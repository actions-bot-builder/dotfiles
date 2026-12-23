#include "playlist_manager.h"

#include "playlist_manager_internal.h"

#include "../playlist/m3u_sync.h"
#include "../playlist/xspf_handler.h"

#include <common-qt/json_store.h>
#include <common-qt/snapshot_undo_command.h>

#include <common-qt/prelude.h>
#include <QSaveFile>
#include <QUndoStack>




QList<TrackItem> PlaylistManager::parseM3uTracks(const QByteArray &content, const QString &baseDir,
                                                 const QList<TrackItem> &playlistTracks) const {
  QList<TrackItem> tracks;
  QTextStream in(content, QIODevice::ReadOnly);
  QString lastExtinf;

  while (!in.atEnd()) {
    const QString line = in.readLine().trimmed();
    if (line.isEmpty()) {
      continue;
    }
    if (line.startsWith(QLatin1String("#EXTINF:"))) {
      lastExtinf = line;
      continue;
    }
    if (line.startsWith(QLatin1Char('#'))) {
      continue;
    }

    TrackItem track = resolveExternalTrack(line, baseDir, playlistTracks);
    if ((track.title.isEmpty() || track.title == QFileInfo(track.filePath).completeBaseName()) &&
        lastExtinf.contains(QLatin1Char(','))) {
      const QString title = lastExtinf.section(QLatin1Char(','), 1).trimmed();
      if (!title.isEmpty()) {
        track.title = title;
      }
    }
    tracks.append(track);
    lastExtinf.clear();
  }
  return tracks;
}

QString PlaylistManager::m3uPathFor(const PlaylistData &pl) const {
  if (m_exportDir.isEmpty()) {
    return {};
  }
  return QDir(m_exportDir).filePath(sanitizeFilename(pl.name) + QStringLiteral(".m3u8"));
}

QString PlaylistManager::syncStatePath() const {
  return CommonUi::JsonStore::hostConfigPath(QStringLiteral("musicplayer"),
                                             QStringLiteral("playlist_sync.json"));
}

void PlaylistManager::loadSyncState() {
  m_syncStates.clear();
  const QJsonObject obj = CommonUi::JsonStore::read(syncStatePath());
  for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
    if (!it.value().isObject()) {
      continue;
    }
    const QJsonObject entry = it.value().toObject();
    SyncState state;
    state.m3uDigest = entry.value(QStringLiteral("m3u_sha1")).toString();
    state.xspfDigest = entry.value(QStringLiteral("xspf_sha1")).toString();
    // State written before the digest scheme held mtimes only. Without both
    // hashes there is no baseline, so the entry is dropped and that playlist
    // gets asked about once rather than guessed at.
    if (!state.m3uDigest.isEmpty() && !state.xspfDigest.isEmpty()) {
      m_syncStates.insert(it.key(), state);
    }
  }
}

void PlaylistManager::saveSyncState() const {
  QJsonObject obj;
  for (auto it = m_syncStates.constBegin(); it != m_syncStates.constEnd(); ++it) {
    QJsonObject entry;
    entry[QStringLiteral("m3u_sha1")] = it.value().m3uDigest;
    entry[QStringLiteral("xspf_sha1")] = it.value().xspfDigest;
    obj[it.key()] = entry;
  }
  CommonUi::JsonStore::write(syncStatePath(), obj);
}

void PlaylistManager::rememberSyncState(const QString &m3uPath, const QString &m3uDigest,
                                        const QString &xspfDigest) {
  const auto existing = m_syncStates.constFind(m3uPath);
  if (existing != m_syncStates.constEnd() && existing->m3uDigest == m3uDigest &&
      existing->xspfDigest == xspfDigest) {
    return;
  }
  SyncState state;
  state.m3uDigest = m3uDigest;
  state.xspfDigest = xspfDigest;
  m_syncStates.insert(m3uPath, state);
  saveSyncState();
}

