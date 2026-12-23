#pragma once

#include "common-qt/audio_metadata.h"

#include <QList>
#include <QString>

namespace CommonUi {

/// TagLib-backed metadata and embedded artwork I/O (`CommonQt::MediaTags`).
namespace AudioMetadataIo {

/// Redirects TagLib's noisy stderr parser warnings once per process.
void silenceTagLibWarnings();

/// Reads all textual metadata, embedded pictures, and picture attributes from `filePath`.
bool read(const QString &filePath, AudioMetadata *out, QString *error = nullptr);

/// Convenience overload returning an empty `AudioMetadata` on failure.
AudioMetadata read(const QString &filePath, bool *ok = nullptr, QString *error = nullptr);

/// Reads all embedded pictures and their attributes from `filePath`.
QList<EmbeddedPicture> readPictures(const QString &filePath, bool *ok = nullptr,
                                    QString *error = nullptr);

/// Writes `metadata` to `filePath`. Reports write errors separately from container-unsupported
/// fields (`AudioMetadataWriteResult::unsupportedFields`).
AudioMetadataWriteResult write(const QString &filePath, const AudioMetadata &metadata,
                               bool atomic = true, bool preserveMtime = true);

/// Replaces front-cover picture(s) while leaving all other tags and embedded pictures intact.
bool replaceFrontCover(const QString &filePath, const QByteArray &imageData,
                       const QString &mimeType = QString(),
                       const QString &description = QString(), bool preserveMtime = true,
                       QString *error = nullptr);

/// Removes front-cover picture(s) while leaving other tags and pictures (back covers, booklets)
/// intact.
bool removeFrontCover(const QString &filePath, bool preserveMtime = true,
                      QString *error = nullptr);

/// Explicitly removes every embedded picture while leaving textual tags intact.
bool removeAllPictures(const QString &filePath, bool preserveMtime = true,
                       QString *error = nullptr);

/// Replaces the complete picture list of `filePath` while leaving textual tags intact.
bool replacePictures(const QString &filePath, const QList<EmbeddedPicture> &pictures,
                     bool preserveMtime = true, QString *error = nullptr);

/// Reads back `filePath` and verifies textual properties and picture bytes/attributes against
/// `expected`. When `ignoredUnsupportedFields` is provided, expected keys listed there produce
/// warnings instead of verification failures.
AudioMetadataVerification verify(const QString &filePath, const AudioMetadata &expected,
                                   const QStringList &ignoredUnsupportedFields = {});

/// Writes metadata to a newly rendered or staged audio file: strips invalidated tags, writes
/// directly (the caller owns the staged file), then verifies the remaining tags and pictures.
/// Stripping to empty metadata is a successful no-op.
AudioMetadataWriteVerification writeStrippedAndVerify(const QString &filePath,
                                                     AudioMetadata metadata);

/// Reads audio duration in milliseconds using TagLib audio properties.
bool readAudioDurationMs(const QString &filePath, qint64 *durationMs);

} // namespace AudioMetadataIo

} // namespace CommonUi
