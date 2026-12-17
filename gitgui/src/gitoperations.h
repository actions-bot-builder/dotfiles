#pragma once

#include "gitquery.h"

#include <QList>
#include <QString>
#include <QStringList>

/// One file's outcome for an operation that can partially succeed (discard).
struct GitPathOutcome {
  QString filePath;
  bool ok = false;
  QString error;
};

/// What one git mutation did, together with the restore patches that undo it.
///
/// `worktreeBackupPatch` is applied to the working tree with `git apply` and
/// `indexBackupPatch` is applied to the index with `git apply --cached`. Both
/// are ordinary git patches recorded so "Revert…" can restore a selected set of
/// earlier changes.
struct GitOperationResult {
  bool ok = false;
  QString error;
  QString operation;
  QString summary;
  QStringList files;
  QString worktreeBackupPatch;
  QString indexBackupPatch;
  QList<GitPathOutcome> outcomes;

  bool hasBackup() const {
    return !worktreeBackupPatch.trimmed().isEmpty() ||
           !indexBackupPatch.trimmed().isEmpty();
  }
};

namespace GitOps {

/// True when the repository has a HEAD commit.
bool headExists(const QString &repoPath);

/// True when `git diff --cached` reports at least one staged path.
bool hasStagedChanges(const QString &repoPath);

/// Stages the working-tree state of the given files (`git add -A`), recording
/// the index restore patch that would unstage them.
GitOperationResult stage(const QString &repoPath, const QList<GitItem> &items);

/// Unstages the given files, recording the staged diff that would restore
/// their staged state.
GitOperationResult unstage(const QString &repoPath, const QList<GitItem> &items);

/// Discards uncommitted changes for the given files: tracked files return to
/// HEAD, staged additions are removed from index and disk, and untracked files
/// are deleted. Records restore patches for both the working tree and index.
GitOperationResult discard(const QString &repoPath, const QList<GitItem> &items);

/// Creates a commit of the staged changes, or amends the last commit. An empty
/// message with `amend` keeps the existing commit message (`--no-edit`).
GitOperationResult commit(const QString &repoPath, const QString &message, bool amend);

} // namespace GitOps