bool PlaylistManager::exportPlaylistM3u8(const QString &playlistName) {
  const PlaylistData *found = getPlaylist(playlistName);
  if (!found || m_exportDir.isEmpty()) {
    return false;
  }
  // The shared copy is rebuilt from what this build could read.
  if (refuseWriteIfNewer(*found)) {
    return false;
  }

  const QString m3uPath = m3uPathFor(*found);
  if (m3uPath.isEmpty()) {
    return false;
  }
  QDir().mkpath(m_exportDir);

  const qint64 xspfMtime = QFileInfo(found->filePath).lastModified().toMSecsSinceEpoch();
  QString hostname = QSysInfo::machineHostName().trimmed();
  if (hostname.isEmpty()) {
    hostname = CommonUi::JsonStore::hostName();
  }

  const QByteArray content =
      M3uSync::m3u8Content(found->tracks, m_exportDir, m_exportRelative, xspfMtime, hostname);

  bool readable = false;
  const QByteArray onDisk = readFileBytes(m3uPath, readable);
  if (readable && onDisk != content) {
    // Box keeps no history of these files: the copy taken here is the only way
    // back once the shared copy is replaced.
    backUpFile(m3uPath);
  }

  if (!M3uSync::exportM3u8(m3uPath, found->tracks, m_exportDir, m_exportRelative, xspfMtime,
                           hostname)) {
    return false;
  }

  rememberSyncState(m3uPath, digestOfBytes(content), fileDigest(found->filePath));
  return true;
}

bool PlaylistManager::exportPlaylistsM3u8(const QStringList &playlistNames) {
  if (m_exportDir.isEmpty()) {
    return false;
  }
  bool ok = true;
  for (const QString &name : playlistNames) {
    ok = exportPlaylistM3u8(name) && ok;
  }
  return ok;
}

bool PlaylistManager::exportPlaylistM3u8(const QString &playlistName,
                                         const QString &destinationPath, const QString &baseDir,
                                         bool useRelative) {
  const PlaylistData *pl = getPlaylist(playlistName);
  if (!pl) {
    return false;
  }
  return M3uSync::exportM3u8(destinationPath, pl->tracks, baseDir, useRelative);
}

