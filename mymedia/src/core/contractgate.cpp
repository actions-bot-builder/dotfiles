#include "core/contractgate.h"
#include <common-qt/prelude.h>
#include <common-qt/core.h>
#include <dotfiles-qt/contract_revision.h>
#include <dotfiles-qt/update_checker.h>




#ifndef MYMEDIA_CONTRACT_REVISION
#define MYMEDIA_CONTRACT_REVISION "unknown"
#endif

namespace ContractGate {

namespace {
constexpr auto kMarkerFile = "contract.json";
constexpr auto kRevisionKey = "revision";
constexpr auto kVersionPath = "version";

/// Uncommitted contract sources make this build newer than origin, not older;
/// watchlistd skips the same comparison through its -dirty stamp.
#ifdef MYMEDIA_CONTRACT_LOCAL_CHANGES
constexpr bool kContractHasLocalChanges = true;
#else
constexpr bool kContractHasLocalChanges = false;
#endif

bool isStamped(const QString &revision) {
  return !revision.isEmpty() && revision != QLatin1String("unknown");
}

Verdict mismatch(const QString &compiled, const QString &published, const QString &source) {
  Verdict verdict;
  verdict.blocked = true;
  verdict.reason =
      QStringLiteral(
          "This mymedia build was compiled for watchlist data contract\n"
          "%1\n\n"
          "but %2 publishes\n"
          "%3\n\n"
          "mymedia and watchlistd rewrite the same files in "
          "~/.config/mymedia, and this build would drop whatever the newer "
          "version stores that it does not know.\n\n"
          "Update it with the CommonUI Apps Installer or update the app checkout "
          "and install matching mymedia and watchlistd builds. If this build is "
          "the newer side, run `scripts/contract-revision.sh --write` from the "
          "repository root, commit the result and publish it so every machine "
          "compares against the same contract.")
          .arg(compiled, source, published);
  return verdict;
}

bool readMarkerRevision(const QString &path, QString *revision) {
  QString error;
  const QJsonObject root = CommonUi::JsonStore::readObject(path, &error);
  if (!error.isEmpty() || root.isEmpty()) {
    return false;
  }
  *revision = root.value(QLatin1String(kRevisionKey)).toString().trimmed();
  return !revision->isEmpty();
}

/// An older daemon omits contract_revision, which is not a mismatch.
bool readDaemonRevision(const QUrl &baseUrl, int timeoutMs, QString *revision) {
  CommonUi::RestClient client(baseUrl);
  client.setTimeout(qMax(1, timeoutMs));
  client.setNetworkLogSource(QStringLiteral("ContractGate"));

  // Shared so a reply settling during teardown cannot touch a dead frame.
  struct Answer {
    bool answered = false;
    QString revision;
  };
  const auto answer = std::make_shared<Answer>();

  QEventLoop loop;
  QTimer guard;
  guard.setSingleShot(true);
  QObject::connect(&guard, &QTimer::timeout, &loop, [&loop]() { loop.quit(); });

  const QPointer<QEventLoop> loopGuard(&loop);
  client.getJson(&client, QLatin1String(kVersionPath), {},
                 [answer, loopGuard](bool success, const QJsonDocument &document,
                                     const CommonUi::ApiErrorInfo &) {
                   if (success && document.isObject()) {
                     answer->revision = document.object()
                                            .value(QStringLiteral("contract_revision"))
                                            .toString()
                                            .trimmed();
                   }
                   if (loopGuard) {
                     answer->answered = true;
                     loopGuard->quit();
                   }
                 });

  guard.start(qMax(1, timeoutMs));
  if (!answer->answered) {
    loop.exec(QEventLoop::ExcludeUserInputEvents);
  }
  guard.stop();

  if (!answer->answered || answer->revision.isEmpty()) {
    return false;
  }
  *revision = answer->revision;
  return true;
}

} // namespace

QString compiledRevision() {
  return QStringLiteral(MYMEDIA_CONTRACT_REVISION);
}

QString markerPath() {
  return CommonUi::JsonStore::cachePath(QStringLiteral("mymedia"),
                                        QString::fromLatin1(kMarkerFile));
}

Options defaultOptions() {
  Options options;
  options.markerPath = markerPath();
  options.daemonBaseUrl = QUrl(QStringLiteral("http://127.0.0.1:8787"));
  options.remoteApiRoot = QUrl(QStringLiteral("https://api.github.com"));
  options.contractHasLocalChanges = kContractHasLocalChanges;
  options.buildHeadCommit = DotfilesQt::buildHeadCommit();
  return options;
}

Verdict check(const QString &publishedPath) {
  const QString compiled = compiledRevision();
  if (!isStamped(compiled)) {
    return {};
  }

  const QString path = publishedPath.isEmpty() ? markerPath() : publishedPath;
  // A corrupt cache file must not strand the app.
  QString published;
  if (!readMarkerRevision(path, &published) || published == compiled) {
    return {};
  }
  return mismatch(compiled, published,
                  QStringLiteral("watchlistd installed here (%1)").arg(path));
}

bool shouldCheckRemote(const Options &options) {
  return isStamped(compiledRevision()) && !options.contractHasLocalChanges &&
         options.remoteApiRoot.isValid() && !options.remoteApiRoot.isEmpty();
}

Verdict checkLocal(const Options &options) {
  const QString compiled = compiledRevision();
  if (!isStamped(compiled)) {
    return {};
  }

  // The running daemon is authoritative.
  if (options.daemonBaseUrl.isValid() && !options.daemonBaseUrl.isEmpty()) {
    QString published;
    if (readDaemonRevision(options.daemonBaseUrl, options.localTimeoutMs, &published) &&
        published != compiled) {
      return mismatch(compiled, published,
                      QStringLiteral("watchlistd running at %1")
                          .arg(options.daemonBaseUrl.toString()));
    }
  }

  const QString path = options.markerPath.isEmpty() ? markerPath() : options.markerPath;
  QString stored;
  if (readMarkerRevision(path, &stored) && stored != compiled) {
    return mismatch(compiled, stored,
                    QStringLiteral("watchlistd installed here (%1)").arg(path));
  }

  return {};
}

Verdict checkRemote(const Options &options) {
  const QString compiled = compiledRevision();
  // Also catches a machine where neither side was rebuilt, but only once a
  // newer release is actually published: unreleased main contract edits must
  // not disable installed releases.
  if (!shouldCheckRemote(options)) {
    return {};
  }

  const QString token = DotfilesQt::gitHubToken();
  const DotfilesQt::PublishedReleaseRef release =
      DotfilesQt::resolvePublishedReleaseRef(
          options.remoteApiRoot, options.remoteRepo, QStringLiteral("watchlistd"),
          options.remoteTimeoutMs, token);
  if (!release.available) {
    qInfo("ContractGate: release check skipped: %s",
          qUtf8Printable(release.notice));
    return {};
  }
  const DotfilesQt::PublishedContractRevision published =
      DotfilesQt::fetchPublishedContractRevision(
          options.remoteApiRoot, options.remoteRepo, options.remotePath,
          release.tag, options.remoteTimeoutMs, token);
  if (!published.available) {
    qInfo("ContractGate: release contract check skipped: %s",
          qUtf8Printable(published.notice));
  }
  if (published.available && published.revision != compiled) {
    const QString source =
        QStringLiteral("release %1 (%2)").arg(release.tag, options.remoteRepo);
    if (options.buildHeadCommit.isEmpty()) {
      // keep the conservative revision comparison rather than hide a
      // possible newer release.
      return mismatch(compiled, published.revision, source);
    }
    // A different revision alone does not mean the published release is
    // newer. An unpushed commit or an unanswered probe is not evidence of
    // newer content, the same rule the update checker uses.
    const DotfilesQt::CommitOrder order =
        DotfilesQt::compareBuildWithOrigin(
            options.remoteApiRoot, options.remoteRepo, options.buildHeadCommit,
            release.tag, options.remoteTimeoutMs, token);
    if (order == DotfilesQt::CommitOrder::OriginAhead ||
        order == DotfilesQt::CommitOrder::Diverged) {
      return mismatch(compiled, published.revision, source);
    }
    qInfo("ContractGate: release %s publishes a different contract but is not "
          "ahead of this build; not blocking",
          qUtf8Printable(release.tag));
  }

  return {};
}

Verdict checkStartup(const Options &options) {
  if (const Verdict local = checkLocal(options); local.blocked) {
    return local;
  }
  return checkRemote(options);
}

} // namespace ContractGate
