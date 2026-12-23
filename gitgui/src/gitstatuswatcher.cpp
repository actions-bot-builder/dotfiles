#include "gitstatuswatcher.h"

#include <common-qt/prelude.h>

namespace {

constexpr int kDebounceMs = 300;
/// A repository is finite but can be large; watching every directory of a huge
/// tree would cost one inotify descriptor each. Beyond this many the deepest
/// directories are left unwatched and the next `.git/index` or top-level
/// change still refreshes the list.
constexpr int kMaxWatchedDirectories = 2000;
constexpr int kMaxWatchedFiles = 2000;
/// Directories whose contents never belong to the view: generated output,
/// dependencies and git's own store (watched explicitly instead).
const QStringList &skippedDirectoryNames() {
  static const QStringList names{
      QStringLiteral(".git"),          QStringLiteral("node_modules"),
      QStringLiteral("target"),        QStringLiteral("build"),
      QStringLiteral(".cache"),        QStringLiteral("__pycache__"),
      QStringLiteral(".pytest_cache"), QStringLiteral(".venv"),
  };
  return names;
}

/// The paths a repository should be watched through: the tree's directories
/// plus git's own store. Runs on the worker thread; it only reads paths.
QStringList collectWatchedPaths(const QString &repoPath) {
  QStringList wanted{repoPath};
  const QFileInfo gitEntry(repoPath + QStringLiteral("/.git"));
  const QString gitDir = gitEntry.isDir() ? gitEntry.filePath() : QString();
  if (!gitDir.isEmpty()) {
    wanted << gitDir << gitDir + QStringLiteral("/index") << gitDir + QStringLiteral("/HEAD")
           << gitDir + QStringLiteral("/refs") << gitDir + QStringLiteral("/packed-refs");
  }

  QStringList pending{repoPath};
  QStringList files;
  int watchedCount = 0;
  while (!pending.isEmpty() && watchedCount < kMaxWatchedDirectories) {
    const QString directory = pending.takeFirst();
    if (directory.isEmpty() || directory == gitDir ||
        (!gitDir.isEmpty() && directory.startsWith(gitDir + QLatin1Char('/')))) {
      continue;
    }
    if (directory != repoPath) {
      wanted.append(directory);
    }
    ++watchedCount;
    const QFileInfoList children = QDir(directory).entryInfoList(
        QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks);
    for (const QFileInfo &child : children) {
      if (skippedDirectoryNames().contains(child.fileName())) {
        continue;
      }
      pending.append(child.filePath());
    }
    // Directory watches see new names and atomic replacements. In-place
    // edits require a watch on the file itself.
    if (files.size() < kMaxWatchedFiles) {
      const auto entries = QDir(directory).entryInfoList(
          QDir::Files | QDir::Hidden | QDir::NoSymLinks);
      for (const QFileInfo &file : entries) {
        files.append(file.filePath());
        if (files.size() == kMaxWatchedFiles) {
          break;
        }
      }
    }
  }
  wanted.append(files);
  return wanted;
}

} // namespace

GitStatusWatcher::GitStatusWatcher(QObject *parent) : QObject(parent) {
  m_debounce.setSingleShot(true);
  m_debounce.setInterval(kDebounceMs);
  connect(&m_debounce, &QTimer::timeout, this, [this]() {
    const bool history = m_pendingHistory;
    const bool workingTree = m_pendingWorkingTree;
    m_pendingHistory = false;
    m_pendingWorkingTree = false;

    // Pick up directories created since the last refresh, or edits inside
    // them would go unnoticed.
    refreshWatchedPaths();

    if (history) {
      emit historyChanged();
    }
    if (workingTree) {
      emit workingTreeChanged();
    }
  });

  connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this]() { noteChange(false); });
  connect(&m_watcher, &QFileSystemWatcher::fileChanged, this, [this](const QString &path) {
    const bool headMoved = path.endsWith(QStringLiteral("/HEAD")) ||
                           path.contains(QStringLiteral("/refs/")) ||
                           path.endsWith(QStringLiteral("/packed-refs"));
    noteChange(headMoved);
  });
}

void GitStatusWatcher::setRepository(const QString &repoPath) {
  const QString previous = m_repoPath;
  m_repoPath = repoPath;
  m_debounce.stop();
  m_pendingHistory = false;
  m_pendingWorkingTree = false;
  if (previous == repoPath) {
    return;
  }

  const QStringList watched = m_watcher.files() + m_watcher.directories();
  if (!watched.isEmpty()) {
    m_watcher.removePaths(watched);
  }
  refreshWatchedPaths();
}

void GitStatusWatcher::noteChange(bool history) {
  if (m_repoPath.isEmpty()) {
    return;
  }
  m_pendingHistory = m_pendingHistory || history;
  m_pendingWorkingTree = true;
  m_debounce.start();
}

void GitStatusWatcher::refreshWatchedPaths() {
  if (m_repoPath.isEmpty()) {
    return;
  }

  if (!m_walkQueue) {
    m_walkQueue = std::make_unique<CommonUi::JobQueue<QString, GitWatchedPaths>>(this, 1);
    m_walkQueue->setHandlers(
        nullptr, [this](quint64, const GitWatchedPaths &paths) { applyWatchedPaths(paths); },
        nullptr);
  }
  // A newer walk supersedes the one in flight; its stale paths must not be
  // applied after the repository changed.
  const quint64 generation = m_walkQueue->startGeneration();
  m_walkQueue->submit(
      generation, m_repoPath,
      [](const QString &repoPath, const auto &cancelled, const auto &) -> GitWatchedPaths {
        GitWatchedPaths paths;
        if (cancelled->load()) {
          return paths;
        }
        paths.paths = collectWatchedPaths(repoPath);
        return paths;
      });
}

void GitStatusWatcher::applyWatchedPaths(const GitWatchedPaths &paths) {
  if (m_repoPath.isEmpty()) {
    return;
  }
  const QStringList &wanted = paths.paths;
  const QStringList currentPaths = m_watcher.files() + m_watcher.directories();
  const QSet<QString> current(currentPaths.cbegin(), currentPaths.cend());
  const QSet<QString> target(wanted.cbegin(), wanted.cend());

  QStringList toAdd;
  for (const QString &path : wanted) {
    if (!current.contains(path) && QFileInfo::exists(path)) {
      toAdd.append(path);
    }
  }
  if (!toAdd.isEmpty()) {
    m_watcher.addPaths(toAdd);
  }

  QStringList toRemove;
  for (const QString &path : currentPaths) {
    if (!target.contains(path)) {
      toRemove.append(path);
    }
  }
  if (!toRemove.isEmpty()) {
    m_watcher.removePaths(toRemove);
  }

  // Recheck once after installing the watches to catch changes made while
  // the initial directory walk was running.
  if (currentPaths.isEmpty() && !m_watcher.directories().isEmpty()) {
    emit workingTreeChanged();
  }
}
