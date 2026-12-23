#include <common-qt/network_image_cache.h>

#include <QThread>

namespace CommonUi {

NetworkImageCache::NetworkImageCache(const QString &cacheDir, QObject *parent)
    : QObject(parent), m_cacheDir(cacheDir) {
  m_nam.setLogSource(QStringLiteral("image cache"));
  PendingNetworkTracker::instance().registerManager(&m_nam);

  const auto pixmapBytes = [](const QString &key, const QPixmap &pm) {
    return static_cast<qint64>(pm.width()) * pm.height() * (pm.depth() / 8) +
           static_cast<qint64>(key.size()) * 2;
  };
  m_memCache.setSizeFunction(pixmapBytes);
  m_transientPosters.setSizeFunction(pixmapBytes);

  // The loader runs on a worker thread, where QPixmap must not be constructed
  // (it is a platform paint resource): the background cache holds QImage and
  // only the GUI thread turns it into a QPixmap here, in the ready handler.
  const auto imageBytes = [](const QString &key, const QImage &image) {
    return static_cast<qint64>(image.width()) * image.height() * (image.depth() / 8) +
           static_cast<qint64>(key.size()) * 2;
  };
  m_thumbnailCache = new AsyncAssetCache<QString, QImage>(
      [this](const QString &id) { return loadThumbnail(id); }, 64, 4, this);
  m_thumbnailCache->setSizeFunction(imageBytes);
  m_thumbnailCache->setReadyHandler([this](const QString &id, const QImage &image) {
    // Never cache an empty thumbnail: a later request must retry.
    if (image.isNull()) {
      if (m_thumbnailCache) {
        m_thumbnailCache->invalidate(id);
      }
      if (m_loadFailedHandler) {
        m_loadFailedHandler(id, QStringLiteral("Thumbnail could not be decoded"));
      }
      return;
    }
    if (m_thumbnailLoadedHandler) {
      m_thumbnailLoadedHandler(id, QPixmap::fromImage(image));
    }
  });
  setMemoryBudget(kDefaultMemoryBudget);
}

NetworkImageCache::~NetworkImageCache() {
  m_imageLoadedHandler = {};
  m_thumbnailLoadedHandler = {};
  m_loadFailedHandler = {};

  const QSet<QNetworkReply *> activeReplies = m_activeReplies;
  m_activeReplies.clear();
  for (QNetworkReply *reply : activeReplies) {
    if (reply) {
      QObject::disconnect(reply, nullptr, this, nullptr);
      reply->abort();
      reply->deleteLater();
    }
  }
  // The thumbnail worker's loader calls back into this object. Join it while
  // this object's state is still alive; QObject would otherwise delete the
  // child cache after this class's members have already been destroyed.
  delete m_thumbnailCache;
  m_thumbnailCache = nullptr;
  m_transientPosters.clear();
}

void NetworkImageCache::setImageLoadedHandler(ImageLoadedHandler handler) {
  m_imageLoadedHandler = std::move(handler);
}

void NetworkImageCache::setThumbnailLoadedHandler(ThumbnailLoadedHandler handler) {
  m_thumbnailLoadedHandler = std::move(handler);
}

void NetworkImageCache::setLoadFailedHandler(LoadFailedHandler handler) {
  m_loadFailedHandler = std::move(handler);
}

void NetworkImageCache::setCacheDirectory(const QString &dir) {
  m_cacheDir = dir;
  if (!m_cacheDir.isEmpty()) {
    QDir().mkpath(m_cacheDir);
    QDir().mkpath(m_cacheDir + QStringLiteral("/thumbnails"));
  }
}

void NetworkImageCache::setDiskPathResolver(DiskPathResolver resolver) {
  m_diskPathResolver = std::move(resolver);
}

void NetworkImageCache::setMemoryBudget(qint64 bytes) {
  // Share the memory budget across full posters, thumbnails, and transient results.
  m_memoryBudget = qMax<qint64>(1, bytes);
  const qint64 fullPosterBudget = m_memoryBudget / 2;
  const qint64 thumbnailBudget = m_memoryBudget / 4;
  const qint64 transientBudget = m_memoryBudget - fullPosterBudget - thumbnailBudget;
  m_memCache.setCapacity(fullPosterBudget > 0 ? 48 : 0);
  m_transientPosters.setCapacity(transientBudget > 0 ? 48 : 0);
  if (fullPosterBudget > 0) {
    m_memCache.setByteBudget(fullPosterBudget);
  }
  if (transientBudget > 0) {
    m_transientPosters.setByteBudget(transientBudget);
  }
  if (m_thumbnailCache) {
    m_thumbnailCache->setCapacity(thumbnailBudget > 0 ? 64 : 0);
    if (thumbnailBudget > 0) {
      m_thumbnailCache->setByteBudget(thumbnailBudget);
    }
  }
}

QString NetworkImageCache::normalizeKey(const QString &id) {
  return id.trimmed().toLower();
}

QString NetworkImageCache::resolveDiskPath(const QString &id, bool isThumbnail) const {
  const QString key = normalizeKey(id);
  if (key.isEmpty()) {
    return {};
  }
  if (m_diskPathResolver) {
    return m_diskPathResolver(key, isThumbnail);
  }
  if (m_cacheDir.isEmpty()) {
    return {};
  }
  const QString dir = isThumbnail ? m_cacheDir + QStringLiteral("/thumbnails") : m_cacheDir;
  const QString fileKey = QString::fromLatin1(key.toUtf8().toHex());
  return dir + QStringLiteral("/") + fileKey + QStringLiteral(".jpg");
}

QString NetworkImageCache::diskPath(const QString &id, bool isThumbnail) const {
  const QString path = resolveDiskPath(id, isThumbnail);
  return (!path.isEmpty() && QFile::exists(path)) ? path : QString();
}

bool NetworkImageCache::isInMemory(const QString &id) const {
  return m_memCache.contains(normalizeKey(id));
}

bool NetworkImageCache::isOnDisk(const QString &id) const {
  const QString key = normalizeKey(id);
  if (key.isEmpty()) {
    return false;
  }
  const QString path = resolveDiskPath(key, false);
  if (path.isEmpty() || !QFile::exists(path)) {
    return false;
  }
  QImageReader reader(path);
  if (reader.canRead()) {
    return true;
  }
  evictDiskEntry(key);
  return false;
}

bool NetworkImageCache::isTransient(const QString &id) const {
  return m_transientPosters.contains(normalizeKey(id));
}

QPixmap NetworkImageCache::cached(const QString &id) const {
  const QString key = normalizeKey(id);
  if (key.isEmpty()) {
    return {};
  }
  if (auto found = m_memCache.get(key)) {
    return *found;
  }
  const QString path = resolveDiskPath(key, false);
  if (!path.isEmpty() && QFile::exists(path)) {
    const QImage image = loadBoundedImage(path);
    if (!image.isNull()) {
      const QPixmap pm = QPixmap::fromImage(image);
      m_memCache.insert(key, pm);
      return pm;
    }
    QImageReader reader(path);
    if (!reader.canRead()) {
      evictDiskEntry(key);
    }
  }
  if (auto found = m_transientPosters.get(key)) {
    return *found;
  }
  return {};
}

QPixmap NetworkImageCache::cachedOrRequest(const QUrl &url, const QString &id,
                                           bool permanent) {
  const QString key = id.trimmed().isEmpty() ? url.toString() : id;
  if (key.isEmpty()) {
    return {};
  }
  const QPixmap image = cached(key);
  if (image.isNull()) {
    if (permanent) {
      request(url, key, true);
    } else {
      requestTransient(url, key);
    }
  }
  return image;
}

QPixmap NetworkImageCache::cachedThumbnail(const QString &id) const {
  const QString key = normalizeKey(id);
  if (key.isEmpty() || !m_thumbnailCache) {
    return {};
  }
  if (auto found = m_thumbnailCache->get(key)) {
    return QPixmap::fromImage(*found);
  }
  return {};
}

void NetworkImageCache::requestThumbnail(const QString &id) {
  const QString key = normalizeKey(id);
  if (key.isEmpty() || !m_thumbnailCache) {
    return;
  }
  if (m_thumbnailCache->contains(key) || m_thumbnailCache->isLoading(key)) {
    // Re-deliver cached thumbnails through the ready handler.
    m_thumbnailCache->request(key);
    return;
  }
  if (auto found = m_transientPosters.get(key)) {
    const QImage thumb = makeThumbnail(found->toImage());
    if (!thumb.isNull()) {
      m_thumbnailCache->insert(key, thumb);
      if (m_thumbnailLoadedHandler) {
        m_thumbnailLoadedHandler(key, QPixmap::fromImage(thumb));
      }
    }
    return;
  }
  const QString thumbPath = resolveDiskPath(key, true);
  const QString fullPath = resolveDiskPath(key, false);
  if ((!thumbPath.isEmpty() && QFile::exists(thumbPath)) ||
      (!fullPath.isEmpty() && QFile::exists(fullPath))) {
    m_thumbnailCache->request(key);
  }
}

void NetworkImageCache::request(const QUrl &url, const QString &id, bool permanent) {
  Q_ASSERT(QThread::currentThread() == thread());
  if (!url.isValid() || url.isEmpty()) {
    return;
  }
  const QString key = id.trimmed().isEmpty()
                          ? QString::fromLatin1(
                                QCryptographicHash::hash(url.toEncoded(), QCryptographicHash::Sha1).toHex())
                          : normalizeKey(id);
  if (key.isEmpty() || m_activeRequests.contains(key)) {
    return;
  }
  if (isInMemory(key) || (!permanent && isTransient(key)) || isOnDisk(key)) {
    return;
  }

  m_activeRequests.insert(key);

  QNetworkRequest req(url);
  req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Mozilla/5.0"));
  req.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                   QNetworkRequest::NoLessSafeRedirectPolicy);

