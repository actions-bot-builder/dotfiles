// Covers bounded image caching, asynchronous requests, cancellation, and thumbnails.
#include "../NativeAssetCache.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QMetaProperty>
#include <QProcess>
#include <QJSEngine>
#include <QScopeGuard>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

namespace {

QByteArray pngImage(QSize size, QColor color = Qt::blue) {
    QImage image(size, QImage::Format_ARGB32_Premultiplied);
    image.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) {
        return {};
    }
    return bytes;
}

void appendBigEndian(QByteArray *target, quint32 value) {
    target->append(char((value >> 24) & 0xFF));
    target->append(char((value >> 16) & 0xFF));
    target->append(char((value >> 8) & 0xFF));
    target->append(char(value & 0xFF));
}

quint32 pngCrc32(const QByteArray &data) {
    quint32 crc = 0xFFFFFFFFu;
    for (const char byte : data) {
        crc ^= quint8(byte);
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 1u) ? (crc >> 1) ^ 0xEDB88320u : crc >> 1;
        }
    }
    return ~crc;
}

QByteArray pngTextChunk(const QByteArray &key, const QByteArray &value) {
    const QByteArray data = key + '\0' + value;
    QByteArray chunk;
    appendBigEndian(&chunk, quint32(data.size()));
    chunk.append(QByteArrayLiteral("tEXt"));
    chunk.append(data);
    appendBigEndian(&chunk, pngCrc32(QByteArrayLiteral("tEXt") + data));
    return chunk;
}

// QImageWriter's PNG handler does not keep a literal "Thumb::URI" keyword (it
// collapses the key), so the XDG fixture writes the tEXt chunks itself with
// valid CRCs, the way the desktop thumbnailers do.
bool writeXdgThumbnailPng(const QString &path, const QImage &image, const QByteArray &uri,
                          qint64 sourceMtime) {
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) {
        return false;
    }
    // PNG signature, then IHDR: length, type, 13 data bytes and CRC.
    constexpr qsizetype ihdrEnd = 8 + 4 + 4 + 13 + 4;
    if (bytes.size() < ihdrEnd || bytes.mid(12, 4) != QByteArrayLiteral("IHDR")) {
        return false;
    }
    bytes.insert(ihdrEnd, pngTextChunk(QByteArrayLiteral("Thumb::URI"), uri)
                              + pngTextChunk(QByteArrayLiteral("Thumb::MTime"),
                                             QByteArray::number(sourceMtime)));
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return false;
    }
    return file.write(bytes) == bytes.size();
}

bool writeExecutable(const QString &path, const QByteArray &contents) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)
        || file.write(contents) != contents.size()) {
        return false;
    }
    file.close();
    return file.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner
                               | QFile::ReadGroup | QFile::ExeGroup | QFile::ReadOther
                               | QFile::ExeOther);
}

class ImageHttpServer final : public QObject {
    Q_OBJECT
public:
    explicit ImageHttpServer(QByteArray body, int delayMs = 0, QObject *parent = nullptr)
        : QObject(parent), m_body(std::move(body)), m_delayMs(delayMs) {
        connect(&m_server, &QTcpServer::newConnection, this, [this]() {
            while (m_server.hasPendingConnections()) {
                QTcpSocket *socket = m_server.nextPendingConnection();
                connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
                    socket->readAll();
                    if (socket->property("test.responded").toBool()) {
                        return;
                    }
                    socket->setProperty("test.responded", true);
                    ++m_requestCount;
                    QTimer::singleShot(m_delayMs, socket, [this, socket]() {
                        if (socket->state() == QAbstractSocket::UnconnectedState) {
                            return;
                        }
                        const QByteArray header =
                            "HTTP/1.1 200 OK\r\nContent-Type: image/png\r\nContent-Length: "
                            + QByteArray::number(m_body.size())
                            + "\r\nConnection: close\r\n\r\n";
                        socket->write(header);
                        socket->write(m_body);
                        socket->disconnectFromHost();
                    });
                });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
    }

    bool listen() { return m_server.listen(QHostAddress::LocalHost); }
    int requestCount() const { return m_requestCount; }
    QUrl url() const {
        return QUrl(QStringLiteral("http://127.0.0.1:%1/image.png").arg(m_server.serverPort()));
    }

private:
    QTcpServer m_server;
    QByteArray m_body;
    int m_delayMs = 0;
    int m_requestCount = 0;
};

} // namespace

