#pragma once

#include "track_item.h"
#include <QList>
#include <QString>

// M3U playlist import/export and change tracking.

class M3uSync {
public:
  struct Metadata {
    qint64 xspfMtimeMs = 0;
    QString hostname;
  };

  static QString sanitizePath(const QString &rawPath);
  static QString makeRelative(const QString &filePath, const QString &baseDir);

  /// The exact bytes exportM3u8() writes. The sync hashes this first so it can
  /// back up the file it is about to replace and skip a rewrite that would
  /// change nothing but the timestamp.
  static QByteArray m3u8Content(const QList<TrackItem> &tracks, const QString &baseDir = QString(),
                                bool useRelative = false, qint64 xspfMtimeMs = 0,
                                const QString &hostname = QString());

  /// Writes an M3U8 playlist atomically (a crash leaves the old file intact).
  /// When `xspfMtimeMs` is positive it is recorded in the `#QL_XSPF_MTIME`
  /// header and the file's mtime is aligned with it, the same convention the
  /// Quod Libet export plugin uses for its own change detection.
  static bool exportM3u8(const QString &m3uPath, const QList<TrackItem> &tracks,
                         const QString &baseDir = QString(), bool useRelative = false,
                         qint64 xspfMtimeMs = 0, const QString &hostname = QString());

  static QList<QString> importM3u8(const QString &m3uPath, const QString &baseDir = QString());

  /// Reads the export metadata headers from an M3U8 file. Older device-created
  /// files without headers return the defaults, which the caller treats as an
  /// external edit.
  static Metadata readMetadata(const QString &m3uPath);
};
