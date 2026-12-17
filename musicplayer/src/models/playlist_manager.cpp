#include "playlist_manager.h"
#include <common-qt/prelude.h>
#include <common-qt/core.h>

#include "playlist_manager_internal.h"

#include "../playlist/m3u_sync.h"
#include "../playlist/xspf_handler.h"

#include <common-qt/snapshot_undo_command.h>

#include <common-qt/widgets.h>
#include <QTextStream>




PlaylistManager::PlaylistManager(QObject *parent)
    : QObject(parent), m_undoStack(new QUndoStack(this)) {}

void PlaylistManager::setStorageDirectory(const QString &dir) {
  if (m_storageDir != dir) {
    m_undoStack->clear();
  }
  m_storageDir = dir;
  QDir().mkpath(m_storageDir);
}

void PlaylistManager::setExportDirectory(const QString &dir) {
  m_exportDir = QDir::cleanPath(dir);
}

void PlaylistManager::LibraryIndex::setTracks(const QList<TrackItem> &libraryTracks) {
  if (tracks.isSharedWith(libraryTracks)) {
    return;
  }
  tracks = libraryTracks;
  rowsByPath.clear();
  rowsByPath.reserve(tracks.size() * 2);
  for (qsizetype i = 0; i < tracks.size(); ++i) {
    const auto &track = tracks.at(i);
    if (!track.filePath.isEmpty()) {
      rowsByPath.insert(QDir::cleanPath(track.filePath), i);
    }
    if (!track.canonicalPath.isEmpty() && track.canonicalPath != track.filePath) {
      rowsByPath.insert(QDir::cleanPath(track.canonicalPath), i);
    }
  }
}

const TrackItem *PlaylistManager::LibraryIndex::find(const QString &path) const {
  if (path.isEmpty())
    return nullptr;
  const auto it = rowsByPath.constFind(QDir::cleanPath(path));
  return it == rowsByPath.cend() ? nullptr : &tracks.at(*it);
}

const TrackItem *PlaylistManager::LibraryIndex::find(const QString &preferred,
                                                    const QString &fallback) const {
  const auto *track = find(preferred);
  return track ? track : find(fallback);
}

void PlaylistManager::scanPlaylists() {
  m_playlists.clear();
  m_refusedWrites.clear();
  if (m_storageDir.isEmpty()) {
    emit playlistsChanged();
    return;
  }
  QDir().mkpath(m_storageDir);
  loadIgnoredExternalNames();

  QSet<QString> seenNames;

  auto playlistEntries = [](const QString &dirPath) {
    QFileInfoList entries =
        QDir(dirPath).entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
    // Prefer the XSPF file when a directory holds both foo.xspf and foo.m3u8.
    std::stable_sort(entries.begin(), entries.end(), [](const QFileInfo &a, const QFileInfo &b) {
      const int pa = playlistPriority(a);
      const int pb = playlistPriority(b);
      return pa != pb ? pa < pb : a.fileName() < b.fileName();
    });
    return entries;
  };

  // The app's own directory is authoritative. Legacy M3U files living there
  // are adopted into an XSPF copy so the original list is never rewritten.
  for (const QFileInfo &fi : playlistEntries(m_storageDir)) {
    if (fi.fileName().startsWith(QLatin1Char('.'))) {
      continue;
    }
    const QString name = playlistName(fi);
    if (seenNames.contains(name) || m_ignoredExternalNames.contains(name)) {
      continue;
    }

    auto loaded = loadPlaylistTracks(fi);
    if (!loaded) {
      // Keep a damaged XSPF authoritative: a sibling M3U must not be adopted over it.
      seenNames.insert(name);
      continue;
    }
    if (loaded->tracks.isEmpty() && !isXspf(fi)) {
      continue;
    }

    PlaylistData pl;
    pl.name = name;
    // Existing XSPF files keep their real path (which may still be Quod
    // Libet's percent-encoded name); adopted M3U files get a sanitized XSPF.
    pl.filePath = isM3u(fi) ? internalPlaylistPath(m_storageDir, name) : fi.absoluteFilePath();
    if (isM3u(fi) && playlistPathOccupied(pl.filePath)) {
      continue;
    }
    pl.tracks = std::move(loaded->tracks);
    pl.dataRevision = loaded->dataRevision;
    for (auto &track : pl.tracks) {
      if (const auto *libraryTrack = m_library.find(track.canonicalPath, track.filePath)) {
        track.title = libraryTrack->title;
        track.artist = libraryTrack->artist;
        track.album = libraryTrack->album;
        track.durationMs = libraryTrack->durationMs;
        track.lastModifiedTime = libraryTrack->lastModifiedTime;
      } else if (track.lastModifiedTime <= 0) {
        const QFileInfo trackFi(track.filePath);
        if (trackFi.exists()) {
          track.lastModifiedTime = trackFi.lastModified().toMSecsSinceEpoch();
        }
      }
    }
    pl.lastModifiedTime = fi.lastModified().toMSecsSinceEpoch();
    if (isM3u(fi) && !savePlaylist(pl)) {
      continue;
    }
    m_playlists.append(pl);
    seenNames.insert(name);
  }

  emit playlistsChanged();
}

