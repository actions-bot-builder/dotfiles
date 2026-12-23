#pragma once

#include "track_item.h"
#include <QHash>
#include <QList>
#include <QObject>
#include <QSet>
#include <QString>

// Playlist, library index and sync state management.

class QUndoStack;

struct PlaylistData {
  QString name;
  QString filePath;
  QList<TrackItem> tracks;
  qint64 lastModifiedTime = 0;
  /// Declared XSPF revision; 0 when the file predates the marker.
  int dataRevision = 0;
};

/// A playlist whose external M3U8 and internal XSPF diverged in a way that cannot be
/// decided automatically. `added` exists only in the shared copy, `removed` only
/// internally. The digests let the UI ask about one divergence only once.
struct PlaylistSyncChange {
  QString playlistName;
  QList<TrackItem> added;
  QList<TrackItem> removed;
  QString externalDigest;
  QString internalDigest;
};

class PlaylistManager : public QObject {
  Q_OBJECT

public:
  explicit PlaylistManager(QObject *parent = nullptr);

  // Both containers are implicitly shared. The sync worker can retain a
  // consistent read-only snapshot while a new scan replaces the UI's library.
  class LibraryIndex {
  public:
    void setTracks(const QList<TrackItem> &libraryTracks);
    const TrackItem *find(const QString &path) const;
    const TrackItem *find(const QString &preferred, const QString &fallback) const;

  private:
    friend class PlaylistManager;
    QList<TrackItem> tracks;
    QHash<QString, qsizetype> rowsByPath;
  };
  LibraryIndex libraryIndex() const { return m_library; }
  void setLibraryIndex(const LibraryIndex &index) { m_library = index; }

  void setStorageDirectory(const QString &dir);
  QString storageDirectory() const { return m_storageDir; }

  /// Directory where M3U8 copies are exported for the shared-folder sync.
  void setExportDirectory(const QString &dir);
  QString exportDirectory() const { return m_exportDir; }
  void setExportRelative(bool relative) { m_exportRelative = relative; }

  /// Library snapshot used to resolve shared M3U8 paths that differ from the
  /// path stored in the XSPF (relative paths, Android prefixes, symlinks).
  void setLibraryTracks(const QList<TrackItem> &tracks) { m_library.setTracks(tracks); }

  void scanPlaylists();
  bool createPlaylist(const QString &name);
  bool deletePlaylist(const QString &name);
  bool renamePlaylist(const QString &oldName, const QString &newName);

  QList<PlaylistData> playlists() const;
  const PlaylistData *getPlaylist(const QString &name) const;

  bool addTrackToPlaylist(const QString &playlistName, const TrackItem &track);
  bool removeTrackFromPlaylist(const QString &playlistName, const QString &filePath);
  bool removeTrackFromAllPlaylists(const QString &filePath);
  int removeDuplicateTracks(const QString &playlistName);
  /// How many entries `removeDuplicateTracks` would drop.
  int duplicateTrackCount(const QString &playlistName) const;

  /// Apply a whole multi-selection to one playlist in one saved file and one undo
  /// step: with `add`, every track still missing is appended; otherwise every listed
  /// track is dropped. Returns how many tracks changed.
  int setPlaylistMembership(const QString &playlistName, const QList<TrackItem> &tracks, bool add);

  /// Move `sourcePaths` beside `destinationPath` (empty, or no longer in the list,
  /// means the end). The block must be a run of the stored order and is matched by
  /// path, not by row. Returns how many tracks moved, 0 when nothing moved.
  int movePlaylistTracks(const QString &playlistName, const QStringList &sourcePaths,
                         const QString &destinationPath, bool beforeDestination);

  QSet<QString> allReferencedTrackPaths() const;
  bool isTrackInAnyPlaylist(const QString &filePath) const;
  /// Names of the playlists containing this track, in playlist order.
  QStringList playlistsForTrack(const QString &filePath,
                                const QString &canonicalPath = QString()) const;
  /// How many of `tracks` the playlist holds, for a tri-state menu check.
  int countTracksInPlaylist(const QString &playlistName, const QList<TrackItem> &tracks) const;

  // Snapshot-based undo/redo for playlist edits (create/delete/add/remove).
  QUndoStack *undoStack() const { return m_undoStack; }
  void restorePlaylistSnapshot(const QList<PlaylistData> &snapshot,
                               const QSet<QString> &ignoredExternalNames);

