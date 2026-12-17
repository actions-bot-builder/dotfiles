#include "mainwindow.h"
using CommonUi::AudioEngine;
using CommonUi::PlaybackState;
using CommonUi::RepeatMode;
using CommonUi::StartMode;


#include "mainwindow_helpers.h"

#include "../audio/audio_edit_manager.h"
#include "../metadata/tag_reader.h"

#include <common-qt/icons.h>
#include <common-qt/prelude.h>

#include <algorithm>
#include <QDBusConnection>
#include <QFileInfo>
#include <QHeaderView>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QRunnable>
#include <QUrl>

#include "play_history_popover.h"

namespace {

QString plasmoidArtworkCacheKey(const QString &filePath) {
  const QFileInfo info(filePath);
  return filePath + QLatin1Char('\n') +
         QString::number(info.lastModified().toMSecsSinceEpoch());
}

} // namespace

void MainWindow::playRow(int row) {
  if (m_proxyModel && row >= 0 && row < m_proxyModel->rowCount()) {
    onPlayTrack(m_proxyModel->index(row, 0));
  }
}

void MainWindow::playTrackByPath(const QString &filePath) {
  if (filePath.isEmpty()) {
    return;
  }
  const int row = currentViewRowForFile(filePath);
  if (row >= 0) {
    onPlayTrack(m_proxyModel->index(row, 0));
    return;
  }
  for (const TrackItem &track : m_libraryModel->tracks()) {
    if (track.filePath == filePath || track.canonicalPath == filePath) {
      playTrackItem(track);
      break;
    }
  }
}

QString MainWindow::plasmoidTracksJson(const QString &playlistName) const {
  // The app's proxy is the table's source of truth: it applies the current
  // view, filter, hidden-folder rules and persisted sort in exactly the same
  // order the user sees in the main window.
  QJsonArray rows;
  if (!m_proxyModel || playlistName != currentPlaylistName()) {
    return QString::fromUtf8(QJsonDocument(rows).toJson(QJsonDocument::Compact));
  }
  for (int i = 0; i < m_proxyModel->rowCount(); ++i) {
    const QModelIndex proxyIndex = m_proxyModel->index(i, TrackModel::ColTitle);
    const QModelIndex sourceIndex = m_proxyModel->mapToSource(proxyIndex);
    const TrackItem *track = m_libraryModel ? m_libraryModel->trackAt(sourceIndex.row()) : nullptr;
    if (!track) continue;
    QJsonObject row;
    row[QStringLiteral("r")] = i;
    row[QStringLiteral("t")] = track->displayTitle();
    row[QStringLiteral("a")] = track->artist;
    row[QStringLiteral("b")] = track->album;
    row[QStringLiteral("dt")] = TrackItem::formatDate(track->lastModifiedTime);
    row[QStringLiteral("mt")] = static_cast<double>(track->lastModifiedTime);
    row[QStringLiteral("d")] = TrackItem::formatDuration(track->durationMs);
    row[QStringLiteral("ms")] = static_cast<double>(track->durationMs);
    row[QStringLiteral("p")] = track->filePath;
    const QString artUrl = m_plasmoidTrackArtwork.value(plasmoidArtworkCacheKey(track->filePath));
    if (!artUrl.isEmpty()) row[QStringLiteral("art")] = artUrl;

    QJsonArray links;
    for (const QString &author : spotifyArtistNames(track->artist)) {
      const QString url = m_artistLinks.urls.value(spotifyArtistKey(author));
      if (url.isEmpty()) continue;
      QJsonObject link;
      link[QStringLiteral("n")] = author;
      link[QStringLiteral("u")] = url;
      const QString thumbnailPath = spotifyArtistThumbnailPath(author);
      if (QFileInfo::exists(thumbnailPath)) {
        link[QStringLiteral("i")] = QUrl::fromLocalFile(thumbnailPath).toString();
      }
      links.append(link);
    }
    row[QStringLiteral("l")] = links;
    rows.append(row);
  }
  return QString::fromUtf8(QJsonDocument(rows).toJson(QJsonDocument::Compact));
}