bool PlaylistManager::createPlaylist(const QString &name) {
  const QString clean = name.trimmed();
  if (clean.isEmpty() || getPlaylist(clean)) {
    return false;
  }

  const QList<PlaylistData> before = copyPlaylists(m_playlists);
  const QSet<QString> beforeIgnored = m_ignoredExternalNames;
  PlaylistData pl;
  pl.name = clean;
  pl.filePath = internalPlaylistPath(m_storageDir, clean);
  if (playlistPathOccupied(pl.filePath) || !savePlaylist(pl)) {
    return false;
  }
  m_playlists.append(pl);
  pushUndo(before, beforeIgnored, QStringLiteral("Create playlist"));
  emit playlistsChanged();
  return true;
}

bool PlaylistManager::deletePlaylist(const QString &name) {
  for (int i = 0; i < m_playlists.size(); ++i) {
    if (m_playlists[i].name == name) {
      const QList<PlaylistData> before = copyPlaylists(m_playlists);
      const QSet<QString> beforeIgnored = m_ignoredExternalNames;
      backUpFile(m_playlists[i].filePath);
      QFile::remove(m_playlists[i].filePath);
      m_playlists.removeAt(i);
      // An external XSPF/M3U with the same name must not silently resurrect
      // the playlist on the next scan.
      m_ignoredExternalNames.insert(name);
      saveIgnoredExternalNames();
      pushUndo(before, beforeIgnored, QStringLiteral("Delete playlist"));
      emit playlistsChanged();
      return true;
    }
  }
  return false;
}

bool PlaylistManager::renamePlaylist(const QString &oldName, const QString &newName) {
  const QString cleanNew = newName.trimmed();
  if (cleanNew.isEmpty() || getPlaylist(cleanNew)) {
    return false;
  }

  for (int i = 0; i < m_playlists.size(); ++i) {
    if (m_playlists[i].name == oldName) {
      const QList<PlaylistData> before = copyPlaylists(m_playlists);
      const QSet<QString> beforeIgnored = m_ignoredExternalNames;
      PlaylistData renamed = m_playlists[i];
      renamed.name = cleanNew;
      renamed.filePath = internalPlaylistPath(m_storageDir, cleanNew);
      // savePlaylist checks the new path, but the file about to be deleted is
      // the one another machine's checkout may have replaced since the scan.
      if (playlistPathOccupied(renamed.filePath) || refuseWriteIfNewer(m_playlists[i]) ||
          !savePlaylist(renamed)) {
        return false;
      }
      backUpFile(m_playlists[i].filePath);
      if (!QFile::remove(m_playlists[i].filePath)) {
        QFile::remove(renamed.filePath);
        return false;
      }
      // Keep an external source with the old name from reappearing after the
      // rename; the renamed playlist is stored internally under the new name.
      m_ignoredExternalNames.insert(oldName);
      saveIgnoredExternalNames();
      m_playlists[i] = std::move(renamed);
      pushUndo(before, beforeIgnored, QStringLiteral("Rename playlist"));
      emit playlistsChanged();
      return true;
    }
  }
  return false;
}

QList<PlaylistData> PlaylistManager::playlists() const {
  return m_playlists;
}

const PlaylistData *PlaylistManager::getPlaylist(const QString &name) const {
  for (const auto &pl : m_playlists) {
    if (pl.name == name) {
      return &pl;
    }
  }
  return nullptr;
}

