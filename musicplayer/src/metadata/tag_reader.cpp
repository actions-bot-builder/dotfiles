#include "tag_reader.h"

#include <common-qt/audio_metadata_io.h>
#include <common-qt/core.h>
#include <common-qt/snapshot_undo_command.h>

#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QUrl>

QUndoCommand *TagReader::albumArtCommand(QList<AlbumArtChange> changes, const QString &text,
                                         std::function<void(const QString &)> callback) {
  QList<QPair<QString, QList<CommonUi::EmbeddedPicture>>> before;
  QList<QPair<QString, QList<CommonUi::EmbeddedPicture>>> after;
  before.reserve(changes.size());
  after.reserve(changes.size());
  for (const AlbumArtChange &change : changes) {
    before.append({change.filePath, change.oldPictures});
    after.append({change.filePath, change.newPictures});
  }

  return new CommonUi::SnapshotUndoCommand<
      QList<QPair<QString, QList<CommonUi::EmbeddedPicture>>>>(
      std::move(before), std::move(after),
      [callback = std::move(callback)](
          const QList<QPair<QString, QList<CommonUi::EmbeddedPicture>>> &picturesByFile) {
        for (const auto &[filePath, pictures] : picturesByFile) {
          CommonUi::AudioMetadataIo::replacePictures(filePath, pictures);
          if (callback) {
            callback(filePath);
          }
        }
      },
      text, {}, /*applyOnFirstRedo=*/true);
}

CommonUi::AudioMetadata TagReader::readAudioMetadata(const QString &filePath, bool *ok,
                                                     QString *error) {
  return CommonUi::AudioMetadataIo::read(filePath, ok, error);
}

bool TagReader::setFileMtime(const QString &filePath, const QDateTime &mtime) {
  return CommonUi::PathUtils::setFileModificationTime(filePath, mtime);
}

bool TagReader::setFileDate(const QString &filePath, const QDate &date) {
  if (!date.isValid()) {
    return false;
  }
  // The setters open the file as a fallback, which would create a song that has
  // gone missing since the library was scanned.
  const QFileInfo info(filePath);
  if (!info.exists()) {
    return false;
  }
  // A file whose mtime cannot be read lands at noon, which stays on `date`
  // whatever the timezone does.
  const QTime time = info.lastModified().isValid() ? info.lastModified().time() : QTime(12, 0);
  return setFileMtime(filePath, QDateTime(date, time));
}

bool TagReader::readMetadata(const QString &filePath, TrackItem &item) {
  item.filePath = filePath;
  const QFileInfo fi(filePath);
  item.canonicalPath = fi.canonicalFilePath();
  if (item.canonicalPath.isEmpty()) {
    item.canonicalPath = QDir::cleanPath(filePath);
  }
  item.lastModifiedTime = fi.lastModified().toMSecsSinceEpoch();

  bool readOk = false;
  const CommonUi::AudioMetadata metadata = readAudioMetadata(filePath, &readOk);
  if (!readOk) {
    item.title = fi.completeBaseName();
    return false;
  }

  item.title = metadata.title().trimmed();
  if (item.title.isEmpty()) {
    item.title = fi.completeBaseName();
  }
  item.artist = metadata.artist().trimmed();
  item.album = metadata.album().trimmed();
  item.genre = metadata.genre().trimmed();
  item.year = metadata.year();
  item.trackNumber = metadata.trackNumber();
  CommonUi::AudioMetadataIo::readAudioDurationMs(filePath, &item.durationMs);
  return true;
}

bool TagReader::writeMetadata(const QString &filePath, const QString &title,
                              const QString &artist, const QString &album,
                              const QString &genre, int year, int track) {
  bool readOk = false;
  CommonUi::AudioMetadata metadata = readAudioMetadata(filePath, &readOk);
  if (!readOk) {
    return false;
  }
  metadata.setTitle(title);
  metadata.setArtist(artist);
  metadata.setAlbum(album);
  metadata.setGenre(genre);
  metadata.setYear(year);
  metadata.setTrackNumber(track);

  const CommonUi::AudioMetadataWriteResult result =
      CommonUi::AudioMetadataIo::write(filePath, metadata);
  return result.allMetadataWritten();
}

bool TagReader::writeAlbumArt(const QString &filePath, const QString &imagePath) {
  QFile imageFile(imagePath);
  if (!imageFile.open(QIODevice::ReadOnly)) {
    return false;
  }
  const QByteArray imageData = imageFile.readAll();
  if (imageData.isEmpty()) {
    return false;
  }

  const QString mimeType = QMimeDatabase().mimeTypeForData(imageData).name();
  return setAlbumArtData(filePath, imageData, mimeType);
}

bool TagReader::setAlbumArtData(const QString &filePath, const QByteArray &imageData,
                                const QString &mimeType) {
  QString error;
  if (imageData.isEmpty()) {
    return CommonUi::AudioMetadataIo::removeFrontCover(filePath, true, &error);
  }
  const QString effectiveMime = mimeType.isEmpty()
                                   ? CommonUi::AudioMetadataUtils::detectImageMimeType(imageData)
                                   : mimeType;
  return CommonUi::AudioMetadataIo::replaceFrontCover(filePath, imageData, effectiveMime, {},
                                                       true, &error);
}

bool TagReader::removeAlbumArt(const QString &filePath) {
  QString error;
  return CommonUi::AudioMetadataIo::removeFrontCover(filePath, true, &error);
}

QList<CommonUi::EmbeddedPicture> TagReader::extractPictures(const QString &filePath, bool *ok,
                                                             QString *error) {
  return CommonUi::AudioMetadataIo::readPictures(filePath, ok, error);
}

QByteArray TagReader::extractAlbumArtData(const QString &filePath) {
  bool ok = false;
  const CommonUi::AudioMetadata metadata = readAudioMetadata(filePath, &ok);
  return ok ? metadata.frontCover().data : QByteArray();
}

QImage TagReader::extractAlbumArt(const QString &filePath) {
  return QImage::fromData(extractAlbumArtData(filePath));
}

QImage TagReader::albumArtThumbnail(const QString &filePath, int sidePx) {
  if (sidePx <= 0) {
    return {};
  }
  bool ok = false;
  const CommonUi::AudioMetadata metadata = readAudioMetadata(filePath, &ok);
  return ok ? CommonUi::AudioMetadataUtils::thumbnailFromPicture(metadata.frontCover(), sidePx)
            : QImage();
}
