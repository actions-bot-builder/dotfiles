#include "common-qt/thumbnail_manager.h"

#include <common-qt/prelude.h>
#include <QImageReader>
#include <QStandardPaths>

namespace CommonUi {

namespace {

// Thumbnail decoding is bursty: a large media folder can paint hundreds of
// rows at once. Keep the pool small and cap queued work so browsing never
// spawns a thread per visible row. Rows request thumbnails while painting, so
// requests that arrive here are already the visible (or just-scrolled) rows.
constexpr int kThumbnailWorkerThreads = 2;
constexpr int kMaxPendingThumbnails = 64;

QHash<QString, QString> pngTextMetadata(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  const QByteArray png = file.readAll();
  if (!png.startsWith(QByteArray::fromHex("89504e470d0a1a0a"))) {
    return {};
  }

  QHash<QString, QString> metadata;
  qsizetype offset = 8;
  while (offset + 12 <= png.size()) {
    const auto byte = [&png](qsizetype index) {
      return static_cast<quint32>(static_cast<unsigned char>(png.at(index)));
    };
    const quint32 length = (byte(offset) << 24) | (byte(offset + 1) << 16) |
                           (byte(offset + 2) << 8) | byte(offset + 3);
    if (length > static_cast<quint32>(png.size() - offset - 12)) {
      return {};
    }
    const QByteArray type = png.mid(offset + 4, 4);
    if (type == "tEXt") {
      const QByteArray data = png.mid(offset + 8, length);
      const qsizetype separator = data.indexOf('\0');
      if (separator > 0) {
        metadata.insert(QString::fromLatin1(data.first(separator)),
                        QString::fromLatin1(data.mid(separator + 1)));
      }
    }
    offset += static_cast<qsizetype>(length) + 12;
    if (type == "IEND") {
      break;
    }
  }
  return metadata;
}

}
ThumbnailTask::ThumbnailTask(QString filePath, QString cachePath)
    : m_filePath(std::move(filePath)), m_cachePath(std::move(cachePath)) {
  setAutoDelete(true);
}

void ThumbnailTask::run() {
  QDir().mkpath(QFileInfo(m_cachePath).absolutePath());
  if (QFile::exists(m_cachePath)) {
    QImage image(m_cachePath);
    if (!image.isNull()) {
      emit ready(m_filePath, image);
      return;
    }
  }

  QProcess proc;
  QStringList args = {"-i", m_filePath, "-o", m_cachePath, "-s", "96", "-q",
                      "3"};

  proc.start("ffmpegthumbnailer", args);
  if (proc.waitForFinished(1200) && proc.exitCode() == 0 &&
      QFile::exists(m_cachePath)) {
    QImage image(m_cachePath);
    if (!image.isNull()) {
      emit ready(m_filePath, image);
      return;
    }
  }

  proc.start("ffmpeg",
             QStringList() << "-ss" << "00:00:05" << "-i" << m_filePath
                           << "-vframes" << "1" << "-vf"
                           << "scale=96:54:force_original_aspect_ratio=decrease"
                           << "-q:v" << "5" << "-y" << m_cachePath);

  if (proc.waitForFinished(2000) && proc.exitCode() == 0 &&
      QFile::exists(m_cachePath)) {
    QImage image(m_cachePath);
    if (!image.isNull()) {
      emit ready(m_filePath, image);
      return;
    }
  }

  emit ready(m_filePath, QImage());
}

ThumbnailManager::ThumbnailManager(QObject *parent)
    : QObject(parent),
      m_cacheDir(QStandardPaths::writableLocation(QStandardPaths::CacheLocation) +
                 "/thumbnails") {
  QDir().mkpath(m_cacheDir);
  m_pool.setMaxThreadCount(kThumbnailWorkerThreads);
  // Let idle decoder threads expire instead of pinning two stacks for the
  // whole session.
  m_pool.setExpiryTimeout(30000);
}

QString ThumbnailManager::getSystemXdgThumbnail(const QString &filePath) const {
  const QString canonical = QFileInfo(filePath).canonicalFilePath();
  if (canonical.isEmpty()) {
    return {};
  }

  const QByteArray fileUri = QUrl::fromLocalFile(canonical).toEncoded();
  const QString md5 = QString::fromLatin1(
      QCryptographicHash::hash(fileUri, QCryptographicHash::Md5).toHex());

  const QString thumbnailRoot =
      QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) +
      "/thumbnails";
  const QStringList paths = {
      thumbnailRoot + "/normal/" + md5 + ".png",
      thumbnailRoot + "/large/" + md5 + ".png",
      thumbnailRoot + "/x-large/" + md5 + ".png"};

