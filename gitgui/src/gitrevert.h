#pragma once

#include "gitquery.h"

#include <QList>
#include <QString>

/// What reverting one file does to the working tree.
///
/// Reverting never creates a commit: every action leaves an ordinary
/// uncommitted change (or no change at all), so `git status` shows exactly what
/// the revert did and the user can still back out of it.
enum class RevertAction {
  /// Undo an uncommitted change: the file goes back to what HEAD holds.
  DiscardWorkingTree,
  /// An untracked file has no HEAD entry, so reverting it means removing it.
  DeleteUntracked,
  /// Undo one commit's change to this file: it goes back to the commit's parent.
  RestoreFromParent,
  /// The commit added the file, so before it the file did not exist.
  DeleteAdded,
  /// The commit renamed the file: the old name comes back, the new one goes.
  RestoreRenamed,
};

/// One file the user can choose to revert, with everything the dialog shows and
/// everything applying it needs.
struct RevertPlanItem {
  QString filePath;
  QString oldFilePath;
  QChar status = 'M';
  bool workingTree = false;
  bool untracked = false;
  QString commitHash;
  QString commitAbbrev;
  /// The commit whose change is being undone; empty for a working-tree change.
  QString parentHash;
  RevertAction action = RevertAction::DiscardWorkingTree;
  /// One line for the dialog's list: what reverting this file will do.
  QString summary;
  /// The patch the revert applies to the working tree. Empty only when the file
  /// is deleted rather than rewritten.
  QString preview;
  /// Non-empty when this file cannot be reverted safely; the dialog shows it
  /// greyed out with this reason and never applies it.
  QString blockedReason;

  bool applicable() const { return blockedReason.isEmpty(); }
};

/// The result of applying one entry.
struct RevertOutcome {
  QString filePath;
  bool ok = false;
  QString error;
};

namespace GitRevert {

/// Builds one entry per distinct path in `items`, in the order given. Rows that
/// name the same path (a file changed by several selected commits) collapse to
/// one entry: reverting a file twice is the same as reverting it to the oldest
/// selected change, which `RestoreFromParent` of that commit already does.
QList<RevertPlanItem> plan(const QString &repoPath, const QList<GitItem> &items);

/// The concatenated preview of the applicable entries, for a single read-only
/// view of the whole revert.
QString previewAll(const QList<RevertPlanItem> &items);

/// Applies the applicable entries in order. A file that fails does not stop the
/// others, so the caller reports per-file outcomes rather than one error.
QList<RevertOutcome> apply(const QString &repoPath, const QList<RevertPlanItem> &items);

} // namespace GitRevert