bool PlaylistManager::addTrackToPlaylist(const QString &playlistName, const TrackItem &track) {
  for (auto &pl : m_playlists) {
    if (pl.name == playlistName) {
      for (const auto &t : pl.tracks) {
        if (sameTrack(t, track)) {
          return false;
        }
      }
      QList<TrackItem> after = pl.tracks;
      after.append(track);
      return storeTracks(pl, after, QStringLiteral("Add track to playlist"));
    }
  }
  return false;
}

bool PlaylistManager::removeTrackFromPlaylist(const QString &playlistName,
                                              const QString &filePath) {
  for (auto &pl : m_playlists) {
    if (pl.name == playlistName) {
      for (int i = 0; i < pl.tracks.size(); ++i) {
        if (pl.tracks[i].filePath == filePath || pl.tracks[i].canonicalPath == filePath) {
          QList<TrackItem> after = pl.tracks;
          after.removeAt(i);
          return storeTracks(pl, after, QStringLiteral("Remove track from playlist"));
        }
      }
    }
  }
  return false;
}

bool PlaylistManager::removeTrackFromAllPlaylists(const QString &filePath) {
  const QList<PlaylistData> before = copyPlaylists(m_playlists);
  const QSet<QString> beforeIgnored = m_ignoredExternalNames;
  bool any = false;
  for (auto &pl : m_playlists) {
    for (int i = pl.tracks.size() - 1; i >= 0; --i) {
      if (pl.tracks[i].filePath == filePath || pl.tracks[i].canonicalPath == filePath) {
        pl.tracks.removeAt(i);
        savePlaylist(pl);
        any = true;
      }
    }
  }
  if (any) {
    pushUndo(before, beforeIgnored, QStringLiteral("Remove track from playlists"));
    emit playlistsChanged();
  }
  return any;
}

int PlaylistManager::removeDuplicateTracks(const QString &playlistName) {
  for (auto &pl : m_playlists) {
    if (pl.name != playlistName) {
      continue;
    }

    const QList<TrackItem> unique = uniqueTracks(pl.tracks);
    const int removed = pl.tracks.size() - unique.size();
    if (removed > 0) {
      return storeTracks(pl, unique, QStringLiteral("Remove duplicate tracks")) ? removed : 0;
    }
    return removed;
  }
  return 0;
}

int PlaylistManager::duplicateTrackCount(const QString &playlistName) const {
  const PlaylistData *pl = getPlaylist(playlistName);
  return pl ? pl->tracks.size() - uniqueTracks(pl->tracks).size() : 0;
}

QList<TrackItem> PlaylistManager::uniqueTracks(const QList<TrackItem> &tracks) {
  QList<TrackItem> unique;
  unique.reserve(tracks.size());
  for (const TrackItem &track : tracks) {
    const bool seen = std::any_of(unique.cbegin(), unique.cend(),
                                  [&track](const TrackItem &other) {
                                    return sameTrack(other, track);
                                  });
    if (!seen) {
      unique.append(track);
    }
  }
  return unique;
}

int PlaylistManager::setPlaylistMembership(const QString &playlistName,
                                           const QList<TrackItem> &tracks, bool add) {
  for (auto &pl : m_playlists) {
    if (pl.name != playlistName) {
      continue;
    }

    QList<TrackItem> after = pl.tracks;
    int changed = 0;
    if (add) {
      for (const TrackItem &track : tracks) {
        bool already = false;
        for (const TrackItem &held : after) {
          if (sameTrack(held, track)) {
            already = true;
            break;
          }
        }
        if (!already) {
          after.append(track);
          ++changed;
        }
      }
    } else {
      for (const TrackItem &track : tracks) {
        for (int i = after.size() - 1; i >= 0; --i) {
          if (sameTrack(after[i], track)) {
            after.removeAt(i);
            ++changed;
          }
        }
      }
    }
    if (changed == 0) {
      return 0;
    }
    return storeTracks(pl, after, QStringLiteral("Change playlist tracks")) ? changed : 0;
  }
  return 0;
}

