#include <common-qt/network_image_cache.h>
#include <mock_http_server.h>

#include <QBuffer>
#include <QElapsedTimer>
#include <QImage>
#include <QSemaphore>
#include <QThread>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>
#include <memory>
#include <thread>

namespace {

QByteArray pngImage(const QSize &size) {
  QImage image(size, QImage::Format_ARGB32);
  image.fill(QColor(24, 96, 160, 255));
  QByteArray bytes;
  QBuffer buffer(&bytes);
  if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) {
    return {};
  }
  return bytes;
}

QUrl imageUrl(const MockHttpServer &server) {
  return QUrl(QStringLiteral("http://127.0.0.1:%1/poster.png").arg(server.serverPort()));
}

} // namespace

class NetworkImageCacheTest : public QObject {
  Q_OBJECT

private slots:
  void transientPostersStayWithinTheConfiguredBudget();
  void networkImagesAreScaledBeforeTheyReachTheCache();
  void diskImagesAreBoundedBeforeEnteringMemoryCache();
  void diskThumbnailsAreResizedToTheRequestedFootprint();
  void oversizedNetworkResponsesAreRejected();
  void chunkedOversizedResponsesAreRejected();
  void malformedImageDataIsReportedAndNotCached();
  void corruptDiskPostersAreEvictedAndRefetched();
  void corruptThumbnailsAreRegeneratedFromTheFullPoster();
  void defaultDiskPathsConfineUntrustedKeys();
  void activeRepliesAreDisconnectedBeforeTeardown();
  void thumbnailWorkerJoinsBeforeCacheStateIsDestroyed();
  void unreadableThumbnailAndPosterAreReported();
  void failedPermanentWritesStillDeliverFromMemory();
  void cachedThumbnailsAreDeliveredAgainWithoutReloading();
  void thumbnailGenerationCanBeTurnedOff();
  void cachedOrRequestReturnsAnAlreadyCachedPoster();
};

void NetworkImageCacheTest::transientPostersStayWithinTheConfiguredBudget() {
  CommonUi::NetworkImageCache cache;
  cache.setMemoryBudget(256 * 1024);
  QImage filledPoster(96, 96, QImage::Format_ARGB32);
  filledPoster.fill(QColor(160, 72, 24, 255));

  for (int i = 0; i < 8; ++i) {
    QVERIFY(cache.saveImageDirect(QStringLiteral("search-%1").arg(i), filledPoster, false));
  }

  QCOMPARE(cache.memoryBudget(), qint64(256 * 1024));
  QVERIFY(!cache.isTransient(QStringLiteral("search-0")));
  QVERIFY(cache.isTransient(QStringLiteral("search-7")));
  QVERIFY(cache.cached(QStringLiteral("search-0")).isNull());
  QVERIFY(!cache.cached(QStringLiteral("search-7")).isNull());
}

void NetworkImageCacheTest::networkImagesAreScaledBeforeTheyReachTheCache() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  const QByteArray image = pngImage(QSize(2048, 1024));
  QVERIFY(!image.isEmpty());
  server.responseHandler = [image](const MockHttpServer::Request &) {
    return CommonQtTest::httpResponse(200, "OK", image, "Content-Type: image/png\r\n");
  };

  QTemporaryDir cacheDir;
  QVERIFY(cacheDir.isValid());
  CommonUi::NetworkImageCache cache;
  cache.setCacheDirectory(cacheDir.path());
  cache.setMaxImageWidth(96);
  QSize loadedSize;
  cache.setImageLoadedHandler([&loadedSize](const QString &, const QPixmap &pixmap) {
    loadedSize = pixmap.size();
  });

  cache.request(imageUrl(server), QStringLiteral("scaled-poster"));
  QTRY_COMPARE_WITH_TIMEOUT(loadedSize.width(), 96, 3000);
  QCOMPARE(loadedSize.height(), 48);
  QCOMPARE(cache.cached(QStringLiteral("scaled-poster")).size(), QSize(96, 48));
  QVERIFY(!cache.diskPath(QStringLiteral("scaled-poster")).isEmpty());
}