  QNetworkReply *reply = m_nam.get(req);
  m_activeReplies.insert(reply);

  // Bound both known Content-Length responses and chunked transfers. The
  // progress signal can arrive after a network chunk has been buffered, but
  // aborting here prevents the rest of an oversized response being retained.
  const qint64 downloadLimit = m_maxDownloadBytes;
  auto oversized = std::make_shared<bool>(false);
  connect(reply, &QNetworkReply::metaDataChanged, this, [reply, oversized, downloadLimit]() {
    const qint64 length = reply->header(QNetworkRequest::ContentLengthHeader).toLongLong();
    if (length > downloadLimit) {
      *oversized = true;
      reply->abort();
    }
  });
  connect(reply, &QNetworkReply::downloadProgress, this,
          [reply, oversized, downloadLimit](qint64 received, qint64) {
            if (received > downloadLimit) {
              *oversized = true;
              reply->abort();
            }
          });

  connect(reply, &QNetworkReply::finished, this,
          [this, reply, key, permanent, oversized, downloadLimit]() {
    m_activeReplies.remove(reply);
    reply->deleteLater();
    m_activeRequests.remove(key);

    if (*oversized) {
      if (m_loadFailedHandler) {
        m_loadFailedHandler(
            key, QStringLiteral("Image response exceeds the %1 byte limit").arg(downloadLimit));
      }
      return;
    }

    if (reply->error() != QNetworkReply::NoError) {
      if (m_loadFailedHandler) {
        m_loadFailedHandler(key, reply->errorString());
      }
      return;
    }

    const QByteArray data = reply->readAll();
    if (data.size() > downloadLimit) {
      if (m_loadFailedHandler) {
        m_loadFailedHandler(
            key, QStringLiteral("Image response exceeds the %1 byte limit").arg(downloadLimit));
      }
      return;
    }
    QString decodeError;
    QImage img = decodeBoundedImage(data, &decodeError);
    if (img.isNull()) {
      if (m_loadFailedHandler) {
        m_loadFailedHandler(key, decodeError);
      }
      return;
    }

    if (m_maxImageWidth > 0 && img.width() > m_maxImageWidth) {
      img = img.scaledToWidth(m_maxImageWidth, Qt::SmoothTransformation);
    }

    if (!permanent) {
      saveTransient(key, img);
    } else {
      writePermanent(key, img);
    }
  });
}

