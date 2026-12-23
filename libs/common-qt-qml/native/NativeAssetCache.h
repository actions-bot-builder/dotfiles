#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <common-qt/lru_cache.h>

#include <QHash>
#include <QByteArray>
#include <QImage>
#include <QJSValue>
#include <QList>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QObject>
#include <QPointer>
#include <QProcess>
#include <QSet>
#include <QSize>
#include <QStringList>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QUrl>

#include <memory>

/// QML-facing bounded image cache backed by asynchronous Qt network requests.
///
/// The object keeps decoded QImages in LRU caches and exposes completed assets
/// to QML through local-file URLs. Permanent assets use an atomic disk cache;
/// transient assets live in a private temporary directory that is removed when
/// this object is destroyed.
class NativeAssetCache : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeAssetCache)
    Q_PROPERTY(QString cacheDirectory READ cacheDirectory WRITE setCacheDirectory
                   NOTIFY cacheDirectoryChanged)
    Q_PROPERTY(int capacity READ capacity WRITE setCapacity NOTIFY capacityChanged)
    Q_PROPERTY(int maxThreads READ maxThreads WRITE setMaxThreads NOTIFY maxThreadsChanged)
    Q_PROPERTY(int pendingCount READ pendingCount NOTIFY pendingCountChanged)
    Q_PROPERTY(qint64 memoryBudget READ memoryBudget WRITE setMemoryBudget NOTIFY memoryBudgetChanged)
    Q_PROPERTY(qint64 bytesUsed READ bytesUsed NOTIFY bytesUsedChanged)
    Q_PROPERTY(qint64 maxDownloadBytes READ maxDownloadBytes WRITE setMaxDownloadBytes
                   NOTIFY maxDownloadBytesChanged)
    Q_PROPERTY(int maxImageWidth READ maxImageWidth WRITE setMaxImageWidth
                   NOTIFY maxImageWidthChanged)
    Q_PROPERTY(QSize thumbnailSize READ thumbnailSize WRITE setThumbnailSize
                   NOTIFY thumbnailSizeChanged)
    Q_PROPERTY(bool thumbnailGeneration READ thumbnailGeneration WRITE setThumbnailGeneration
                   NOTIFY thumbnailGenerationChanged)
    /// Fast, side-effect-free QML callback mapping a remote URL string to a
    /// local file path or file URL. It is called synchronously on this object's
    /// thread before a network request starts; use native async services for I/O.
    Q_PROPERTY(QJSValue diskPathResolver READ diskPathResolver WRITE setDiskPathResolver
                   NOTIFY diskPathResolverChanged)
    /// Maps the normalized cache key and thumbnail flag to a persistent output path.
    /// Keep returned paths within the intended cache root. The callback runs
    /// synchronously on this object's thread and should be fast and side-effect-free.
    Q_PROPERTY(QJSValue cachePathResolver READ cachePathResolver WRITE setCachePathResolver
                   NOTIFY cachePathResolverChanged)

public:
    explicit NativeAssetCache(QObject *parent = nullptr);
    ~NativeAssetCache() override;

    QString cacheDirectory() const;
    void setCacheDirectory(const QString &directory);

    int capacity() const;
    void setCapacity(int capacity);
    int maxThreads() const;
    void setMaxThreads(int threads);
    int pendingCount() const;
    qint64 memoryBudget() const;
    void setMemoryBudget(qint64 bytes);
    qint64 bytesUsed() const;
    qint64 maxDownloadBytes() const;
    void setMaxDownloadBytes(qint64 bytes);
    int maxImageWidth() const;
    void setMaxImageWidth(int width);
    QSize thumbnailSize() const;
    void setThumbnailSize(const QSize &size);
    bool thumbnailGeneration() const;
    void setThumbnailGeneration(bool enabled);
    QJSValue diskPathResolver() const;
    void setDiskPathResolver(const QJSValue &resolver);
    QJSValue cachePathResolver() const;
    void setCachePathResolver(const QJSValue &resolver);

    Q_INVOKABLE quint64 request(const QUrl &url, const QString &id = QString(),
                                bool permanent = true);
    Q_INVOKABLE quint64 requestTransient(const QUrl &url, const QString &id);
    Q_INVOKABLE quint64 requestThumbnail(const QString &id);
    Q_INVOKABLE quint64 requestLocalThumbnail(const QString &filePath);
    Q_INVOKABLE void cancel(quint64 requestId);
    Q_INVOKABLE void invalidate(const QString &id);
    Q_INVOKABLE void clearMemory();
    Q_INVOKABLE void promoteToPermanent(const QString &id);
    Q_INVOKABLE void pruneMemory(const QStringList &keepIds);
    Q_INVOKABLE void setPinnedThumbnails(const QStringList &ids);
    Q_INVOKABLE bool saveImageDirect(const QString &id, const QImage &image,
                                     bool permanent = true);

    Q_INVOKABLE QString cachedUrl(const QString &id) const;
    Q_INVOKABLE QString cachedThumbnailUrl(const QString &id) const;
    Q_INVOKABLE QString diskPath(const QString &id, bool thumbnail = false) const;
    Q_INVOKABLE bool isInMemory(const QString &id) const;
    Q_INVOKABLE bool isOnDisk(const QString &id) const;
    Q_INVOKABLE bool isTransient(const QString &id) const;