int PlaylistManager::movePlaylistTracks(const QString &playlistName, const QStringList &sourcePaths,
                                        const QString &destinationPath, bool beforeDestination) {
  for (auto &pl : m_playlists) {
    if (pl.name != playlistName) {
      continue;
    }

    // Split into the dragged block and everything else, both in stored order. Tracks
    // are matched by path, not by row, so a list that moved underneath the drag is
    // caught below instead of edited somewhere else.
    QList<TrackItem> block;
    QList<TrackItem> rest;
    int firstDraggedRow = -1;
    int lastDraggedRow = -1;
    int draggedRows = 0;
    for (int row = 0; row < pl.tracks.size(); ++row) {
      const TrackItem &track = pl.tracks[row];
      bool dragged = false;
      for (const QString &path : sourcePaths) {
        if (pathMatchesTrack(path, track)) {
          dragged = true;
          break;
        }
      }
      if (dragged) {
        if (firstDraggedRow < 0) {
          firstDraggedRow = row;
        }
        lastDraggedRow = row;
        ++draggedRows;
        block.append(track);
      } else {
        rest.append(track);
      }
    }
    // The block must be exactly one run of the stored order, and as many rows as the
    // drag carried paths. Otherwise this is not the list the drag started from, so
    // write nothing rather than an unintended order.
    if (draggedRows == 0 || draggedRows != sourcePaths.size() ||
        lastDraggedRow - firstDraggedRow + 1 != draggedRows) {
      return 0;
    }

    int destination = rest.size();
    if (!destinationPath.isEmpty()) {
      for (int i = 0; i < rest.size(); ++i) {
        if (pathMatchesTrack(destinationPath, rest[i])) {
          destination = beforeDestination ? i : i + 1;
          break;
        }
      }
    }

    QList<TrackItem> after = rest;
    for (int i = 0; i < block.size(); ++i) {
      after.insert(destination + i, block[i]);
    }
    if (tracksInSameOrder(after, pl.tracks)) {
      return 0;
    }
    return storeTracks(pl, after, QStringLiteral("Reorder playlist")) ? block.size() : 0;
  }
  return 0;
}

bool PlaylistManager::storeTracks(PlaylistData &pl, const QList<TrackItem> &after,
                                  const QString &undoText) {
  const QList<PlaylistData> before = copyPlaylists(m_playlists);
  const QSet<QString> beforeIgnored = m_ignoredExternalNames;
  const QList<TrackItem> previous = pl.tracks;
  pl.tracks = after;
  if (!savePlaylist(pl)) {
    // A write that failed must not leave the in-memory list ahead of the file:
    // the next scan would read the old tracks back and the edit would be lost
    // while undo still pointed at it.
    pl.tracks = previous;
    return false;
  }
  pushUndo(before, beforeIgnored, undoText);
  emit playlistsChanged();
  return true;
}

QSet<QString> PlaylistManager::allReferencedTrackPaths() const {
  QSet<QString> set;
  for (const auto &pl : m_playlists) {
    for (const auto &t : pl.tracks) {
      set.insert(t.filePath);
      if (!t.canonicalPath.isEmpty()) {
        set.insert(t.canonicalPath);
      }
    }
  }
  return set;
}

bool PlaylistManager::isTrackInAnyPlaylist(const QString &filePath) const {
  return !playlistsForTrack(filePath).isEmpty();
}

QStringList PlaylistManager::playlistsForTrack(const QString &filePath,
                                               const QString &canonicalPath) const {
  QSet<QString> keys;
  const auto addKey = [&keys](const QString &path) {
    if (!path.isEmpty()) {
      keys.insert(QDir::cleanPath(path));
    }
  };
  addKey(filePath);
  addKey(canonicalPath);
  if (!filePath.isEmpty()) {
    addKey(QFileInfo(filePath).canonicalFilePath());
  }
  if (keys.isEmpty()) {
    return {};
  }

  QStringList names;
  for (const auto &pl : m_playlists) {
    for (const auto &t : pl.tracks) {
      if ((!t.filePath.isEmpty() && keys.contains(QDir::cleanPath(t.filePath))) ||
          (!t.canonicalPath.isEmpty() && keys.contains(QDir::cleanPath(t.canonicalPath)))) {
        names.append(pl.name);
        break;
      }
    }
  }
  return names;
}

int PlaylistManager::countTracksInPlaylist(const QString &playlistName,
                                           const QList<TrackItem> &tracks) const {
  const PlaylistData *pl = getPlaylist(playlistName);
  if (!pl) {
    return 0;
  }

  int present = 0;
  for (const TrackItem &track : tracks) {
    for (const TrackItem &held : pl->tracks) {
      if (sameTrack(held, track)) {
        ++present;
        break;
      }
    }
  }
  return present;
}

