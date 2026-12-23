#pragma once

#include <QString>
#include <QUrl>

/// Detects when this build's stamped contract revision differs from an
/// installed/running watchlistd or from a newer published watchlistd release.
/// Local mismatches block startup; the newer-release check runs after the
/// window starts with shared-file writes deferred, then blocks writes and exits
/// on a mismatch. Both writers would otherwise drop fields they do not know.
namespace ContractGate {

struct Verdict {
  bool blocked = false;
  QString reason;
};

/// An invalid URL disables that source.
struct Options {
  QString markerPath;
  QUrl daemonBaseUrl;
  QUrl remoteApiRoot;
  QString remoteRepo = QStringLiteral("actions-bot-builder/dotfiles");
  QString remotePath = QStringLiteral("watchlistd/contract.revision");
  int localTimeoutMs = 800;
  /// The GitHub check must not hold the window back for longer than this when
  /// offline.
  int remoteTimeoutMs = 3000;
  /// This checkout's contract sources are newer than origin, so an origin
  /// revision is not newer than this build. defaultOptions() copies the build
  /// stamp; an Options built by hand compares against origin.
  bool contractHasLocalChanges = false;
  /// The commit this build came from. The release check asks GitHub how it
  /// compares to the published watchlistd release tag, so a release that is
  /// merely behind this build does not block. Empty keeps the conservative
  /// revision-only comparison.
  QString buildHeadCommit;
};

Options defaultOptions();

/// "unknown" when the build was not stamped.
QString compiledRevision();

QString markerPath();

/// Missing or unparsable markers do not block.
Verdict check(const QString &publishedPath = QString());

/// True when checkRemote() will query GitHub for a newer release.
bool shouldCheckRemote(const Options &options);

/// Fast local checks only: live daemon, then marker file.
Verdict checkLocal(const Options &options);

/// Remote GitHub release check; safe to run on a worker thread.
Verdict checkRemote(const Options &options);

/// Synchronous composition of checkLocal() then checkRemote(); unreadable
/// sources are skipped. Startup uses the split checks so the remote request
/// runs off the UI thread while writes are deferred.
Verdict checkStartup(const Options &options);

} // namespace ContractGate
