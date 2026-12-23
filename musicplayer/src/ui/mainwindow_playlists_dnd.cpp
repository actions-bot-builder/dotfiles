#include "mainwindow.h"

#include "mainwindow_helpers.h"

#include "../playlist/m3u_sync.h"
#include "../audio/audio_edit_manager.h"
#include "../metadata/tag_reader.h"
#include "artist_link_dialog.h"
#include "settings_dialog.h"

#include <common-qt/api_error.h>
#include <common-qt/path_utils.h>
#include <common-qt/prelude.h>
#include <common-qt/single_instance.h>
#include <common-qt/widgets.h>
#include <common-qt/ui.h>

#include <QFileInfo>

#include <utility>

void MainWindow::onPlaylistSelectionChanged() {
  cancelPendingTrash();
  const QModelIndex idx = m_playlistView->currentIndex();
  if (!idx.isValid()) {
    return;
  }
  const QString plName = idx.data(Qt::DisplayRole).toString();
  if (!plName.isEmpty()) {
    recordViewHistory(LibraryFilterProxy::PlaylistView, plName);
  }
  m_libraryBtn->setChecked(false);
  CommonUi::clearStyleVariant(m_libraryBtn);
  m_proxyModel->setHideMissingTracks(true);
  m_proxyModel->setViewMode(LibraryFilterProxy::PlaylistView);
  m_machineConfig.lastPlaylistName = plName;
  const PlaylistData *pl = m_playlistMgr->getPlaylist(plName);
  if (pl) {
    m_libraryModel->setTracks(pl->tracks);
    m_libraryModel->updateHiddenFolderFlags(m_config.hiddenFolders);
    m_libraryModel->updatePlaylistMembership(m_playlistMgr->allReferencedTrackPaths());
    m_libraryModel->setReorderable(true);
    applyViewSort();
    if (!hasLoadedPlaybackQueue()) {
      updatePlayQueueFromView();
    }
  }
  if (m_plasmoidTracksTimer) {
    m_plasmoidTracksTimer->start();
  }
  exportPlasmoidStatus();
  if (!m_restoringSession) {
    saveMachineConfig();
  }
}

void MainWindow::onReorderDragStarted() {
  if (m_proxyModel->viewMode() != LibraryFilterProxy::PlaylistView) {
    return;
  }

  applyViewSort();
}

void MainWindow::onTracksDropped(const QStringList &sourcePaths, const QString &destinationPath,
                                 bool beforeDestination) {
  if (m_proxyModel->viewMode() != LibraryFilterProxy::PlaylistView || sourcePaths.isEmpty()) {
    return;
  }
  const QString playlistName = m_playlistView->currentIndex().data(Qt::DisplayRole).toString();
  if (playlistName.isEmpty()) {
    return;
  }

  m_playlistMgr->movePlaylistTracks(playlistName, sourcePaths, destinationPath, beforeDestination);
}

void MainWindow::onFilesDropped(const QStringList &filePaths) {
  if (m_proxyModel->viewMode() != LibraryFilterProxy::PlaylistView) {
    return;
  }
  const QString playlistName = m_playlistView->currentIndex().data(Qt::DisplayRole).toString();
  addDroppedFilesToPlaylist(filePaths, playlistName);
}

void MainWindow::addDroppedFilesToPlaylist(const QStringList &filePaths,
                                           const QString &playlistName) {
  if (filePaths.isEmpty() || playlistName.isEmpty() || !m_playlistMgr->getPlaylist(playlistName)) {
    return;
  }

  QStringList audioFiles;
  for (const QString &path : filePaths) {
    const QFileInfo info(path);
    if (info.isFile() && hasAudioSuffix(path)) {
      audioFiles.append(info.absoluteFilePath());
    }
  }
  if (audioFiles.isEmpty()) {
    return;
  }

  for (const QString &path : audioFiles) {
    if (!pathIsInConfiguredFolders(path)) {
      showFolderNotConfiguredToast(path);
      return;
    }
  }

  auto library = m_playlistMgr->libraryIndex();
  library.setTracks(m_cachedLibraryTracks);
  QSet<QString> seen;
  QList<TrackItem> tracks;
  tracks.reserve(audioFiles.size());
  for (const QString &path : audioFiles) {
    const QString canonical = CommonUi::PathUtils::cleanCanonical(path);
    if (canonical.isEmpty() || seen.contains(canonical)) {
      continue;
    }
    seen.insert(canonical);

    if (const TrackItem *found = library.find(canonical, path)) {
      tracks.append(*found);
    } else {
      TrackItem track;
      TagReader::readMetadata(path, track);
      tracks.append(track);
    }
  }

  if (m_playlistMgr->setPlaylistMembership(playlistName, tracks, true) > 0) {
    refreshPlaylistLibraryIndex();
  }
}