void NetworkImageCacheTest::diskImagesAreBoundedBeforeEnteringMemoryCache() {
  QTemporaryDir cacheDir;
  QVERIFY(cacheDir.isValid());
  CommonUi::NetworkImageCache cache(cacheDir.path());
  cache.setMaxImageWidth(96);

  QImage source(QSize(2400, 1600), QImage::Format_ARGB32);
  QVERIFY(!source.isNull());
  source.fill(QColor(24, 96, 160, 255));
  const QString path = cache.resolveDiskPath(QStringLiteral("large-poster"), false);
  QVERIFY(source.save(path, "JPEG"));

  const QPixmap loaded = cache.cached(QStringLiteral("large-poster"));
  QCOMPARE(loaded.size(), QSize(96, 64));
  QCOMPARE(cache.cached(QStringLiteral("large-poster")).size(), QSize(96, 64));
}

/// Caches whose callers only ever ask for the picture itself -- the 32px artist
/// avatars -- must not leave a larger copy beside it, which in a synced directory
/// is pure bloat.
void NetworkImageCacheTest::thumbnailGenerationCanBeTurnedOff() {
  QTemporaryDir cacheDir;
  QVERIFY(cacheDir.isValid());
  CommonUi::NetworkImageCache cache(cacheDir.path());
  QVERIFY(cache.thumbnailGeneration());
  cache.setThumbnailGeneration(false);
  QVERIFY(!cache.thumbnailGeneration());

  QImage avatar(32, 32, QImage::Format_RGB32);
  avatar.fill(QColor(40, 40, 40));
  QVERIFY(cache.saveImageDirect(QStringLiteral("avatar"), avatar));

  QVERIFY(QFile::exists(cache.resolveDiskPath(QStringLiteral("avatar"), false)));
  QVERIFY(!QFile::exists(cache.resolveDiskPath(QStringLiteral("avatar"), true)));
  QVERIFY(!cache.cached(QStringLiteral("avatar")).isNull());
  QVERIFY(!cache.cachedThumbnail(QStringLiteral("avatar")).isNull());
}

void NetworkImageCacheTest::diskThumbnailsAreResizedToTheRequestedFootprint() {
  QTemporaryDir cacheDir;
  QVERIFY(cacheDir.isValid());
  CommonUi::NetworkImageCache cache(cacheDir.path());
  cache.setMaxImageWidth(96);
  cache.setThumbnailSize(QSize(64, 88));

  const QString path = cache.resolveDiskPath(QStringLiteral("large-thumbnail"), true);
  const QString directory = QFileInfo(path).absolutePath();
  QVERIFY(QDir().mkpath(directory));
  QImage source(QSize(2400, 1600), QImage::Format_ARGB32);
  source.fill(QColor(24, 96, 160, 255));
  QVERIFY(source.save(path, "JPEG"));

  QSize loadedSize;
  cache.setThumbnailLoadedHandler([&loadedSize](const QString &, const QPixmap &pixmap) {
    loadedSize = pixmap.size();
  });
  cache.requestThumbnail(QStringLiteral("large-thumbnail"));
  QTRY_COMPARE_WITH_TIMEOUT(loadedSize, QSize(64, 88), 3000);
}

void NetworkImageCacheTest::malformedImageDataIsReportedAndNotCached() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return CommonQtTest::httpResponse(200, "OK", QByteArray("not an image"));
  };

  CommonUi::NetworkImageCache cache;
  QString failedKey;
  QString error;
  cache.setLoadFailedHandler([&failedKey, &error](const QString &key, const QString &message) {
    failedKey = key;
    error = message;
  });

  cache.request(imageUrl(server), QStringLiteral("bad-poster"));
  QTRY_VERIFY_WITH_TIMEOUT(!error.isEmpty(), 3000);
  QCOMPARE(failedKey, QStringLiteral("bad-poster"));
  QVERIFY(!cache.isInMemory(failedKey));
  QVERIFY(!cache.isTransient(failedKey));
}

void NetworkImageCacheTest::oversizedNetworkResponsesAreRejected() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return CommonQtTest::httpResponse(200, "OK", QByteArray(64, 'x'));
  };

  CommonUi::NetworkImageCache cache;
  cache.setMaxDownloadBytes(32);
  QString failedKey;
  QString error;
  cache.setLoadFailedHandler([&failedKey, &error](const QString &key, const QString &message) {
    failedKey = key;
    error = message;
  });

  cache.request(imageUrl(server), QStringLiteral("oversized-poster"));
  QTRY_VERIFY_WITH_TIMEOUT(!error.isEmpty(), 3000);
  QCOMPARE(failedKey, QStringLiteral("oversized-poster"));
  QVERIFY(error.contains(QStringLiteral("32 byte limit")));
  QVERIFY(!cache.isInMemory(failedKey));
  QVERIFY(!cache.isTransient(failedKey));
}

