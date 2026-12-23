#pragma once

#include <QString>
#include <QUrl>

namespace DotfilesQt {

/// The revision origin publishes for a shared data contract.
struct PublishedContractRevision {
  bool available = false;
  QString revision;
  /// Why it is unavailable: no token, 404, unexpected body.
  QString notice;
};

/// The latest published release tag for a component, resolved from the release
/// manifest and verified to be non-draft with uploaded assets.
struct PublishedReleaseRef {
  bool available = false;
  QString tag;
  /// Why it is unavailable: no token, unpublished release, invalid manifest.
  QString notice;
};

/// Which side of a build/origin commit pair carries newer work, as GitHub's
/// compare API reports it. `Unknown` means no answer was established, e.g. a
/// build commit origin has never seen or an unreachable GitHub; it is never
/// evidence that origin is newer.
enum class CommitOrder {
  Unknown,
  OriginAhead,
  BuildAhead,
  Diverged,
  Identical,
};

/// GH_TOKEN/GITHUB_TOKEN, else `gh auth token`. The dotfiles repository is
/// private, so an empty token means the revision cannot be read.
QString gitHubToken();

/// Blocking and bounded: call it off the UI thread (mymedia runs it after
/// creating the window with shared-file writes deferred). Failure is
/// `available == false`, never an empty revision. Pass `token` when the caller
/// already resolved one for a second GitHub request.
PublishedContractRevision
fetchPublishedContractRevision(const QUrl &apiRoot, const QString &repo,
                               const QString &filePath,
                               const QString &ref = QStringLiteral("main"),
                               int timeoutMs = 3000,
                               const QString &token = QString());

/// Resolves the latest published release tag for `component`. An unreleased
/// manifest version or a draft/incomplete release is unavailable, so callers
/// fail open instead of blocking installed builds on unreleased main commits.
PublishedReleaseRef resolvePublishedReleaseRef(const QUrl &apiRoot,
                                               const QString &repo,
                                               const QString &component,
                                               int timeoutMs = 3000,
                                               const QString &token = QString());

/// Blocking and bounded like fetchPublishedContractRevision. Asks GitHub how
/// `buildCommit` compares to `ref`; a commit origin has never seen (404) and
/// any transport failure answer `Unknown`.
CommitOrder compareBuildWithOrigin(const QUrl &apiRoot, const QString &repo,
                                   const QString &buildCommit, const QString &ref,
                                   int timeoutMs = 3000,
                                   const QString &token = QString());

} // namespace DotfilesQt
