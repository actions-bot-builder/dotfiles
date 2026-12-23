#include "dotfiles-qt/contract_revision.h"

#include <common-qt/json_store.h>
#include <common-qt/rest_client.h>

#include <QEventLoop>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>
#include <QUrlQuery>

namespace DotfilesQt {

namespace {

/// A slow `gh auth token` is waiting on the network; continue without a token.
constexpr int kTokenLookupTimeoutMs = 3000;

QString tokenFromEnvironment() {
  for (const char *name : {"GH_TOKEN", "GITHUB_TOKEN"}) {
    const QString value = qEnvironmentVariable(name).trimmed();
    if (!value.isEmpty()) {
      return value;
    }
  }
  return {};
}

QString tokenFromGhCli() {
  QProcess process;
  process.setProgram(QStringLiteral("gh"));
  process.setArguments({QStringLiteral("auth"), QStringLiteral("token")});
  process.start();
  if (!process.waitForStarted(kTokenLookupTimeoutMs)) {
    return {};
  }
  if (!process.waitForFinished(kTokenLookupTimeoutMs)) {
    process.kill();
    process.waitForFinished(200);
    return {};
  }
  if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
    return {};
  }
  return QString::fromUtf8(process.readAllStandardOutput()).trimmed();
}

bool isSafeReleaseComponent(const QString &value) {
  static const QRegularExpression pattern(QStringLiteral("^[a-z0-9][a-z0-9_-]*$"));
  return pattern.match(value).hasMatch();
}

bool isReleaseVersion(const QString &value) {
  static const QRegularExpression pattern(QStringLiteral("^v0\\.0\\.(0|[1-9][0-9]*)$"));
  return pattern.match(value).hasMatch();
}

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
      if (end < 0) {
        return {};
      }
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

bool isSafeReleaseTag(const QString &value) {
  static const QRegularExpression pattern(
      QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]*$"));
  return pattern.match(value).hasMatch();
}

struct GitHubResponse {
  int status = 0;
  QByteArray body;
  QString etag;
  QNetworkReply::NetworkError error = QNetworkReply::NoError;
  QString errorString;
  bool timedOut = false;
};

/// Drops pooled GitHub keep-alive sockets before the manager is destroyed so
/// Qt's HTTP thread cannot spin on sockets GitHub already closed.
struct ConnectionCacheGuard {
  CommonUi::RestClient &client;
  ~ConnectionCacheGuard() {
    client.networkAccessManager().clearConnectionCache();
  }
};

/// Runs synchronously with its own event loop and a hard time budget. Callers
/// invoke it from the background contract check or tests, never the startup path.
GitHubResponse getBlocking(CommonUi::RestClient &client, const QNetworkRequest &request,
                           int timeoutMs) {
  GitHubResponse response;
  QNetworkReply *reply = client.sendRawRequest(request, "GET", {}, timeoutMs);

  QEventLoop loop;
  QTimer guard;
  guard.setSingleShot(true);
  QObject::connect(&guard, &QTimer::timeout, &loop, [&]() {
    response.timedOut = true;
    loop.quit();
  });
  QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
  guard.start(timeoutMs);
  if (!reply->isFinished()) {
    loop.exec(QEventLoop::ExcludeUserInputEvents);
  }
  guard.stop();

  if (response.timedOut || !reply->isFinished()) {
    reply->abort();
    reply->deleteLater();
    response.timedOut = true;
    return response;
  }

  response.status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
  response.body = reply->readAll();
  response.etag = QString::fromLatin1(reply->rawHeader("ETag")).trimmed();
  response.error = reply->error();
  response.errorString = reply->errorString();
  reply->deleteLater();
  return response;
}

/// Uses a cache file separate from UpdateNotice's github-http-cache.json so
/// raw/json media types never collide and background contract checks never race
/// UpdateNotice's cache writes.
GitHubResponse getCachedGitHubPath(CommonUi::RestClient &client,
                                   const QUrl &apiRoot, const QString &path,
                                   const QUrlQuery &query,
                                   const QByteArray &accept,
                                   const QString &resolvedToken,
                                   int timeoutMs) {
  const QString cachePath = CommonUi::JsonStore::cachePath(
      QStringLiteral("dotfiles-qt"),
      QStringLiteral("contract-http-cache.json"));
  const QUrl fullUrl =
      query.isEmpty() ? client.urlForPath(path) : client.urlForPath(path, query);
  const QString cacheKey = apiRoot.toString() + QLatin1Char('\n') +
                           fullUrl.toString() + QLatin1Char('\n') +
                           QString::fromLatin1(accept);
  const QJsonObject cache = CommonUi::JsonStore::read(cachePath);
  const QJsonObject cachedEntry = cache.value(cacheKey).toObject();
  const QString etag = cachedEntry.value(QStringLiteral("etag")).toString();
  const QByteArray cachedBody =
      cachedEntry.value(QStringLiteral("body")).toString().toUtf8();

  auto fetch = [&](bool conditional) {
    QNetworkRequest request(fullUrl);
    request.setRawHeader("Accept", accept);
    request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
    request.setRawHeader("Authorization",
                         QByteArrayLiteral("Bearer ") + resolvedToken.toUtf8());
    if (conditional && !etag.isEmpty()) {
      request.setRawHeader("If-None-Match", etag.toUtf8());
    }
    return getBlocking(client, request, timeoutMs);
  };

  GitHubResponse response = fetch(!etag.isEmpty());
  if (response.status == 304) {
    if (!cachedBody.isEmpty()) {
      response.status = 200;
      response.body = cachedBody;
      response.error = QNetworkReply::NoError;
      return response;
    }
    response = fetch(false);
  }
  if (!response.timedOut && response.error == QNetworkReply::NoError &&
      response.status >= 200 && response.status < 300) {
    CommonUi::JsonStore::update(cachePath, [&](QJsonObject &root) {
      if (response.etag.isEmpty()) {
        // A newer successful response without a validator must not keep
        // serving an older cached body on the next conditional request.
        root.remove(cacheKey);
        return;
      }
      root.insert(cacheKey,
                  QJsonObject{{QStringLiteral("etag"), response.etag},
                              {QStringLiteral("body"),
                               QString::fromUtf8(response.body)}});
    });
  }
  return response;
}

} // namespace