void MainWindow::openFilesFromFileManager(const QStringList &filePaths) {
  QStringList paths;
  QSet<QString> seen;
  for (const QString &raw : filePaths) {
    if (raw.trimmed().isEmpty()) {
      continue;
    }
    const QFileInfo info(raw);
    if (!info.exists() || !info.isFile()) {
      continue;
    }
    const QString path = info.absoluteFilePath();
    const QString canonical = CommonUi::PathUtils::cleanCanonical(path);
    if (canonical.isEmpty() || seen.contains(canonical)) {
      continue;
    }
    seen.insert(canonical);
    paths.append(path);
  }
  if (paths.isEmpty()) {
    return;
  }

  if (m_searchEdit && !m_searchEdit->text().isEmpty()) {
    m_searchEdit->clear();
  }
  onLibraryViewRequested();

  auto library = m_playlistMgr->libraryIndex();
  library.setTracks(m_cachedLibraryTracks);
  QList<TrackItem> tracks;
  tracks.reserve(paths.size());
  for (const QString &path : paths) {
    const QString canonical = CommonUi::PathUtils::cleanCanonical(path);
    if (const TrackItem *found = library.find(canonical, path)) {
      tracks.append(*found);
    } else {
      TrackItem track;
      TagReader::readMetadata(path, track);
      tracks.append(track);
    }
  }
  if (tracks.isEmpty()) {
    return;
  }

  bool allInLibraryView = true;
  for (const TrackItem &track : tracks) {
    if (currentViewRowForFile(track.filePath) < 0) {
      allInLibraryView = false;
      break;
    }
  }

  if (allInLibraryView) {
    const int firstRow = currentViewRowForFile(tracks.first().filePath);
    if (auto *selection = m_trackTable->selectionModel()) {
      selection->clearSelection();
      for (const TrackItem &track : tracks) {
        const int row = currentViewRowForFile(track.filePath);
        if (row >= 0) {
          selection->select(m_proxyModel->index(row, 0),
                            QItemSelectionModel::Select | QItemSelectionModel::Rows);
        }
      }
    }
    if (firstRow >= 0) {
      const QModelIndex first = m_proxyModel->index(firstRow, 0);
      m_trackTable->setCurrentIndex(first);
      m_trackTable->scrollTo(first, QAbstractItemView::PositionAtCenter);
      onPlayTrack(first);
    }
    return;
  }

  m_proxyModel->setViewMode(LibraryFilterProxy::TransientView);
  m_libraryModel->setReorderable(false);
  m_libraryModel->setTracks(tracks);
  m_libraryModel->updatePlaylistMembership(m_playlistMgr->allReferencedTrackPaths());
  applyViewSort();

  if (auto *selection = m_trackTable->selectionModel()) {
    selection->clearSelection();
    for (int row = 0; row < tracks.size(); ++row) {
      selection->select(m_proxyModel->index(row, 0),
                        QItemSelectionModel::Select | QItemSelectionModel::Rows);
    }
  }
  if (!tracks.isEmpty()) {
    const QModelIndex first = m_proxyModel->index(0, 0);
    m_trackTable->setCurrentIndex(first);
    m_trackTable->scrollTo(first, QAbstractItemView::PositionAtCenter);
  }

  m_playbackOrigin = PlaybackOrigin::Transient;
  m_playbackOriginPlaylist.clear();
  m_activePlayQueue = tracks;
  m_activeQueueIndex = 0;
  playTrackItem(tracks.first());
}

void MainWindow::playTrackItem(const TrackItem &item) {
  m_libraryModel->setPlayingFilePath(item.filePath);
  m_trackTable->viewport()->update();

  clearRenderedEffectsTemp();
  QString actualPath = AudioEditManager::instance()->getActiveFilePath(item.filePath);
  m_audio->loadFileWithTemp(item.filePath, actualPath);
  m_waveSeekBar->setAudioFile(actualPath);
  onTrackLoadedForEffects(item.filePath);
  setNowPlayingTrack(item);
  updateCoverArt(item.filePath);
  recordPlayHistory(item);

  m_machineConfig.lastPlayedFilePath = item.filePath;
  m_machineConfig.lastPlayedPositionMs = 0;
  if (!m_restoringSession) {
    saveMachineConfig();
  }

  m_trackStartedEpochSec = QDateTime::currentSecsSinceEpoch();
  m_accumulatedListenMs = 0;
  m_lastPosSampleMs = 0;
  m_scrobbledCurrent = false;

  if (m_scrobbler && m_scrobbler->isEnabled()) {
    m_scrobbler->updateNowPlaying(item);
  }

  updateMprisTrack(item);
  exportPlasmoidStatus();
}