void NetworkImageCacheTest::chunkedOversizedResponsesAreRejected() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  const QByteArray body(64, 'x');
  const QByteArray response = QByteArray("HTTP/1.1 200 OK\r\n") +
                              "Transfer-Encoding: chunked\r\nConnection: close\r\n\r\n" +
                              QByteArray::number(body.size(), 16) + "\r\n" + body +
                              "\r\n0\r\n\r\n";
  server.responseHandler = [response](const MockHttpServer::Request &) { return response; };

  CommonUi::NetworkImageCache cache;
  cache.setMaxDownloadBytes(32);
  QString error;
  cache.setLoadFailedHandler([&error](const QString &, const QString &message) {
    error = message;
  });

  cache.request(imageUrl(server), QStringLiteral("chunked-oversized-poster"));
  QTRY_VERIFY_WITH_TIMEOUT(!error.isEmpty(), 3000);
  QVERIFY(error.contains(QStringLiteral("32 byte limit")));
}

void NetworkImageCacheTest::corruptDiskPostersAreEvictedAndRefetched() {
  QTemporaryDir cacheDir;
  QVERIFY(cacheDir.isValid());
  const QByteArray image = pngImage(QSize(12, 18));
  QVERIFY(!image.isEmpty());

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  int downloads = 0;
  server.responseHandler = [image, &downloads](const MockHttpServer::Request &) {
    ++downloads;
    return CommonQtTest::httpResponse(200, "OK", image, "Content-Type: image/png\r\n");
  };

  CommonUi::NetworkImageCache cache(cacheDir.path());
  const QString id = QStringLiteral("corrupt-poster");
  const QString path = cache.resolveDiskPath(id, false);
  QVERIFY(!path.isEmpty());
  QFile corrupt(path);
  QVERIFY(corrupt.open(QIODevice::WriteOnly));
  QCOMPARE(corrupt.write("not an image"), qint64(12));
  corrupt.close();

  // A truncated file is not a cache hit, and the lookup repairs it.
  QVERIFY(!cache.isOnDisk(id));
  QVERIFY(!QFile::exists(path));
  QVERIFY(cache.cached(id).isNull());

  int loaded = 0;
  cache.setImageLoadedHandler([&loaded](const QString &, const QPixmap &) { ++loaded; });
  cache.request(imageUrl(server), id);
  QTRY_COMPARE_WITH_TIMEOUT(loaded, 1, 3000);
  QCOMPARE(downloads, 1);
  QVERIFY(cache.isOnDisk(id));
  QCOMPARE(cache.cached(id).size(), QSize(12, 18));
}

void NetworkImageCacheTest::corruptThumbnailsAreRegeneratedFromTheFullPoster() {
  QTemporaryDir cacheDir;
  QVERIFY(cacheDir.isValid());
  CommonUi::NetworkImageCache cache(cacheDir.path());
  cache.setThumbnailSize(QSize(64, 88));

  const QString fullPath = cache.resolveDiskPath(QStringLiteral("thumb-repair"), false);
  const QString thumbPath = cache.resolveDiskPath(QStringLiteral("thumb-repair"), true);
  QVERIFY(QDir().mkpath(QFileInfo(thumbPath).absolutePath()));
  QImage source(QSize(120, 160), QImage::Format_RGB32);
  source.fill(QColor(12, 34, 56, 255));
  QVERIFY(source.save(fullPath, "JPEG"));
  QFile corrupt(thumbPath);
  QVERIFY(corrupt.open(QIODevice::WriteOnly));
  QCOMPARE(corrupt.write("truncated"), qint64(9));
  corrupt.close();

  QSize loaded;
  cache.setThumbnailLoadedHandler(
      [&loaded](const QString &, const QPixmap &pixmap) { loaded = pixmap.size(); });
  cache.requestThumbnail(QStringLiteral("thumb-repair"));
  QTRY_COMPARE_WITH_TIMEOUT(loaded, QSize(64, 88), 3000);

  QImageReader reader(thumbPath);
  QVERIFY2(reader.canRead(), qPrintable(thumbPath));
}

