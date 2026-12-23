#pragma once

#include <common-qt/async_asset_cache.h>
#include <common-qt/logging_network_access_manager.h>
#include <common-qt/lru_cache.h>
#include <common-qt/pending_network_tracker.h>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QBuffer>
#include <QImage>
#include <QImageIOHandler>
#include <QImageReader>
#include <QImageWriter>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPixmap>
#include <QSaveFile>
#include <QSet>
#include <QString>
#include <QUrl>

#include <functional>
#include <cmath>
#include <memory>
#include <utility>

namespace CommonUi {

/// Asynchronous image fetcher with memory and disk caching plus thumbnail
/// generation. Callback handlers keep the template header independent of moc.

class NetworkImageCache : public QObject {
public:
  using DiskPathResolver = std::function<QString(const QString &id, bool isThumbnail)>;
  using ImageLoadedHandler = std::function<void(const QString &id, const QPixmap &pixmap)>;
  using ThumbnailLoadedHandler = std::function<void(const QString &id, const QPixmap &pixmap)>;
  using LoadFailedHandler = std::function<void(const QString &id, const QString &error)>;

  explicit NetworkImageCache(const QString &cacheDir = QString(), QObject *parent = nullptr);

  ~NetworkImageCache() override;

  void setImageLoadedHandler(ImageLoadedHandler handler);

  void setThumbnailLoadedHandler(ThumbnailLoadedHandler handler);

  void setLoadFailedHandler(LoadFailedHandler handler);

  void setCacheDirectory(const QString &dir);

  QString cacheDirectory() const { return m_cacheDir; }

  /// Custom resolvers receive the normalized logical ID and must keep their
  /// returned path within the intended cache root.
  void setDiskPathResolver(DiskPathResolver resolver);

  void setMaxImageWidth(int width) { m_maxImageWidth = width; }
  int maxImageWidth() const { return m_maxImageWidth; }

  /// Maximum encoded image response size, in bytes; oversized responses are aborted.
  void setMaxDownloadBytes(qint64 bytes) { m_maxDownloadBytes = qMax<qint64>(0, bytes); }
  qint64 maxDownloadBytes() const { return m_maxDownloadBytes; }

  void setThumbnailSize(const QSize &size) { m_thumbnailSize = size; }
  QSize thumbnailSize() const { return m_thumbnailSize; }

  /// Skips the `<cache dir>/thumbnails` copy for permanent images. Meant for
  /// caches whose callers never ask for a thumbnail: the copy there is larger
  /// than the picture and nothing reads it.
  void setThumbnailGeneration(bool enabled) { m_generateThumbnails = enabled; }
  bool thumbnailGeneration() const { return m_generateThumbnails; }

  /// Total in-memory budget shared by full posters, thumbnails, and transient results.
  void setMemoryBudget(qint64 bytes);

  /// Total configured in-memory budget, in bytes.
  qint64 memoryBudget() const { return m_memoryBudget; }

  static QString normalizeKey(const QString &id);

  QString resolveDiskPath(const QString &id, bool isThumbnail) const;

  QString diskPath(const QString &id, bool isThumbnail = false) const;

  bool isInMemory(const QString &id) const;

  /// Corrupt files are evicted so the next request re-downloads them.
  bool isOnDisk(const QString &id) const;

  bool isTransient(const QString &id) const;

  QPixmap cached(const QString &id) const;

  /// Returns an in-memory/on-disk image if present, otherwise queues `url` and
  /// returns an empty pixmap. `id` defaults to the URL text.
  QPixmap cachedOrRequest(const QUrl &url, const QString &id = QString(),
                          bool permanent = true);

  QPixmap cachedThumbnail(const QString &id) const;

  void requestThumbnail(const QString &id);

  void request(const QUrl &url, const QString &id = QString(), bool permanent = true);

  void requestTransient(const QUrl &url, const QString &id);

  void promoteToPermanent(const QString &id);

  void pruneMemory(const QSet<QString> &keepIds);

  /// Thumbnails whose rows are currently painted. They survive the thumbnail
  /// cache's LRU/byte-budget eviction, so scrolling one panel cannot blank the
  /// visible cards of another.
  void setPinnedThumbnails(const QSet<QString> &ids);

  void clearMemory();

  bool saveImageDirect(const QString &id, const QImage &image, bool permanent = true);

private:
  static constexpr qint64 kDefaultMemoryBudget = 64LL * 1024 * 1024;
  static constexpr qint64 kMaxDownloadBytes = 24LL * 1024 * 1024;
  static constexpr qint64 kMaxDecodedPixels = 16LL * 1024 * 1024;

  QImage decodeBoundedImage(const QByteArray &data, QString *error) const;

  QImage loadBoundedImage(const QString &path, QString *error = nullptr) const;

  QImage decodeBoundedImage(QImageReader &reader, QString *error) const;

  QImage makeThumbnail(const QImage &image) const;

  /// Drops every representation of a corrupt entry.
  void evictDiskEntry(const QString &key) const;

  /// QSaveFile keeps the previous poster if this write is interrupted.
  bool saveJpeg(const QString &path, const QImage &img, int quality) const;

  /// Worker-thread half of the thumbnail cache: QImage only, never QPixmap.
  QImage loadThumbnail(const QString &key) const;

  /// Activates a decoded image; disk persistence is the caller's job.
  void deliverImage(const QString &key, const QImage &img, bool transient,
                    const QImage *thumbnail = nullptr);

  void saveTransient(const QString &key, const QImage &img);

  /// Returns whether the image reached disk; delivery happens either way.
  bool writePermanent(const QString &key, const QImage &img);

  QString m_cacheDir;
  DiskPathResolver m_diskPathResolver;
  ImageLoadedHandler m_imageLoadedHandler;
  ThumbnailLoadedHandler m_thumbnailLoadedHandler;
  LoadFailedHandler m_loadFailedHandler;
  int m_maxImageWidth = 0;
  bool m_generateThumbnails = true;
  QSize m_thumbnailSize{64, 88};
  qint64 m_memoryBudget = kDefaultMemoryBudget;
  qint64 m_maxDownloadBytes = kMaxDownloadBytes;

  LoggingNetworkAccessManager m_nam;
  QSet<QNetworkReply *> m_activeReplies;
  QSet<QString> m_activeRequests;
  mutable LruCache<QString, QPixmap> m_transientPosters{48};
  mutable LruCache<QString, QPixmap> m_memCache{48};
  AsyncAssetCache<QString, QImage> *m_thumbnailCache = nullptr;
};

}