void NetworkImageCache::requestTransient(const QUrl &url, const QString &id) {
  request(url, id, false);
}

void NetworkImageCache::promoteToPermanent(const QString &id) {
  const QString key = normalizeKey(id);
  const auto image = m_transientPosters.get(key);
  if (!image) {
    return;
  }

  if (!writePermanent(key, image->toImage())) {
    return;
  }

  m_memCache.remove(key);
}

void NetworkImageCache::pruneMemory(const QSet<QString> &keepIds) {
  QSet<QString> normalized;
  normalized.reserve(keepIds.size());
  for (const QString &id : keepIds) {
    normalized.insert(normalizeKey(id));
  }
  m_memCache.removeIf([&normalized](const QString &key) { return !normalized.contains(key); });
}

void NetworkImageCache::setPinnedThumbnails(const QSet<QString> &ids) {
  if (!m_thumbnailCache) {
    return;
  }
  QSet<QString> normalized;
  normalized.reserve(ids.size());
  for (const QString &id : ids) {
    const QString key = normalizeKey(id);
    if (!key.isEmpty()) {
      normalized.insert(key);
    }
  }
  m_thumbnailCache->setPinnedKeys(std::move(normalized));
}

void NetworkImageCache::clearMemory() {
  m_memCache.clear();
  m_transientPosters.clear();
  if (m_thumbnailCache) {
    m_thumbnailCache->clear();
  }
}