QString gitHubToken() {
  QString environmentToken = tokenFromEnvironment();
  if (!environmentToken.isEmpty()) {
    return environmentToken;
  }
  return tokenFromGhCli();
}

PublishedContractRevision
fetchPublishedContractRevision(const QUrl &apiRoot, const QString &repo,
                               const QString &filePath, const QString &ref,
                               int timeoutMs, const QString &token) {
  PublishedContractRevision result;
  if (!apiRoot.isValid() || apiRoot.isEmpty() || repo.isEmpty() || filePath.isEmpty()) {
    result.notice = QStringLiteral("no GitHub location configured");
    return result;
  }

  const QString resolvedToken = token.isEmpty() ? gitHubToken() : token;
  if (resolvedToken.isEmpty()) {
    result.notice = QStringLiteral("no GitHub token (set GH_TOKEN or run `gh auth login`)");
    return result;
  }

  CommonUi::RestClient client(apiRoot);
  ConnectionCacheGuard cacheGuard{client};
  const int budget = qMax(1, timeoutMs);
  client.setTimeout(budget);
  client.setNetworkLogSource(QStringLiteral("ContractRevision"));

  QUrlQuery query;
  query.addQueryItem(QStringLiteral("ref"), ref);
  const QString path =
      QStringLiteral("repos/%1/contents/%2").arg(repo, filePath);

  const GitHubResponse response = getCachedGitHubPath(
      client, apiRoot, path, query,
      QByteArrayLiteral("application/vnd.github.raw"), resolvedToken, budget);
  if (response.timedOut) {
    result.notice = QStringLiteral("GitHub request timed out");
    return result;
  }
  if (response.error != QNetworkReply::NoError || response.status < 200 ||
      response.status >= 300) {
    result.notice = response.status > 0
                        ? QStringLiteral("GitHub returned %1").arg(response.status)
                        : response.errorString;
    return result;
  }

  const QString revision = QString::fromUtf8(response.body).trimmed();
  // A JSON envelope means the media type was ignored; comparing it would block
  // every client over a transport detail.
  if (revision.isEmpty() || revision.contains(QLatin1Char('{')) ||
      revision.contains(QLatin1Char('\n'))) {
    result.notice = QStringLiteral("GitHub returned an unexpected response shape");
    return result;
  }

  result.available = true;
  result.revision = revision;
  return result;
}

