#include "dotfiles-qt/update_checker.h"

#include <common-qt/api_error.h>
#include <common-qt/json_store.h>
#include <common-qt/rest_client.h>

#include <common-qt/prelude.h>

#include <QHash>
#include <QFileInfo>
#include <QJsonArray>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSet>
#include <QRegularExpression>
#include <QStringList>
#include <QVersionNumber>

namespace DotfilesQt {

namespace {

constexpr const char *kDefaultRepoPath = "repos/actions-bot-builder/dotfiles";

/// `gh auth token` is a local process; anything slower than this means it is
/// waiting on the network, and the check continues unauthenticated instead.
constexpr int kTokenLookupTimeoutMs = 3000;

/// Headroom on top of the per-request timeouts for the blocking wrapper.
constexpr int kWrapperSlackMs = 2000;

/// Environment token, without spawning anything.
QString tokenFromEnvironment() {
  for (const char *name : {"GH_TOKEN", "GITHUB_TOKEN"}) {
    const QString value = qEnvironmentVariable(name).trimmed();
    if (!value.isEmpty()) {
      return value;
    }
  }
  return {};
}

QString treeSha(const QJsonDocument &document) {
  if (!document.isObject()) {
    return {};
  }
  return document.object().value(QStringLiteral("sha")).toString();
}

bool isReleaseVersion(const QString &value) {
  static const QRegularExpression pattern(QStringLiteral("^v0\\.0\\.(0|[1-9][0-9]*)$"));
  return pattern.match(value).hasMatch();
}

QVersionNumber parsedReleaseVersion(const QString &value) {
  return QVersionNumber::fromString(value.mid(1));
}

bool isSafeReleaseComponent(const QString &value) {
  static const QRegularExpression pattern(
      QStringLiteral("^[a-z0-9][a-z0-9_-]*$"));
  return pattern.match(value).hasMatch();
}

/// Mirrors scripts/app_build.py's manifest validation: the tag format may use
/// only {component}, {version} and {sequence}, and must include the component
/// id and sequence so every component gets its own release tag.
bool validateReleaseTagFormat(const QString &format) {
  bool hasComponent = false;
  bool hasSequence = false;
  for (qsizetype i = 0; i < format.size();) {
    const QChar character = format.at(i);
    if (character == QLatin1Char('{')) {
      if (i + 1 < format.size() && format.at(i + 1) == QLatin1Char('{')) {
        i += 2;
        continue;
      }
      const qsizetype end = format.indexOf(QLatin1Char('}'), i + 1);
      if (end < 0) {
        return false;
      }
      const QString field = format.mid(i + 1, end - i - 1);
      if (field == QLatin1String("component")) {
        hasComponent = true;
      } else if (field == QLatin1String("sequence")) {
        hasSequence = true;
      } else if (field != QLatin1String("version")) {
        return false;
      }
      i = end + 1;
    } else if (character == QLatin1Char('}')) {
      if (i + 1 < format.size() && format.at(i + 1) == QLatin1Char('}')) {
        i += 2;
        continue;
      }
      return false;
    } else {
      ++i;
    }
  }
  return hasComponent && hasSequence;
}

QString expandReleaseTag(const QString &format, const QString &component,
                         const QString &version) {
  QString expanded;
  for (qsizetype i = 0; i < format.size();) {
    const QChar character = format.at(i);
    if (character == QLatin1Char('{')) {
      if (i + 1 < format.size() && format.at(i + 1) == QLatin1Char('{')) {
        expanded.append(QLatin1Char('{'));
        i += 2;
        continue;
      }
      const qsizetype end = format.indexOf(QLatin1Char('}'), i + 1);
      const QString field = format.mid(i + 1, end - i - 1);
      if (field == QLatin1String("component")) {
        expanded.append(component);
      } else if (field == QLatin1String("version")) {
        expanded.append(version);
      } else if (field == QLatin1String("sequence")) {
        expanded.append(version.mid(5));
      }
      i = end + 1;
    } else if (character == QLatin1Char('}') &&
               i + 1 < format.size() && format.at(i + 1) == QLatin1Char('}')) {
      expanded.append(QLatin1Char('}'));
      i += 2;
    } else {
      expanded.append(character);
      ++i;
    }
  }
  return expanded;
}

QString githubRepoPath() {
  const QString repository = qEnvironmentVariable("DOTFILES_RELEASE_REPO").trimmed();
  if (!repository.isEmpty()) {
    static const QRegularExpression safeRepository(
        QStringLiteral("^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$"));
    const QStringList parts = repository.split(QLatin1Char('/'));
    if (safeRepository.match(repository).hasMatch() && parts.size() == 2 &&
        parts[0] != QLatin1String(".") && parts[0] != QLatin1String("..") &&
        parts[1] != QLatin1String(".") && parts[1] != QLatin1String("..")) {
      return QStringLiteral("repos/%1").arg(repository);
    }
  }
  return QString::fromLatin1(kDefaultRepoPath);
}

QList<QSet<QString>> expectedReleaseAssets(const QJsonObject &component,
                                           const QJsonObject &cpuTargets) {
  QList<QSet<QString>> groups;
  const QString identifier = component.value(QStringLiteral("id")).toString();
  const QJsonArray artifacts = component.value(QStringLiteral("artifacts")).isArray()
                                   ? component.value(QStringLiteral("artifacts")).toArray()
                                   : QJsonArray{component.value(QStringLiteral("artifact"))};
  const QJsonArray runtimeAssets = component.value(QStringLiteral("runtime_assets")).toArray();
  const QJsonValue bundle = component.value(QStringLiteral("plasmoid_bundle"));
  for (auto cpu = cpuTargets.begin(); cpu != cpuTargets.end(); ++cpu) {
    const QString cpuName = cpu.key();
    const QString prefix = QStringLiteral("%1-%2-").arg(identifier, cpuName);
    QSet<QString> expected;
    for (const QJsonValue &value : artifacts) {
      if (value.isString() && !value.toString().isEmpty()) {
        expected.insert(prefix + QFileInfo(value.toString()).fileName());
      }
    }
    for (const QJsonValue &value : runtimeAssets) {
      if (!value.isObject()) {
        continue;
      }
      const QJsonObject asset = value.toObject();
      const QString name = asset.value(QStringLiteral("archive")).toBool()
                               ? QFileInfo(asset.value(QStringLiteral("source")).toString()).fileName()
                               : asset.value(QStringLiteral("install")).toString().replace(
                                     QLatin1Char('/'), QLatin1Char('-'));
      if (!name.isEmpty()) {
        expected.insert(prefix + QStringLiteral("runtime-") + name);
      }
    }
    if (bundle.isObject()) {
      expected.insert(prefix + QStringLiteral("runtime-plasmoids.zip"));
    }
    if (!expected.isEmpty()) {
      groups.append(expected);
    }
  }
  return groups;
}

bool hasUploadedReleaseAssets(const QJsonObject &release,
                              const QList<QSet<QString>> &expectedGroups) {
  if (expectedGroups.isEmpty()) {
    return false;
  }
  const QJsonValue assets = release.value(QStringLiteral("assets"));
  if (!assets.isArray()) {
    return false;
  }
  QSet<QString> uploaded;
  for (const QJsonValue &value : assets.toArray()) {
    if (!value.isObject()) {
      continue;
    }
    const QJsonObject asset = value.toObject();
    const QString name = asset.value(QStringLiteral("name")).toString();
    const QString state = asset.value(QStringLiteral("state"))
                              .toString(QStringLiteral("uploaded"));
    if (!name.isEmpty() && state == QLatin1String("uploaded")) {
      uploaded.insert(name);
    }
  }
  // A published release may finish its CPU targets at different times. One
  // target with every uploaded asset is enough to announce the release; the
  // installer still verifies the assets for this machine's target.
  for (const QSet<QString> &expected : expectedGroups) {
    bool complete = true;
    for (const QString &name : expected) {
      if (!uploaded.contains(name)) {
        complete = false;
        break;
      }
    }
    if (complete) {
      return true;
    }
  }
  return false;
}

struct BuildStamp {
  QString stamps;
  QString committedStamps;
  QString branch;
  QString headCommit;
  QString repoRoot;
  QString releaseComponent;
  QString releaseVersion;
};

BuildStamp &buildStamp() {
  static BuildStamp stamp;
  return stamp;
}

} // namespace

void setBuildStamp(const char *scopeStamps, const char *branch,
                   const char *committedStamps) {
  buildStamp().stamps = QString::fromUtf8(scopeStamps);
  buildStamp().committedStamps = QString::fromUtf8(committedStamps);
  buildStamp().branch = QString::fromUtf8(branch);
}

void setBuildRepoRoot(const char *repoRoot) {
  buildStamp().repoRoot = QString::fromUtf8(repoRoot);
}

void setBuildHeadCommit(const char *commit) {
  buildStamp().headCommit = QString::fromUtf8(commit).trimmed();
}

void setBuildRelease(const char *component, const char *version) {
  buildStamp().releaseComponent = QString::fromUtf8(component).trimmed();
  buildStamp().releaseVersion = QString::fromUtf8(version).trimmed();
}

QString buildHeadCommit() { return buildStamp().headCommit; }
QString buildReleaseComponent() { return buildStamp().releaseComponent; }
QString buildReleaseVersion() { return buildStamp().releaseVersion; }

/// Parses the `path=tree-id|path=tree-id|` lists the generated stamp carries.
QHash<QString, QString> parseStampList(const QString &stamps) {
  QHash<QString, QString> parsed;
  for (const QString &entry :
       stamps.split(QLatin1Char('|'), Qt::SkipEmptyParts)) {
    const qsizetype separator = entry.indexOf(QLatin1Char('='));
    if (separator <= 0 || separator >= entry.size() - 1) {
      continue;
    }
    parsed.insert(entry.left(separator), entry.mid(separator + 1));
  }
  return parsed;
}

QList<VersionScope> buildScopes() {
  // The two lists are written from the same scope list in the same order, but
  // HEAD's is looked up by path so a scope that was never committed can be
  // absent without shifting the others.
  const QHash<QString, QString> committed =
      parseStampList(buildStamp().committedStamps);
  QList<VersionScope> scopes;
  for (const QString &entry :
       buildStamp().stamps.split(QLatin1Char('|'), Qt::SkipEmptyParts)) {
    const qsizetype separator = entry.indexOf(QLatin1Char('='));
    if (separator <= 0 || separator >= entry.size() - 1) {
      continue;
    }
    const QString path = entry.left(separator);
    scopes.append({path, entry.mid(separator + 1), committed.value(path)});
  }
  return scopes;
}

QString buildBranch() { return buildStamp().branch; }

QString buildRepoRoot() { return buildStamp().repoRoot; }

VersionChecker::VersionChecker(QUrl apiRoot, QObject *parent)
    : QObject(parent), m_apiRoot(std::move(apiRoot)) {}

VersionChecker::~VersionChecker() = default;

void VersionChecker::setCompletionHandler(CompletionHandler handler) {
  m_handler = std::move(handler);
}

void VersionChecker::start(const QList<VersionScope> &localScopes,
                           const QString &localBranch, int timeoutMs) {
  if (m_running) {
    return;
  }
  m_running = true;
  m_scopes = localScopes;
  m_branch = localBranch;
  m_timeoutMs = qMax(1, timeoutMs);
  m_checkedPaths.clear();
  m_index = 0;
  m_result = VersionCheckResult{};
  m_releaseCheck = false;
  m_releaseComponent.clear();
  m_releaseVersion.clear();
  m_releaseTag.clear();
  m_tokenResolved = false;
  m_originAheadKnown = false;
  m_originAhead = false;

  auto skip = [this](const QString &notice) {
    VersionCheckResult result;
    result.localRevision =
        m_scopes.isEmpty() ? QString() : m_scopes.first().revision;
    result.notice = notice;
    finish(result);
  };

  if (m_scopes.isEmpty()) {
    skip(QStringLiteral("no revision stamped at build time"));
    return;
  }
  m_result.localRevision = m_scopes.first().revision;

  if (!m_branch.isEmpty() && m_branch != QStringLiteral("main")) {
    skip(QStringLiteral("branch %1").arg(m_branch));
    return;
  }
  for (const VersionScope &scope : m_scopes) {
    if (scope.revision.isEmpty()) {
      skip(QStringLiteral("no revision stamped at build time"));
      return;
    }
  }

  resolveToken();
}

void VersionChecker::startReleaseCheck(const QString &component,
                                       const QString &localVersion,
                                       int timeoutMs) {
  if (m_running) {
    return;
  }
  m_running = true;
  m_timeoutMs = qMax(1, timeoutMs);
  m_releaseCheck = true;
  m_releaseComponent = component.trimmed();
  m_releaseVersion = localVersion.trimmed();
  m_scopes.clear();
  m_branch.clear();
  m_checkedPaths.clear();
  m_index = 0;
  m_result = VersionCheckResult{};
  m_result.releaseVersionCheck = true;
  m_result.localRevision = m_releaseVersion;
  m_tokenResolved = true;
  m_originAheadKnown = false;
  m_originAhead = false;

  if (!isSafeReleaseComponent(m_releaseComponent) ||
      !isReleaseVersion(m_releaseVersion)) {
    m_result.notice = QStringLiteral(
        "no valid app release version was stamped at build time");
    finish(m_result);
    return;
  }

  configureClient({});
  checkReleaseManifest();
}

void VersionChecker::abort() {
  m_running = false;
  m_tokenResolved = true;
  if (m_tokenTimeout) {
    m_tokenTimeout->stop();
  }
  if (m_tokenProcess) {
    m_tokenProcess->disconnect(this);
    m_tokenProcess->kill();
    m_tokenProcess->deleteLater();
    m_tokenProcess = nullptr;
  }
  if (m_client) {
    m_client->networkAccessManager().clearConnectionCache();
  }
}

void VersionChecker::resolveToken() {
  const QString environmentToken = tokenFromEnvironment();
  if (!environmentToken.isEmpty()) {
    applyToken(environmentToken);
    return;
  }

  m_tokenProcess = new QProcess(this);
  m_tokenProcess->setProgram(QStringLiteral("gh"));
  m_tokenProcess->setArguments(
      {QStringLiteral("auth"), QStringLiteral("token")});
  connect(m_tokenProcess, &QProcess::errorOccurred, this,
          [this](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
              applyToken({});
            }
          });
  connect(m_tokenProcess,
          qOverload<int, QProcess::ExitStatus>(&QProcess::finished), this,
          [this](int exitCode, QProcess::ExitStatus status) {
            const QString token =
                status == QProcess::NormalExit && exitCode == 0
                    ? QString::fromUtf8(m_tokenProcess->readAllStandardOutput())
                          .trimmed()
                    : QString();
            applyToken(token);
          });