QList<PlaylistSyncChange> PlaylistManager::syncWithM3u8() {
  QList<PlaylistSyncChange> conflicts;
  if (m_exportDir.isEmpty()) {
    return conflicts;
  }
  QDir().mkpath(m_exportDir);
  loadSyncState();

  bool playlistsModified = false;

  for (PlaylistData &pl : m_playlists) {
    const QString m3uPath = m3uPathFor(pl);
    if (m3uPath.isEmpty()) {
      continue;
    }
    if (refuseWriteIfNewer(pl)) {
      continue;
    }

    const QString localDigest = fileDigest(pl.filePath);
    if (localDigest.isEmpty()) {
      // The authoritative file is gone or unreadable. Nothing can be concluded
      // about either side, so nothing is written.
      continue;
    }

    bool remoteReadable = false;
    const QByteArray remoteBytes = readFileBytes(m3uPath, remoteReadable);
    if (!remoteReadable) {
      if (QFileInfo::exists(m3uPath)) {
        // Locked, empty mid-download, or half written by Box: treating it as an
        // empty device playlist would delete the list from the inside out.
        continue;
      }
      // Never exported: there is no shared copy whose content could be lost.
      exportPlaylistM3u8(pl.name);
      continue;
    }

    const QString remoteDigest = digestOfBytes(remoteBytes);
    const QList<TrackItem> remoteTracks =
        parseM3uTracks(remoteBytes, QFileInfo(m3uPath).absolutePath(), pl.tracks);

    QList<TrackItem> added;
    QList<TrackItem> removed;
    diffTracks(pl.tracks, remoteTracks, added, removed);

    if (added.isEmpty() && removed.isEmpty()) {
      if (tracksInSameOrder(pl.tracks, remoteTracks)) {
        // The two lists agree. Only the baseline moves, so a header rewrite or a
        // Box touch is never mistaken for an edit.
        rememberSyncState(m3uPath, remoteDigest, localDigest);
        continue;
      }
      // The same songs in another order: a reorder. No track can be lost either way,
      // and the XSPF is authoritative, so its order is what has to reach the device.
      exportPlaylistM3u8(pl.name);
      continue;
    }

    const auto stateIt = m_syncStates.constFind(m3uPath);
    if (stateIt == m_syncStates.constEnd()) {
      // First sight of this pair, or the state file was reset: there is no
      // baseline to compare either hash against, so ask instead of picking.
      conflicts.append(makeConflict(pl.name, added, removed, remoteDigest, localDigest));
      continue;
    }

    const bool remoteChanged = remoteDigest != stateIt->m3uDigest;
    const bool localChanged = localDigest != stateIt->xspfDigest;

    if (remoteChanged && localChanged) {
      // Both sides moved: the usual outcome when a device edit lands while the
      // git-tracked playlist was edited or checked out to an older version.
      // Guessing here is what loses one side's tracks.
      conflicts.append(makeConflict(pl.name, added, removed, remoteDigest, localDigest));
      continue;
    }

    if (remoteChanged) {
      if (!adoptionKeepsMostTracks(pl.tracks, remoteTracks)) {
        conflicts.append(makeConflict(pl.name, added, removed, remoteDigest, localDigest));
        continue;
      }
      // Device edit alone, and it keeps the list: adopt it into the XSPF. The
      // M3U8 already holds exactly what was adopted, so it is not rewritten.
      const QList<TrackItem> previous = pl.tracks;
      pl.tracks = remoteTracks;
      if (!savePlaylist(pl)) {
        pl.tracks = previous;
        continue;
      }
      rememberSyncState(m3uPath, remoteDigest, fileDigest(pl.filePath));
      playlistsModified = true;
      continue;
    }

    if (localChanged) {
      // Our own edit alone: the shared copy still matches the last agreed
      // content, so overwriting it loses nothing.
      exportPlaylistM3u8(pl.name);
      continue;
    }

    // Neither hash moved away from the baseline but the lists differ, so the
    // divergence predates the baseline. Ask; do not ping-pong writes.
    conflicts.append(makeConflict(pl.name, added, removed, remoteDigest, localDigest));
  }

  if (playlistsModified) {
    emit playlistsChanged();
  }
  return conflicts;
}

bool PlaylistManager::applyExternalChanges(const QList<PlaylistSyncChange> &changes) {
  const QList<PlaylistData> before = copyPlaylists(m_playlists);
  const QSet<QString> beforeIgnored = m_ignoredExternalNames;
  bool any = false;
  for (const PlaylistSyncChange &change : changes) {
    for (PlaylistData &pl : m_playlists) {
      if (pl.name != change.playlistName) {
        continue;
      }
      if (refuseWriteIfNewer(pl)) {
        break;
      }

      for (const TrackItem &remove : change.removed) {
        for (int i = pl.tracks.size() - 1; i >= 0; --i) {
          if (sameTrack(pl.tracks[i], remove)) {
            pl.tracks.removeAt(i);
            any = true;
          }
        }
      }
      for (const TrackItem &add : change.added) {
        bool exists = false;
        for (const TrackItem &track : pl.tracks) {
          if (sameTrack(track, add)) {
            exists = true;
            break;
          }
        }
        if (!exists) {
          pl.tracks.append(add);
          any = true;
        }
      }

      savePlaylist(pl);
      exportPlaylistM3u8(pl.name);
      break;
    }
  }

  if (any) {
    pushUndo(before, beforeIgnored, QStringLiteral("Merge device playlist changes"));
    emit playlistsChanged();
  }
  return any;
}

QString PlaylistManager::ignoredExternalPath() const {
  if (m_storageDir.isEmpty()) {
    return {};
  }
  return QDir(m_storageDir).filePath(QStringLiteral(".ignored_external_playlists"));
}

void PlaylistManager::loadIgnoredExternalNames() {
  m_ignoredExternalNames.clear();
  QFile file(ignoredExternalPath());
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return;
  }
  QTextStream in(&file);
  while (!in.atEnd()) {
    const QString name = in.readLine().trimmed();
    if (!name.isEmpty()) {
      m_ignoredExternalNames.insert(name);
    }
  }
}

