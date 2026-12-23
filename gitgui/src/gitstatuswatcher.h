#pragma once

#include <common-qt/job_queue.h>

#include <QFileSystemWatcher>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <memory>

/// Result of the off-thread directory walk: the paths the watcher should watch.
struct GitWatchedPaths {
  QStringList paths;
};

/// Watches a repository so the view can show uncommitted changes as they
/// happen. Watches files and directories in the working tree, plus `.git/index`
/// (staging) and `.git/HEAD`/`.git/refs` (commits, checkouts). A burst of
/// filesystem events is coalesced into one signal, so a build writing hundreds
/// of files does not trigger hundreds of `git status` runs.
class GitStatusWatcher : public QObject {
  Q_OBJECT
public:
  explicit GitStatusWatcher(QObject *parent = nullptr);

  void setRepository(const QString &repoPath);
  QString repository() const { return m_repoPath; }

signals:
  /// A tracked or untracked file in the working tree changed.
  void workingTreeChanged();
  /// HEAD moved (commit, checkout, reset), so the history list is stale too.
  void historyChanged();

private:
  void refreshWatchedPaths();
  void applyWatchedPaths(const GitWatchedPaths &paths);
  void noteChange(bool history);

  QFileSystemWatcher m_watcher;
  QTimer m_debounce;
  QString m_repoPath;
  bool m_pendingWorkingTree = false;
  bool m_pendingHistory = false;
  /// Walking the tree stats every directory; a build or a synced checkout fires
  /// events continuously, so the walk runs on a worker instead of the GUI.
  std::unique_ptr<CommonUi::JobQueue<QString, GitWatchedPaths>> m_walkQueue;
};