  m_tokenTimeout = new QTimer(this);
  m_tokenTimeout->setSingleShot(true);
  connect(m_tokenTimeout, &QTimer::timeout, this, [this]() {
    if (!m_tokenProcess) {
      return;
    }
    m_tokenProcess->disconnect(this);
    m_tokenProcess->kill();
    m_tokenProcess->deleteLater();
    m_tokenProcess = nullptr;
    applyToken({});
  });
  m_tokenTimeout->start(kTokenLookupTimeoutMs);
  m_tokenProcess->start();
}

void VersionChecker::applyToken(const QString &token) {
  if (m_tokenResolved || !m_running) {
    return;
  }
  m_tokenResolved = true;
  if (m_tokenTimeout) {
    m_tokenTimeout->stop();
    m_tokenTimeout->deleteLater();
    m_tokenTimeout = nullptr;
  }
  if (m_tokenProcess) {
    m_tokenProcess->deleteLater();
    m_tokenProcess = nullptr;
  }
  m_token = token;

  configureClient(token);
  beginRequests();
}

void VersionChecker::configureClient(const QString &token) {
  // One manager for the whole check, living on this object's thread. Creating
  // and destroying one per request left keep-alive sockets behind for
  // connections GitHub had already closed, and Qt's HTTP thread spun on them
  // at 100% CPU.
  m_client = std::make_unique<CommonUi::RestClient>(m_apiRoot, this);
  m_client->setTimeout(m_timeoutMs);

  QHash<QByteArray, QByteArray> headers;
  headers.insert("Accept", "application/vnd.github+json");
  if (!token.isEmpty()) {
    headers.insert("Authorization", QByteArray("Bearer ") + token.toUtf8());
  }
  m_client->setDefaultHeaders(headers);
}

