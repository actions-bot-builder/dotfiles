#include "media/history/mpvbrowserwidget.h"

#include <common-qt/heap_footprint.h>
#include "api/watchlistclient.h"
#include "media/history/historydelegate.h"
#include "app/styles.h"
#include "media/history/historyloader.h"
#include "media/history/historymodel.h"
#include <common-qt/text_utils.h>
#include <common-qt/ui.h>
#include "media/media_prelude.h"
#include "streaming/core/streamassignments.h"
#include "streaming/core/streamassignmentservice.h"
#include "watchorder/watchordermodels.h"
#include <common-qt/async_task.h>
#include <common-qt/thumbnail_manager.h>

#include <common-qt/widgets.h>

#include <algorithm>

namespace {

struct HistoryLoadResult {
  QList<HistoryEntry> entries;
  QHash<QString, MediaItem> torrentItems;
};

QString humanResume(double seconds) {
  return seconds > 0 ? CommonUi::Text::formatClockSeconds(static_cast<qint64>(seconds)) : QString();
}

/// Torrent rows come from the daemon's stored playback, not the mpv log.
QList<HistoryEntry> torrentHistoryEntries(const QList<MediaItem> &items,
                                          QHash<QString, MediaItem> *itemsById,
                                          const QList<StreamAssignment> &assignments) {
  QList<HistoryEntry> entries;
  for (const MediaItem &item : items) {
    const QString fileName = item.torrentLastWatchedPath.trimmed();
    // Without hash/magnet and file id the row resumes nothing: the daemon saw a
    // stream URL, not a torrent the player can reopen.
    if (!item.hasResumableTorrentPlayback() || fileName.isEmpty()) {
      continue;
    }

    int fallbackSeason = 0;
    int folderSeason = 0;
    for (const StreamAssignment &assignment : assignments) {
      if (assignment.itemID.compare(item.id, Qt::CaseInsensitive) != 0) {
        continue;
      }
      if (!item.torrentLastWatchedHash.isEmpty() &&
          !assignment.hash.isEmpty() &&
          assignment.hash.compare(item.torrentLastWatchedHash, Qt::CaseInsensitive) != 0) {
        continue;
      }
      if (!assignment.targetKey.startsWith(QStringLiteral("season:"))) {
        continue;
      }
      const int season = assignment.targetKey.mid(7).toInt();
      if (season <= 0) {
        continue;
      }
      if (!assignment.folder.isEmpty() &&
          streamAssignmentFolderContains(assignment.folder, fileName)) {
        folderSeason = season;
        break;
      }
      if (fallbackSeason == 0) {
        fallbackSeason = season;
      }
    }
    const int season = folderSeason > 0 ? folderSeason : fallbackSeason;

    const TorrentMeta::Episode episode =
        TorrentMeta::episodeFromPath(fileName, season);
    const QString code = TorrentMeta::episodeCode(fileName, season);
    const QString base = QFileInfo(QDir::fromNativeSeparators(fileName)).fileName();

    HistoryEntry entry;
    entry.isTorrent = true;
    entry.exists = true;
    entry.rawPath = QStringLiteral("torrent:%1:%2")
                        .arg(item.torrentLastWatchedHash, QString::number(item.torrentLastWatchedFileID.value_or(0)));
    entry.fileName = code.isEmpty() ? base : QStringLiteral("%1 · %2").arg(code, base);
    entry.directory = item.title;
    const QString resume = humanResume(item.torrentLastWatchedPosition.value_or(0));
    entry.directory += resume.isEmpty()
                           ? QStringLiteral(" · Torrent stream")
                           : QStringLiteral(" · Torrent stream · %1").arg(resume);
    entry.timestamp = item.torrentLastWatchedAt;
    entry.itemID = item.id;
    entry.torrentSource = item.torrentLastWatchedSource;
    entry.torrentHash = item.torrentLastWatchedHash;
    entry.torrentFileID = item.torrentLastWatchedFileID.value_or(0);
    entry.torrentFileName = fileName;
    entry.torrentPositionSeconds = item.torrentLastWatchedPosition.value_or(0);
    entry.season = episode.season;
    entry.episode = episode.episode;
    entries.append(entry);
    itemsById->insert(item.id, item);
  }
  return entries;
}

} // namespace