void PlaylistManager::saveIgnoredExternalNames() const {
  const QString path = ignoredExternalPath();
  if (path.isEmpty()) {
    return;
  }
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
    return;
  }
  QTextStream out(&file);
  QStringList names = m_ignoredExternalNames.values();
  names.sort(Qt::CaseInsensitive);
  for (const QString &name : names) {
    out << name << '\n';
  }
  out.flush();
  if (out.status() != QTextStream::Ok) {
    file.cancelWriting();
    return;
  }
  file.commit();
}

bool PlaylistManager::playlistIsNewerThanThisBuild(const PlaylistData &pl) const {
  if (pl.dataRevision > XspfHandler::kDataRevision) {
    return true;
  }
  // The scan's copy may be stale: another machine's checkout can replace the file.
  return XspfHandler::declaredDataRevision(pl.filePath) > XspfHandler::kDataRevision;
}

bool PlaylistManager::refuseWriteIfNewer(const PlaylistData &pl) {
  if (!playlistIsNewerThanThisBuild(pl)) {
    return false;
  }
  if (m_refusedWrites.contains(pl.name)) {
    return true;
  }
  m_refusedWrites.insert(pl.name);
  const int declared = std::max(pl.dataRevision, XspfHandler::declaredDataRevision(pl.filePath));
  qWarning().noquote() << "musicplayer: leaving" << pl.filePath
                       << "untouched: it declares data revision" << declared << "but this build writes"
                       << XspfHandler::kDataRevision;
  emit playlistWriteRefused(pl.name, declared);
  return true;
}

bool PlaylistManager::savePlaylist(const PlaylistData &pl) {
  if (refuseWriteIfNewer(pl)) {
    return false;
  }

  const QByteArray content = XspfHandler::buildPlaylist(pl.name, pl.tracks);
  if (content.isEmpty()) {
    return false;
  }

  bool readable = false;
  if (readFileBytes(pl.filePath, readable) == content) {
    // Undo of a no-op, or a rescan that changed nothing: rewriting the same
    // bytes would touch the mtime of a git-tracked file on every host.
    return true;
  }
  if (readable) {
    backUpFile(pl.filePath);
  }
  return XspfHandler::writePlaylist(pl.filePath, pl.name, pl.tracks);
}

void PlaylistManager::pushUndo(const QList<PlaylistData> &before,
                               const QSet<QString> &beforeIgnored, const QString &text) {
  if (!m_undoStack) {
    return;
  }
  const QPointer<PlaylistManager> guard(this);
  m_undoStack->push(new CommonUi::SnapshotUndoCommand<PlaylistSnapshot>(
      PlaylistSnapshot{before, beforeIgnored}, PlaylistSnapshot{m_playlists, m_ignoredExternalNames},
      [guard](const PlaylistSnapshot &snapshot) {
        if (guard) {
          guard->restorePlaylistSnapshot(snapshot.playlists, snapshot.ignoredExternalNames);
        }
      },
      text));
}

void PlaylistManager::restorePlaylistSnapshot(const QList<PlaylistData> &snapshot,
                                              const QSet<QString> &ignoredExternalNames) {
  QSet<QString> keepPaths;
  keepPaths.reserve(snapshot.size());
  for (const PlaylistData &pl : snapshot) {
    keepPaths.insert(QDir::cleanPath(pl.filePath));
  }

  // Files created after the snapshot (new/renamed playlists) must disappear
  // when undoing, while files restored by the snapshot are rewritten below.
  for (const PlaylistData &pl : m_playlists) {
    const QString path = QDir::cleanPath(pl.filePath);
    if (!keepPaths.contains(path)) {
      backUpFile(path);
      QFile::remove(path);
    }
  }

  m_playlists = copyPlaylists(snapshot);
  m_ignoredExternalNames = ignoredExternalNames;
  saveIgnoredExternalNames();
  for (PlaylistData &pl : m_playlists) {
    savePlaylist(pl);
    pl.lastModifiedTime = QFileInfo(pl.filePath).lastModified().toMSecsSinceEpoch();
  }

  emit playlistsChanged();
}