void VersionChecker::getCachedJson(
    const QString &path,
    std::function<void(bool, const QJsonDocument &, const CommonUi::ApiErrorInfo &)> callback) {
  if (!m_running || !m_client) {
    return;
  }
  const QString cachePath =
      CommonUi::JsonStore::cachePath(QStringLiteral("dotfiles-qt"),
                                     QStringLiteral("github-http-cache.json"));
  const QString cacheKey = m_apiRoot.toString() + QLatin1Char('\n') + path;
  QJsonObject cachedEntry;
  const QJsonObject cache = CommonUi::JsonStore::read(cachePath);
  if (cache.value(cacheKey).isObject()) {
    cachedEntry = cache.value(cacheKey).toObject();
  }
  const QString etag = cachedEntry.value(QStringLiteral("etag")).toString();
  const QByteArray cachedBody =
      cachedEntry.value(QStringLiteral("body")).toString().toUtf8();

  auto send = std::make_shared<std::function<void(bool)>>();
  *send = [this, path, cachePath, cacheKey, etag, cachedBody, callback,
           send](bool conditional) {
    if (!m_running || !m_client) {
      return;
    }
    QNetworkRequest request(m_client->urlForPath(path));
    if (conditional && !etag.isEmpty()) {
      request.setRawHeader("If-None-Match", etag.toUtf8());
    }
    QNetworkReply *reply = m_client->sendRawRequest(request, "GET");
    connect(reply, &QNetworkReply::finished, this,
            [this, reply, cachePath, cacheKey, cachedBody, callback, send]() {
      if (!m_running) {
        reply->deleteLater();
        return;
      }
      const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
      const QByteArray payload = reply->readAll();
      const QString responseEtag =
          QString::fromLatin1(reply->rawHeader("ETag")).trimmed();
      if (status == 304) {
        reply->deleteLater();
        const QJsonDocument cachedDocument = QJsonDocument::fromJson(cachedBody);
        if (!cachedBody.isEmpty() && !cachedDocument.isNull()) {
          callback(true, cachedDocument, CommonUi::ApiErrorInfo{});
          return;
        }
        // The cache disappeared between the conditional request and its
        // reply: retry unconditionally instead of flashing a 304 failure.
        (*send)(false);
        return;
      }
      const QJsonDocument document = QJsonDocument::fromJson(payload);
      const bool success = reply->error() == QNetworkReply::NoError && !document.isNull();
      CommonUi::ApiErrorInfo error;
      if (!success) {
        error.httpStatus = status;
        error.endpoint = reply->url().path();
        error.method = QStringLiteral("GET");
        error.rawResponse = payload;
        if (document.isObject()) {
          const QJsonObject object = document.object();
          QString message = object.value(QStringLiteral("message")).toString();
          if (message.isEmpty()) {
            message = object.value(QStringLiteral("error")).toString();
          }
          if (message.isEmpty()) {
            message = object.value(QStringLiteral("detail")).toString();
          }
          error.message = message;
        }
        if (document.isNull() && reply->error() == QNetworkReply::NoError) {
          error.errorCode = QStringLiteral("invalid_json");
          error.message = QStringLiteral("The response was not valid JSON");
        }
        if (error.message.isEmpty()) {
          error.message = reply->errorString();
        }
      } else if (!responseEtag.isEmpty()) {
        CommonUi::JsonStore::update(cachePath, [&](QJsonObject &root) {
          root.insert(cacheKey,
                      QJsonObject{{QStringLiteral("etag"), responseEtag},
                                  {QStringLiteral("body"),
                                   QString::fromUtf8(payload)}});
        });
      }
      reply->deleteLater();
      callback(success, document, error);
    });
  };
  (*send)(!etag.isEmpty());
}