void MainWindow::requestPlasmoidArtwork(const QString &filePath) {
  if (filePath.trimmed().isEmpty()) return;

  const QString cacheKey = plasmoidArtworkCacheKey(filePath);
  const QString cachedUrl = m_plasmoidTrackArtwork.value(cacheKey);
  if (!cachedUrl.isEmpty() || m_plasmoidArtworkResolved.contains(cacheKey)) {
    emit plasmoidArtworkReady(filePath, cachedUrl);
    return;
  }
  if (m_plasmoidArtworkInFlight.contains(cacheKey)) return;

  m_plasmoidArtworkInFlight.insert(cacheKey);
  m_plasmoidArtworkPool.start(QRunnable::create([this, filePath, cacheKey]() {
    const QString artworkPath = mprisArtworkPath(filePath);
    const QString artworkUrl = artworkPath.isEmpty()
                                   ? QString()
                                   : QUrl::fromLocalFile(artworkPath).toString();
    QMetaObject::invokeMethod(
        this,
        [this, filePath, cacheKey, artworkUrl]() {
          m_plasmoidArtworkInFlight.remove(cacheKey);
          m_plasmoidArtworkResolved.insert(cacheKey);
          m_plasmoidTrackArtwork.insert(cacheKey, artworkUrl);
          emit plasmoidArtworkReady(filePath, artworkUrl);
          if (m_plasmoidTracksTimer) m_plasmoidTracksTimer->start();
        },
        Qt::QueuedConnection);
  }));
}

void MainWindow::playTrackFromPlasmoid(const QString &playlistName, int row,
                                       const QString &filePath) {
  Q_UNUSED(row);
  if (!m_proxyModel || playlistName != currentPlaylistName() || filePath.isEmpty()) return;
  const int viewRow = currentViewRowForFile(filePath);
  if (viewRow >= 0) onPlayTrack(m_proxyModel->index(viewRow, 0));
}

void MainWindow::setPlasmoidLibrarySort(int column, int order) {
  if (!m_trackTable || !m_proxyModel || currentPlaylistName().size() > 0) return;
  if (order != static_cast<int>(Qt::AscendingOrder) &&
      order != static_cast<int>(Qt::DescendingOrder)) return;
  m_trackTable->horizontalHeader()->setSortIndicator(column, static_cast<Qt::SortOrder>(order));
}

void MainWindow::setPlasmoidSearchQuery(const QString &query) {
  if (m_searchEdit && m_searchEdit->text() != query) {
    m_searchEdit->setText(query);
  }
}

void MainWindow::seekMs(qint64 positionMs) {
  if (m_audio) {
    m_audio->seek(positionMs);
    exportPlasmoidStatus();
  }
}

void MainWindow::seekRelative(qint64 deltaMs) {
  if (m_audio) {
    const qint64 target = qMax<qint64>(0, m_audio->positionMs() + deltaMs);
    m_audio->seek(target);
    exportPlasmoidStatus();
  }
}

void MainWindow::toggleLoopAt(qint64 positionMs) {
  if (!m_audio || m_audio->durationMs() <= 0) {
    return;
  }
  const qint64 target = std::clamp<qint64>(positionMs, 0, m_audio->durationMs());
  m_audio->toggleLoopAt(target);
  exportPlasmoidStatus();
}

void MainWindow::toggleShuffle() {
  if (m_audio) {
    m_audio->setShuffleEnabled(!m_audio->shuffleEnabled());
    exportPlasmoidStatus();
  }
}

void MainWindow::cycleRepeatMode() {
  if (!m_audio) {
    return;
  }
  RepeatMode mode = m_audio->repeatMode();
  if (mode == RepeatMode::Off) {
    m_audio->setRepeatMode(RepeatMode::All);
  } else if (mode == RepeatMode::All) {
    m_audio->setRepeatMode(RepeatMode::One);
  } else {
    m_audio->setRepeatMode(RepeatMode::Off);
  }
  exportPlasmoidStatus();
}