void PlaylistManager::resolveTracksInMemory() {
  if (m_playlists.isEmpty())
    return;
  // Only exact canonical paths qualify for metadata refresh. A raw path
  // alias in the device-import index can identify a different track.
  QHash<QString, const TrackItem *> canonicalLibrary;
  canonicalLibrary.reserve(m_library.tracks.size());
  for (const TrackItem &track : std::as_const(m_library.tracks)) {
    if (!track.canonicalPath.isEmpty())
      canonicalLibrary.insert(track.canonicalPath, &track);
  }
  bool modified = false;
  for (auto &pl : m_playlists) {
    for (auto &track : pl.tracks) {
      if (const auto *found = canonicalLibrary.value(track.canonicalPath)) {
        track.title = found->title;
        track.artist = found->artist;
        track.album = found->album;
        track.durationMs = found->durationMs;
        // The XSPF only stores location and these four fields, so the playlist
        // view's Date column stays empty unless the file date is carried over
        // from the library scan too.
        track.lastModifiedTime = found->lastModifiedTime;
        modified = true;
      }
    }
  }
  if (modified) {
    emit playlistsChanged();
  }
}

void PlaylistManager::updateTrackDuration(const QString &filePath, qint64 durationMs,
                                          bool persist) {
  if (filePath.isEmpty() || durationMs <= 0) {
    return;
  }
  const QString clean = QDir::cleanPath(filePath);
  const QString canonical = QFileInfo(filePath).canonicalFilePath();
  const auto matches = [&](const TrackItem &track) {
    return (!track.filePath.isEmpty() && QDir::cleanPath(track.filePath) == clean) ||
           (!track.canonicalPath.isEmpty() && QDir::cleanPath(track.canonicalPath) == clean) ||
           (!canonical.isEmpty() &&
            ((!track.filePath.isEmpty() && QDir::cleanPath(track.filePath) == canonical) ||
             (!track.canonicalPath.isEmpty() && QDir::cleanPath(track.canonicalPath) == canonical)));
  };

  for (TrackItem &track : m_library.tracks) {
    if (matches(track)) {
      track.durationMs = durationMs;
    }
  }

  for (PlaylistData &pl : m_playlists) {
    bool holdsTrack = false;
    for (TrackItem &track : pl.tracks) {
      if (matches(track)) {
        track.durationMs = durationMs;
        holdsTrack = true;
      }
    }
    if (holdsTrack && persist) {
      // The stored duration is the one an export or another host reads, and the
      // in-memory value may already match it from an earlier preview pass, so
      // write regardless and let savePlaylist() skip an unchanged file.
      savePlaylist(pl);
      pl.lastModifiedTime = QFileInfo(pl.filePath).lastModified().toMSecsSinceEpoch();
    }
  }
}

QString PlaylistManager::trackKey(const TrackItem &track) {
  if (!track.canonicalPath.isEmpty()) {
    return QDir::cleanPath(track.canonicalPath);
  }
  return QDir::cleanPath(track.filePath);
}

bool PlaylistManager::sameTrack(const TrackItem &a, const TrackItem &b) {
  const QString keyA = trackKey(a);
  const QString keyB = trackKey(b);
  if (!keyA.isEmpty() && keyA == keyB) {
    return true;
  }
  if (!a.canonicalPath.isEmpty() && !b.canonicalPath.isEmpty()) {
    return QDir::cleanPath(a.canonicalPath) == QDir::cleanPath(b.canonicalPath);
  }
  if (!a.filePath.isEmpty() && !b.filePath.isEmpty()) {
    return QDir::cleanPath(a.filePath) == QDir::cleanPath(b.filePath);
  }
  return false;
}

bool PlaylistManager::pathMatchesTrack(const QString &path, const TrackItem &track) {
  if (path.isEmpty()) {
    return false;
  }
  const QString clean = QDir::cleanPath(path);
  return clean == QDir::cleanPath(track.filePath) ||
         (!track.canonicalPath.isEmpty() && clean == QDir::cleanPath(track.canonicalPath));
}

bool PlaylistManager::tracksInSameOrder(const QList<TrackItem> &local,
                                        const QList<TrackItem> &remote) {
  if (local.size() != remote.size()) {
    return false;
  }
  for (int i = 0; i < local.size(); ++i) {
    if (!sameTrack(local[i], remote[i])) {
      return false;
    }
  }
  return true;
}