void VersionChecker::beginRequests() {
  m_index = 0;
  checkNextScope();
}

void VersionChecker::checkNextScope() {
  if (!m_running) {
    return;
  }
  if (m_index >= m_scopes.size()) {
    const QString checked = m_checkedPaths.join(QStringLiteral(", "));
    if (m_result.localOnlyPaths.isEmpty() && m_result.unpushedPaths.isEmpty()) {
      m_result.notice = QStringLiteral("%1 matches origin").arg(checked);
    } else if (m_result.localOnlyPaths.isEmpty()) {
      m_result.notice =
          QStringLiteral(
              "%1 is ahead of origin (unpublished commits); nothing to update")
              .arg(m_result.unpushedPaths.join(QStringLiteral(", ")));
    } else if (m_result.unpushedPaths.isEmpty()) {
      m_result.notice =
          QStringLiteral(
              "%1 carries uncommitted changes; origin has nothing newer")
              .arg(m_result.localOnlyPaths.join(QStringLiteral(", ")));
    } else {
      // One scope can be dirty while another has commits origin lacks.
      m_result.notice =
          QStringLiteral(
              "%1 carries uncommitted changes and %2 has unpublished commits; "
              "origin has nothing newer")
              .arg(m_result.localOnlyPaths.join(QStringLiteral(", ")),
                   m_result.unpushedPaths.join(QStringLiteral(", ")));
    }
    finish(m_result);
    return;
  }

  const VersionScope scope = m_scopes.at(m_index);
  m_checkedPaths.append(scope.path);

  const QString ref = m_branch.isEmpty() ? QStringLiteral("main") : m_branch;
  QString publicPath = scope.path;
  if (publicPath.startsWith(QStringLiteral("apps/"))) {
    publicPath.remove(0, 5);
  }
  const QString treePath = QStringLiteral("%1/git/trees/%2:%3")
                               .arg(githubRepoPath(), ref, publicPath);

  getCachedJson(
      treePath,
      [this, scope](bool success, const QJsonDocument &document,
                    const CommonUi::ApiErrorInfo &error) {
        if (!m_running) {
          return;
        }
        const QString remoteRevision = success ? treeSha(document) : QString();
        if (remoteRevision.isEmpty()) {
          const QString detail = error.message.isEmpty()
                                     ? QStringLiteral("no response")
                                     : error.message;
          m_result.notice =
              error.httpStatus > 0
                  ? QStringLiteral("GitHub returned %1 (%2)")
                        .arg(error.httpStatus)
                        .arg(detail)
                  : QStringLiteral("GitHub unreachable: %1").arg(detail);
          finish(m_result);
          return;
        }
        m_result.remoteRevision = remoteRevision;
        m_result.localRevision = scope.revision;
        if (remoteRevision != scope.revision) {
          // Origin's tree is exactly the one this build's HEAD records, so
          // origin holds nothing the build's commit lacks: the difference is
          // the build's own uncommitted edits, and pulling cannot change it.
          // A dirty build of a commit that is itself behind differs from HEAD's
          // tree too, so a real update is never swallowed here.
          if (!scope.committedRevision.isEmpty() &&
              remoteRevision == scope.committedRevision) {
            m_result.localOnlyPaths.append(scope.path);
            ++m_index;
            checkNextScope();
            return;
          }
          // The work tree was clean relative to HEAD, or origin moved as well.
          // Tree ids cannot say which side is newer, so ask origin; the answer
          // covers every scope, since it is about this build's commit.
          if (m_originAheadKnown) {
            if (m_originAhead) {
              m_result.outdated = true;
              m_result.notice =
                  QStringLiteral("origin has newer content for %1")
                      .arg(scope.path);
              finish(m_result);
              return;
            }
            m_result.unpushedPaths.append(scope.path);
            ++m_index;
            checkNextScope();
            return;
          }
          resolveDirection(scope);
          return;
        }
        ++m_index;
        checkNextScope();
      });
}

