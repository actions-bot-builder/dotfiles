#pragma once

#include <QByteArray>
#include <QImage>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <functional>

namespace CommonUi {

/// One embedded image frame/block preserved with its raw compressed bytes and attributes.
struct EmbeddedPicture {
  static constexpr int kTypeOther = 0;
  static constexpr int kTypeFrontCover = 3;
  static constexpr int kTypeBackCover = 4;

  QByteArray data;
  QString mimeType;
  QString description;

  int type = kTypeOther;
  int width = 0;
  int height = 0;
  int colorDepth = 0;
  int indexedColors = 0;

  bool isEmpty() const { return data.isEmpty(); }
  bool operator==(const EmbeddedPicture &other) const = default;

  static EmbeddedPicture frontCover(QByteArray imageData, QString mime = QString(),
                                    QString desc = QString());
};

/// Container-agnostic metadata snapshot storing multivalued properties and all embedded pictures.
struct AudioMetadata {
  QMap<QString, QStringList> properties;
  QList<EmbeddedPicture> pictures;
  QString sourceContainer;

  bool isEmpty() const { return properties.isEmpty() && pictures.isEmpty(); }
  bool operator==(const AudioMetadata &other) const = default;

  QStringList values(const QString &key) const;
  QString value(const QString &key) const;
  void setValues(const QString &key, const QStringList &vals);
  void setValue(const QString &key, const QString &val);
  void removeKey(const QString &key);

  QString title() const;
  void setTitle(const QString &val);
  QStringList artists() const;
  QString artist() const;
  void setArtist(const QString &val);
  QString album() const;
  void setAlbum(const QString &val);
  QString genre() const;
  void setGenre(const QString &val);
  QString date() const;
  void setDate(const QString &val);
  int year() const;
  void setYear(int val);
  int trackNumber() const;
  void setTrackNumber(int val);
  QString comment() const;
  void setComment(const QString &val);

  /// Returns the front cover (or first embedded picture when no explicit front cover exists).
  EmbeddedPicture frontCover() const;
  /// Replaces front-cover picture(s) while leaving all other picture types intact.
  void replaceFrontCover(const EmbeddedPicture &picture);
  /// Removes front-cover picture(s) while leaving all other picture types intact.
  void removeFrontCover();
  void removeAllPictures();

  /// Removes tags invalidated when audio samples are modified (ReplayGain, fingerprints,
  /// cuesheets). Album ReplayGain values can optionally be kept when unmodified.
  void stripInvalidatedAudioTags(bool keepAlbumReplayGain = false);
};

/// Outcome of writing metadata to an audio file.
struct AudioMetadataWriteResult {
  bool ok = false;
  QString error;
  QStringList unsupportedFields;

  bool allMetadataWritten() const { return ok && unsupportedFields.isEmpty(); }
};

/// Outcome of verifying written metadata and artwork against an expected snapshot.
struct AudioMetadataVerification {
  bool ok = false;
  QStringList mismatches;
  QStringList warnings;
};

/// Outcome of stripping invalidated tags, writing metadata to a staged audio file, and
/// verifying the result. Container-unsupported fields are ignored during verification so
/// callers can decide whether partial metadata is acceptable.
struct AudioMetadataWriteVerification {
  AudioMetadataWriteResult write;
  AudioMetadataVerification verification;

  bool ok() const { return write.ok && verification.ok; }
  bool allMetadataWritten() const { return ok() && write.unsupportedFields.isEmpty(); }
};

namespace AudioMetadataUtils {

/// Detects an image MIME type from raw bytes (returns empty string if not an image).
QString detectImageMimeType(const QByteArray &imageData);

/// Reads image dimensions into `picture->width` / `picture->height` without modifying `data`.
void populateImageDimensions(EmbeddedPicture *picture);

/// Decodes `bytes` into a centered square RGB16 thumbnail of `sidePx` without mutating stored data.
QImage thumbnailFromBytes(const QByteArray &bytes, int sidePx);

/// Decodes `picture.data` into a centered square RGB16 thumbnail of `sidePx`.
QImage thumbnailFromPicture(const EmbeddedPicture &picture, int sidePx);

/// Atomically rewrites `filePath` by copying it to a temporary sibling file, invoking `mutate`,
/// and renaming over the destination (preserving mtime when `preserveMtime` is true).
bool atomicRewriteFile(const QString &filePath,
                       const std::function<bool(const QString &tempPath, QString *error)> &mutate,
                       bool preserveMtime = true, QString *error = nullptr);

} // namespace AudioMetadataUtils

} // namespace CommonUi