class NativeAssetCacheTest final : public QObject {
    Q_OBJECT

private slots:
    void exposesQmlPropertiesAndInvokables();
    void leavesDefaultAndConfiguredCacheDirectoriesUncreatedUntilWrite();
    void loadsValidXdgThumbnailsAndRejectsStaleOnes();
    void resolvesRemoteImageUrlsThroughTheQmlDiskPathResolver();
    void deduplicatesDownloadsAndPublishesPermanentImageAndThumbnailUrls();
    void cancellingOneSubscriberPreservesTheSharedDownload();
    void skipsPermanentThumbnailFilesWithoutSkippingThumbnailDelivery();
    void invalidationCancelsOutstandingDownloadsAndDropsStaleResults();
    void directImagesRespectLruCapacityAndCreateCroppedThumbnails();
    void customPathResolverSelectsPermanentImageAndThumbnailFiles();
    void loadsLocalImageThumbnailsAsynchronously();
    void usesFfmpegthumbnailerBeforeTheAsyncFrameExtractor();
    void fallsBackToAsyncFrameExtractorWhenFfmpegthumbnailerFails();
    void rejectsResponsesAboveTheConfiguredDownloadLimit();
};

void NativeAssetCacheTest::exposesQmlPropertiesAndInvokables() {
    NativeAssetCache cache;
    const QMetaObject *meta = cache.metaObject();
    QVERIFY(meta->indexOfProperty("cacheDirectory") >= 0);
    QVERIFY(meta->indexOfProperty("pendingCount") >= 0);
    QVERIFY(meta->indexOfProperty("memoryBudget") >= 0);
    QVERIFY(meta->indexOfProperty("diskPathResolver") >= 0);
    QVERIFY(meta->indexOfProperty("cachePathResolver") >= 0);
    QVERIFY(meta->indexOfMethod("request(QUrl,QString,bool)") >= 0);
    QVERIFY(meta->indexOfMethod("requestThumbnail(QString)") >= 0);
    QVERIFY(meta->indexOfMethod("invalidate(QString)") >= 0);
}

void NativeAssetCacheTest::loadsValidXdgThumbnailsAndRejectsStaleOnes() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    const QByteArray oldCacheHome = qgetenv("XDG_CACHE_HOME");
    const bool hadCacheHome = qEnvironmentVariableIsSet("XDG_CACHE_HOME");
    const auto restoreEnvironment = qScopeGuard([&]() {
        if (hadCacheHome) {
            qputenv("XDG_CACHE_HOME", oldCacheHome);
        } else {
            qunsetenv("XDG_CACHE_HOME");
        }
    });
    const QString xdgCache = temp.filePath(QStringLiteral("xdg-cache"));
    qputenv("XDG_CACHE_HOME", xdgCache.toLocal8Bit());

    const auto writeSource = [&temp](const QString &name, QColor color) {
        const QString path = temp.filePath(name);
        QImage source(QSize(40, 24), QImage::Format_ARGB32_Premultiplied);
        source.fill(color);
        if (!source.save(path)) {
            return QString();
        }
        return path;
    };
    const QString validSource = writeSource(QStringLiteral("xdg-valid.png"), Qt::blue);
    const QString staleSource = writeSource(QStringLiteral("xdg-stale.png"), Qt::green);
    QVERIFY(!validSource.isEmpty());
    QVERIFY(!staleSource.isEmpty());

    const auto writeXdgThumbnail = [&xdgCache](const QString &sourcePath, QColor color,
                                                qint64 sourceMtime) {
        const QByteArray uri = QUrl::fromLocalFile(QFileInfo(sourcePath).absoluteFilePath())
                                   .toString(QUrl::FullyEncoded).toUtf8();
        const QByteArray hash = QCryptographicHash::hash(uri, QCryptographicHash::Md5).toHex();
        const QString path = QDir(xdgCache).filePath(
            QStringLiteral("thumbnails/normal/%1.png").arg(QString::fromLatin1(hash)));
        if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
            return false;
        }
        QImage thumbnail(QSize(32, 32), QImage::Format_ARGB32_Premultiplied);
        thumbnail.fill(color);
        return writeXdgThumbnailPng(path, thumbnail, uri, sourceMtime);
    };
    const qint64 validMtime = QFileInfo(validSource).lastModified().toSecsSinceEpoch();
    const qint64 staleMtime = QFileInfo(staleSource).lastModified().toSecsSinceEpoch();
    QVERIFY(writeXdgThumbnail(validSource, QColor(238, 190, 20), validMtime));
    QVERIFY(writeXdgThumbnail(staleSource, QColor(220, 30, 190), staleMtime + 60));
    NativeAssetCache cache;
    cache.setCacheDirectory(temp.filePath(QStringLiteral("asset-cache")));
    cache.setThumbnailSize(QSize(20, 12));
    QSignalSpy thumbnailSpy(&cache, &NativeAssetCache::thumbnailReady);
    QSignalSpy failureSpy(&cache, &NativeAssetCache::loadFailed);

    const quint64 validId = cache.requestLocalThumbnail(validSource);
    const quint64 staleId = cache.requestLocalThumbnail(staleSource);
    QTRY_COMPARE_WITH_TIMEOUT(thumbnailSpy.size(), 2, 3000);
    QCOMPARE(failureSpy.size(), 0);

    const auto deliveredColor = [&thumbnailSpy](quint64 requestId) {
        for (const QList<QVariant> &arguments : thumbnailSpy) {
            if (arguments.at(0).toULongLong() != requestId) {
                continue;
            }
            QImageReader reader(arguments.at(2).toUrl().toLocalFile());
            const QImage image = reader.read();
            if (image.isNull()) {
                return QColor();
            }
            return image.pixelColor(image.width() / 2, image.height() / 2);
        }
        return QColor();
    };
    const QColor validColor = deliveredColor(validId);
    const QColor staleColor = deliveredColor(staleId);
    QVERIFY(validColor.isValid());
    QVERIFY(staleColor.isValid());
    // The valid entry is the orange XDG thumbnail; the stale one (magenta) must
    // be rejected, so the green source image is decoded instead.
    QVERIFY(validColor.red() > 200 && validColor.green() > 140 && validColor.blue() < 80);
    QVERIFY(staleColor.green() > 100 && staleColor.red() < 60 && staleColor.blue() < 60);
}

