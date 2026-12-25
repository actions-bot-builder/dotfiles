#pragma once

#include <common-qt/process_runner.h>

#include <QChar>
#include <QDateTime>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimeZone>

// Git query types and commit search result grouping.

struct GitItem {
  QString commitHash;
  QString commitAbbrev;
  QString commitDate;
  QDateTime commitTimestamp;
  QString author;
  QString commitSubject;
  QChar status = 'M'; // 'D' (deleted), 'A' (added), 'M' (modified), 'R' (renamed)
  QString filePath;
  QString oldFilePath; // for renames

  /// The change is not committed yet: it comes from `git status` and every
  /// diff/content lookup compares the working tree and index against HEAD.
  bool workingTree = false;
  /// Only meaningful with workingTree: the file is not tracked by git yet, so
  /// its diff is rendered as a new file instead of asking git for one.
  bool untracked = false;
  /// The independent index and worktree columns from `git status --porcelain`.
  /// These distinguish staged edits from unstaged edits during refresh.
  char indexStatus = ' ';
  char worktreeStatus = ' ';

  bool isDeleted() const { return status == 'D'; }
  bool isAdded() const { return status == 'A'; }
  bool isModified() const { return status == 'M'; }
  bool isRenamed() const { return status == 'R'; }

  QString statusText() const {
    if (status == 'D')
      return QStringLiteral("DELETED");
    if (status == 'A')
      return QStringLiteral("ADDED");
    if (status == 'M')
      return QStringLiteral("MODIFIED");
    if (status == 'R')
      return QStringLiteral("RENAMED");
    return QString(status);
  }
};

/// One commit's worth of search hits: what the list shows when rows are
/// coalesced by commit instead of one row per changed file.
struct GitCommitGroup {
  QString commitHash;
  QString commitAbbrev;
  QString commitDate;
  QDateTime commitTimestamp;
  QString author;
  QString commitSubject;
  QList<GitItem> files;
  /// The synthetic leading group holding the uncommitted changes.
  bool workingTree = false;

  bool isValid() const { return !commitHash.isEmpty(); }
  int fileCount() const { return static_cast<int>(files.size()); }
};

/// A parsed search query: `message:` terms constrain the commit message,
/// `diff:` terms the changed lines, and the remaining text is the path glob.
struct GitSearchQuery {
  QString pathGlob;
  QStringList repositoryTerms;
  QStringList messageTerms;
  QStringList diffTerms;

  /// Repository filters match either the root directory name or its full path.
  bool matchesRepository(const QString &repositoryRoot) const;

  /// Uncommitted rows have no commit message and their diff is computed per
  /// file, so a message/diff constraint leaves only committed rows.
  bool matchesWorkingTree() const {
    return messageTerms.isEmpty() && diffTerms.isEmpty();
  }
};

/// Everything one history search reads from the widgets, captured before the
/// job starts so the worker never touches the window.
struct GitSearchRequest {
  QString repoPath;
  GitSearchQuery query;
  QString diffFilter;
  QString since;
  int maxCount = 0;
  bool coalesceByCommit = false;
};

/// What one background search produced.
struct GitSearchResult {
  QList<GitItem> history;
  QList<GitItem> commitHistory;
  QList<GitItem> workingTree;
  /// Computed with the background query so applying a refresh does not stat
  /// every changed path on the GUI thread.
  QString workingTreeFingerprint;
  QString error;
};

/// Which side of an uncommitted change a working-tree diff compares.
///
/// Combined compares HEAD with the working tree (what the user sees as the
/// whole change), Staged compares HEAD with the index, and Unstaged compares
/// the index with the working tree.
enum class WorkingTreeDiffScope { Combined, Staged, Unstaged };

class GitQuery {
public:
  static QString findRepositoryRoot(const QString &targetPath);
  static QString formatPathspec(const QString &pattern);

  /// Splits a search-bar query into the field filters and the path glob.
  /// `message:` and `diff:` prefixes are case-insensitive; a field token with
  /// no value carries no constraint. With no plain token the path glob is
  /// `defaultPathGlob` (the whole repository by default).
  static GitSearchQuery parseSearchQuery(const QString &query,
                                         const QString &defaultPathGlob =
                                             QStringLiteral("**/*"));

  /// Literal runs of a path glob, for painting matches. Wildcards are dropped
  /// and separator-only runs, such as the `/` in `**/*`, are not terms.
  static QStringList pathHighlightTerms(const QString &pathGlob);

  /// True when `path` (repo-relative) matches a search pattern such as
  /// `*.rs`, `**/*osd*.py` or a bare word (matched anywhere). Used for the
  /// working-tree rows, which do not come from git log's pathspec.
  static bool pathMatchesPattern(const QString &path, const QString &pattern);