void MpvBrowserWidget::startHistoryLoad() {
  if (m_historyLoadPending) {
    return;
  }
  m_historyLoadPending = true;
  const QString path = m_historyPath;
  const auto snapshotLoader = m_watchlistSnapshotLoader;
  const QList<StreamAssignment> assignments =
      m_streamAssignments ? m_streamAssignments->entries() : QList<StreamAssignment>();
  CommonUi::AsyncTask<HistoryLoadResult>::run(
      this,
      [path, snapshotLoader, assignments](const auto &) {
        HistoryLoadResult result;
        result.entries = HistoryLoader::load(path);
        const QList<MediaItem> items =
            snapshotLoader ? snapshotLoader() : QList<MediaItem>();
        QList<HistoryEntry> torrents =
            torrentHistoryEntries(items, &result.torrentItems, assignments);
        result.entries.append(torrents);
        std::stable_sort(result.entries.begin(), result.entries.end(),
                         [](const HistoryEntry &left, const HistoryEntry &right) {
                           if (left.timestamp.isValid() != right.timestamp.isValid()) {
                             return left.timestamp.isValid();
                           }
                           return left.timestamp > right.timestamp;
                         });
        return result;
      },
      [this](const HistoryLoadResult &result) {
        m_historyLoadPending = false;
        m_torrentItems = result.torrentItems;
        onHistoryLoaded(result.entries);
      },
      [this](const QString &) {
        m_historyLoadPending = false;
        m_torrentItems.clear();
        onHistoryLoaded({});
      });
}

void MpvBrowserWidget::onHistoryLoaded(const QList<HistoryEntry> &entries) {
  m_historyModel->setEntries(entries);
  const bool firstIsLocal = !entries.isEmpty() && !entries.first().isTorrent;
  m_mediaTree->setLastPlayedPath(firstIsLocal ? entries.first().rawPath : QString());
  applyFilter();
  updateIncompleteWatches();
  CommonUi::releaseFreeHeap();
}

void MpvBrowserWidget::resumeTorrentEntry(const HistoryEntry &entry) {
  const MediaItem item = m_torrentItems.value(entry.itemID);
  QList<StreamAssignmentTarget> targets;
  if (!item.id.isEmpty()) {
    const WatchOrderRecord record = m_client
                                        ? m_client->cachedWatchOrder(item.id)
                                        : WatchOrderRecord();
    targets = streamAssignmentTargets(item, record);
  }
  emit torrentResumeRequested(item.title.isEmpty() ? entry.directory : item.title, entry.itemID,
                              targets, entry.torrentSource, entry.torrentHash,
                              entry.torrentFileID, entry.torrentFileName,
                              entry.torrentPositionSeconds);
}

void MpvBrowserWidget::applyFilter() {
  const QString text = m_header->searchEdit()->text();
  m_historyModel->setExcludeMissing(m_excludeMissingCheck ? m_excludeMissingCheck->isChecked()
                                                          : false);
  m_historyModel->setFilter(text);
  m_mediaTree->setSeeAllFilesInFolder(m_seeAllFilesCheck ? m_seeAllFilesCheck->isChecked() : true);
  m_mediaTree->setFilter(text);
  selectFirstHistory();
  m_header->setStatusText(QString("Showing %1 of %2 history entries")
                              .arg(m_historyModel->matchedCount())
                              .arg(m_historyModel->totalCount()));
  updateIncompleteWatches();
}

void MpvBrowserWidget::selectFirstHistory() {
  if (m_historyModel->rowCount() > 0) {
    const QModelIndex first = m_historyModel->index(0, 0);
    m_historyView->setCurrentIndex(first);
    if (m_historyView->selectionModel()) {
      m_historyView->selectionModel()->select(first, QItemSelectionModel::ClearAndSelect |
                                                         QItemSelectionModel::Rows);
    }
  }
}

void MpvBrowserWidget::focusMediaTreeAt(const QModelIndex &historyIndex) {
  if (!m_mediaTree || !historyIndex.isValid()) {
    return;
  }
  const HistoryEntry *entry = m_historyModel->entryForIndex(historyIndex);
  if (!entry || entry->isTorrent) {
    return;
  }
  if (entry->rawPath.isEmpty()) {
    return;
  }
  m_mediaTree->focusPath(entry->rawPath, /*takeFocus=*/false);
}

void MpvBrowserWidget::selectFirstMedia() {
  QTreeView *tree = m_mediaTree->treeView();
  if (m_mediaTree->model()->rowCount() > 0) {
    const QModelIndex first = m_mediaTree->model()->index(0, 0);
    tree->setCurrentIndex(first);
    if (tree->selectionModel()) {
      tree->selectionModel()->select(first, QItemSelectionModel::ClearAndSelect |
                                                QItemSelectionModel::Rows);
    }
  }
}

void MpvBrowserWidget::launchMpv(const QString &path) {
  CommonUi::ShellActions::openFile(path);
}

void MpvBrowserWidget::openInDolphin(const QString &path) {
  CommonUi::ShellActions::revealInFileManager(path);
}

void MpvBrowserWidget::revealHistoryPath(const QString &path) {
  const QString target = revealTargetForPath(path, m_folderMgr->allFolders());
  if (!target.isEmpty()) {
    openInDolphin(target);
  }
}