void NativeAssetCacheTest::resolvesRemoteImageUrlsThroughTheQmlDiskPathResolver() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString localPath = temp.filePath(QStringLiteral("resolved-image.png"));
    QVERIFY(QImage::fromData(pngImage(QSize(32, 24), Qt::green)).save(localPath));
    ImageHttpServer server(pngImage(QSize(32, 24), Qt::red));
    QVERIFY(server.listen());

    QJSEngine engine;
    engine.globalObject().setProperty(QStringLiteral("resolvedPath"), engine.toScriptValue(localPath));
    const QJSValue resolver = engine.evaluate(QStringLiteral(
        "(function(url) { return url.indexOf('http://') === 0 ? resolvedPath : ''; })"));
    QVERIFY(resolver.isCallable());

    NativeAssetCache cache;
    cache.setCacheDirectory(temp.filePath(QStringLiteral("cache")));
    cache.setDiskPathResolver(resolver);
    QSignalSpy imageSpy(&cache, &NativeAssetCache::imageReady);
    QSignalSpy failureSpy(&cache, &NativeAssetCache::loadFailed);

    const quint64 requestId = cache.request(server.url(), QStringLiteral("resolved"));
    QTRY_COMPARE_WITH_TIMEOUT(imageSpy.size(), 1, 3000);
    QCOMPARE(failureSpy.size(), 0);
    QCOMPARE(imageSpy.first().at(0).toULongLong(), requestId);
    QCOMPARE(server.requestCount(), 0);
    QImageReader reader(imageSpy.first().at(2).toUrl().toLocalFile());
    const QImage image = reader.read();
    QVERIFY(!image.isNull());
    QVERIFY(image.pixelColor(image.width() / 2, image.height() / 2).green() > 180);
}

void NativeAssetCacheTest::leavesDefaultAndConfiguredCacheDirectoriesUncreatedUntilWrite() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    const QByteArray oldCacheHome = qgetenv("XDG_CACHE_HOME");
    const bool hadCacheHome = qEnvironmentVariableIsSet("XDG_CACHE_HOME");
    const auto restoreEnvironment = qScopeGuard([&]() {
        if (hadCacheHome) {
            qputenv("XDG_CACHE_HOME", oldCacheHome);
        } else {
            qunsetenv("XDG_CACHE_HOME");
        }
    });
    qputenv("XDG_CACHE_HOME", temp.path().toLocal8Bit());

    {
        NativeAssetCache cache;
        QVERIFY(!QFileInfo::exists(cache.cacheDirectory()));
        const QString explicitCache = temp.filePath(QStringLiteral("explicit-cache"));
        cache.setCacheDirectory(explicitCache);
        QVERIFY(!QFileInfo::exists(explicitCache));

        QImage image(QSize(8, 8), QImage::Format_ARGB32_Premultiplied);
        image.fill(Qt::green);
        QVERIFY(cache.saveImageDirect(QStringLiteral("lazy-write"), image));
        QVERIFY(QFileInfo::exists(explicitCache));
    }
}

