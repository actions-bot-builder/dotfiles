#pragma once

#include "track_item.h"
#include <QList>
#include <QString>
#include <optional>

// XSPF playlist parsing and serialization.

class XspfHandler {
public:
  /// Bump whenever a stored field is added: `buildPlaylist` drops every element
  /// it does not emit, so an older build must refuse to rewrite the file.
  static constexpr int kDataRevision = 1;

  /// XSPF `<meta rel="...">` value carrying kDataRevision.
  static QString dataRevisionRel();

  struct Document {
    QList<TrackItem> tracks;
    /// 0 for a playlist written before the marker existed.
    int dataRevision = 0;
  };

  /// Empty when the file cannot be read or is truncated.
  static std::optional<Document> readDocument(const QString &filePath);

  /// For the write path, where the file may have been replaced since the scan.
  static int declaredDataRevision(const QString &filePath);

  static std::optional<QList<TrackItem>> readPlaylist(const QString &filePath);

  /// Serialises a playlist without touching the filesystem, so the caller can
  /// compare it with what is already on disk before deciding to write.
  static QByteArray buildPlaylist(const QString &title, const QList<TrackItem> &tracks);

  /// Writes atomically (a crash leaves the previous file intact) and does not
  /// rewrite a file whose bytes already match, so undo or a no-op save cannot
  /// churn the git-tracked playlist directory.
  static bool writePlaylist(const QString &filePath, const QString &title,
                            const QList<TrackItem> &tracks);
};