PublishedReleaseRef resolvePublishedReleaseRef(const QUrl &apiRoot,
                                               const QString &repo,
                                               const QString &component,
                                               int timeoutMs,
                                               const QString &token) {
  PublishedReleaseRef result;
  if (!apiRoot.isValid() || apiRoot.isEmpty() || repo.isEmpty() ||
      component.isEmpty()) {
    result.notice = QStringLiteral("no GitHub location configured");
    return result;
  }
  if (!isSafeReleaseComponent(component)) {
    result.notice = QStringLiteral("invalid release component");
    return result;
  }

  const QString resolvedToken = token.isEmpty() ? gitHubToken() : token;
  if (resolvedToken.isEmpty()) {
    result.notice = QStringLiteral(
        "no GitHub token (set GH_TOKEN or run `gh auth login`)");
    return result;
  }
  const int budget = qMax(1, timeoutMs);
  CommonUi::RestClient client(apiRoot);
  ConnectionCacheGuard cacheGuard{client};
  client.setTimeout(budget);
  client.setNetworkLogSource(QStringLiteral("ContractRevision"));

  const QString manifestPath =
      QStringLiteral("repos/%1/contents/release-components.json").arg(repo);
  const GitHubResponse manifestResponse = getCachedGitHubPath(
      client, apiRoot, manifestPath, QUrlQuery(),
      QByteArrayLiteral("application/vnd.github.raw"), resolvedToken, budget);
  if (manifestResponse.timedOut) {
    result.notice = QStringLiteral("GitHub request timed out");
    return result;
  }
  if (manifestResponse.error != QNetworkReply::NoError ||
      manifestResponse.status < 200 || manifestResponse.status >= 300) {
    result.notice =
        manifestResponse.status > 0
            ? QStringLiteral("GitHub returned %1").arg(manifestResponse.status)
            : manifestResponse.errorString;
    return result;
  }

  const QJsonDocument manifestDocument =
      QJsonDocument::fromJson(manifestResponse.body);
  if (!manifestDocument.isObject()) {
    result.notice = QStringLiteral("invalid app release manifest");
    return result;
  }
  const QJsonObject manifest = manifestDocument.object();
  const QJsonValue schemaVersion =
      manifest.value(QStringLiteral("schema_version"));
  const QJsonValue tagFormatValue =
      manifest.value(QStringLiteral("tag_format"));
  if (!schemaVersion.isDouble() || schemaVersion.toDouble(-1.0) != 1.0 ||
      !tagFormatValue.isString() ||
      !validateReleaseTagFormat(tagFormatValue.toString())) {
    result.notice = QStringLiteral("invalid app release manifest");
    return result;
  }

  QString publishedVersion;
  const QJsonArray components =
      manifest.value(QStringLiteral("components")).toArray();
  for (const QJsonValue &value : components) {
    if (!value.isObject()) {
      continue;
    }
    const QJsonObject candidate = value.toObject();
    if (candidate.value(QStringLiteral("id")).toString() == component &&
        candidate.value(QStringLiteral("release")).toBool()) {
      publishedVersion = candidate.value(QStringLiteral("version")).toString();
      break;
    }
  }
  if (!isReleaseVersion(publishedVersion)) {
    result.notice = QStringLiteral("no released version is listed for %1")
                        .arg(component);
    return result;
  }

  const QString tagFormat = tagFormatValue.toString();
  const QString tag = expandReleaseTag(tagFormat, component, publishedVersion);
  if (tag.isEmpty() || tag == tagFormat || !isSafeReleaseTag(tag)) {
    result.notice = QStringLiteral("the app release manifest has an invalid tag format");
    return result;
  }

  const QString releasePath =
      QStringLiteral("repos/%1/releases/tags/%2").arg(repo, tag);
  const GitHubResponse releaseResponse = getCachedGitHubPath(
      client, apiRoot, releasePath, QUrlQuery(),
      QByteArrayLiteral("application/vnd.github+json"), resolvedToken, budget);
  if (releaseResponse.timedOut) {
    result.notice = QStringLiteral("GitHub request timed out");
    return result;
  }
  if (releaseResponse.error != QNetworkReply::NoError ||
      releaseResponse.status < 200 || releaseResponse.status >= 300) {
    result.notice =
        releaseResponse.status > 0
            ? QStringLiteral("GitHub returned %1").arg(releaseResponse.status)
            : releaseResponse.errorString;
    return result;
  }

  const QJsonDocument releaseDocument =
      QJsonDocument::fromJson(releaseResponse.body);
  if (!releaseDocument.isObject()) {
    result.notice = QStringLiteral("invalid published release");
    return result;
  }
  const QJsonObject release = releaseDocument.object();
  if (release.value(QStringLiteral("tag_name")).toString() != tag ||
      release.value(QStringLiteral("draft")).toBool()) {
    result.notice =
        QStringLiteral("release %1 is not published yet").arg(tag);
    return result;
  }
  bool hasUploadedAsset = false;
  const QJsonArray assets = release.value(QStringLiteral("assets")).toArray();
  for (const QJsonValue &value : assets) {
    if (!value.isObject()) {
      continue;
    }
    const QJsonObject asset = value.toObject();
    const QString name = asset.value(QStringLiteral("name")).toString();
    const QString state = asset.value(QStringLiteral("state"))
                              .toString(QStringLiteral("uploaded"));
    if (!name.isEmpty() && state == QLatin1String("uploaded")) {
      hasUploadedAsset = true;
      break;
    }
  }
  if (!hasUploadedAsset) {
    result.notice =
        QStringLiteral("release %1 has no uploaded assets yet").arg(tag);
    return result;
  }

  result.available = true;
  result.tag = tag;
  return result;
}