void NativeAssetCacheTest::deduplicatesDownloadsAndPublishesPermanentImageAndThumbnailUrls() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    ImageHttpServer server(pngImage(QSize(80, 40)), 80);
    QVERIFY(server.listen());

    NativeAssetCache cache;
    cache.setCacheDirectory(temp.filePath(QStringLiteral("cache")));
    cache.setMaxImageWidth(40);
    cache.setThumbnailSize(QSize(16, 12));
    QSignalSpy imageSpy(&cache, &NativeAssetCache::imageReady);
    QSignalSpy thumbnailSpy(&cache, &NativeAssetCache::thumbnailReady);
    QVERIFY(imageSpy.isValid());
    QVERIFY(thumbnailSpy.isValid());

    const quint64 first = cache.request(server.url(), QStringLiteral(" Poster "));
    const quint64 second = cache.request(server.url(), QStringLiteral("poster"));
    QVERIFY(first != second);
    QTRY_COMPARE_WITH_TIMEOUT(imageSpy.size(), 2, 3000);
    QTRY_COMPARE_WITH_TIMEOUT(thumbnailSpy.size(), 2, 3000);
    QCOMPARE(server.requestCount(), 1);
    QCOMPARE(imageSpy.at(0).at(0).toULongLong(), first);
    QCOMPARE(imageSpy.at(1).at(0).toULongLong(), second);
    QCOMPARE(imageSpy.at(0).at(1).toString(), QStringLiteral("poster"));

    const QUrl imageUrl = imageSpy.at(0).at(2).toUrl();
    QVERIFY(imageUrl.isLocalFile());
    QImageReader reader(imageUrl.toLocalFile());
    QVERIFY2(reader.canRead(), qPrintable(reader.errorString()));
    QCOMPARE(reader.size(), QSize(40, 20));
    QVERIFY(cache.isOnDisk(QStringLiteral("POSTER")));
    QVERIFY(cache.isInMemory(QStringLiteral("poster")));
    QCOMPARE(cache.diskPath(QStringLiteral("poster")), imageUrl.toLocalFile());
    QCOMPARE(imageUrl.toLocalFile(),
             temp.filePath(QStringLiteral("cache/706f73746572.jpg")));

    const QUrl thumbUrl = thumbnailSpy.at(0).at(2).toUrl();
    QVERIFY(thumbUrl.isLocalFile());
    QCOMPARE(thumbUrl.toLocalFile(),
             temp.filePath(QStringLiteral("cache/thumbnails/706f73746572.jpg")));
    QImageReader thumbReader(thumbUrl.toLocalFile());
    QCOMPARE(thumbReader.size(), QSize(16, 12));
}

void NativeAssetCacheTest::cancellingOneSubscriberPreservesTheSharedDownload() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    ImageHttpServer server(pngImage(QSize(32, 24)), 100);
    QVERIFY(server.listen());

    NativeAssetCache cache;
    cache.setCacheDirectory(temp.filePath(QStringLiteral("cache")));
    QSignalSpy imageSpy(&cache, &NativeAssetCache::imageReady);
    QSignalSpy cancelSpy(&cache, &NativeAssetCache::requestCancelled);
    const quint64 cancelledId = cache.request(server.url(), QStringLiteral("shared"));
    const quint64 liveId = cache.request(server.url(), QStringLiteral("SHARED"));
    QCOMPARE(cache.pendingCount(), 1);

    cache.cancel(cancelledId);
    QCOMPARE(cancelSpy.size(), 1);
    QTRY_COMPARE_WITH_TIMEOUT(imageSpy.size(), 1, 3000);
    QCOMPARE(imageSpy.first().at(0).toULongLong(), liveId);
    QCOMPARE(server.requestCount(), 1);
    QCOMPARE(cache.pendingCount(), 0);
}

