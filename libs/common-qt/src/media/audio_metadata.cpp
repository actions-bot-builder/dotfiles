#include "common-qt/audio_metadata.h"

#include "common-qt/file_mtime_guard.h"
#include "common-qt/image_utils.h"

#include <common-qt/prelude.h>
#include <QBuffer>
#include <QImageReader>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <QTemporaryFile>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <system_error>

namespace CommonUi {

namespace {

QString canonicalKey(const QString &key) {
  return key.trimmed().toUpper();
}

bool renameFile(const QString &source, const QString &destination) {
  std::error_code error;
  std::filesystem::rename(source.toStdString(), destination.toStdString(), error);
  return !error;
}

} // namespace

EmbeddedPicture EmbeddedPicture::frontCover(QByteArray imageData, QString mime, QString desc) {
  EmbeddedPicture pic;
  pic.data = std::move(imageData);
  pic.mimeType = mime.isEmpty() ? AudioMetadataUtils::detectImageMimeType(pic.data) : std::move(mime);
  pic.description = std::move(desc);
  pic.type = kTypeFrontCover;
  AudioMetadataUtils::populateImageDimensions(&pic);
  return pic;
}

QStringList AudioMetadata::values(const QString &key) const {
  const QString k = canonicalKey(key);
  if (properties.contains(k)) {
    return properties.value(k);
  }
  for (auto it = properties.constBegin(); it != properties.constEnd(); ++it) {
    if (it.key().compare(key.trimmed(), Qt::CaseInsensitive) == 0) {
      return it.value();
    }
  }
  return {};
}

QString AudioMetadata::value(const QString &key) const {
  const QStringList list = values(key);
  return list.isEmpty() ? QString() : list.first();
}

void AudioMetadata::setValues(const QString &key, const QStringList &vals) {
  const QString k = canonicalKey(key);
  if (k.isEmpty()) {
    return;
  }
  if (vals.isEmpty()) {
    removeKey(key);
  } else {
    properties.insert(k, vals);
  }
}

void AudioMetadata::setValue(const QString &key, const QString &val) {
  if (val.isEmpty()) {
    removeKey(key);
  } else {
    setValues(key, {val});
  }
}

void AudioMetadata::removeKey(const QString &key) {
  const QString target = key.trimmed();
  for (auto it = properties.begin(); it != properties.end();) {
    if (it.key().compare(target, Qt::CaseInsensitive) == 0) {
      it = properties.erase(it);
    } else {
      ++it;
    }
  }
}

QString AudioMetadata::title() const { return value(QStringLiteral("TITLE")); }
void AudioMetadata::setTitle(const QString &val) { setValue(QStringLiteral("TITLE"), val); }

QStringList AudioMetadata::artists() const { return values(QStringLiteral("ARTIST")); }
QString AudioMetadata::artist() const {
  return artists().join(QStringLiteral("; "));
}
void AudioMetadata::setArtist(const QString &val) { setValue(QStringLiteral("ARTIST"), val); }

QString AudioMetadata::album() const { return value(QStringLiteral("ALBUM")); }
void AudioMetadata::setAlbum(const QString &val) { setValue(QStringLiteral("ALBUM"), val); }

QString AudioMetadata::genre() const { return value(QStringLiteral("GENRE")); }
void AudioMetadata::setGenre(const QString &val) { setValue(QStringLiteral("GENRE"), val); }

QString AudioMetadata::date() const {
  const QString d = value(QStringLiteral("DATE"));
  return d.isEmpty() ? value(QStringLiteral("YEAR")) : d;
}
void AudioMetadata::setDate(const QString &val) {
  removeKey(QStringLiteral("YEAR"));
  setValue(QStringLiteral("DATE"), val);
}

int AudioMetadata::year() const {
  const QString d = date().trimmed();
  if (d.isEmpty()) {
    return 0;
  }
  static const QRegularExpression kYearRe(QStringLiteral("^(\\d{4})"));
  const QRegularExpressionMatch match = kYearRe.match(d);
  if (match.hasMatch()) {
    return match.captured(1).toInt();
  }
  bool ok = false;
  const int v = d.toInt(&ok);
  return ok && v > 0 ? v : 0;
}

void AudioMetadata::setYear(int val) {
  if (val <= 0) {
    removeKey(QStringLiteral("DATE"));
    removeKey(QStringLiteral("YEAR"));
    return;
  }
  // Preserve full ISO dates (e.g. "2024-05-12") when the year itself did not change.
  const QString existing = date().trimmed();
  if (year() == val && !existing.isEmpty()) {
    return;
  }
  setDate(QString::number(val));
}

int AudioMetadata::trackNumber() const {
  const QString raw = value(QStringLiteral("TRACKNUMBER")).trimmed();
  if (raw.isEmpty()) {
    return 0;
  }
  const int slash = raw.indexOf(QLatin1Char('/'));
  const QString numPart = slash >= 0 ? raw.left(slash) : raw;
  bool ok = false;
  const int n = numPart.toInt(&ok);
  return ok && n > 0 ? n : 0;
}

void AudioMetadata::setTrackNumber(int val) {
  if (val <= 0) {
    removeKey(QStringLiteral("TRACKNUMBER"));
    return;
  }
  const QString existing = value(QStringLiteral("TRACKNUMBER")).trimmed();
  const int slash = existing.indexOf(QLatin1Char('/'));
  if (slash >= 0) {
    setValue(QStringLiteral("TRACKNUMBER"),
             QString::number(val) + existing.mid(slash));
  } else {
    setValue(QStringLiteral("TRACKNUMBER"), QString::number(val));
  }
}

QString AudioMetadata::comment() const { return value(QStringLiteral("COMMENT")); }
void AudioMetadata::setComment(const QString &val) { setValue(QStringLiteral("COMMENT"), val); }

EmbeddedPicture AudioMetadata::frontCover() const {
  for (const EmbeddedPicture &pic : pictures) {
    if (!pic.isEmpty() && pic.type == EmbeddedPicture::kTypeFrontCover) {
      return pic;
    }
  }
  for (const EmbeddedPicture &pic : pictures) {
    if (!pic.isEmpty()) {
      return pic;
    }
  }
  return {};
}

void AudioMetadata::replaceFrontCover(const EmbeddedPicture &picture) {
  if (picture.isEmpty()) {
    removeFrontCover();
    return;
  }
  EmbeddedPicture replacement = picture;
  if (replacement.type == EmbeddedPicture::kTypeOther) {
    replacement.type = EmbeddedPicture::kTypeFrontCover;
  }
  if (replacement.mimeType.isEmpty()) {
    replacement.mimeType = AudioMetadataUtils::detectImageMimeType(replacement.data);
  }
  AudioMetadataUtils::populateImageDimensions(&replacement);

  bool replaced = false;
  QList<EmbeddedPicture> next;
  next.reserve(pictures.size() + 1);
  for (const EmbeddedPicture &existing : pictures) {
    if (existing.type == EmbeddedPicture::kTypeFrontCover) {
      if (!replaced) {
        next.append(replacement);
        replaced = true;
      }
    } else {
      next.append(existing);
    }
  }
  if (!replaced) {
    next.prepend(replacement);
  }
  pictures = std::move(next);
}

void AudioMetadata::removeFrontCover() {
  QList<EmbeddedPicture> next;
  next.reserve(pictures.size());
  for (const EmbeddedPicture &pic : pictures) {
    if (pic.type == EmbeddedPicture::kTypeFrontCover) {
      continue;
    }
    next.append(pic);
  }
  pictures = std::move(next);
}

void AudioMetadata::removeAllPictures() {
  pictures.clear();
}

void AudioMetadata::stripInvalidatedAudioTags(bool keepAlbumReplayGain) {
  static const QStringList kAlwaysStrip = {
      QStringLiteral("REPLAYGAIN_TRACK_GAIN"),
      QStringLiteral("REPLAYGAIN_TRACK_PEAK"),
      QStringLiteral("REPLAYGAIN_TRACK_RANGE"),
      QStringLiteral("REPLAYGAIN_REFERENCE_LOUDNESS"),
      QStringLiteral("R128_TRACK_GAIN"),
      QStringLiteral("ACOUSTID_ID"),
      QStringLiteral("ACOUSTID_FINGERPRINT"),
      QStringLiteral("CHROMAPRINT"),
      QStringLiteral("FINGERPRINT"),
      QStringLiteral("MUSICIP_PUID"),
      QStringLiteral("CUESHEET"),
  };
  for (const QString &key : kAlwaysStrip) {
    removeKey(key);
  }
  if (!keepAlbumReplayGain) {
    removeKey(QStringLiteral("REPLAYGAIN_ALBUM_GAIN"));
    removeKey(QStringLiteral("REPLAYGAIN_ALBUM_PEAK"));
    removeKey(QStringLiteral("REPLAYGAIN_ALBUM_RANGE"));
    removeKey(QStringLiteral("R128_ALBUM_GAIN"));
  }
}

namespace AudioMetadataUtils {

QString detectImageMimeType(const QByteArray &imageData) {
  if (imageData.isEmpty()) {
    return {};
  }
  const QString mime = QMimeDatabase().mimeTypeForData(imageData).name();
  return mime.startsWith(QLatin1String("image/")) ? mime : QString();
}

void populateImageDimensions(EmbeddedPicture *picture) {
  if (!picture || picture->data.isEmpty() ||
      (picture->width > 0 && picture->height > 0)) {
    return;
  }
  QBuffer buf(&picture->data);
  if (!buf.open(QIODevice::ReadOnly)) {
    return;
  }
  QImageReader reader(&buf);
  const QSize size = reader.size();
  if (size.isValid()) {
    picture->width = size.width();
    picture->height = size.height();
  }
}

QImage thumbnailFromBytes(const QByteArray &bytes, int sidePx) {
  if (bytes.isEmpty() || sidePx <= 0) {
    return {};
  }
  QByteArray copy = bytes;
  QBuffer device(&copy);
  if (!device.open(QIODevice::ReadOnly)) {
    return {};
  }

  QImageReader reader;
  reader.setDevice(&device);
  reader.setAutoTransform(true);

  const QSize dimensions = reader.size();
  if (dimensions.isEmpty()) {
    return {};
  }

  const int shortSide = std::min(dimensions.width(), dimensions.height());
  if (shortSide > sidePx) {
    const qreal factor = static_cast<qreal>(sidePx) / shortSide;
    reader.setScaledSize(QSize(std::max(1, qRound(dimensions.width() * factor)),
                               std::max(1, qRound(dimensions.height() * factor))));
  }

  const QImage image = reader.read();
  if (image.isNull()) {
    return {};
  }

  QImage thumb = ImageUtils::centerCropSquare(image, sidePx);
  if (thumb.width() != sidePx) {
    thumb = thumb.scaled(sidePx, sidePx, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
  }
  return thumb.convertToFormat(QImage::Format_RGB16);
}

QImage thumbnailFromPicture(const EmbeddedPicture &picture, int sidePx) {
  return thumbnailFromBytes(picture.data, sidePx);
}

bool atomicRewriteFile(const QString &filePath,
                       const std::function<bool(const QString &tempPath, QString *error)> &mutate,
                       bool preserveMtime, QString *error) {
  const QString targetFile = QFileInfo(filePath).canonicalFilePath();
  if (targetFile.isEmpty() || !mutate) {
    if (error) {
      *error = QStringLiteral("File does not exist: %1").arg(filePath);
    }
    return false;
  }

  const QFileInfo info(targetFile);
  QFile source(targetFile);
  if (!source.open(QIODevice::ReadOnly)) {
    if (error) {
      *error = QStringLiteral("Cannot open %1 for reading: %2")
                   .arg(targetFile, source.errorString());
    }
    return false;
  }

  QString tempTemplate = info.absolutePath() + QStringLiteral("/.commonqt-meta-XXXXXX");
  if (!info.suffix().isEmpty()) {
    tempTemplate += QLatin1Char('.') + info.suffix();
  }
  QTemporaryFile temp(tempTemplate);
  temp.setAutoRemove(false);
  if (!temp.open()) {
    if (error) {
      *error = QStringLiteral("Cannot create temporary file in %1").arg(info.absolutePath());
    }
    return false;
  }
  const QString tempPath = temp.fileName();

  auto fail = [&tempPath, error](const QString &msg) {
    QFile::remove(tempPath);
    if (error && error->isEmpty()) {
      *error = msg;
    }
    return false;
  };

  QByteArray buffer(1 << 20, '\0');
  while (true) {
    const qint64 n = source.read(buffer.data(), buffer.size());
    if (n < 0) {
      return fail(QStringLiteral("Read error copying %1").arg(targetFile));
    }
    if (n == 0) {
      break;
    }
    if (temp.write(buffer.constData(), n) != n) {
      return fail(QStringLiteral("Write error staging temporary copy of %1").arg(targetFile));
    }
  }
  if (!temp.flush()) {
    return fail(QStringLiteral("Flush failed on temporary copy of %1").arg(targetFile));
  }
  temp.close();
  if (!QFile::setPermissions(tempPath, source.permissions())) {
    return fail(QStringLiteral("Could not preserve permissions on %1").arg(tempPath));
  }
  source.close();

  std::unique_ptr<FileMtimeGuard> mtimeGuard;
  if (preserveMtime) {
    mtimeGuard = std::make_unique<FileMtimeGuard>(targetFile);
  }

  QString mutateError;
  if (!mutate(tempPath, &mutateError)) {
    if (mtimeGuard) {
      mtimeGuard->dismiss();
    }
    if (error && !mutateError.isEmpty()) {
      *error = mutateError;
    }
    return fail(QStringLiteral("Metadata mutation failed on %1").arg(targetFile));
  }

  if (!renameFile(tempPath, targetFile)) {
    if (mtimeGuard) {
      mtimeGuard->dismiss();
    }
    return fail(QStringLiteral("Could not atomically replace %1").arg(targetFile));
  }

  return true;
}

} // namespace AudioMetadataUtils

} // namespace CommonUi