void NetworkImageCacheTest::defaultDiskPathsConfineUntrustedKeys() {
  QTemporaryDir cacheDir;
  QVERIFY(cacheDir.isValid());
  CommonUi::NetworkImageCache cache(cacheDir.path());

  const QStringList keys = {
      QStringLiteral("../escape"), QStringLiteral("/absolute/path"),
      QStringLiteral("nested\\path"), QStringLiteral("."), QStringLiteral(".."),
      QStringLiteral("a/../../escape"), QStringLiteral("provider:id/part")};
  for (const QString &key : keys) {
    for (const bool thumbnail : {false, true}) {
      const QString path = cache.resolveDiskPath(key, thumbnail);
      QVERIFY2(!path.isEmpty(), qPrintable(key));
      const QString expectedName =
          QString::fromLatin1(CommonUi::NetworkImageCache::normalizeKey(key).toUtf8().toHex()) +
          QStringLiteral(".jpg");
      QCOMPARE(QFileInfo(path).fileName(), expectedName);
      const QString expectedRelative =
          (thumbnail ? QStringLiteral("thumbnails/") : QString()) + expectedName;
      QCOMPARE(QDir::fromNativeSeparators(QDir(cacheDir.path()).relativeFilePath(path)),
               expectedRelative);
    }
  }
}

void NetworkImageCacheTest::thumbnailWorkerJoinsBeforeCacheStateIsDestroyed() {
  QTemporaryDir cacheDir;
  QVERIFY(cacheDir.isValid());
  const QString thumbnailPath = cacheDir.filePath(QStringLiteral("source.jpg"));
  QImage source(QSize(20, 20), QImage::Format_RGB32);
  source.fill(QColor(12, 34, 56));
  QVERIFY(source.save(thumbnailPath, "JPEG"));

  QSemaphore workerEnteredResolver;
  QSemaphore allowWorkerToContinue;
  const QThread *ownerThread = QThread::currentThread();
  auto blocked = std::make_shared<std::atomic_bool>(false);
  auto cache = std::make_unique<CommonUi::NetworkImageCache>(cacheDir.path());
  cache->setDiskPathResolver(
      [&, blocked](const QString &, bool) {
        if (QThread::currentThread() != ownerThread && !blocked->exchange(true)) {
          workerEnteredResolver.release();
          allowWorkerToContinue.acquire();
        }
        return QString(thumbnailPath);
      });
  cache->requestThumbnail(QStringLiteral("gated-worker"));
  QVERIFY(workerEnteredResolver.tryAcquire(1, 3000));

  std::thread releaseWorker([&allowWorkerToContinue]() {
    QThread::msleep(100);
    allowWorkerToContinue.release();
  });
  QElapsedTimer elapsed;
  elapsed.start();
  cache.reset();
  releaseWorker.join();
  QVERIFY2(elapsed.elapsed() >= 50, "cache destruction returned before the loader joined");
}

void NetworkImageCacheTest::activeRepliesAreDisconnectedBeforeTeardown() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseDelayMs = 250;
  const QByteArray image = pngImage(QSize(16, 16));
  server.responseHandler = [image](const MockHttpServer::Request &) {
    return CommonQtTest::httpResponse(200, "OK", image, "Content-Type: image/png\r\n");
  };

  int loaded = 0;
  int failed = 0;
  auto cache = std::make_unique<CommonUi::NetworkImageCache>();
  cache->setImageLoadedHandler([&loaded](const QString &, const QPixmap &) { ++loaded; });
  cache->setLoadFailedHandler([&failed](const QString &, const QString &) { ++failed; });
  cache->request(imageUrl(server), QStringLiteral("teardown-reply"));
  QCOMPARE(waitForRequest(server, QStringLiteral("/poster.png"), QStringLiteral("GET")).path,
           QStringLiteral("/poster.png"));

  cache.reset();
  QTest::qWait(300);
  QCOMPARE(loaded, 0);
  QCOMPARE(failed, 0);
}