void NativeAssetCacheTest::skipsPermanentThumbnailFilesWithoutSkippingThumbnailDelivery() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    ImageHttpServer server(pngImage(QSize(40, 32)));
    QVERIFY(server.listen());

    NativeAssetCache cache;
    cache.setCacheDirectory(temp.filePath(QStringLiteral("cache")));
    cache.setThumbnailSize(QSize(16, 12));
    cache.setThumbnailGeneration(false);
    QSignalSpy imageSpy(&cache, &NativeAssetCache::imageReady);
    QSignalSpy thumbnailSpy(&cache, &NativeAssetCache::thumbnailReady);

    const quint64 requestId = cache.request(server.url(), QStringLiteral("poster-no-disk-thumb"));
    QTRY_COMPARE_WITH_TIMEOUT(imageSpy.size(), 1, 3000);
    QTRY_COMPARE_WITH_TIMEOUT(thumbnailSpy.size(), 1, 3000);
    QCOMPARE(thumbnailSpy.first().at(0).toULongLong(), requestId);
    QVERIFY(QFileInfo::exists(imageSpy.first().at(2).toUrl().toLocalFile()));
    const QString thumbnailPath = thumbnailSpy.first().at(2).toUrl().toLocalFile();
    QVERIFY(QFileInfo::exists(thumbnailPath));
    QVERIFY(cache.diskPath(QStringLiteral("poster-no-disk-thumb"), true).isEmpty());
    QCOMPARE(cache.cachedThumbnailUrl(QStringLiteral("poster-no-disk-thumb")), thumbnailPath);
}

void NativeAssetCacheTest::invalidationCancelsOutstandingDownloadsAndDropsStaleResults() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    ImageHttpServer server(pngImage(QSize(24, 16)), 250);
    QVERIFY(server.listen());

    NativeAssetCache cache;
    cache.setCacheDirectory(temp.filePath(QStringLiteral("cache")));
    QSignalSpy imageSpy(&cache, &NativeAssetCache::imageReady);
    QSignalSpy cancelSpy(&cache, &NativeAssetCache::requestCancelled);
    const quint64 requestId = cache.request(server.url(), QStringLiteral("stale"));
    QCOMPARE(cache.pendingCount(), 1);
    cache.invalidate(QStringLiteral("STALE"));

    QCOMPARE(cache.pendingCount(), 0);
    QCOMPARE(cancelSpy.size(), 1);
    QCOMPARE(cancelSpy.first().at(0).toULongLong(), requestId);
    QTest::qWait(350);
    QCOMPARE(imageSpy.size(), 0);
    QVERIFY(!cache.isOnDisk(QStringLiteral("stale")));
}

void NativeAssetCacheTest::directImagesRespectLruCapacityAndCreateCroppedThumbnails() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    NativeAssetCache cache;
    cache.setCacheDirectory(temp.filePath(QStringLiteral("cache")));
    cache.setCapacity(1);
    cache.setMemoryBudget(1024 * 1024);
    cache.setThumbnailSize(QSize(16, 12));

    QImage image(QSize(64, 32), QImage::Format_RGB32);
    image.fill(QColor(220, 40, 20));
    QVERIFY(cache.saveImageDirect(QStringLiteral("first"), image));
    QVERIFY(cache.saveImageDirect(QStringLiteral("second"), image));
    QVERIFY(!cache.isInMemory(QStringLiteral("first")));
    QVERIFY(cache.isInMemory(QStringLiteral("second")));
    QVERIFY(cache.isOnDisk(QStringLiteral("first")));
    QVERIFY(cache.isOnDisk(QStringLiteral("second")));

    QSignalSpy thumbnailSpy(&cache, &NativeAssetCache::thumbnailReady);
    const quint64 requestId = cache.requestThumbnail(QStringLiteral("second"));
    QTRY_COMPARE_WITH_TIMEOUT(thumbnailSpy.size(), 1, 1000);
    QCOMPARE(thumbnailSpy.first().at(0).toULongLong(), requestId);
    const QUrl source = thumbnailSpy.first().at(2).toUrl();
    QVERIFY(source.isLocalFile());
    QImageReader reader(source.toLocalFile());
    QCOMPARE(reader.size(), QSize(16, 12));
    QVERIFY(cache.bytesUsed() > 0);
}