void MainWindow::recordPlayHistory(const TrackItem &track) {
  const QString playlistName =
      m_playbackOrigin == PlaybackOrigin::Playlist ? m_playbackOriginPlaylist : QString();
  m_playHistory.record(track, playlistName);
}

bool MainWindow::pathIsInConfiguredFolders(const QString &filePath) const {
  const QString file = CommonUi::PathUtils::cleanCanonical(filePath);
  if (file.isEmpty()) {
    return false;
  }

  const auto isInside = [&file](const QStringList &folders) {
    for (const QString &folder : folders) {
      if (folder.trimmed().isEmpty()) {
        continue;
      }
      const QString root = CommonUi::PathUtils::cleanCanonical(folder);
      if (root.isEmpty()) {
        continue;
      }
      if (file == root) {
        return true;
      }
      if (root == QStringLiteral("/")) {
        return file.startsWith(QLatin1Char('/'));
      }
      if (file.startsWith(root + QLatin1Char('/'))) {
        return true;
      }
    }
    return false;
  };

  return isInside(m_config.musicFolders) || isInside(m_config.hiddenFolders);
}

void MainWindow::showFolderNotConfiguredToast(const QString &filePath) {
  CommonUi::ApiErrorInfo error;
  error.errorCode = QStringLiteral("FOLDER_NOT_CONFIGURED");
  error.message =
      QStringLiteral("The directory \"%1\" must be added to Folders (Music folders or Hidden "
                     "folders) in Settings before its files can be added to a playlist.")
          .arg(QFileInfo(filePath).absolutePath());

  auto *toast = new CommonUi::ErrorToast(error, this);
  toast->setMaximumWidth(qMin(440, qMax(240, width() - 32)));
  toast->adjustSize();
  toast->move(qMax(8, width() - toast->width() - 16), 16);
  toast->show();
  toast->raise();
}

void MainWindow::onPlaylistContextMenu(const QPoint &pos) {
  const QModelIndex idx = m_playlistView->indexAt(pos);
  if (!idx.isValid()) {
    return;
  }
  const QString playlistName = idx.data(Qt::DisplayRole).toString();

  CommonUi::ContextMenu::ContextMenuBuilder menu(this);
  menu.addAction(
      QStringLiteral("Remove Duplicate Tracks"),
      [this, playlistName]() {
        if (m_playlistMgr->removeDuplicateTracks(playlistName) == 0) {
          CommonUi::showInformation(this, QStringLiteral("Remove Duplicate Tracks"),
                                   QStringLiteral("No duplicate tracks found."));
        }
      },
      QKeySequence(), m_playlistMgr->duplicateTrackCount(playlistName) > 0);
  menu.addSeparator();
  menu.addAction(
      CommonUi::Icons::remove(), QStringLiteral("Remove Playlist"), [this, playlistName]() {
        if (!CommonUi::askConfirmation(
                this, QStringLiteral("Remove Playlist"),
                QStringLiteral("Remove playlist \"%1\"? You can undo this with Ctrl+Z.")
                    .arg(playlistName),
                QStringLiteral("Remove"), /*destructive=*/true)) {
          return;
        }
        const bool removingCurrent =
            m_playlistView->currentIndex().data(Qt::DisplayRole).toString() == playlistName;
        if (m_playlistMgr->deletePlaylist(playlistName) && removingCurrent) {
          onLibraryViewRequested();
        }
      });
  menu.exec(m_playlistView->viewport()->mapToGlobal(pos));
}

void MainWindow::onNewPlaylistClicked() {
  bool ok = false;
  const QString name = QInputDialog::getText(this, "New Playlist",
                                             "Playlist Name:", QLineEdit::Normal, QString(), &ok);
  if (ok && !name.trimmed().isEmpty()) {
    m_playlistMgr->createPlaylist(name.trimmed());
  }
}

void MainWindow::openSettings() {
  CommonUi::SingleInstance::activateWindow(this);
  onSettingsClicked();
}

