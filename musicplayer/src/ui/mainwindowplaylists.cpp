#include "mainwindow.h"

#include "../models/library_scan.h"
#include "../playlist/m3u_sync.h"
#include "playlist_merge_dialog.h"

#include <common-qt/core.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>

namespace {

/// Identifies one divergence between a shared M3U8 and its internal XSPF. The
/// two content hashes change as soon as either file does, so a suppressed key
/// can never stand for a newer question.
QString syncConflictKey(const PlaylistSyncChange &change) {
  return change.playlistName + QLatin1Char('|') + change.externalDigest + QLatin1Char('|') +
         change.internalDigest;
}

} // namespace

void MainWindow::scanMusicLibrary() {
  const QList<TrackItem> tracks =
      scanAudioFolders(m_config.musicFolders + m_config.hiddenFolders, m_config.ignoredFolders);

  m_cachedLibraryTracks = tracks;

  if (m_proxyModel->viewMode() == LibraryFilterProxy::LibraryView) {
    m_libraryModel->setTracks(tracks);
    m_libraryModel->updateHiddenFolderFlags(m_config.hiddenFolders);
    m_libraryModel->updatePlaylistMembership(m_playlistMgr->allReferencedTrackPaths());
  }
  refreshPlaylistLibraryIndex();

  // Every tag the scan read has been copied into the model; the buffers behind
  // them are free but still resident. Hand those pages back instead of keeping
  // the scan's peak as the app's floor.
  CommonUi::releaseFreeHeap();
}

void MainWindow::refreshPlaylistLibraryIndex() {
  const QList<TrackItem> &tracks =
      m_cachedLibraryTracks.isEmpty() ? m_libraryModel->tracks() : m_cachedLibraryTracks;
  m_playlistMgr->setLibraryTracks(tracks);

  m_playlistMgr->resolveTracksInMemory();
}

void MainWindow::syncPlaylistsWithM3u8(bool interactive) {
  if (m_syncDialogOpen || m_m3u8SyncInFlight ||
      m_config.playlistExportDirectory.trimmed().isEmpty()) {
    return;
  }

  m_playlistMgr->setExportDirectory(m_config.playlistExportDirectory);
  m_playlistMgr->setExportRelative(m_config.playlistExportRelative);
  const QList<TrackItem> libraryTracks =
      m_cachedLibraryTracks.isEmpty() ? m_libraryModel->tracks() : m_cachedLibraryTracks;
  m_playlistMgr->setLibraryTracks(libraryTracks);
  const auto libraryIndex = m_playlistMgr->libraryIndex();

  // Hashing every playlist and its M3U8 twice is real disk I/O, so it runs on a
  // scratch manager in a worker thread; a device edit adopted there is picked up
  // by rescanning the storage directory when the scan reports back.
  struct SyncOutcome {
    QList<PlaylistSyncChange> conflicts;
    bool playlistsModified = false;
  };

  const QString storageDir = m_playlistMgr->storageDirectory();
  const QString exportDir = m_config.playlistExportDirectory;
  const bool exportRelative = m_config.playlistExportRelative;
  m_m3u8SyncInFlight = true;
  QPointer<MainWindow> self(this);
  CommonUi::AsyncTask<SyncOutcome>::run(
      this,
      [storageDir, exportDir, exportRelative, libraryIndex](const auto &) {
        SyncOutcome outcome;
        PlaylistManager scratch;
        scratch.setStorageDirectory(storageDir);
        scratch.setExportDirectory(exportDir);
        scratch.setExportRelative(exportRelative);
        scratch.setLibraryIndex(libraryIndex);
        scratch.scanPlaylists();
        QObject::connect(&scratch, &PlaylistManager::playlistsChanged,
                         [&outcome]() { outcome.playlistsModified = true; });
        outcome.conflicts = scratch.syncWithM3u8();
        return outcome;
      },
      [self, interactive](SyncOutcome outcome) {
        if (!self) {
          return;
        }
        self->m_m3u8SyncInFlight = false;
        if (outcome.playlistsModified) {
          self->m_playlistMgr->scanPlaylists();
          self->refreshPlaylistLibraryIndex();
        }
        self->handleM3u8Conflicts(outcome.conflicts, interactive);
      },
      [self](const QString &error) {
        if (!self) {
          return;
        }
        self->m_m3u8SyncInFlight = false;
        qWarning() << "musicplayer: playlist sync failed:" << error;
      });
}

void MainWindow::handleM3u8Conflicts(const QList<PlaylistSyncChange> &conflicts,
                                   bool interactive) {
  QList<PlaylistSyncChange> ask;
  for (const PlaylistSyncChange &change : conflicts) {
    if (!m_suppressedSyncConflicts.contains(syncConflictKey(change))) {
      ask.append(change);
    }
  }
  if (ask.isEmpty() || !interactive) {
    return;
  }

  QStringList playlistNames;
  for (const PlaylistSyncChange &change : ask) {
    playlistNames.append(change.playlistName);
  }

  m_syncDialogOpen = true;
  PlaylistMergeDialog dialog(ask, this);
  dialog.exec();
  const PlaylistMergeDialog::Outcome outcome = dialog.outcome();
  m_syncDialogOpen = false;

  if (outcome == PlaylistMergeDialog::Outcome::Cancel) {
    // Both sides stay exactly as they are -- the M3U8 has no history in Box, so
    // an Escape must not be able to overwrite either one.
    for (const PlaylistSyncChange &change : ask) {
      m_suppressedSyncConflicts.insert(syncConflictKey(change));
    }
    return;
  }

  if (outcome == PlaylistMergeDialog::Outcome::Apply) {
    m_playlistMgr->applyExternalChanges(dialog.selectedChanges());
  }
  // Write back only the playlists the user just answered for. Playlists that
  // were not part of this prompt are never touched, so a device edit that has
  // not been inspected yet cannot be overwritten by it.
  m_playlistMgr->exportPlaylistsM3u8(playlistNames);

  for (const PlaylistSyncChange &change : ask) {
    m_suppressedSyncConflicts.remove(syncConflictKey(change));
  }
}

void MainWindow::onSyncPlaylistsClicked() {
  if (m_config.playlistExportDirectory.trimmed().isEmpty()) {
    CommonUi::showInformation(this, "Sync Playlists",
                             "Set a device playlist export directory in Settings first.");
    return;
  }
  syncPlaylistsWithM3u8(true);
}