void NativeAssetCacheTest::customPathResolverSelectsPermanentImageAndThumbnailFiles() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());

    QJSEngine engine;
    engine.globalObject().setProperty(QStringLiteral("cacheRoot"),
                                      engine.toScriptValue(temp.path()));
    const QJSValue resolver = engine.evaluate(QStringLiteral(
        "(function(id, isThumbnail) { return cacheRoot + '/' + id "
        "+ (isThumbnail ? '-thumbnail.jpg' : '.jpg'); })"));
    QVERIFY(resolver.isCallable());

    NativeAssetCache cache;
    cache.setCachePathResolver(resolver);
    QImage image(QSize(80, 60), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::cyan);
    QVERIFY(cache.saveImageDirect(QStringLiteral("Example"), image));

    const QString imagePath = temp.filePath(QStringLiteral("example.jpg"));
    const QString thumbnailPath = temp.filePath(QStringLiteral("example-thumbnail.jpg"));
    QVERIFY(QFileInfo::exists(imagePath));
    QVERIFY(QFileInfo::exists(thumbnailPath));
    QCOMPARE(cache.diskPath(QStringLiteral("EXAMPLE")), imagePath);
    QCOMPARE(cache.diskPath(QStringLiteral("Example"), true), thumbnailPath);
    QCOMPARE(cache.cachedUrl(QStringLiteral("Example")), imagePath);
    QCOMPARE(cache.cachedThumbnailUrl(QStringLiteral("Example")), thumbnailPath);
}

void NativeAssetCacheTest::loadsLocalImageThumbnailsAsynchronously() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString filePath = temp.filePath(QStringLiteral("local-image.png"));
    QVERIFY(QImage::fromData(pngImage(QSize(40, 24))).save(filePath));

    NativeAssetCache cache;
    cache.setCacheDirectory(temp.filePath(QStringLiteral("cache")));
    cache.setThumbnailSize(QSize(20, 12));
    QSignalSpy thumbnailSpy(&cache, &NativeAssetCache::thumbnailReady);
    QSignalSpy failureSpy(&cache, &NativeAssetCache::loadFailed);
    QVERIFY(thumbnailSpy.isValid());
    QVERIFY(failureSpy.isValid());

    const quint64 requestId = cache.requestLocalThumbnail(filePath);
    QTRY_COMPARE_WITH_TIMEOUT(thumbnailSpy.size(), 1, 3000);
    QCOMPARE(failureSpy.size(), 0);
    QCOMPARE(thumbnailSpy.first().at(0).toULongLong(), requestId);
    const QUrl source = thumbnailSpy.first().at(2).toUrl();
    QVERIFY(source.isLocalFile());
    QImageReader reader(source.toLocalFile());
    QCOMPARE(reader.size(), QSize(20, 12));

    const quint64 cachedRequestId = cache.requestLocalThumbnail(filePath);
    QTRY_COMPARE_WITH_TIMEOUT(thumbnailSpy.size(), 2, 1000);
    QCOMPARE(thumbnailSpy.last().at(0).toULongLong(), cachedRequestId);
    QCOMPARE(thumbnailSpy.last().at(2).toUrl(), source);
}