void MainWindow::onSettingsClicked() {
  SettingsDialog dlg(&m_config, &m_machineConfig, m_scrobbler, this);
  m_spotifySettingsDialog = &dlg;
  QHash<QString, QString> artistNames;
  QHash<QString, QList<SpotifyArtistSong>> songsByArtist;
  const QList<TrackItem> &tracks =
      m_cachedLibraryTracks.isEmpty() ? m_libraryModel->tracks() : m_cachedLibraryTracks;
  for (const TrackItem &track : tracks) {
    if (track.isTrashed) {
      continue;
    }
    const QString title = track.displayTitle().trimmed();
    for (const QString &artistName : spotifyArtistNames(track.artist)) {
      const QString key = spotifyArtistKey(artistName);
      if (!artistNames.contains(key)) {
        artistNames.insert(key, artistName);
      }
      if (key.isEmpty() || track.filePath.isEmpty() || title.isEmpty()) {
        continue;
      }
      QList<SpotifyArtistSong> &songs = songsByArtist[key];
      const bool duplicate =
          std::any_of(songs.cbegin(), songs.cend(), [&title](const SpotifyArtistSong &song) {
            return song.title.compare(title, Qt::CaseInsensitive) == 0;
          });
      if (!duplicate) {
        songs.append(SpotifyArtistSong{title, track.filePath});
      }
    }
  }
  for (auto it = songsByArtist.begin(); it != songsByArtist.end(); ++it) {
    std::sort(it.value().begin(), it.value().end(),
              [](const SpotifyArtistSong &left, const SpotifyArtistSong &right) {
                return QString::compare(left.title, right.title, Qt::CaseInsensitive) < 0;
              });
    if (it.value().size() > 3) {
      it.value().resize(3);
    }
  }

  QList<SpotifyArtistSetting> spotifyArtists;
  spotifyArtists.reserve(m_artistLinks.urls.size());
  for (auto it = m_artistLinks.urls.cbegin(); it != m_artistLinks.urls.cend(); ++it) {
    const auto profile = spotifyArtistLinkFromUrl(it.value());
    if (!profile) {
      continue;
    }
    const QString name = artistNames.value(it.key(), it.key());
    QString imagePath = spotifyArtistThumbnailPath(name);
    if (!QFileInfo::exists(imagePath)) {
      imagePath = spotifyArtistImagePath(name);
    }
    spotifyArtists.append(SpotifyArtistSetting{profile->spotifyId, name, profile->url, imagePath,
                                               songsByArtist.value(it.key())});
  }
  dlg.setSpotifyArtists(std::move(spotifyArtists), m_followedSpotifyArtistIds,
                        m_spotifyFollowStatusLoaded);
  connect(&dlg, &SettingsDialog::spotifyArtistFollowChangeRequested, this,
          [this, &dlg](const QString &artistName, const QString &spotifyUrl, bool following) {
            setSpotifyArtistFollowing(artistName, spotifyUrl, following, &dlg);
          });
  connect(&dlg, &SettingsDialog::spotifyPreviewStarted, this, &MainWindow::stopPlayback);
  connect(&dlg, &SettingsDialog::autoIndexSpotifyArtistsRequested, this, [this]() {
    m_attemptedAutoIndexKeys.clear();
    reindexAllSpotifyArtists(false);
  });
  connect(&dlg, &SettingsDialog::reindexSpotifyArtistsRequested, this,
          [this]() { reindexAllSpotifyArtists(true); });
  connect(&dlg, &SettingsDialog::configSaved, this, [this]() {
    m_proxyModel->setHiddenFolders(m_config.hiddenFolders);
    m_playlistMgr->setStorageDirectory(m_config.playlistsDirectory);
    m_playlistMgr->setExportDirectory(m_config.playlistExportDirectory);
    m_playlistMgr->setExportRelative(m_config.playlistExportRelative);
    m_playlistMgr->scanPlaylists();
    if (m_columnPersistence) {
      m_columnPersistence->refreshFlexColumn();
    }
    scanMusicLibrary();
    syncPlaylistsWithM3u8(true);
  });
  if (!m_spotifyFollowStatusLoaded) {
    refreshSpotifyFollowedArtists();
  }
  dlg.exec();
  m_spotifySettingsDialog = nullptr;
}

QList<TrackItem> MainWindow::selectedTracks(const QModelIndex &clicked) const {
  QModelIndexList rows;
  if (auto *selection = m_trackTable->selectionModel()) {
    rows = selection->selectedRows();
  }

  bool clickedSelected = false;
  for (const QModelIndex &row : rows) {
    if (row.row() == clicked.row()) {
      clickedSelected = true;
      break;
    }
  }
  if (!clickedSelected) {
    rows.clear();
    rows.append(clicked);
  }

  QList<TrackItem> items;
  items.reserve(rows.size());
  for (const QModelIndex &row : rows) {
    const QModelIndex source = m_proxyModel->mapToSource(row);
    if (const TrackItem *item = m_libraryModel->trackAt(source.row())) {
      items.append(*item);
    }
  }
  return items;
}