  /// `cancelToken`, when set, kills the in-flight git process instead of
  /// letting a cancelled search or a closing window wait out its timeout.
  static QList<GitItem> searchFiles(
      const QString &repoPath, const QString &pattern, const QString &diffFilter = QString(),
      const QString &since = QString(), const QString &until = QString(), int maxCount = 500,
      QString *errorMessage = nullptr,
      const CommonUi::ProcessRunner::CancelToken &cancelToken = {});

  /// The same history search with the message/diff filters applied.
  static QList<GitItem> searchFiles(
      const QString &repoPath, const GitSearchQuery &query, const QString &diffFilter = QString(),
      const QString &since = QString(), const QString &until = QString(), int maxCount = 500,
      QString *errorMessage = nullptr,
      const CommonUi::ProcessRunner::CancelToken &cancelToken = {});

  /// Runs the history and working-tree parts of a MainWindow search request.
  /// Shared with the aggregate view so both use the same search grammar and
  /// filtering rules.
  static GitSearchResult executeSearchRequest(
      const GitSearchRequest &request,
      const CommonUi::ProcessRunner::CancelToken &cancelToken = {});

  /// History-only form for the cross-repository history view. It deliberately
  /// does not query working-tree state.
  static GitSearchResult executeHistorySearchRequest(
      const GitSearchRequest &request,
      const CommonUi::ProcessRunner::CancelToken &cancelToken = {});

  /// Re-reads only the working tree for a request, for watcher-triggered
  /// refreshes that should not repeat the repository's history search.
  static GitSearchResult executeWorkingTreeRequest(
      const GitSearchRequest &request,
      const CommonUi::ProcessRunner::CancelToken &cancelToken = {});

  /// Returns every changed file for commits represented by `matchingItems`.
  /// Use this after a path-filtered search when presenting one row per commit.
  static QList<GitItem> allFilesForCommits(
      const QString &repoPath, const QList<GitItem> &matchingItems,
      QString *errorMessage = nullptr,
      const CommonUi::ProcessRunner::CancelToken &cancelToken = {});

  static QString getFileContent(const QString &repoPath, const GitItem &item,
                                QString *errorMessage = nullptr);

  static QString getFileDiff(const QString &repoPath, const GitItem &item,
                             QString *errorMessage = nullptr);

  static QString getCombinedFileDiff(const QString &repoPath, const QList<GitItem> &items,
                                     QString *errorMessage = nullptr);

  /// Staged and unstaged changes merged into one list, plus untracked files as
  /// additions: exactly what differs from HEAD, in `git status` order.
  static QList<GitItem> workingTreeChanges(
      const QString &repoPath, QString *errorMessage = nullptr,
      const CommonUi::ProcessRunner::CancelToken &cancelToken = {});

  /// One uncommitted change, diffed according to `scope`. Combined compares
  /// HEAD with the working tree, Staged compares HEAD with the index, and
  /// Unstaged compares the index with the working tree. Untracked files are
  /// drawn as a new file for Combined and Unstaged, since git has no HEAD blob
  /// to compare them with, and have no staged diff.
  static QString getWorkingTreeDiff(const QString &repoPath, const GitItem &item,
                                    QString *errorMessage = nullptr,
                                    WorkingTreeDiffScope scope =
                                        WorkingTreeDiffScope::Combined);

  /// Groups search hits per commit, keeping the order git log produced (newest
  /// first). Files keep their order inside a commit; a path repeated by the
  /// same commit is kept once.
  static QList<GitCommitGroup> groupByCommit(const QList<GitItem> &items);

  /// The actual changes of one commit for `items`' paths, without the commit
  /// message header `git show` prints by default.
  static QString getCommitDiff(const QString &repoPath, const QList<GitItem> &items,
                               QString *errorMessage = nullptr);

  /// True when `filePath` has an image extension.
  static bool isImageFile(const QString &filePath);

  /// Query configured git remote origin URL for the repository.
  static QString remoteOriginUrl(const QString &repoPath);

  /// Largest encoded image side accepted for image diff previews. The size is
  /// checked before reading a blob or file so a huge image cannot stall or
  /// exhaust memory.
  static constexpr qint64 kMaxImageDiffBytes = 16 * 1024 * 1024;

  struct ImageDiffPair {
    QByteArray oldBytes;
    QByteArray newBytes;
    QString oldLabel;
    QString newLabel;
    QString error;
    bool isImage = false;
  };
  static ImageDiffPair getImageDiffPair(const QString &repoPath, const GitItem &item,
                                        QString *errorMessage = nullptr,
                                        WorkingTreeDiffScope scope =
                                            WorkingTreeDiffScope::Combined,
                                        const CommonUi::ProcessRunner::CancelToken &cancelToken =
                                            {});
};
