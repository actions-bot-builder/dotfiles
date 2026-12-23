#pragma once

#include "track_item.h"

#include <common-qt/audio_metadata.h>

#include <QByteArray>
#include <QDateTime>
#include <QImage>
#include <QList>
#include <QString>
#include <functional>

// Audio file tag and album-art reading.

class QUndoCommand;

/// One file's complete embedded-picture state before and after an edit.
struct AlbumArtChange {
  QString filePath;
  QList<CommonUi::EmbeddedPicture> oldPictures;
  QList<CommonUi::EmbeddedPicture> newPictures;
};

class TagReader {
public:
  static bool readMetadata(const QString &filePath, TrackItem &item);
  static CommonUi::AudioMetadata readAudioMetadata(const QString &filePath, bool *ok = nullptr,
                                                   QString *error = nullptr);
  static bool writeMetadata(const QString &filePath, const QString &title,
                            const QString &artist, const QString &album,
                            const QString &genre, int year, int track);
  static QImage extractAlbumArt(const QString &filePath);
  /// Raw binary data of the embedded front cover. Empty when none exists.
  static QByteArray extractAlbumArtData(const QString &filePath);
  static QList<CommonUi::EmbeddedPicture> extractPictures(const QString &filePath,
                                                          bool *ok = nullptr,
                                                          QString *error = nullptr);
  /// Decodes the embedded cover at thumbnail resolution when the image reader
  /// supports scaling. Empty when the file has no art.
  static QImage albumArtThumbnail(const QString &filePath, int sidePx);
  /// Embeds `imagePath` as the file's front cover. Supported containers are MP3,
  /// FLAC and MP4/M4A; other formats leave the file untouched.
  static bool writeAlbumArt(const QString &filePath, const QString &imagePath);
  /// Sets raw image bytes as the file's front cover. If `imageData` is empty,
  /// removes any embedded front cover.
  static bool setAlbumArtData(const QString &filePath, const QByteArray &imageData,
                              const QString &mimeType = QString());
  /// Removes any embedded front cover from the file.
  static bool removeAlbumArt(const QString &filePath);

  /// Sets file modification time using direct filesystem calls so it is never
  /// reset on close.
  static bool setFileMtime(const QString &filePath, const QDateTime &mtime);
  /// Changes only the date of a file's modification time, keeping its time of
  /// day so a batch of songs does not all collapse onto 00:00.
  static bool setFileDate(const QString &filePath, const QDate &date);

  /// An undo command that writes the new covers as one step and restores the
  /// old ones on undo. Pass it straight to a QUndoStack.
  static QUndoCommand *albumArtCommand(
      QList<AlbumArtChange> changes, const QString &text,
      std::function<void(const QString &)> callback = nullptr);
};