  void resolveTracksInMemory();
  /// Updates stored track durations in memory, without emitting playlistsChanged()
  /// so that active table selections stay intact during audio editing/playback.
  /// With `persist`, the playlists holding the track are also rewritten, because
  /// the XSPF is the authority for what the export and other hosts see.
  void updateTrackDuration(const QString &filePath, qint64 durationMs, bool persist = false);

  // --- Device / M3U8 synchronisation ---------------------------------------
  // The XSPF is authoritative and the shared copy has no history once Box overwrites it,
  // so nothing here writes on a guess. Each side's content hash is compared with the
  // hashes from the last agreed sync; a side that changed alone is applied, anything
  // ambiguous (no baseline, both changed, a destructive device edit) is returned for the
  // UI to ask about, with no file touched.
  QList<PlaylistSyncChange> syncWithM3u8();
  bool applyExternalChanges(const QList<PlaylistSyncChange> &changes);

  /// Export only the named playlists. Untouched playlists are never rewritten,
  /// so a sync of one playlist cannot clobber another playlist's device edits.
  bool exportPlaylistsM3u8(const QStringList &playlistNames);
  bool exportPlaylistM3u8(const QString &playlistName);

  bool exportPlaylistM3u8(const QString &playlistName, const QString &destinationPath,
                          const QString &baseDir = QString(), bool useRelative = false);

signals:
  void playlistsChanged();
  /// Emitted once per playlist per scan, not on every attempted edit.
  void playlistWriteRefused(const QString &playlistName, int declaredRevision);

private:
  /// Both files' content at the last sync where they agreed. Digests, not mtimes: Box
  /// and git rewrite timestamps without changing meaning, and an mtime that lies is how
  /// an old repo playlist ends up exported over newer device edits.
  struct SyncState {
    QString xspfDigest;
    QString m3uDigest;
  };

  bool savePlaylist(const PlaylistData &pl);
  bool playlistIsNewerThanThisBuild(const PlaylistData &pl) const;
  /// playlistIsNewerThanThisBuild() plus the one-time warning and signal.
  bool refuseWriteIfNewer(const PlaylistData &pl);
  /// Write a whole new track list for one playlist as a single undo step, keeping
  /// the in-memory list unchanged if the file could not be written.
  bool storeTracks(PlaylistData &pl, const QList<TrackItem> &after, const QString &undoText);
  void pushUndo(const QList<PlaylistData> &before, const QSet<QString> &beforeIgnored,
                const QString &text);
  QString ignoredExternalPath() const;
  void loadIgnoredExternalNames();
  void saveIgnoredExternalNames() const;

  QString m3uPathFor(const PlaylistData &pl) const;
  QString syncStatePath() const;
  void loadSyncState();
  void saveSyncState() const;
  void rememberSyncState(const QString &m3uPath, const QString &m3uDigest,
                         const QString &xspfDigest);

  TrackItem resolveExternalTrack(const QString &rawPath, const QString &baseDir,
                                 const QList<TrackItem> &playlistTracks) const;
  QList<TrackItem> parseM3uTracks(const QByteArray &content, const QString &baseDir,
                                  const QList<TrackItem> &playlistTracks) const;
  static QString trackKey(const TrackItem &track);
  static bool sameTrack(const TrackItem &a, const TrackItem &b);
  static QList<TrackItem> uniqueTracks(const QList<TrackItem> &tracks);
  /// Whether `path` names `track` under either of its spellings, raw or canonical,
  /// which is how a view row is tied back to the stored entry it came from.
  static bool pathMatchesTrack(const QString &path, const TrackItem &track);
  static bool tracksInSameOrder(const QList<TrackItem> &local, const QList<TrackItem> &remote);
  static bool adoptionKeepsMostTracks(const QList<TrackItem> &local,
                                      const QList<TrackItem> &remote);
  static void diffTracks(const QList<TrackItem> &local, const QList<TrackItem> &remote,
                         QList<TrackItem> &added, QList<TrackItem> &removed);

  QString m_storageDir;
  QString m_exportDir;
  bool m_exportRelative = true;
  QList<PlaylistData> m_playlists;
  QSet<QString> m_ignoredExternalNames;
  LibraryIndex m_library;
  QHash<QString, SyncState> m_syncStates;
  QSet<QString> m_refusedWrites;
  QUndoStack *m_undoStack = nullptr;
};