signals:
    void cacheDirectoryChanged();
    void capacityChanged();
    void maxThreadsChanged();
    void pendingCountChanged();
    void memoryBudgetChanged();
    void bytesUsedChanged();
    void maxDownloadBytesChanged();
    void maxImageWidthChanged();
    void thumbnailSizeChanged();
    void thumbnailGenerationChanged();
    void diskPathResolverChanged();
    void cachePathResolverChanged();

    void imageReady(quint64 requestId, const QString &id, const QUrl &source);
    void thumbnailReady(quint64 requestId, const QString &id, const QUrl &source);
    void loadFailed(quint64 requestId, const QString &id, const QString &message);
    void requestCancelled(quint64 requestId, const QString &id);

private:
    struct Subscriber {
        quint64 requestId = 0;
        QString id;
    };

    struct PendingRequest {
        QString key;
        QString id;
        bool thumbnail = false;
        bool permanent = true;
        quint64 generation = 0;
        QPointer<QNetworkReply> reply;
        QPointer<QProcess> thumbnailProcess;
        QList<Subscriber> subscribers;
        std::shared_ptr<bool> oversized;
    };

    struct DecodeResult {
        QImage image;
        QImage thumbnail;
        QString error;
    };

    static QString normalizeKey(const QString &id);
    static QString cacheKey(const QString &id, bool thumbnail);
    static QString fileToken(const QString &key);
    static QString xdgThumbnailPath(const QString &filePath);
    static DecodeResult decode(const QByteArray &data, int maxImageWidth,
                               const QSize &thumbnailSize, bool makeThumbnail);
    static DecodeResult decodeFile(const QString &path, int maxImageWidth,
                                   const QSize &thumbnailSize, bool makeThumbnail,
                                   qint64 maxEncodedBytes);
    static QImage makeThumbnail(const QImage &image, const QSize &size);
    static qint64 imageCost(const QString &key, const QImage &image);

    QString permanentImagePath(const QString &key) const;
    QString permanentThumbnailPath(const QString &key) const;
    QString resolveCachePath(const QString &key, bool thumbnail) const;
    QString runtimeImagePath(const QString &key, bool thumbnail) const;
    QUrl saveResult(const QString &key, const QImage &image, bool thumbnail,
                    bool permanent);
    bool writeJpeg(const QString &path, const QImage &image, int quality) const;
    bool writePng(const QString &path, const QImage &image) const;
    QString validDiskPath(const QString &key, bool thumbnail) const;
    QString resolveDiskPath(const QUrl &url) const;
    void emitCached(quint64 requestId, const QString &id, const QString &operationKey,
                    bool thumbnail, const QUrl &source);
    void emitFailure(quint64 requestId, const QString &id, const QString &message);
    void addSubscriber(const QString &operationKey, const Subscriber &subscriber);
    quint64 beginRequest(const QString &id, const QString &operationKey, bool thumbnail,
                        bool permanent);
    void startNetworkRequest(const QUrl &url, const QString &operationKey,
                             quint64 generation);
    void startDecode(const QString &operationKey, quint64 generation,
                     const QByteArray &data, const QString &filePath = QString(),
                     bool removeFileWhenDone = false);
    void startVideoThumbnailer(const QString &operationKey, quint64 generation,
                               const QString &filePath);
    void startVideoFrameExtractor(const QString &operationKey, quint64 generation,
                                  const QString &filePath);
    void startThumbnailFromImage(const QString &id, const QString &operationKey,
                                 quint64 generation, const QImage &image);
    void finishNetwork(const QString &operationKey, quint64 generation,
                       QNetworkReply *reply, bool oversized);
    void finishDecode(const QString &operationKey, quint64 generation,
                      DecodeResult result);
    void finishFailure(const QString &operationKey, quint64 generation,
                       const QString &message);
    void removePending(const QString &operationKey, quint64 generation,
                       QList<Subscriber> *subscribers);
    void cancelOperation(const QString &operationKey, const QString &id);
    void updateCacheBytes();
    void updatePendingCount();

    QString m_cacheDirectory;
    int m_capacity = 48;
    int m_maxThreads = 2;
    qint64 m_memoryBudget = 64LL * 1024 * 1024;
    qint64 m_maxDownloadBytes = 24LL * 1024 * 1024;
    int m_maxImageWidth = 0;
    QSize m_thumbnailSize{64, 88};
    bool m_thumbnailGeneration = true;
    QJSValue m_diskPathResolver;
    QJSValue m_cachePathResolver;

    QNetworkAccessManager m_network;
    QThreadPool m_workers;
    QTemporaryDir m_runtimeDirectory;
    CommonUi::LruCache<QString, QImage> m_images{48};
    CommonUi::LruCache<QString, QImage> m_transientImages{48};
    CommonUi::LruCache<QString, QImage> m_thumbnails{64};
    QHash<QString, PendingRequest> m_pending;
    QHash<QString, quint64> m_generations;
    QHash<quint64, QString> m_requestOperations;
    QSet<QString> m_transientKeys;
    quint64 m_nextRequestId = 0;
    qint64 m_reportedBytesUsed = 0;
    int m_reportedPendingCount = 0;
};