void NativeAssetCacheTest::usesFfmpegthumbnailerBeforeTheAsyncFrameExtractor() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString binDir = temp.filePath(QStringLiteral("bin"));
    QVERIFY(QDir().mkpath(binDir));

    const QString fixturePath = temp.filePath(QStringLiteral("frame.png"));
    QVERIFY(QImage::fromData(pngImage(QSize(32, 16))).save(fixturePath));
    QFile video(temp.filePath(QStringLiteral("sample.mkv")));
    QVERIFY(video.open(QIODevice::WriteOnly));
    video.close();

    const QString thumbnailerFixture = temp.filePath(QStringLiteral("thumbnailer.png"));
    QVERIFY(QImage::fromData(pngImage(QSize(32, 16), QColor(240, 130, 20)))
                .save(thumbnailerFixture));
    const QString thumbnailerMarker = temp.filePath(QStringLiteral("thumbnailer-ran"));
    const QString ffmpegMarker = temp.filePath(QStringLiteral("ffmpeg-ran"));
    QVERIFY(writeExecutable(QDir(binDir).filePath(QStringLiteral("ffmpegthumbnailer")),
        "#!/bin/sh\nprintf used > \"$THUMBNAILER_MARKER\"\n"
        "while [ \"$#\" -gt 0 ]; do\n"
        "  if [ \"$1\" = \"-o\" ]; then shift; output=$1; fi\n"
        "  shift\n"
        "done\n/bin/cp \"$THUMBNAILER_FIXTURE\" \"$output\"\n"));
    QVERIFY(writeExecutable(QDir(binDir).filePath(QStringLiteral("ffmpeg")),
        "#!/bin/sh\nprintf used > \"$FFMPEG_MARKER\"\n"
        "exec /bin/cat \"$ASYNC_VIDEO_FRAME_FIXTURE\"\n"));

    const QByteArray oldPath = qgetenv("PATH");
    const bool hadPath = qEnvironmentVariableIsSet("PATH");
    const QByteArray oldFixture = qgetenv("ASYNC_VIDEO_FRAME_FIXTURE");
    const bool hadFixture = qEnvironmentVariableIsSet("ASYNC_VIDEO_FRAME_FIXTURE");
    const QByteArray oldThumbnailerFixture = qgetenv("THUMBNAILER_FIXTURE");
    const bool hadThumbnailerFixture = qEnvironmentVariableIsSet("THUMBNAILER_FIXTURE");
    const QByteArray oldThumbnailerMarker = qgetenv("THUMBNAILER_MARKER");
    const bool hadThumbnailerMarker = qEnvironmentVariableIsSet("THUMBNAILER_MARKER");
    const QByteArray oldFfmpegMarker = qgetenv("FFMPEG_MARKER");
    const bool hadFfmpegMarker = qEnvironmentVariableIsSet("FFMPEG_MARKER");
    const auto restoreEnvironment = qScopeGuard([&]() {
        if (hadPath) {
            qputenv("PATH", oldPath);
        } else {
            qunsetenv("PATH");
        }
        if (hadFixture) {
            qputenv("ASYNC_VIDEO_FRAME_FIXTURE", oldFixture);
        } else {
            qunsetenv("ASYNC_VIDEO_FRAME_FIXTURE");
        }
        if (hadThumbnailerFixture) {
            qputenv("THUMBNAILER_FIXTURE", oldThumbnailerFixture);
        } else {
            qunsetenv("THUMBNAILER_FIXTURE");
        }
        if (hadThumbnailerMarker) {
            qputenv("THUMBNAILER_MARKER", oldThumbnailerMarker);
        } else {
            qunsetenv("THUMBNAILER_MARKER");
        }
        if (hadFfmpegMarker) {
            qputenv("FFMPEG_MARKER", oldFfmpegMarker);
        } else {
            qunsetenv("FFMPEG_MARKER");
        }
    });
    qputenv("PATH", binDir.toLocal8Bit());
    qputenv("ASYNC_VIDEO_FRAME_FIXTURE", fixturePath.toLocal8Bit());
    qputenv("THUMBNAILER_FIXTURE", thumbnailerFixture.toLocal8Bit());
    qputenv("THUMBNAILER_MARKER", thumbnailerMarker.toLocal8Bit());
    qputenv("FFMPEG_MARKER", ffmpegMarker.toLocal8Bit());

    NativeAssetCache cache;
    cache.setCacheDirectory(temp.filePath(QStringLiteral("cache")));
    cache.setThumbnailSize(QSize(16, 12));
    QSignalSpy thumbnailSpy(&cache, &NativeAssetCache::thumbnailReady);
    const quint64 requestId = cache.requestLocalThumbnail(video.fileName());
    QTRY_COMPARE_WITH_TIMEOUT(thumbnailSpy.size(), 1, 5000);
    QCOMPARE(thumbnailSpy.first().at(0).toULongLong(), requestId);
    QVERIFY(QFileInfo::exists(thumbnailerMarker));
    QVERIFY(!QFileInfo::exists(ffmpegMarker));
    const QUrl source = thumbnailSpy.first().at(2).toUrl();
    QImageReader reader(source.toLocalFile());
    const QImage thumbnail = reader.read();
    QCOMPARE(thumbnail.size(), QSize(16, 12));
    QVERIFY(thumbnail.pixelColor(8, 6).red() > 180);
    QVERIFY(thumbnail.pixelColor(8, 6).green() > 80);
}