QString MainWindow::plasmoidStatusJson() {
  if (!m_audio) {
    return QStringLiteral("{}");
  }

  QJsonObject obj;
  obj[QStringLiteral("active")] = true;
  obj[QStringLiteral("playbackState")] = CommonUi::mprisPlaybackStatus(m_audio->state());
  obj[QStringLiteral("positionMs")] = static_cast<double>(m_audio->positionMs());
  obj[QStringLiteral("durationMs")] = static_cast<double>(m_audio->durationMs());

  const TrackItem current = nowPlayingTrack();
  obj[QStringLiteral("title")] = current.displayTitle();
  obj[QStringLiteral("artist")] = current.artist;
  obj[QStringLiteral("album")] = current.album;
  obj[QStringLiteral("filePath")] = current.filePath;
  // Artwork extraction can scan the file; only do it when the current track
  // changes, not on every 100 ms status frame.
  if (current.filePath != m_plasmoidArtworkFile) {
    m_plasmoidArtworkFile = current.filePath;
    const QString artFile = mprisArtworkPath(current.filePath);
    m_plasmoidArtworkUrl = artFile.isEmpty() ? QString()
                                             : QUrl::fromLocalFile(artFile).toString();
  }
  if (!m_plasmoidArtworkUrl.isEmpty()) {
    obj[QStringLiteral("artUrl")] = m_plasmoidArtworkUrl;
  }
  obj[QStringLiteral("playlistName")] =
      m_playbackOrigin == PlaybackOrigin::Playlist ? m_playbackOriginPlaylist : QString();
  obj[QStringLiteral("viewPlaylistName")] = currentPlaylistName();
  obj[QStringLiteral("sortColumn")] =
      currentPlaylistName().isEmpty() && m_trackTable
          ? m_trackTable->horizontalHeader()->sortIndicatorSection()
          : -1;
  obj[QStringLiteral("sortOrder")] = m_trackTable
      ? static_cast<int>(m_trackTable->horizontalHeader()->sortIndicatorOrder())
      : static_cast<int>(Qt::AscendingOrder);
  obj[QStringLiteral("searchQuery")] = m_searchEdit ? m_searchEdit->text() : QString();
  obj[QStringLiteral("windowMinimized")] = isMinimized();
  obj[QStringLiteral("volume")] = m_audio->volume();
  obj[QStringLiteral("repeatMode")] = static_cast<int>(m_audio->repeatMode());
  obj[QStringLiteral("shuffleEnabled")] = m_audio->shuffleEnabled();
  obj[QStringLiteral("loopAMs")] = static_cast<double>(m_audio->loopAMs());
  obj[QStringLiteral("loopBMs")] = static_cast<double>(m_audio->loopBMs());

  QJsonArray playlists;
  if (m_playlistMgr) {
    const QList<PlaylistData> stored = m_playlistMgr->playlists();
    for (const PlaylistData &playlist : stored) {
      playlists.append(playlist.name);
    }
  }
  obj[QStringLiteral("playlists")] = playlists;
  // currentPlayingRow is intentionally omitted: resolving it scans the whole
  // proxy model, and the widgets highlight by filePath instead.

  return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

void MainWindow::exportPlasmoidStatus() {
  emit plasmoidStatusChanged(plasmoidStatusJson());
}

void MainWindow::publishPlasmoidTracks() {
  emit plasmoidTracksChanged(plasmoidTracksJson(currentPlaylistName()));
}

void MainWindow::restorePlaybackSession(qint64 savedLoopA, qint64 savedLoopB) {
  if (m_machineConfig.lastPlayedFilePath.isEmpty() ||
      !QFile::exists(m_machineConfig.lastPlayedFilePath)) {
    applyRestoredLoop(savedLoopA, savedLoopB);
    return;
  }

  const QString lastFile = m_machineConfig.lastPlayedFilePath;
  const qint64 savedPositionMs = m_machineConfig.lastPlayedPositionMs;
  m_libraryModel->setPlayingFilePath(lastFile);

  clearRenderedEffectsTemp();
  QString actualPath = AudioEditManager::instance()->getActiveFilePath(lastFile);
  m_audio->loadFileWithTemp(lastFile, actualPath, StartMode::Paused);
  onTrackLoadedForEffects(lastFile);

  applyRestoredLoop(savedLoopA, savedLoopB);

  if (savedPositionMs > 0 || (savedLoopA >= 0 && savedLoopB > savedLoopA)) {
    const qint64 targetPosMs = std::max<qint64>(0, savedPositionMs);
    m_audio->seek(targetPosMs);
    m_machineConfig.lastPlayedPositionMs = targetPosMs;
  }

  m_waveSeekBar->setAudioFile(actualPath);
  updateCoverArt(lastFile);

  TrackItem dummy;
  TagReader::readMetadata(lastFile, dummy);
  setNowPlayingTrack(dummy);

  if (!m_machineConfig.lastPlaylistName.isEmpty() &&
      m_proxyModel->viewMode() == LibraryFilterProxy::PlaylistView) {
    m_playbackOrigin = PlaybackOrigin::Playlist;
    m_playbackOriginPlaylist = m_machineConfig.lastPlaylistName;
  } else {
    m_playbackOrigin = PlaybackOrigin::Library;
    m_playbackOriginPlaylist.clear();
  }

  updatePlayQueueFromView();

  updateMprisTrack(dummy);
  exportPlasmoidStatus();
}

void MainWindow::selectPlaylist(const QString &name) {
  if (name.isEmpty()) {
    return;
  }
  QAbstractItemModel *model = m_playlistView ? m_playlistView->model() : nullptr;
  for (int row = 0; model && row < model->rowCount(); ++row) {
    const QModelIndex index = model->index(row, 0);
    if (index.data(Qt::DisplayRole).toString() == name) {
      m_playlistView->setCurrentIndex(index);
      if (m_playlistView->selectionModel()) {
        m_playlistView->selectionModel()->select(index, QItemSelectionModel::ClearAndSelect);
      }
      onPlaylistSelectionChanged();
      return;
    }
  }
}

QString MainWindow::currentPlaylistName() const {
  if (m_proxyModel && m_proxyModel->viewMode() == LibraryFilterProxy::PlaylistView &&
      m_playlistView) {
    return m_playlistView->currentIndex().data(Qt::DisplayRole).toString();
  }
  return {};
}

void MainWindow::applyRestoredLoop(qint64 savedLoopA, qint64 savedLoopB) {
  if (savedLoopA < 0) {
    return;
  }
  m_audio->setLoopA(savedLoopA);
  if (savedLoopB > savedLoopA) {
    m_audio->setLoopB(savedLoopB);
  }
}

void MainWindow::restorePlaylistView() {
  if (!m_machineConfig.lastPlaylistName.isEmpty()) {
    selectPlaylist(m_machineConfig.lastPlaylistName);
  }
}

void MainWindow::updatePlayQueueFromView(int currentRow) {
  m_activePlayQueue.clear();
  m_activeQueueIndex = -1;
  const QString curFile = m_audio ? m_audio->currentFilePath() : QString();
  for (int r = 0; r < m_proxyModel->rowCount(); ++r) {
    const QModelIndex s = m_proxyModel->mapToSource(m_proxyModel->index(r, 0));
    if (const TrackItem *ti = m_libraryModel->trackAt(s.row())) {
      m_activePlayQueue.append(*ti);
      if (currentRow >= 0) {
        if (r == currentRow) {
          m_activeQueueIndex = r;
        }
      } else if (m_activeQueueIndex == -1 && !curFile.isEmpty() &&
                 (ti->filePath == curFile || ti->canonicalPath == curFile)) {
        m_activeQueueIndex = r;
      }
    }
  }
  if (m_audio && m_audio->shuffleEnabled()) {
    rebuildShuffleOrder(m_activeQueueIndex);
  }
}

void MainWindow::rebuildShuffleOrder(int currentIndex) {
  m_shuffleOrder.clear();
  m_shufflePosition = -1;
  if (!m_audio || !m_audio->shuffleEnabled() || m_activePlayQueue.isEmpty()) {
    return;
  }

  for (int i = 0; i < m_activePlayQueue.size(); ++i) {
    if (!m_activePlayQueue.at(i).isTrashed) {
      m_shuffleOrder.append(i);
    }
  }
  std::shuffle(m_shuffleOrder.begin(), m_shuffleOrder.end(), m_shuffleRng);

  const int currentPosition = m_shuffleOrder.indexOf(currentIndex);
  if (currentPosition > 0) {
    std::swap(m_shuffleOrder[0], m_shuffleOrder[currentPosition]);
  }
  if (currentPosition >= 0) {
    m_shufflePosition = 0;
  }
}

int MainWindow::nextShuffledIndex() {
  if (!m_audio || !m_audio->shuffleEnabled() || m_activePlayQueue.isEmpty()) {
    return -1;
  }
  if (m_shuffleOrder.isEmpty()) {
    rebuildShuffleOrder(m_activeQueueIndex);
  }
  if (m_shuffleOrder.isEmpty()) {
    return -1;
  }
  if (m_shuffleOrder.size() == 1) {
    return m_audio->repeatMode() == RepeatMode::Off ? -1 : m_shuffleOrder.first();
  }
  if (m_shufflePosition >= 0 && m_shufflePosition < m_shuffleOrder.size() &&
      m_shuffleOrder.at(m_shufflePosition) != m_activeQueueIndex) {
    rebuildShuffleOrder(m_activeQueueIndex);
  }
  if (m_shufflePosition < 0) {
    const int currentPosition = m_shuffleOrder.indexOf(m_activeQueueIndex);
    m_shufflePosition = currentPosition >= 0 ? currentPosition : -1;
  }

  for (int attempt = 0; attempt < m_shuffleOrder.size(); ++attempt) {
    ++m_shufflePosition;
    if (m_shufflePosition >= m_shuffleOrder.size()) {
      if (m_audio->repeatMode() == RepeatMode::Off) {
        return -1;
      }
      rebuildShuffleOrder(m_activeQueueIndex);
      m_shufflePosition = 0;
      continue;
    }
    const int index = m_shuffleOrder.at(m_shufflePosition);
    if (index >= 0 && index < m_activePlayQueue.size() && !m_activePlayQueue.at(index).isTrashed) {
      return index;
    }
  }
  return -1;
}

int MainWindow::previousShuffledIndex() {
  if (!m_audio || !m_audio->shuffleEnabled() || m_activePlayQueue.isEmpty()) {
    return -1;
  }
  if (m_shuffleOrder.isEmpty()) {
    rebuildShuffleOrder(m_activeQueueIndex);
  }
  if (m_shuffleOrder.isEmpty()) {
    return -1;
  }
  if (m_shuffleOrder.size() == 1) {
    return m_shuffleOrder.first();
  }
  if (m_shufflePosition >= 0 && m_shufflePosition < m_shuffleOrder.size() &&
      m_shuffleOrder.at(m_shufflePosition) != m_activeQueueIndex) {
    rebuildShuffleOrder(m_activeQueueIndex);
  }
  if (m_shufflePosition < 0) {
    const int currentPosition = m_shuffleOrder.indexOf(m_activeQueueIndex);
    m_shufflePosition = currentPosition >= 0 ? currentPosition : m_shuffleOrder.size();
  }

  for (int attempt = 0; attempt < m_shuffleOrder.size(); ++attempt) {
    --m_shufflePosition;
    if (m_shufflePosition < 0) {
      m_shufflePosition = m_shuffleOrder.size() - 1;
    }
    const int index = m_shuffleOrder.at(m_shufflePosition);
    if (index >= 0 && index < m_activePlayQueue.size() && !m_activePlayQueue.at(index).isTrashed) {
      return index;
    }
  }
  return -1;
}

void MainWindow::ensurePlayQueueInitialized() {
  if (!m_activePlayQueue.isEmpty()) {
    return;
  }
  updatePlayQueueFromView();
}

void MainWindow::onPlayTrack(const QModelIndex &index) {
  if (!index.isValid()) {
    return;
  }
  const QModelIndex src = m_proxyModel->mapToSource(index);
  const TrackItem *item = m_libraryModel->trackAt(src.row());
  if (!item || item->isTrashed) {
    return;
  }
  if (m_libraryModel->isPendingTrashRow(src.row())) {
    return;
  }

  if (m_proxyModel->viewMode() == LibraryFilterProxy::PlaylistView) {
    m_playbackOrigin = PlaybackOrigin::Playlist;
    m_playbackOriginPlaylist = m_playlistView->currentIndex().data(Qt::DisplayRole).toString();
    if (m_playbackOriginPlaylist.isEmpty()) {
      m_playbackOriginPlaylist = m_machineConfig.lastPlaylistName;
    }
  } else if (m_proxyModel->viewMode() == LibraryFilterProxy::TransientView) {
    m_playbackOrigin = PlaybackOrigin::Transient;
    m_playbackOriginPlaylist.clear();
  } else {
    m_playbackOrigin = PlaybackOrigin::Library;
    m_playbackOriginPlaylist.clear();
  }

  updatePlayQueueFromView(index.row());
  playTrackItem(*item);
}

void MainWindow::onTrackFinished() {
  if (m_audio->repeatMode() == RepeatMode::One) {
    m_audio->seek(0);
    m_audio->play();
    return;
  }

  onNextClicked();
}

void MainWindow::onPositionChanged(qint64 posMs) {
  const qint64 dur = m_audio->durationMs();
  m_waveSeekBar->setDuration(dur);
  m_waveSeekBar->setPosition(posMs);
  if (m_mpris) {
    m_mpris->setPositionUs(static_cast<qlonglong>(posMs) * 1000);
  }
  const QString timeText = QStringLiteral("%1 / %2").arg(TrackItem::formatDuration(posMs),
                                                         TrackItem::formatDuration(dur));
  if (m_timeLabel->text() != timeText) {
    m_timeLabel->setText(timeText);
  }
  if (!m_restoringSession) {
    m_machineConfig.lastPlayedPositionMs = posMs;
  }

  if (m_audio->state() == PlaybackState::Playing) {
    if (m_lastPosSampleMs > 0 && posMs >= m_lastPosSampleMs) {
      m_accumulatedListenMs += (posMs - m_lastPosSampleMs);
    }
    m_lastPosSampleMs = posMs;

    if (!m_scrobbledCurrent && dur > 30000 && m_scrobbler && m_scrobbler->isEnabled()) {
      const qint64 scrobbleThresholdMs = std::min<qint64>(dur / 2, 240000);
      if (m_accumulatedListenMs >= scrobbleThresholdMs && m_activeQueueIndex >= 0 &&
          m_activeQueueIndex < m_activePlayQueue.size()) {
        m_scrobbledCurrent = true;
        m_scrobbler->scrobble(m_activePlayQueue[m_activeQueueIndex], m_trackStartedEpochSec);
      }
    }
  } else {
    m_lastPosSampleMs = 0;
  }
}

void MainWindow::onDurationChanged(qint64 durMs) {
  m_waveSeekBar->setDuration(durMs);
  if (durMs > 0 && !m_audio->currentFilePath().isEmpty() && !m_playingRenderedEffectsTemp) {
    updateTrackDuration(m_audio->currentFilePath(), durMs);
  }
  updateTimeLabelWidth(durMs);
  onPositionChanged(m_audio->positionMs());
  exportPlasmoidStatus();
}

void MainWindow::onPlaybackStateChanged(PlaybackState state) {
  updatePlayPauseButton();
  if (m_mpris) {
    m_mpris->setPlaybackStatus(state);
  }
  if (state == PlaybackState::Playing) {
    if (m_positionCheckpointTimer && !m_positionCheckpointTimer->isActive()) {
      m_positionCheckpointTimer->start();
    }
  } else {
    if (m_positionCheckpointTimer) {
      m_positionCheckpointTimer->stop();
    }
  }
  if (!m_restoringSession) {
    saveMachineConfig();
  }
  exportPlasmoidStatus();
}

void MainWindow::updatePlayPauseButton() {
  if (m_audio->state() == PlaybackState::Playing) {
    m_playPauseBtn->setIcon(CommonUi::Icons::themeIcon({QStringLiteral("media-playback-pause")},
                                                       QStyle::SP_MediaPause));
    CommonUi::setStyleVariant(m_playPauseBtn, CommonUi::StyleVariant::Danger);
  } else {
    m_playPauseBtn->setIcon(CommonUi::Icons::play());
    CommonUi::setStyleVariant(m_playPauseBtn, CommonUi::StyleVariant::Success);
  }
}

void MainWindow::onPlayPauseClicked() {
  if (m_audio->state() != PlaybackState::Playing) {
    if (m_audio->currentFilePath().isEmpty() && m_proxyModel->rowCount() > 0) {
      int row = 0;
      if (m_trackTable && m_trackTable->currentIndex().isValid()) {
        row = m_trackTable->currentIndex().row();
      }
      onPlayTrack(m_proxyModel->index(row, 0));
      return;
    }
  }
  m_audio->togglePause();
}

void MainWindow::togglePlayPause() { onPlayPauseClicked(); }

void MainWindow::stopPlayback() {
  if (m_audio) {
    m_audio->stop();
  }
}

void MainWindow::onNextClicked() {
  ensurePlayQueueInitialized();
  if (m_activePlayQueue.isEmpty()) {
    return;
  }

  int nextIdx = -1;
  if (m_audio->shuffleEnabled()) {
    nextIdx = nextShuffledIndex();
    if (nextIdx < 0) {
      m_audio->stop();
      return;
    }
  } else {
    nextIdx = m_activeQueueIndex + 1;
    while (nextIdx < m_activePlayQueue.size() && m_activePlayQueue[nextIdx].isTrashed) {
      ++nextIdx;
    }

    if (nextIdx >= m_activePlayQueue.size()) {
      if (m_audio->repeatMode() == RepeatMode::All || m_audio->repeatMode() == RepeatMode::One) {
        nextIdx = 0;
        while (nextIdx < m_activePlayQueue.size() && m_activePlayQueue[nextIdx].isTrashed) {
          ++nextIdx;
        }
        if (nextIdx >= m_activePlayQueue.size()) {
          m_audio->stop();
          return;
        }
      } else {
        m_audio->stop();
        return;
      }
    }
  }

  m_activeQueueIndex = nextIdx;
  const TrackItem &nextTrack = m_activePlayQueue[nextIdx];
  m_libraryModel->setPlayingFilePath(nextTrack.filePath);
  m_trackTable->viewport()->update();

  clearRenderedEffectsTemp();
  QString actualPath = AudioEditManager::instance()->getActiveFilePath(nextTrack.filePath);
  m_audio->loadFileWithTemp(nextTrack.filePath, actualPath);
  m_waveSeekBar->setAudioFile(actualPath);
  onTrackLoadedForEffects(nextTrack.filePath);
  setNowPlayingTrack(nextTrack);
  updateCoverArt(nextTrack.filePath);
  recordPlayHistory(nextTrack);

  m_machineConfig.lastPlayedFilePath = nextTrack.filePath;
  m_machineConfig.lastPlayedPositionMs = 0;
  if (!m_restoringSession) {
    saveMachineConfig();
  }

  m_trackStartedEpochSec = QDateTime::currentSecsSinceEpoch();
  m_accumulatedListenMs = 0;
  m_lastPosSampleMs = 0;
  m_scrobbledCurrent = false;

  if (m_scrobbler && m_scrobbler->isEnabled()) {
    m_scrobbler->updateNowPlaying(nextTrack);
  }

  updateMprisTrack(nextTrack);
  exportPlasmoidStatus();
}

void MainWindow::onPrevClicked() {
  ensurePlayQueueInitialized();
  if (m_activePlayQueue.isEmpty()) {
    m_audio->seek(0);
    return;
  }
  if (m_audio->repeatMode() != RepeatMode::One && m_audio->positionMs() > 3000) {
    m_audio->seek(0);
    return;
  }
  int prevIdx = -1;
  if (m_audio->shuffleEnabled()) {
    prevIdx = previousShuffledIndex();
    if (prevIdx < 0) {
      m_audio->seek(0);
      return;
    }
  } else {
    prevIdx = m_activeQueueIndex - 1;
    while (prevIdx >= 0 && m_activePlayQueue[prevIdx].isTrashed) {
      --prevIdx;
    }
    if (prevIdx < 0) {
      prevIdx = m_activePlayQueue.size() - 1;
      while (prevIdx >= 0 && m_activePlayQueue[prevIdx].isTrashed) {
        --prevIdx;
      }
      if (prevIdx < 0) {
        m_audio->seek(0);
        return;
      }
    }
  }
  m_activeQueueIndex = prevIdx;
  const TrackItem &prevTrack = m_activePlayQueue[prevIdx];
  m_libraryModel->setPlayingFilePath(prevTrack.filePath);
  m_trackTable->viewport()->update();

  clearRenderedEffectsTemp();
  QString actualPath = AudioEditManager::instance()->getActiveFilePath(prevTrack.filePath);
  m_audio->loadFileWithTemp(prevTrack.filePath, actualPath);
  m_waveSeekBar->setAudioFile(actualPath);
  onTrackLoadedForEffects(prevTrack.filePath);
  setNowPlayingTrack(prevTrack);
  updateCoverArt(prevTrack.filePath);
  recordPlayHistory(prevTrack);

  m_machineConfig.lastPlayedFilePath = prevTrack.filePath;
  m_machineConfig.lastPlayedPositionMs = 0;
  if (!m_restoringSession) {
    saveMachineConfig();
  }

  m_trackStartedEpochSec = QDateTime::currentSecsSinceEpoch();
  m_accumulatedListenMs = 0;
  m_lastPosSampleMs = 0;
  m_scrobbledCurrent = false;

  if (m_scrobbler && m_scrobbler->isEnabled()) {
    m_scrobbler->updateNowPlaying(prevTrack);
  }

  updateMprisTrack(prevTrack);
  exportPlasmoidStatus();
}

void MainWindow::updateVolumeButtonIcon() {
  if (!m_volumeBtn)
    return;
  const int vol = m_audio->volume();
  if (vol == 0) {
    m_volumeBtn->setIcon(CommonUi::Icons::themeIcon({QStringLiteral("audio-volume-muted")},
                                                    QStyle::SP_MediaVolumeMuted));
  } else if (vol < 35) {
    m_volumeBtn->setIcon(
        CommonUi::Icons::themeIcon({QStringLiteral("audio-volume-low")}, QStyle::SP_MediaVolume));
  } else if (vol < 70) {
    m_volumeBtn->setIcon(CommonUi::Icons::themeIcon({QStringLiteral("audio-volume-medium")},
                                                    QStyle::SP_MediaVolume));
  } else {
    m_volumeBtn->setIcon(
        CommonUi::Icons::themeIcon({QStringLiteral("audio-volume-high")}, QStyle::SP_MediaVolume));
  }
}

void MainWindow::onVolumeClicked() {
  auto *popover = new VolumePopover(this);
  popover->setVolume(m_audio->volume());
  connect(popover, &VolumePopover::volumeChanged, m_audio, &AudioEngine::setVolume);

  const QPoint globalPos =
      m_volumeBtn->mapToGlobal(QPoint(m_volumeBtn->width() / 2 - 90, m_volumeBtn->height() + 4));
  popover->showAt(globalPos);
}

void MainWindow::onHistoryClicked() {
  auto *popover = new PlayHistoryPopover(m_playHistory.entries(), this);
  connect(popover, &PlayHistoryPopover::entryActivated, this, &MainWindow::playHistoryEntry);

  const QPoint globalPos = m_historyBtn->mapToGlobal(
      QPoint(m_historyBtn->width() / 2 - popover->width() / 2, m_historyBtn->height() + 4));
  popover->showAt(globalPos);
}

void MainWindow::playHistoryEntry(int index) {
  const PlayHistoryEntry *entry = m_playHistory.at(index);
  if (!entry) {
    return;
  }
  const TrackItem track = entry->track;
  const QString playlistName = entry->playlistName;

  if (!playlistName.isEmpty() && m_playlistMgr->getPlaylist(playlistName)) {
    if (m_proxyModel->viewMode() != LibraryFilterProxy::PlaylistView ||
        currentPlaylistName() != playlistName) {
      selectPlaylist(playlistName);
    }
  } else if (m_proxyModel->viewMode() != LibraryFilterProxy::LibraryView) {
    onLibraryViewRequested();
  }

  int row = currentViewRowForFile(track.filePath);
  if (row < 0 && m_searchEdit && !m_searchEdit->text().isEmpty()) {
    m_searchEdit->clear();
    row = currentViewRowForFile(track.filePath);
  }

  if (row >= 0) {
    const QModelIndex target = m_proxyModel->index(row, 0);
    m_trackTable->setCurrentIndex(target);
    m_trackTable->selectRow(row);
    if (isVisible()) {
      m_trackTable->scrollTo(target, QAbstractItemView::PositionAtCenter);
      m_trackTable->setFocus();
    }
    onPlayTrack(target);
    return;
  }

  m_playbackOrigin =
      playlistName.isEmpty() ? PlaybackOrigin::Library : PlaybackOrigin::Playlist;
  m_playbackOriginPlaylist = playlistName;
  playTrackItem(track);
}