void VersionChecker::checkReleaseManifest() {
  if (!m_running || !m_client) {
    return;
  }
  const QString path = QStringLiteral("%1/contents/release-components.json")
                           .arg(githubRepoPath());
  getCachedJson(
      path,
      [this](bool success, const QJsonDocument &document,
             const CommonUi::ApiErrorInfo &error) {
        if (!m_running) {
          return;
        }
        if (!success || !document.isObject()) {
          if (success) {
            m_result.notice =
                QStringLiteral("GitHub returned an invalid app release manifest");
            finish(m_result);
            return;
          }
          const QString detail = error.message.isEmpty()
                                     ? QStringLiteral("no response")
                                     : error.message;
          m_result.notice =
              error.httpStatus > 0
                  ? QStringLiteral("GitHub returned %1 (%2)")
                        .arg(error.httpStatus)
                        .arg(detail)
                  : QStringLiteral("GitHub unreachable: %1").arg(detail);
          finish(m_result);
          return;
        }

        const QJsonObject contentResponse = document.object();
        const QByteArray encoded =
            contentResponse.value(QStringLiteral("content"))
                .toString()
                .toLatin1();
        const QByteArray decoded = QByteArray::fromBase64(encoded);
        QJsonParseError parseError;
        const QJsonDocument manifest =
            QJsonDocument::fromJson(decoded, &parseError);
        const QJsonObject manifestObject = manifest.object();
        const QJsonValue schemaVersion =
            manifestObject.value(QStringLiteral("schema_version"));
        if (contentResponse.value(QStringLiteral("encoding")).toString() !=
                QLatin1String("base64") ||
            parseError.error != QJsonParseError::NoError ||
            !manifest.isObject() || !schemaVersion.isDouble() ||
            schemaVersion.toDouble(-1.0) != 1.0 ||
            !manifestObject.value(QStringLiteral("components")).isArray()) {
          m_result.notice =
              QStringLiteral("GitHub returned an invalid app release manifest");
          finish(m_result);
          return;
        }

        const QJsonValue tagFormatValue =
            manifestObject.value(QStringLiteral("tag_format"));
        if (!tagFormatValue.isString() ||
            !validateReleaseTagFormat(tagFormatValue.toString())) {
          m_result.notice = QStringLiteral(
              "the app release manifest has an invalid tag format");
          finish(m_result);
          return;
        }

        const QJsonArray components =
            manifestObject.value(QStringLiteral("components")).toArray();
        const QJsonObject cpuTargets =
            manifestObject.value(QStringLiteral("cpu_targets")).toObject();
        QString latestVersion;
        QJsonObject releaseComponent;
        for (const QJsonValue &value : components) {
          if (!value.isObject()) {
            continue;
          }
          const QJsonObject component = value.toObject();
          if (component.value(QStringLiteral("id")).toString() ==
                  m_releaseComponent &&
              component.value(QStringLiteral("release")).toBool()) {
            latestVersion =
                component.value(QStringLiteral("version")).toString();
            releaseComponent = component;
            break;
          }
        }
        if (!isReleaseVersion(latestVersion)) {
          m_result.notice =
              QStringLiteral("no released version is listed for %1")
                  .arg(m_releaseComponent);
          finish(m_result);
          return;
        }

        m_result.remoteRevision = latestVersion;
        if (parsedReleaseVersion(latestVersion) <=
            parsedReleaseVersion(m_releaseVersion)) {
          m_result.notice = QStringLiteral("%1 is current (latest %2)")
                                .arg(m_releaseComponent, latestVersion);
          finish(m_result);
          return;
        }

        const QString tagFormat = tagFormatValue.toString();
        const QString tag =
            expandReleaseTag(tagFormat, m_releaseComponent, latestVersion);
        static const QRegularExpression safeTag(
            QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]*$"));
        if (tag.isEmpty() || tag == tagFormat || !safeTag.match(tag).hasMatch()) {
          m_result.notice = QStringLiteral(
              "the app release manifest has an invalid tag format");
          finish(m_result);
          return;
        }
        checkReleaseTag(latestVersion, tag, releaseComponent, cpuTargets);
      });
}