void NetworkImageCacheTest::unreadableThumbnailAndPosterAreReported() {
  QTemporaryDir cacheDir;
  QVERIFY(cacheDir.isValid());
  CommonUi::NetworkImageCache cache(cacheDir.path());

  const QString fullPath = cache.resolveDiskPath(QStringLiteral("broken-poster"), false);
  const QString thumbPath = cache.resolveDiskPath(QStringLiteral("broken-poster"), true);
  QVERIFY(QDir().mkpath(QFileInfo(thumbPath).absolutePath()));
  for (const QString &path : {fullPath, thumbPath}) {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("not an image"), qint64(12));
    file.close();
  }

  QString failedKey;
  QString error;
  cache.setLoadFailedHandler([&failedKey, &error](const QString &key, const QString &message) {
    failedKey = key;
    error = message;
  });
  cache.requestThumbnail(QStringLiteral("broken-poster"));

  QTRY_VERIFY_WITH_TIMEOUT(!error.isEmpty(), 3000);
  QCOMPARE(failedKey, QStringLiteral("broken-poster"));
  QVERIFY(cache.cachedThumbnail(QStringLiteral("broken-poster")).isNull());
}

void NetworkImageCacheTest::failedPermanentWritesStillDeliverFromMemory() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString blocked = dir.filePath(QStringLiteral("blocked"));
  QFile blocker(blocked);
  QVERIFY(blocker.open(QIODevice::WriteOnly));
  QCOMPARE(blocker.write("x"), qint64(1));
  blocker.close();

  CommonUi::NetworkImageCache cache;
  cache.setDiskPathResolver([blocked](const QString &id, bool isThumbnail) {
    return blocked + QStringLiteral("/") + id +
           (isThumbnail ? QStringLiteral("-thumb") : QString()) + QStringLiteral(".jpg");
  });

  QImage image(QSize(20, 30), QImage::Format_RGB32);
  image.fill(QColor(90, 80, 70, 255));
  bool notified = false;
  cache.setImageLoadedHandler([&notified](const QString &, const QPixmap &) { notified = true; });

  QVERIFY(!cache.saveImageDirect(QStringLiteral("memory-only"), image, true));
  QVERIFY(notified);
  QVERIFY(!cache.isOnDisk(QStringLiteral("memory-only")));
  QVERIFY(!cache.cached(QStringLiteral("memory-only")).isNull());
  QVERIFY(cache.isInMemory(QStringLiteral("memory-only")));
}

void NetworkImageCacheTest::cachedThumbnailsAreDeliveredAgainWithoutReloading() {
  QTemporaryDir cacheDir;
  QVERIFY(cacheDir.isValid());
  CommonUi::NetworkImageCache cache(cacheDir.path());

  const QString thumbPath = cache.resolveDiskPath(QStringLiteral("cached-thumb"), true);
  QVERIFY(QDir().mkpath(QFileInfo(thumbPath).absolutePath()));
  QImage thumbnail(QSize(64, 88), QImage::Format_RGB32);
  thumbnail.fill(QColor(1, 2, 3, 255));
  QVERIFY(thumbnail.save(thumbPath, "JPEG"));

  int loaded = 0;
  cache.setThumbnailLoadedHandler([&loaded](const QString &, const QPixmap &) { ++loaded; });
  cache.requestThumbnail(QStringLiteral("cached-thumb"));
  QTRY_COMPARE_WITH_TIMEOUT(loaded, 1, 3000);

  // A reused thumbnail must reach a new row without a second disk decode.
  cache.requestThumbnail(QStringLiteral("cached-thumb"));
  QTRY_COMPARE_WITH_TIMEOUT(loaded, 2, 3000);
}

void NetworkImageCacheTest::cachedOrRequestReturnsAnAlreadyCachedPoster() {
  QTemporaryDir cacheDir;
  QVERIFY(cacheDir.isValid());
  CommonUi::NetworkImageCache cache(cacheDir.path());
  QImage poster(32, 32, QImage::Format_ARGB32);
  poster.fill(QColor(20, 90, 160));
  QVERIFY(cache.saveImageDirect(QStringLiteral("poster-key"), poster, true));

  const QPixmap loaded =
      cache.cachedOrRequest(QUrl(QStringLiteral("https://invalid.test/poster.png")),
                            QStringLiteral("poster-key"));
  QVERIFY(!loaded.isNull());
  QCOMPARE(loaded.toImage().size(), poster.size());
  QCOMPARE(loaded.toImage().pixelColor(4, 4), poster.pixelColor(4, 4));
}

QTEST_MAIN(NetworkImageCacheTest)
#include "network_image_cache_test.moc"
