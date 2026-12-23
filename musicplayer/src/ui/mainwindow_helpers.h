#pragma once

#include <common-qt/audio_engine.h>

#include <QString>
#include <QIcon>
#include <Qt>
#include <QStringList>

// Internal role, icon and path helpers for the player main window.

class QMimeData;

inline constexpr int kDuplicateCountRole = Qt::UserRole + 2;
inline constexpr int kContainsSelectedTrackRole = Qt::UserRole + 3;
inline constexpr int kPlaylistDropTargetRole = Qt::UserRole + 4;
inline constexpr int kArtistArtPx = 32;

QIcon artistIcon(const QImage &image);

QStringList localFilePaths(const QMimeData *mimeData);
bool hasAudioSuffix(const QString &path);
void optimizeSpotifyArtistImagesDir();
QString mprisArtworkPath(const QString &filePath);
QString spotifyBridgePathForApplication(const QString &applicationDirectory);