void VersionChecker::checkReleaseTag(const QString &latestVersion,
                                     const QString &tag,
                                     const QJsonObject &component,
                                     const QJsonObject &cpuTargets) {
  if (!m_running || !m_client) {
    return;
  }
  const QString path =
      QStringLiteral("%1/releases/tags/%2").arg(githubRepoPath(), tag);
  const QList<QSet<QString>> expected = expectedReleaseAssets(component, cpuTargets);
  getCachedJson(
      path,
      [this, latestVersion, tag, expected](bool success,
                                           const QJsonDocument &document,
                                           const CommonUi::ApiErrorInfo &error) {
        if (!m_running) {
          return;
        }
        const QJsonObject release = document.object();
        const bool published =
            success && document.isObject() &&
            release.value(QStringLiteral("tag_name")).toString() == tag &&
            !release.value(QStringLiteral("draft")).toBool() &&
            hasUploadedReleaseAssets(release, expected);
        if (published) {
          m_result.outdated = true;
          m_result.remoteRevision = latestVersion;
          m_result.notice =
              QStringLiteral("%1 %2 is available (installed %3)")
                  .arg(m_releaseComponent, latestVersion, m_releaseVersion);
        } else if (error.httpStatus > 0) {
          m_result.notice =
              QStringLiteral("GitHub returned %1 while checking %2")
                  .arg(error.httpStatus)
                  .arg(tag);
        } else if (success) {
          m_result.notice =
              QStringLiteral("%1 is not published with release assets yet")
                  .arg(tag);
        } else {
          const QString detail = error.message.isEmpty()
                                     ? QStringLiteral("no response")
                                     : error.message;
          m_result.notice =
              QStringLiteral("GitHub unreachable while checking %1: %2")
                  .arg(tag, detail);
        }
        finish(m_result);
      });
}

