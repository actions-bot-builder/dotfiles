#include "mainwindow_helpers.h"
#include <common-qt/prelude.h>

#include "cover_thumbs.h"
#include "../metadata/tag_reader.h"

#include <common-qt/image_utils.h>
#include <common-qt/media_artwork.h>
#include <common-qt/theme.h>

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QImage>
#include <QMimeData>
#include <QSaveFile>
#include <QStandardPaths>

QStringList localFilePaths(const QMimeData *mimeData) {
  QStringList paths;
  if (!mimeData || !mimeData->hasUrls()) {
    return paths;
  }
  for (const QUrl &url : mimeData->urls()) {
    if (url.isLocalFile()) {
      paths.append(url.toLocalFile());
    }
  }
  return paths;
}

bool hasAudioSuffix(const QString &path) {
  static const QStringList suffixes = {QStringLiteral("mp3"),  QStringLiteral("flac"),
                                       QStringLiteral("ogg"),  QStringLiteral("m4a"),
                                       QStringLiteral("opus"), QStringLiteral("wav")};
  return suffixes.contains(QFileInfo(path).suffix().toLower());
}

QIcon artistIcon(const QImage &image) {
  if (image.isNull()) {
    return {};
  }
  return QIcon(CommonUi::MediaArtwork::circularPixmap(
      CommonUi::ImageUtils::centerCropSquare(image, kArtistArtPx), kArtistArtPx, 1.0,
      CommonUi::themeColor(CommonUi::ColorRole::ArtworkBorder), 2.0));
}

QString mprisArtworkPath(const QString &filePath) {
  if (filePath.isEmpty()) {
    return {};
  }

  const QFileInfo fileInfo(filePath);
  QByteArray key = filePath.toUtf8();
  key.append(QByteArray::number(fileInfo.lastModified().toMSecsSinceEpoch()));
  const QString cacheLocation =
      QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
  if (cacheLocation.isEmpty()) {
    return {};
  }
  const QString directoryPath =
      QDir(cacheLocation).absoluteFilePath(QStringLiteral("musicplayer/mpris-artwork"));
  QDir directory(directoryPath);
  if (!directory.mkpath(directoryPath)) {
    return {};
  }

  QString artworkPath = directory.filePath(
      QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex()) +
      QStringLiteral(".png"));
  if (QFileInfo::exists(artworkPath)) {
    return artworkPath;
  }

  const QImage artwork = TagReader::albumArtThumbnail(filePath, 256);
  if (artwork.isNull()) {
    return {};
  }

  QSaveFile saveFile(artworkPath);
  if (!saveFile.open(QIODevice::WriteOnly) || !artwork.save(&saveFile, "PNG") ||
      !saveFile.commit()) {
    return {};
  }
  return artworkPath;
}
