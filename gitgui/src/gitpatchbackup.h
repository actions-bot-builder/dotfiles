#pragma once

#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

/// One recorded mutation's restore patches, stored under the repository's git
/// directory as git patch files with a small JSON metadata sidecar.
struct PatchBackupEntry {
  QString id;
  QString repositoryRoot;
  QString operation;
  QString summary;
  QStringList files;
  QDateTime createdAt;
  /// Applied to the working tree with `git apply`.
  QString worktreePatch;
  /// Applied to the index with `git apply --cached`.
  QString indexPatch;

  bool isEmpty() const {
    return worktreePatch.trimmed().isEmpty() && indexPatch.trimmed().isEmpty();
  }
  /// Both layers in application order, for preview and combined patches.
  QString combinedPatch() const;
};

/// Outcome of applying the selected entries for one repository.
struct PatchBackupApplyOutcome {
  QString repositoryRoot;
  bool ok = false;
  int appliedCount = 0;
  QString error;
};

namespace GitPatchBackup {

/// `<git-dir>/gitgui-revert`, resolved with `git rev-parse --absolute-git-dir`.
QString storageDirectory(const QString &repoPath);

/// Writes one backup entry and returns it with its generated id.
PatchBackupEntry record(const QString &repoPath, const QString &operation,
                        const QString &summary, const QStringList &files,
                        const QString &worktreePatch, const QString &indexPatch,
                        QString *errorMessage = nullptr);

/// Lists stored entries newest-first.
QList<PatchBackupEntry> list(const QString &repoPath, QString *errorMessage = nullptr);

/// Lists entries from several repositories, newest-first across all of them.
QList<PatchBackupEntry> listForRepositories(const QStringList &repositoryRoots,
                                            QString *errorMessage = nullptr);

/// The combined patch text of `entries`, newest-first, for display/export.
QString combinedPatchFor(const QList<PatchBackupEntry> &entries);

/// Applies the selected entries' restore patches, grouped per repository and
/// ordered newest-first so repeated changes to the same file unwind in order.
QList<PatchBackupApplyOutcome> applyCombined(const QList<PatchBackupEntry> &entries);

/// Deletes one stored entry.
bool remove(const QString &repoPath, const PatchBackupEntry &entry,
            QString *errorMessage = nullptr);

} // namespace GitPatchBackup
