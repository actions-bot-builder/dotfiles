#pragma once

#include "playlist_manager.h"

#include <QByteArray>
#include <QFileInfo>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

#include <optional>

// Internal snapshot types for playlist loading and saving.

inline constexpr int kBackupsToKeep = 12;

struct LoadedPlaylist {
  QList<TrackItem> tracks;
  int dataRevision = 0;
};

QByteArray readFileBytes(const QString &path, bool &readable);
QString digestOfBytes(const QByteArray &bytes);
QString fileDigest(const QString &path);
QString backupsDirectory();
void backUpFile(const QString &path);
PlaylistSyncChange makeConflict(const QString &name, const QList<TrackItem> &added,
                                const QList<TrackItem> &removed, const QString &externalDigest,
                                const QString &internalDigest);
QString playlistName(const QFileInfo &info);
bool isM3u(const QFileInfo &info);
bool isXspf(const QFileInfo &info);
QString sanitizeFilename(const QString &name);
std::optional<LoadedPlaylist> loadPlaylistTracks(const QFileInfo &info);
int playlistPriority(const QFileInfo &info);
QString internalPlaylistPath(const QString &storageDir, const QString &name);
bool playlistPathOccupied(const QString &path);
QList<PlaylistData> copyPlaylists(const QList<PlaylistData> &source);

/// Complete playlist list plus the external names the user ignored, which is
/// what one undoable action stores.
struct PlaylistSnapshot {
  QList<PlaylistData> playlists;
  QSet<QString> ignoredExternalNames;
};