bool NetworkImageCache::saveImageDirect(const QString &id, const QImage &image, bool permanent) {
  const QString key = normalizeKey(id);
  if (key.isEmpty() || image.isNull()) {
    return false;
  }
  QImage img = image;
  if (m_maxImageWidth > 0 && img.width() > m_maxImageWidth) {
    img = img.scaledToWidth(m_maxImageWidth, Qt::SmoothTransformation);
  }
  if (!permanent) {
    saveTransient(key, img);
    return true;
  }
  return writePermanent(key, img);
}

QImage NetworkImageCache::decodeBoundedImage(const QByteArray &data, QString *error) const {
  QBuffer buffer;
  buffer.setData(data);
  if (!buffer.open(QIODevice::ReadOnly)) {
    if (error) {
      *error = QStringLiteral("Failed to read image data");
    }
    return {};
  }

  QImageReader reader(&buffer);
  return decodeBoundedImage(reader, error);
}

QImage NetworkImageCache::loadBoundedImage(const QString &path, QString *error) const {
  QImageReader reader(path);
  reader.setAutoTransform(true);
  return decodeBoundedImage(reader, error);
}

QImage NetworkImageCache::decodeBoundedImage(QImageReader &reader, QString *error) const {
  reader.setAutoTransform(true);
  const QSize sourceSize = reader.size();
  const int maxWidth = m_maxImageWidth > 0 ? m_maxImageWidth : 4096;
  if (sourceSize.isValid()) {
    const qint64 sourcePixels = static_cast<qint64>(sourceSize.width()) * sourceSize.height();
    qreal scale = 1.0;
    if (sourceSize.width() > maxWidth) {
      scale = qMin(scale, static_cast<qreal>(maxWidth) / sourceSize.width());
    }
    if (sourcePixels > kMaxDecodedPixels) {
      scale = qMin(scale, std::sqrt(static_cast<qreal>(kMaxDecodedPixels) / sourcePixels));
    }
    if (scale < 1.0) {
      if (reader.supportsOption(QImageIOHandler::ScaledSize)) {
        reader.setScaledSize(QSize(qMax(1, qRound(sourceSize.width() * scale)),
                                   qMax(1, qRound(sourceSize.height() * scale))));
      } else if (sourcePixels > kMaxDecodedPixels) {
        if (error) {
          *error = QStringLiteral("Image dimensions exceed the decoder memory limit");
        }
        return {};
      }
    }
  }

  QImage image = reader.read();
  if (image.isNull()) {
    if (error) {
      *error = reader.errorString().isEmpty() ? QStringLiteral("Failed to decode image data")
                                              : reader.errorString();
    }
    return {};
  }
  if (image.width() > maxWidth) {
    image = image.scaledToWidth(maxWidth, Qt::SmoothTransformation);
  }
  const qint64 decodedPixels = static_cast<qint64>(image.width()) * image.height();
  if (decodedPixels > kMaxDecodedPixels) {
    if (error) {
      *error = QStringLiteral("Image dimensions exceed the decoder memory limit");
    }
    return {};
  }
  return image;
}

