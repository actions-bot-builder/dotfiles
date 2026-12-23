#include "mainwindow.h"

#include <common-qt/ui.h>

#include "../models/library_filter_proxy.h"
#include "../models/track_model.h"

#include "mainwindow_helpers.h"

void MainWindow::updatePlaylistMembershipHighlights() {
  if (!m_playlistView || !m_playlistView->model() || !m_playlistMgr) {
    return;
  }

  QSet<QString> matchingPlaylists;
  if (m_trackTable && m_trackTable->selectionModel()) {
    QModelIndex selectedIdx;
    const QModelIndexList selectedRows = m_trackTable->selectionModel()->selectedRows();
    if (!selectedRows.isEmpty()) {
      const QModelIndex cur = m_trackTable->currentIndex();
      if (cur.isValid() &&
          m_trackTable->selectionModel()->isRowSelected(cur.row(), QModelIndex())) {
        selectedIdx = cur;
      } else {
        selectedIdx = selectedRows.first();
      }
    }
    if (selectedIdx.isValid()) {
      const QModelIndex pathIdx = selectedIdx.siblingAtColumn(TrackModel::ColPath);
      const QString filePath = pathIdx.data(TrackModel::FilePathRole).toString();
      const QString canonicalPath = pathIdx.data(TrackModel::CanonicalPathRole).toString();
      const QStringList names = m_playlistMgr->playlistsForTrack(filePath, canonicalPath);
      matchingPlaylists = QSet<QString>(names.cbegin(), names.cend());
    }
  }

  QAbstractItemModel *model = m_playlistView->model();
  for (int row = 0; row < model->rowCount(); ++row) {
    const QModelIndex idx = model->index(row, 0);
    const QString name = idx.data(Qt::DisplayRole).toString();
    const bool contains = matchingPlaylists.contains(name);
    if (idx.data(kContainsSelectedTrackRole).toBool() != contains) {
      model->setData(idx, contains, kContainsSelectedTrackRole);
    }
  }
}

void MainWindow::onSearchTextChanged(const QString &text) {
  cancelPendingTrash();
  m_proxyModel->setSearchText(text);
  if (m_plasmoidTracksTimer) {
    m_plasmoidTracksTimer->start();
  }
  exportPlasmoidStatus();
  if (!m_restoringSession) {
    saveMachineConfig();
  }
}

void MainWindow::onLibraryViewRequested() {
  cancelPendingTrash();
  recordViewHistory(LibraryFilterProxy::LibraryView, QString());
  if (!m_machineConfig.lastPlaylistName.isEmpty()) {
    m_previousPlaylistName = m_machineConfig.lastPlaylistName;
    m_machineConfig.lastPlaylistName.clear();
  }
  m_libraryBtn->setChecked(true);
  CommonUi::setStyleVariant(m_libraryBtn, CommonUi::StyleVariant::Accent);
  m_playlistView->clearSelection();
  m_proxyModel->setHideMissingTracks(false);
  m_proxyModel->setViewMode(LibraryFilterProxy::LibraryView);
  m_libraryModel->setReorderable(false);
  m_libraryModel->setTracks(m_cachedLibraryTracks);
  m_libraryModel->updateHiddenFolderFlags(m_config.hiddenFolders);
  m_libraryModel->updatePlaylistMembership(m_playlistMgr->allReferencedTrackPaths());
  applyViewSort();
  if (m_plasmoidTracksTimer) {
    m_plasmoidTracksTimer->start();
  }
  exportPlasmoidStatus();
  if (!hasLoadedPlaybackQueue()) {
    updatePlayQueueFromView();
  }
  if (!m_restoringSession) {
    saveMachineConfig();
  }
}

int MainWindow::currentViewRowForFile(const QString &filePath) const {
  if (filePath.isEmpty()) {
    return -1;
  }
  const QString canonical = QFileInfo(filePath).canonicalFilePath();
  for (int row = 0; row < m_proxyModel->rowCount(); ++row) {
    const QModelIndex index = m_proxyModel->index(row, TrackModel::ColPath);
    const QString path = index.data(TrackModel::FilePathRole).toString();
    const QString canonicalPath = index.data(TrackModel::CanonicalPathRole).toString();
    if (path == filePath || canonicalPath == filePath ||
        (!canonical.isEmpty() && (path == canonical || canonicalPath == canonical))) {
      return row;
    }
  }
  return -1;
}

bool MainWindow::focusFirstTrackRow() {
  if (!m_trackTable || !m_proxyModel || m_proxyModel->rowCount() == 0) {
    return false;
  }

  const QModelIndex first = m_proxyModel->index(0, 0);
  if (!first.isValid()) {
    return false;
  }

  if (auto *selection = m_trackTable->selectionModel()) {
    selection->setCurrentIndex(first,
                               QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
  } else {
    m_trackTable->setCurrentIndex(first);
  }
  m_trackTable->scrollTo(first);
  m_trackTable->setFocus(Qt::ShortcutFocusReason);
  return true;
}

void MainWindow::focusCurrentTrackInList() {
  const QString currentFile = m_audio->currentFilePath();
  if (currentFile.isEmpty()) {
    return;
  }

  if (m_playbackOrigin == PlaybackOrigin::Playlist && !m_playbackOriginPlaylist.isEmpty()) {
    if (m_proxyModel->viewMode() != LibraryFilterProxy::PlaylistView ||
        currentPlaylistName() != m_playbackOriginPlaylist) {
      selectPlaylist(m_playbackOriginPlaylist);
    }
  } else if (m_playbackOrigin == PlaybackOrigin::Library) {
    if (m_proxyModel->viewMode() != LibraryFilterProxy::LibraryView) {
      onLibraryViewRequested();
    }
  }

  if (m_searchEdit && !m_searchEdit->text().isEmpty()) {
    m_searchEdit->clear();
  }

  if (currentViewRowForFile(currentFile) < 0 &&
      m_proxyModel->viewMode() != LibraryFilterProxy::LibraryView) {
    onLibraryViewRequested();
  }

  const int row = currentViewRowForFile(currentFile);
  if (row < 0) {
    return;
  }
  const QModelIndex index = m_proxyModel->index(row, 0);
  m_trackTable->setCurrentIndex(index);
  m_trackTable->selectRow(row);
  if (isVisible()) {
    m_trackTable->scrollTo(index, QAbstractItemView::PositionAtCenter);
    m_trackTable->setFocus();
  }
}

void MainWindow::recordViewHistory(LibraryFilterProxy::ViewMode mode, const QString &playlistName) {
  if (m_navigatingHistory) {
    return;
  }
  m_history.record(ViewHistoryEntry{mode, playlistName});
}

void MainWindow::navigateHistoryBack() {
  if (const auto entry = m_history.goBack()) {
    applyHistoryEntry(*entry);
  }
}

void MainWindow::navigateHistoryForward() {
  if (const auto entry = m_history.goForward()) {
    applyHistoryEntry(*entry);
  }
}

void MainWindow::applyHistoryEntry(const ViewHistoryEntry &entry) {
  m_navigatingHistory = true;
  if (entry.viewMode == LibraryFilterProxy::PlaylistView) {
    if (m_playlistMgr->getPlaylist(entry.playlistName)) {
      selectPlaylist(entry.playlistName);
    } else {
      onLibraryViewRequested();
    }
  } else {
    onLibraryViewRequested();
  }
  m_navigatingHistory = false;
}
