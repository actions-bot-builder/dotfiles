#pragma once

#include <QChar>
#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

/// One working-tree checkpoint stored in Git's object database via a shadow
/// index (`GIT_INDEX_FILE`), under `refs/gitgui-snapshots/`.
///
/// Creating a snapshot never touches `.git/index` or `HEAD` and creates no
/// separate worktree checkout on disk, so it cannot contend with background
/// edits or `git` commands on the main index.
struct GitSnapshotInfo {
  QString refName;
  QString commitHash;
  QString commitAbbrev;
  QString treeHash;
  QString baseCommit;
  QString label;
  QDateTime createdAt;

  bool isValid() const { return !refName.isEmpty() && !commitHash.isEmpty(); }
};

enum class SnapshotRestoreAction {
  /// File existed in the snapshot and was modified, deleted, or type-changed
  /// afterwards: restoring writes the snapshot's content back to disk.
  RestoreFile,
  /// File was created after the snapshot (for example by a background LLM):
  /// restoring this entry deletes it from disk, so the UI leaves it unchecked
  /// by default.
  DeleteAdded,
};

struct SnapshotDiffItem {
  QString filePath;
  QChar status = 'M';
  SnapshotRestoreAction action = SnapshotRestoreAction::RestoreFile;
  QString summary;
};

struct SnapshotOutcome {
  QString filePath;
  bool ok = false;
  QString error;
};

namespace GitSnapshot {

/// Reference prefix for snapshots. Excluded from `GitQuery::searchFiles()` so
/// checkpoints never appear in the repository history list.
inline constexpr const char *kRefPrefix = "refs/gitgui-snapshots/";

/// Computes a tree SHA representing the current working tree (tracked +
/// untracked non-ignored files) using a temporary `GIT_INDEX_FILE`.
QString workingTreeSha(const QString &repoPath, QString *errorMessage = nullptr);

/// Creates a snapshot commit capturing the current working tree (staged,
/// unstaged, and untracked non-ignored files) without modifying `.git/index`.
/// When `skipIfUnchanged` is true and the newest snapshot already holds the
/// exact same tree and base `HEAD`, that existing snapshot is returned.
GitSnapshotInfo create(const QString &repoPath, const QString &label = QString(),
                       bool skipIfUnchanged = false, QString *errorMessage = nullptr);

/// Lists stored snapshots newest-first.
QList<GitSnapshotInfo> list(const QString &repoPath, QString *errorMessage = nullptr);

/// Deletes one snapshot reference (`git update-ref -d`).
bool remove(const QString &repoPath, const GitSnapshotInfo &snapshot,
            QString *errorMessage = nullptr);

/// Compares `currentTreeSha` (or the live working tree when empty) against
/// `snapshot`, returning every file that differs.
QList<SnapshotDiffItem> diffAgainstWorkingTree(const QString &repoPath,
                                               const GitSnapshotInfo &snapshot,
                                               const QString &currentTreeSha = QString(),
                                               QString *errorMessage = nullptr);

/// Patch that restoring `filePath` from `snapshot` would apply over
/// `currentTreeSha`.
QString diffFileAgainstWorkingTree(const QString &repoPath, const GitSnapshotInfo &snapshot,
                                   const QString &filePath,
                                   const QString &currentTreeSha = QString(),
                                   QString *errorMessage = nullptr);

/// Applies the chosen entries directly to the working tree without touching
/// `.git/index` or `HEAD`.
QList<SnapshotOutcome> restore(const QString &repoPath, const GitSnapshotInfo &snapshot,
                               const QList<SnapshotDiffItem> &items);

} // namespace GitSnapshot