CommitOrder compareBuildWithOrigin(const QUrl &apiRoot, const QString &repo,
                                   const QString &buildCommit, const QString &ref,
                                   int timeoutMs, const QString &token) {
  if (!apiRoot.isValid() || apiRoot.isEmpty() || repo.isEmpty() ||
      buildCommit.isEmpty() || ref.isEmpty()) {
    return CommitOrder::Unknown;
  }

  const QString resolvedToken = token.isEmpty() ? gitHubToken() : token;
  if (resolvedToken.isEmpty()) {
    return CommitOrder::Unknown;
  }

  CommonUi::RestClient client(apiRoot);
  ConnectionCacheGuard cacheGuard{client};
  const int budget = qMax(1, timeoutMs);
  client.setTimeout(budget);
  client.setNetworkLogSource(QStringLiteral("ContractRevision"));

  const QString path =
      QStringLiteral("repos/%1/compare/%2...%3").arg(repo, buildCommit, ref);
  QNetworkRequest request(client.urlForPath(path));
  request.setRawHeader("Accept", "application/vnd.github+json");
  request.setRawHeader("X-GitHub-Api-Version", "2022-11-28");
  request.setRawHeader("Authorization", QByteArrayLiteral("Bearer ") + resolvedToken.toUtf8());

  const GitHubResponse response = getBlocking(client, request, budget);
  if (response.timedOut || response.error != QNetworkReply::NoError ||
      response.status < 200 || response.status >= 300) {
    // 404 is what GitHub answers for a commit it has never seen; either way it
    // is not an answer that origin holds newer work.
    return CommitOrder::Unknown;
  }

  const QJsonDocument document = QJsonDocument::fromJson(response.body);
  if (!document.isObject()) {
    return CommitOrder::Unknown;
  }
  const QString order = document.object().value(QStringLiteral("status")).toString();
  if (order == QLatin1String("ahead")) {
    return CommitOrder::OriginAhead;
  }
  if (order == QLatin1String("behind")) {
    return CommitOrder::BuildAhead;
  }
  if (order == QLatin1String("diverged")) {
    return CommitOrder::Diverged;
  }
  if (order == QLatin1String("identical")) {
    return CommitOrder::Identical;
  }
  return CommitOrder::Unknown;
}

} // namespace DotfilesQt