QImage NetworkImageCache::makeThumbnail(const QImage &image) const {
  if (image.isNull() || !m_thumbnailSize.isValid() || m_thumbnailSize.isEmpty()) {
    return {};
  }
  const int w = m_thumbnailSize.width();
  const int h = m_thumbnailSize.height();
  const QImage scaled =
      image.scaled(w, h, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
  const int left = (scaled.width() - w) / 2;
  const int top = (scaled.height() - h) / 2;
  return scaled.copy(left, top, w, h);
}

void NetworkImageCache::evictDiskEntry(const QString &key) const {
  const QString fullPath = resolveDiskPath(key, false);
  if (!fullPath.isEmpty()) {
    QFile::remove(fullPath);
  }
  const QString thumbPath = resolveDiskPath(key, true);
  if (!thumbPath.isEmpty()) {
    QFile::remove(thumbPath);
  }
  m_memCache.remove(key);
  m_transientPosters.remove(key);
  if (m_thumbnailCache) {
    m_thumbnailCache->invalidate(key);
  }
}

bool NetworkImageCache::saveJpeg(const QString &path, const QImage &img, int quality) const {
  if (path.isEmpty() || img.isNull()) {
    return false;
  }
  if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
    return false;
  }
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly)) {
    return false;
  }
  QImageWriter writer(&file, "JPEG");
  writer.setQuality(quality);
  if (!writer.write(img)) {
    file.cancelWriting();
    return false;
  }
  return file.commit();
}

QImage NetworkImageCache::loadThumbnail(const QString &key) const {
  const QString thumbPath = resolveDiskPath(key, true);
  if (!thumbPath.isEmpty() && QFile::exists(thumbPath)) {
    QImage thumb = loadBoundedImage(thumbPath);
    if (!thumb.isNull()) {
      if (thumb.size() != m_thumbnailSize) {
        thumb = makeThumbnail(thumb);
        if (!thumb.isNull()) {
          saveJpeg(thumbPath, thumb, 82);
        }
      }
      return thumb;
    }
    // A truncated thumbnail must not mask the healthy full poster.
    QImageReader reader(thumbPath);
    if (!reader.canRead()) {
      QFile::remove(thumbPath);
    }
  }
  const QString fullPath = resolveDiskPath(key, false);
  if (!fullPath.isEmpty() && QFile::exists(fullPath)) {
    QImage img = loadBoundedImage(fullPath);
    if (!img.isNull()) {
      const QImage thumb = makeThumbnail(img);
      if (!thumb.isNull() && !thumbPath.isEmpty()) {
        saveJpeg(thumbPath, thumb, 82);
      }
      return thumb;
    }
    QImageReader reader(fullPath);
    if (!reader.canRead()) {
      QFile::remove(fullPath);
    }
  }
  return {};
}

void NetworkImageCache::deliverImage(const QString &key, const QImage &img, bool transient,
                                    const QImage *thumbnail) {
  if (key.isEmpty() || img.isNull()) {
    return;
  }
  const QPixmap pm = QPixmap::fromImage(img);
  if (transient) {
    m_transientPosters.insert(key, pm);
  } else {
    m_memCache.insert(key, pm);
  }

  const QImage thumb = thumbnail ? *thumbnail : makeThumbnail(img);
  if (!thumb.isNull()) {
    if (m_thumbnailCache) {
      m_thumbnailCache->insert(key, thumb);
    }
    if (m_thumbnailLoadedHandler) {
      m_thumbnailLoadedHandler(key, QPixmap::fromImage(thumb));
    }
  }
  if (m_imageLoadedHandler) {
    m_imageLoadedHandler(key, pm);
  }
}

void NetworkImageCache::saveTransient(const QString &key, const QImage &img) {
  deliverImage(key, img, true);
}

bool NetworkImageCache::writePermanent(const QString &key, const QImage &img) {
  if (key.isEmpty() || img.isNull()) {
    return false;
  }

  const QString path = resolveDiskPath(key, false);
  bool persisted = false;
  QImage thumbnail;
  if (!path.isEmpty() && saveJpeg(path, img, 85)) {
    persisted = true;
    if (m_generateThumbnails) {
      thumbnail = makeThumbnail(img);
      const QString thumbPath = resolveDiskPath(key, true);
      if (!thumbnail.isNull() && !thumbPath.isEmpty()) {
        saveJpeg(thumbPath, thumbnail, 82);
      }
    }
  }

  deliverImage(key, img, false, thumbnail.isNull() ? nullptr : &thumbnail);
  return persisted;
}

} // namespace CommonUi