void NativeAssetCacheTest::fallsBackToAsyncFrameExtractorWhenFfmpegthumbnailerFails() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString binDir = temp.filePath(QStringLiteral("bin"));
    QVERIFY(QDir().mkpath(binDir));

    const QString fixturePath = temp.filePath(QStringLiteral("frame.png"));
    QVERIFY(QImage::fromData(pngImage(QSize(32, 16), Qt::blue)).save(fixturePath));
    QFile video(temp.filePath(QStringLiteral("sample.mkv")));
    QVERIFY(video.open(QIODevice::WriteOnly));
    video.close();

    const QString thumbnailerMarker = temp.filePath(QStringLiteral("thumbnailer-ran"));
    const QString ffmpegMarker = temp.filePath(QStringLiteral("ffmpeg-ran"));
    QVERIFY(writeExecutable(QDir(binDir).filePath(QStringLiteral("ffmpegthumbnailer")),
        "#!/bin/sh\nprintf used > \"$THUMBNAILER_MARKER\"\nexit 1\n"));
    QVERIFY(writeExecutable(QDir(binDir).filePath(QStringLiteral("ffmpeg")),
        "#!/bin/sh\nprintf used > \"$FFMPEG_MARKER\"\n"
        "exec /bin/cat \"$ASYNC_VIDEO_FRAME_FIXTURE\"\n"));

    const QByteArray oldPath = qgetenv("PATH");
    const bool hadPath = qEnvironmentVariableIsSet("PATH");
    const QByteArray oldFixture = qgetenv("ASYNC_VIDEO_FRAME_FIXTURE");
    const bool hadFixture = qEnvironmentVariableIsSet("ASYNC_VIDEO_FRAME_FIXTURE");
    const QByteArray oldThumbnailerMarker = qgetenv("THUMBNAILER_MARKER");
    const bool hadThumbnailerMarker = qEnvironmentVariableIsSet("THUMBNAILER_MARKER");
    const QByteArray oldFfmpegMarker = qgetenv("FFMPEG_MARKER");
    const bool hadFfmpegMarker = qEnvironmentVariableIsSet("FFMPEG_MARKER");
    const auto restoreEnvironment = qScopeGuard([&]() {
        if (hadPath) {
            qputenv("PATH", oldPath);
        } else {
            qunsetenv("PATH");
        }
        if (hadFixture) {
            qputenv("ASYNC_VIDEO_FRAME_FIXTURE", oldFixture);
        } else {
            qunsetenv("ASYNC_VIDEO_FRAME_FIXTURE");
        }
        if (hadThumbnailerMarker) {
            qputenv("THUMBNAILER_MARKER", oldThumbnailerMarker);
        } else {
            qunsetenv("THUMBNAILER_MARKER");
        }
        if (hadFfmpegMarker) {
            qputenv("FFMPEG_MARKER", oldFfmpegMarker);
        } else {
            qunsetenv("FFMPEG_MARKER");
        }
    });
    qputenv("PATH", binDir.toLocal8Bit());
    qputenv("ASYNC_VIDEO_FRAME_FIXTURE", fixturePath.toLocal8Bit());
    qputenv("THUMBNAILER_MARKER", thumbnailerMarker.toLocal8Bit());
    qputenv("FFMPEG_MARKER", ffmpegMarker.toLocal8Bit());

    NativeAssetCache cache;
    cache.setCacheDirectory(temp.filePath(QStringLiteral("cache")));
    cache.setThumbnailSize(QSize(16, 12));
    QSignalSpy thumbnailSpy(&cache, &NativeAssetCache::thumbnailReady);
    QSignalSpy failureSpy(&cache, &NativeAssetCache::loadFailed);
    const quint64 requestId = cache.requestLocalThumbnail(video.fileName());
    QTRY_COMPARE_WITH_TIMEOUT(thumbnailSpy.size(), 1, 5000);
    QCOMPARE(failureSpy.size(), 0);
    QCOMPARE(thumbnailSpy.first().at(0).toULongLong(), requestId);
    QVERIFY(QFileInfo::exists(thumbnailerMarker));
    QVERIFY(QFileInfo::exists(ffmpegMarker));
    QImageReader reader(thumbnailSpy.first().at(2).toUrl().toLocalFile());
    const QImage thumbnail = reader.read();
    QCOMPARE(thumbnail.size(), QSize(16, 12));
    QVERIFY(thumbnail.pixelColor(8, 6).blue() > 180);
}

void NativeAssetCacheTest::rejectsResponsesAboveTheConfiguredDownloadLimit() {
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    ImageHttpServer server(pngImage(QSize(64, 64)));
    QVERIFY(server.listen());

    NativeAssetCache cache;
    cache.setCacheDirectory(temp.filePath(QStringLiteral("cache")));
    cache.setMaxDownloadBytes(32);
    QSignalSpy imageSpy(&cache, &NativeAssetCache::imageReady);
    QSignalSpy failureSpy(&cache, &NativeAssetCache::loadFailed);
    QVERIFY(failureSpy.isValid());

    const quint64 requestId = cache.request(server.url(), QStringLiteral("too-large"));
    QTRY_COMPARE_WITH_TIMEOUT(failureSpy.size(), 1, 3000);
    QCOMPARE(imageSpy.size(), 0);
    QCOMPARE(failureSpy.first().at(0).toULongLong(), requestId);
    QVERIFY(failureSpy.first().at(2).toString().contains(QStringLiteral("byte limit")));
    QVERIFY(!cache.isInMemory(QStringLiteral("too-large")));
}

QTEST_MAIN(NativeAssetCacheTest)
#include "tst_native_asset_cache.moc"