void VersionChecker::resolveDirection(const VersionScope &scope) {
  const QString head = buildHeadCommit();
  if (head.isEmpty()) {
    // A stamp from before the commit was recorded: nothing to ask about, so
    // report the difference as before rather than hide a possible update.
    m_result.outdated = true;
    m_result.notice =
        QStringLiteral("origin has newer content for %1").arg(scope.path);
    finish(m_result);
    return;
  }

  const QString ref = m_branch.isEmpty() ? QStringLiteral("main") : m_branch;
  const QString comparePath = QStringLiteral("%1/compare/%2...%3")
                                  .arg(githubRepoPath(), head, ref);

  getCachedJson(
      comparePath,
      [this, scope](bool success, const QJsonDocument &document,
                    const CommonUi::ApiErrorInfo &error) {
        if (!m_running) {
          return;
        }
        const QString status =
            success
                ? document.object().value(QStringLiteral("status")).toString()
                : QString();

        // GitHub describes `compare/<base>...<head>` from the second ref's
        // side: "ahead" means the origin ref is ahead of the build's commit,
        // and "diverged" means both moved. Either way origin holds content this
        // build lacks.
        if (status == QLatin1String("ahead") ||
            status == QLatin1String("diverged")) {
          m_originAheadKnown = true;
          m_originAhead = true;
          m_result.outdated = true;
          m_result.notice =
              QStringLiteral("origin has newer content for %1").arg(scope.path);
          finish(m_result);
          return;
        }

        // "behind": the build has commits origin does not. 404: origin has
        // never seen this commit, so it exists only here. Both mean origin
        // holds nothing newer and a pull would change nothing.
        if ((success && !status.isEmpty()) ||
            (!success && error.httpStatus == 404)) {
          m_originAheadKnown = true;
          m_originAhead = false;
          m_result.unpushedPaths.append(scope.path);
          ++m_index;
          checkNextScope();
          return;
        }

        // Cannot tell. A chip has to mean origin positively holds newer
        // content, which an unanswered probe does not establish.
        const QString detail = error.message.isEmpty()
                                   ? QStringLiteral("unexpected response")
                                   : error.message;
        m_result.localRevision = scope.revision;
        m_result.notice =
            error.httpStatus > 0
                ? QStringLiteral(
                      "GitHub returned %1 while comparing with origin (%2)")
                      .arg(error.httpStatus)
                      .arg(detail)
                : QStringLiteral(
                      "GitHub unreachable while comparing with origin: %1")
                      .arg(detail);
        finish(m_result);
      });
}