/// A device edit that drops most of the list -- an emptied file, a half
/// downloaded copy from Box, a player that rewrote what it could not read --
/// must never be adopted silently into the authoritative XSPF.
bool PlaylistManager::adoptionKeepsMostTracks(const QList<TrackItem> &local,
                                              const QList<TrackItem> &remote) {
  if (local.isEmpty()) {
    return true;
  }
  if (remote.isEmpty()) {
    return false;
  }
  int kept = 0;
  for (const TrackItem &track : local) {
    for (const TrackItem &candidate : remote) {
      if (sameTrack(track, candidate)) {
        ++kept;
        break;
      }
    }
  }
  return kept * 2 >= local.size();
}

void PlaylistManager::diffTracks(const QList<TrackItem> &local, const QList<TrackItem> &remote,
                                 QList<TrackItem> &added, QList<TrackItem> &removed) {
  for (const TrackItem &candidate : remote) {
    bool found = false;
    for (const TrackItem &track : local) {
      if (sameTrack(candidate, track)) {
        found = true;
        break;
      }
    }
    if (!found) {
      added.append(candidate);
    }
  }
  for (const TrackItem &candidate : local) {
    bool found = false;
    for (const TrackItem &track : remote) {
      if (sameTrack(candidate, track)) {
        found = true;
        break;
      }
    }
    if (!found) {
      removed.append(candidate);
    }
  }
}

TrackItem PlaylistManager::resolveExternalTrack(const QString &rawPath, const QString &baseDir,
                                                const QList<TrackItem> &playlistTracks) const {
  const QString sanitized = M3uSync::sanitizePath(rawPath);
  QString absolute = sanitized;
  if (!sanitized.isEmpty() && QFileInfo(sanitized).isAbsolute() == false) {
    absolute = QDir(baseDir).filePath(sanitized);
  }
  absolute = QDir::cleanPath(absolute);
  const QString canonical = QFileInfo(absolute).canonicalFilePath();

  auto matches = [&](const TrackItem &track) {
    if (!track.filePath.isEmpty() && QDir::cleanPath(track.filePath) == absolute) {
      return true;
    }
    if (!track.canonicalPath.isEmpty() && QDir::cleanPath(track.canonicalPath) == absolute) {
      return true;
    }
    if (!canonical.isEmpty()) {
      if (!track.filePath.isEmpty() && QDir::cleanPath(track.filePath) == canonical) {
        return true;
      }
      if (!track.canonicalPath.isEmpty() && QDir::cleanPath(track.canonicalPath) == canonical) {
        return true;
      }
    }
    return false;
  };

  for (const TrackItem &track : playlistTracks) {
    if (matches(track)) {
      return track;
    }
  }

  if (const auto *track = m_library.find(absolute, canonical)) {
    return *track;
  }

  // Device exports may use a relative prefix such as "Music/Artist/song.mp3"
  // while the library stores an absolute path. Match on the last components.
  QStringList parts = sanitized.split(QLatin1Char('/'), Qt::SkipEmptyParts);
  if (!parts.isEmpty()) {
    const QString baseName = parts.constLast();
    const int maxParts = qMin(parts.size(), 4);
    for (int n = maxParts; n >= 2; --n) {
      const QString suffix = parts.mid(parts.size() - n).join(QLatin1Char('/'));
      const QString needle = QLatin1Char('/') + suffix;
      for (const TrackItem &track : playlistTracks) {
        if (track.filePath.endsWith(needle) || track.canonicalPath.endsWith(needle)) {
          return track;
        }
      }
      for (auto it = m_library.rowsByPath.constBegin(); it != m_library.rowsByPath.constEnd(); ++it) {
        if (it.key().endsWith(needle)) {
          return m_library.tracks.at(*it);
        }
      }
    }

    for (const TrackItem &track : playlistTracks) {
      if (QFileInfo(track.filePath).fileName() == baseName ||
          QFileInfo(track.canonicalPath).fileName() == baseName) {
        return track;
      }
    }
    for (auto it = m_library.rowsByPath.constBegin(); it != m_library.rowsByPath.constEnd(); ++it) {
      if (QFileInfo(it.key()).fileName() == baseName) {
        return m_library.tracks.at(*it);
      }
    }
  }

  TrackItem fallback;
  fallback.filePath = absolute.isEmpty() ? sanitized : absolute;
  fallback.canonicalPath = canonical.isEmpty() ? fallback.filePath : canonical;
  fallback.title = QFileInfo(fallback.filePath).completeBaseName();
  const QFileInfo fi(fallback.filePath);
  if (fi.exists()) {
    fallback.lastModifiedTime = fi.lastModified().toMSecsSinceEpoch();
  }
  return fallback;
}
