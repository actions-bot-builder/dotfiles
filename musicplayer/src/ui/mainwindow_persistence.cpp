#include "mainwindow.h"

#include <common-qt/ui.h>

#include "../models/library_filter_proxy.h"
#include "../models/track_model.h"

#include "cover_thumbs.h"
#include "track_icons.h"

void MainWindow::applyColumnConfiguration() {
  m_restoringColumns = true;
  auto *header = m_trackTable->horizontalHeader();

  // Both glyph columns hug their picture: no style padding beyond a couple of pixels,
  // and no resize that can leave a thumbnail sitting in a gutter.
  const int checkColumnWidth = TrackIcons::kPlaylistIconLogicalSize + 6;
  header->setMinimumSectionSize(checkColumnWidth);

  if (!m_columnPersistence) {
    m_columnPersistence = new CommonUi::ColumnPersistence(
        m_trackTable, QStringLiteral("musicplayer"), QStringLiteral("library"), this);
    m_columnPersistence->setColumnLabels({
        {TrackModel::ColPlaylistCheck, QStringLiteral("In Playlist")},
        {TrackModel::ColAlbumArt, QStringLiteral("Album Art")},
        {TrackModel::ColArtistCircles, QStringLiteral("Links")},
    });
    m_columnPersistence->setDefaultWidths({
        {TrackModel::ColTitle, 260},
        {TrackModel::ColArtist, 160},
        {TrackModel::ColAlbum, 160},
        {TrackModel::ColDuration, 60},
        {TrackModel::ColTrackNumber, 44},
        {TrackModel::ColYear, 48},
        {TrackModel::ColDate, 130},
        {TrackModel::ColPath, 200},
        {TrackModel::ColArtistCircles, 64},
    });
    m_columnPersistence->setFixedWidths({
        {TrackModel::ColPlaylistCheck, checkColumnWidth},
        {TrackModel::ColAlbumArt, CoverThumbs::kColumnWidth},
    });
    m_columnPersistence->setFlexColumn(CommonUi::ColumnPersistence::LastVisibleColumn);
    m_columnPersistence->restore();

    if (!m_columnPersistence->restoredFromState()) {
      // Parked beside the playlist icon it follows; after this the order on screen is the
      // user's own and only a new column would move it again.
      header->moveSection(header->visualIndex(TrackModel::ColAlbumArt),
                          header->visualIndex(TrackModel::ColPlaylistCheck) + 1);
      header->moveSection(header->visualIndex(TrackModel::ColArtistCircles),
                          header->visualIndex(TrackModel::ColArtist));
    }

    connect(m_columnPersistence, &CommonUi::ColumnPersistence::columnsChanged, this,
            [this]() { m_columnPersistence->refreshFlexColumn(); });
  } else {
    m_columnPersistence->refreshFlexColumn();
  }

  m_restoringColumns = false;
  adoptStoredHeaderSort();
  applyViewSort();
}

void MainWindow::adoptStoredHeaderSort() {
  m_machineConfig.hasStoredSort = true;
}

void MainWindow::applyViewSort() {
  // A playlist is its stored order, so nothing is sorted; the library returns to the
  // sort it was left with. sort(-1) is what clears a sort: the proxy then lays the
  // rows out in the model's own order again.
  const bool libraryView = m_proxyModel->viewMode() == LibraryFilterProxy::LibraryView;

  m_applyingSort = true;
  // The header draws the arrow, so it has to move even though the proxy decides rows:
  // an arrow left over a column would look sorted while the rows are in stored order.
  if (libraryView) {
    m_trackTable->horizontalHeader()->setSortIndicator(m_machineConfig.sortColumn,
                                                       m_machineConfig.sortOrder);
    m_proxyModel->sort(m_machineConfig.sortColumn, m_machineConfig.sortOrder);
  } else {
    m_trackTable->horizontalHeader()->setSortIndicator(-1, Qt::AscendingOrder);
    m_proxyModel->clearSort();
  }
  m_applyingSort = false;
}

void MainWindow::onSortIndicatorChanged(int column, Qt::SortOrder order) {
  if (m_applyingSort || m_restoringColumns) {
    return;
  }

  // Only the library's sort is remembered; a playlist's header click is transient.
  if (m_proxyModel->viewMode() == LibraryFilterProxy::LibraryView) {
    m_machineConfig.sortColumn = column;
    m_machineConfig.sortOrder = order;
    if (!m_restoringSession) {
      saveMachineConfig();
    }
  }
  exportPlasmoidStatus();
}

void MainWindow::saveMachineConfig() {
  if (m_restoringColumns || m_restoringSession) {
    return;
  }
  if (m_saveSessionTimer) {
    m_saveSessionTimer->stop();
  }
  if (!isFullScreen()) {
    m_machineConfig.windowGeometry = saveGeometry();
  }
  m_machineConfig.lastPlayedFilePath = m_audio->currentFilePath();
  m_machineConfig.lastPlayedPositionMs = m_audio->positionMs();
  m_machineConfig.volume = m_audio->volume();
  m_machineConfig.repeatMode = static_cast<int>(m_audio->repeatMode());
  m_machineConfig.shuffleEnabled = m_audio->shuffleEnabled();
  m_machineConfig.lastPlaylistName = currentPlaylistName();
  if (m_closingCleanly) {
    // A session the user ended themselves is over: the next launch reopens the
    // song where it stopped and the playlist it came from, with a fresh view.
    m_machineConfig.searchQuery.clear();
    m_machineConfig.loopAMs = -1;
    m_machineConfig.loopBMs = -1;
  } else {
    m_machineConfig.searchQuery = m_searchEdit ? m_searchEdit->text() : QString();
    m_machineConfig.loopAMs = m_audio->loopAMs();
    m_machineConfig.loopBMs = m_audio->loopBMs();
  }

  m_lastCheckpointedPositionMs = m_machineConfig.lastPlayedPositionMs;
  m_machineConfig.save();
}

void MainWindow::saveColumnConfiguration() {
  if (m_restoringColumns) {
    return;
  }
  if (m_splitter) {
    m_splitter->saveLayout();
  }

  if (m_columnPersistence) {
    m_columnPersistence->save();
  }

  saveMachineConfig();
}