void VersionChecker::finish(VersionCheckResult result) {
  m_running = false;
  // The check is answered: drop GitHub's pooled keep-alive sockets instead of
  // leaving them idle in the manager.
  if (m_client) {
    m_client->networkAccessManager().clearConnectionCache();
  }
  const CompletionHandler handler = m_handler;
  if (!handler) {
    return;
  }
  QMetaObject::invokeMethod(
      this, [handler, result = std::move(result)]() { handler(result); },
      Qt::QueuedConnection);
}

VersionCheckResult checkRemoteVersion(const QList<VersionScope> &localScopes,
                                      const QString &localBranch,
                                      const QString &apiRoot, int timeoutMs) {
  VersionCheckResult result;
  bool done = false;

  QEventLoop loop;
  QTimer guard;
  guard.setSingleShot(true);
  QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);

  VersionChecker checker{QUrl{apiRoot}};
  checker.setCompletionHandler([&](const VersionCheckResult &answer) {
    result = answer;
    done = true;
    loop.quit();
  });
  checker.start(localScopes, localBranch, timeoutMs);

  // Token lookup, one tree request per scope, and the direction probe that can
  // follow a differing tree.
  guard.start(kTokenLookupTimeoutMs +
              qMax(1, timeoutMs) * (static_cast<int>(localScopes.size()) + 2) +
              kWrapperSlackMs);
  loop.exec(QEventLoop::ExcludeUserInputEvents);

  if (!done) {
    checker.abort();
    result.localRevision =
        localScopes.isEmpty() ? QString() : localScopes.first().revision;
    result.notice =
        QStringLiteral("GitHub unreachable: the version check timed out");
  }
  return result;
}

VersionCheckResult checkRemoteReleaseVersion(const QString &component,
                                             const QString &localVersion,
                                             const QString &apiRoot,
                                             int timeoutMs) {
  VersionCheckResult result;
  bool done = false;

  QEventLoop loop;
  QTimer guard;
  guard.setSingleShot(true);
  QObject::connect(&guard, &QTimer::timeout, &loop, &QEventLoop::quit);

  VersionChecker checker{QUrl{apiRoot}};
  checker.setCompletionHandler([&](const VersionCheckResult &answer) {
    result = answer;
    done = true;
    loop.quit();
  });
  checker.startReleaseCheck(component, localVersion, timeoutMs);
  guard.start(qMax(1, timeoutMs) * 2 + kWrapperSlackMs);
  loop.exec(QEventLoop::ExcludeUserInputEvents);

  if (!done) {
    checker.abort();
    result.releaseVersionCheck = true;
    result.localRevision = localVersion;
    result.notice =
        QStringLiteral("GitHub unreachable: the release check timed out");
  }
  return result;
}

} // namespace DotfilesQt