  for (const QString &p : paths) {
    QImageReader reader(p);
    const QImage image = reader.read();
    const auto metadata = pngTextMetadata(p);
    if (image.isNull() || metadata.value(QStringLiteral("Thumb::URI")) !=
                              QString::fromUtf8(fileUri)) {
      continue;
    }
    bool cacheMtimeValid = false;
    const qint64 cachedMtime = metadata.value(QStringLiteral("Thumb::MTime"))
                                   .toLongLong(&cacheMtimeValid);
    const qint64 sourceMtime = QFileInfo(canonical).lastModified().toSecsSinceEpoch();
    if (cacheMtimeValid && cachedMtime == sourceMtime) {
      return p;
    }
  }
  return {};
}

QString ThumbnailManager::cacheFilePath(const QString &filePath) const {
  const QString hash = QString::fromLatin1(
      QCryptographicHash::hash(filePath.toUtf8(), QCryptographicHash::Sha1)
          .toHex());
  return m_cacheDir + "/" + hash + ".jpg";
}

namespace {

qint64 pixmapBytes(const QPixmap &pixmap) {
  return static_cast<qint64>(pixmap.width()) * pixmap.height() *
         qMax(1, pixmap.depth() / 8);
}

}
void ThumbnailManager::store(const QString &filePath, const QPixmap &pixmap) {
  if (pixmap.isNull()) {
    return;
  }
  if (const auto previous = m_cache.constFind(filePath); previous != m_cache.constEnd()) {
    m_bytesUsed -= pixmapBytes(previous.value());
  }
  m_cache.insert(filePath, pixmap);
  m_sourceMtimes.insert(filePath, QFileInfo(filePath).lastModified());
  m_bytesUsed += pixmapBytes(pixmap);
  m_lastUsed.insert(filePath, ++m_clock);
  evictToBudget();
}

void ThumbnailManager::evictToBudget() {
  if (m_byteBudget <= 0) {
    return;
  }
  while (m_bytesUsed > m_byteBudget && !m_cache.isEmpty()) {
    auto oldest = m_lastUsed.begin();
    for (auto it = m_lastUsed.begin(); it != m_lastUsed.end(); ++it) {
      if (it.value() < oldest.value()) {
        oldest = it;
      }
    }
    const QString key = oldest.key();
    m_bytesUsed -= pixmapBytes(m_cache.value(key));
    m_cache.remove(key);
    m_lastUsed.remove(key);
    m_sourceMtimes.remove(key);
  }
}

void ThumbnailManager::setCacheDir(const QString &dir) {
  const QString cleaned = dir.trimmed();
  if (cleaned.isEmpty()) {
    return;
  }
  m_cacheDir = cleaned;
  QDir().mkpath(m_cacheDir);
}

void ThumbnailManager::setByteBudget(qint64 bytes) {
  m_byteBudget = qMax<qint64>(0, bytes);
  evictToBudget();
}

qint64 ThumbnailManager::bytesUsed() const { return m_bytesUsed; }

QPixmap ThumbnailManager::getThumbnail(const QString &filePath) {
  if (m_cache.contains(filePath)) {
    if (m_sourceMtimes.value(filePath) == QFileInfo(filePath).lastModified()) {
      m_lastUsed.insert(filePath, ++m_clock);
      return m_cache.value(filePath);
    }
    m_bytesUsed -= pixmapBytes(m_cache.value(filePath));
    m_cache.remove(filePath);
    m_lastUsed.remove(filePath);
    m_sourceMtimes.remove(filePath);
  }

  const QString xdgThumb = getSystemXdgThumbnail(filePath);
  if (!xdgThumb.isEmpty()) {
    QPixmap pm(xdgThumb);
    if (!pm.isNull()) {
      store(filePath, pm);
      return pm;
    }
  }

  const QString cachedFile = cacheFilePath(filePath);
  const QFileInfo sourceInfo(filePath);
  const QFileInfo cacheInfo(cachedFile);
  if (cacheInfo.exists() && sourceInfo.exists() &&
      cacheInfo.lastModified() >= sourceInfo.lastModified()) {
    QPixmap pm(cachedFile);
    if (!pm.isNull()) {
      store(filePath, pm);
      return pm;
    }
  }

  requestThumbnail(filePath);
  return {};
}

void ThumbnailManager::requestThumbnail(const QString &filePath) {
  if (m_pending.contains(filePath) || !QFileInfo::exists(filePath)) {
    return;
  }
  if (m_pending.size() >= kMaxPendingThumbnails) {
    return;
  }

  m_pending.insert(filePath);
  auto *task = new ThumbnailTask(filePath, cacheFilePath(filePath));
  connect(task, &ThumbnailTask::ready, this,
          &ThumbnailManager::onThumbnailReady);
  m_pool.start(task);
}

void ThumbnailManager::onThumbnailReady(const QString &filePath,
                                        const QImage &image) {
  m_pending.remove(filePath);
  store(filePath, QPixmap::fromImage(image));
  emit thumbnailLoaded(filePath);
}

}
