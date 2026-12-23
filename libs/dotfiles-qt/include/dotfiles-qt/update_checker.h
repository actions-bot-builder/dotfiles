#pragma once

#include <QList>
#include <QJsonObject>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>

#include <functional>
#include <memory>

class QProcess;
class QTimer;

namespace CommonUi {
class RestClient;
struct ApiErrorInfo;
}

namespace DotfilesQt {

struct VersionScope {
  /// Repository-relative to this checkout; legacy nested paths such as
  /// "apps/musicplayer" are translated to the public root's "musicplayer".
  QString path;
  /// Git tree id of that path in the work tree the build read (a content hash,
  /// so it includes uncommitted edits).
  QString revision;
  /// Git tree id of the same path in the build's HEAD commit, empty when the
  /// scope had never been committed. Comparing origin's tree with this one
  /// tells a build that merely carries local edits from one that is actually
  /// behind.
  QString committedRevision;
};

struct VersionCheckResult {
  bool outdated = false; ///< origin or a published release has content/version
                         ///< this build lacks.
  bool releaseVersionCheck =
      false;              ///< result compares a published app release version.
  QString localRevision;  ///< the build's revision for the scope that differs
                          ///< (or the first scope).
  QString remoteRevision; ///< the origin revision for the scope that differs
                          ///< (or the last checked).
  /// Human-readable reason: why the check was skipped or unanswered, or what
  /// moved.
  QString notice;
  /// Scopes whose content differs from origin only through edits the build's
  /// own commit does not contain. Pulling cannot change anything for those, so
  /// they never set `outdated`.
  QStringList localOnlyPaths;
  /// Scopes whose build contains commits origin does not have yet. Origin holds
  /// nothing newer for them either, so they never set `outdated`.
  QStringList unpushedPaths;
};

/// Records the revisions dotfiles_version_stamp() generated for this build.
/// The generated translation unit calls this before main(); it takes plain
/// strings so that file needs no Qt or common-qt includes. `scopeStamps` and
/// `committedStamps` are both `path=tree-id|` lists: the first from the work
/// tree, the second from HEAD.
void setBuildStamp(const char *scopeStamps, const char *branch,
                   const char *committedStamps = "");

/// The commit this build came from. A tree id comparison cannot say which side
/// moved when the two differ, so the check asks origin how that commit compares
/// to the branch; a commit origin has never seen is one this build made alone.
void setBuildHeadCommit(const char *commit);
/// Records the public release component/version embedded in an installed build.
void setBuildRelease(const char *component, const char *version);
QString buildHeadCommit();
QString buildReleaseComponent();
QString buildReleaseVersion();

/// The content revisions stamped by dotfiles_version_stamp() at build time,
/// empty when the build tree had no git information.
QList<VersionScope> buildScopes();
QString buildBranch();
/// The checkout this build came from, for pulling and rebuilding it in place;
/// empty when the build tree had no git information.
QString buildRepoRoot();

/// Non-blocking remote version check. Keep the manager on the owning thread:
/// destroying pooled HTTP connections from a worker spun Qt's HTTP thread.
/// Compares git tree ids, so commit metadata cannot cause a false "outdated".
/// A scope whose local content differs from its own HEAD tree is reported in
/// `localOnlyPaths` instead of `outdated`: the difference is this build's
/// uncommitted work, and pulling would not change it. A build whose commits
/// origin does not have yet lands in `unpushedPaths` the same way.
/// `outdated` is only ever set when origin positively holds newer content.
class VersionChecker : public QObject {
public:
  using CompletionHandler = std::function<void(const VersionCheckResult &)>;

  explicit VersionChecker(
      QUrl apiRoot = QUrl(QStringLiteral("https://api.github.com")),
      QObject *parent = nullptr);
  ~VersionChecker() override;

  void setCompletionHandler(CompletionHandler handler);

  /// Resolves the GitHub token, then checks the scopes one request at a time.
  /// The handler always fires exactly once, from the event loop.
  void start(const QList<VersionScope> &localScopes, const QString &localBranch,
             int timeoutMs = 5000);

  /// Checks the public component manifest and confirms its matching release is
  /// published with assets. This path does not require `gh` authentication.
  void startReleaseCheck(const QString &component, const QString &localVersion,
                         int timeoutMs = 5000);

  /// Drops outstanding work. The completion handler does not fire afterwards.
  void abort();

  bool running() const { return m_running; }

private:
  void resolveToken();
  void applyToken(const QString &token);
  void configureClient(const QString &token);
  void getCachedJson(const QString &path,
                     std::function<void(bool, const QJsonDocument &, const CommonUi::ApiErrorInfo &)> callback);
  void beginRequests();
  void checkNextScope();
  void checkReleaseManifest();
  void checkReleaseTag(const QString &latestVersion, const QString &tag,
                       const QJsonObject &component,
                       const QJsonObject &cpuTargets);
  /// Asks origin how the build's HEAD commit relates to it, once per run.
  void resolveDirection(const VersionScope &scope);
  void finish(VersionCheckResult result);

  QUrl m_apiRoot;
  int m_timeoutMs = 5000;
  QList<VersionScope> m_scopes;
  QString m_branch;
  QString m_token;
  QString m_releaseComponent;
  QString m_releaseVersion;
  QString m_releaseTag;
  QStringList m_checkedPaths;
  int m_index = 0;
  bool m_running = false;
  bool m_tokenResolved = false;
  bool m_originAheadKnown = false;
  bool m_originAhead = false;
  bool m_releaseCheck = false;
  VersionCheckResult m_result;
  CompletionHandler m_handler;
  std::unique_ptr<CommonUi::RestClient> m_client;
  QProcess *m_tokenProcess = nullptr;
  QTimer *m_tokenTimeout = nullptr;
};

/// Blocking convenience wrapper for callers that provide an event loop (tests).
VersionCheckResult checkRemoteVersion(
    const QList<VersionScope> &localScopes, const QString &localBranch,
    const QString &apiRoot = QStringLiteral("https://api.github.com"),
    int timeoutMs = 5000);

VersionCheckResult checkRemoteReleaseVersion(
    const QString &component, const QString &localVersion,
    const QString &apiRoot = QStringLiteral("https://api.github.com"),
    int timeoutMs = 5000);

} // namespace DotfilesQt