void MpvBrowserWidget::ignoreFolder(const QString &folderPath) {
  if (folderPath.isEmpty()) {
    return;
  }
  if (m_settingsMgr->addIgnoredFolder(folderPath)) {
    m_historyModel->setIgnoredFolders(m_settingsMgr->ignoredFolders());
    applyFilter();
  }
}

void MpvBrowserWidget::onHistoryActivated(const QModelIndex &index) {
  const HistoryEntry *entry = m_historyModel->entryForIndex(index);
  if (!entry) {
    return;
  }
  if (entry->isTorrent) {
    resumeTorrentEntry(*entry);
    return;
  }
  if (QFileInfo::exists(entry->rawPath)) {
    m_mediaTree->setLastPlayedPath(entry->rawPath);
    launchMpv(entry->rawPath);
  } else {
    revealHistoryPath(entry->rawPath);
  }
}

void MpvBrowserWidget::copyFocusedFullPath() {
  QString path;
  if (m_historyView->hasFocus() || m_historyView->viewport()->hasFocus()) {
    const HistoryEntry *entry = m_historyModel->entryForIndex(m_historyView->currentIndex());
    if (entry) {
      path = entry->isTorrent && !entry->torrentSource.isEmpty() ? entry->torrentSource
                                                                 : entry->rawPath;
    }
  } else if (m_mediaTree->treeView()->hasFocus() ||
             m_mediaTree->treeView()->viewport()->hasFocus()) {
    path = m_mediaTree->currentPath();
  }
  if (!path.isEmpty()) {
    CommonUi::Clipboard::copyText(path);
  }
}

void MpvBrowserWidget::showHistoryContextMenu(const QPoint &pos) {
  const QModelIndex index = m_historyView->indexAt(pos);
  const HistoryEntry *entry = m_historyModel->entryForIndex(index);
  if (!entry) {
    return;
  }
  CommonUi::ContextMenu::ContextMenuBuilder menu(this);
  if (entry->isTorrent) {
    const HistoryEntry torrent = *entry;
    menu.addAction(QStringLiteral("Resume torrent stream"),
                   [this, torrent]() { resumeTorrentEntry(torrent); });
    if (!torrent.torrentSource.isEmpty()) {
      menu.addAction(QStringLiteral("Copy magnet"), [torrent]() {
        CommonUi::Clipboard::copyText(torrent.torrentSource);
      });
    }
    menu.exec(m_historyView->viewport()->mapToGlobal(pos));
    return;
  }

  const QString fullPath = entry->rawPath;
  const QString dirPath = entry->directory;
  if (fullPath.isEmpty()) {
    return;
  }

  menu.addRevealInFileManager(fullPath);
  menu.addCopyPath(fullPath);
  if (!dirPath.isEmpty()) {
    menu.addSeparator();
    const QString dirName =
        QFileInfo(dirPath).fileName().isEmpty() ? dirPath : QFileInfo(dirPath).fileName();
    menu.addAction(CommonUi::Icons::themeIcon({QStringLiteral("list-remove")}),
                   QString("Ignore Folder (%1)").arg(dirName),
                   [this, dirPath]() { ignoreFolder(dirPath); });
  }
  menu.exec(m_historyView->viewport()->mapToGlobal(pos));
}

void MpvBrowserWidget::checkIncompleteFiles() {
  const bool historyChanged = m_historyModel->checkIncompleteFiles();
  m_mediaTree->checkIncompleteFiles();
  if (historyChanged) {
    m_historyView->viewport()->update();
    m_mediaTree->treeView()->viewport()->update();
    updateIncompleteWatches();
  }
}

void MpvBrowserWidget::updateIncompleteWatches() {
  QSet<QString> dirsToWatch;
  const QStringList mediaIncomplete = m_mediaTree->incompleteFilePaths();
  for (const QString &path : mediaIncomplete) {
    const QString dir = QFileInfo(path).absolutePath();
    if (QFileInfo::exists(dir)) {
      dirsToWatch.insert(dir);
    }
  }
  const QStringList historyIncomplete = m_historyModel->incompleteFilePaths();
  for (const QString &path : historyIncomplete) {
    const QString dir = QFileInfo(path).absolutePath();
    if (QFileInfo::exists(dir)) {
      dirsToWatch.insert(dir);
    }
  }

  const QStringList currentWatched = m_fileWatcher->directories();
  for (const QString &dir : currentWatched) {
    if (!dirsToWatch.contains(dir)) {
      m_fileWatcher->removePath(dir);
    }
  }
  for (const QString &dir : dirsToWatch) {
    if (!currentWatched.contains(dir)) {
      m_fileWatcher->addPath(dir);
    }
  }
}
