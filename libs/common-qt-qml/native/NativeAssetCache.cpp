#include "NativeAssetCache.h"

#include <common-qt/async_video_frame_extractor.h>

#include <QBuffer>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageIOHandler>
#include <QImageReader>
#include <QImageWriter>
#include <QMetaObject>
#include <QNetworkRequest>
#include <QProcess>
#include <QSaveFile>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace {

constexpr qint64 kMaxDecodedPixels = 16LL * 1024 * 1024;

QString appCacheDirectory() {
    QString cacheRoot = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
    if (cacheRoot.isEmpty()) {
        cacheRoot = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    }
    if (cacheRoot.isEmpty()) {
        cacheRoot = QDir::tempPath();
    }
    return QDir(cacheRoot).filePath(QStringLiteral("commonui/assets"));
}

bool isVideoFile(const QString &path) {
    static const QSet<QString> suffixes{
        QStringLiteral("avi"), QStringLiteral("m4v"), QStringLiteral("mkv"),
        QStringLiteral("mov"), QStringLiteral("mp4"), QStringLiteral("mpeg"),
        QStringLiteral("mpg"), QStringLiteral("mts"), QStringLiteral("ogv"),
        QStringLiteral("ts"), QStringLiteral("webm"), QStringLiteral("wmv")};
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

bool readXdgThumbnailText(const QString &path, QString *uri, QString *mtime) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)
        || file.read(8) != QByteArray::fromHex("89504e470d0a1a0a")) {
        return false;
    }

    bool foundUri = false;
    bool foundMtime = false;
    while (!file.atEnd()) {
        const QByteArray lengthBytes = file.read(4);
        const QByteArray type = file.read(4);
        if (lengthBytes.size() != 4 || type.size() != 4) {
            return false;
        }
        const auto *bytes = reinterpret_cast<const uchar *>(lengthBytes.constData());
        const quint32 length = (quint32(bytes[0]) << 24) | (quint32(bytes[1]) << 16)
            | (quint32(bytes[2]) << 8) | quint32(bytes[3]);
        if (type == QByteArrayLiteral("IDAT")) {
            break;
        }
        if (qint64(length) > file.size() - file.pos() - 4) {
            return false;
        }
        if (type == QByteArrayLiteral("tEXt") && length <= 64 * 1024) {
            const QByteArray text = file.read(length);
            const qsizetype separator = text.indexOf('\0');
            if (separator > 0) {
                const QByteArray key = text.left(separator);
                const QString value = QString::fromUtf8(text.mid(separator + 1));
                if (key == QByteArrayLiteral("Thumb::URI")) {
                    *uri = value;
                    foundUri = true;
                } else if (key == QByteArrayLiteral("Thumb::MTime")) {
                    *mtime = value;
                    foundMtime = true;
                }
            }
        } else if (!file.seek(file.pos() + length)) {
            return false;
        }
        if (type == QByteArrayLiteral("tEXt")) {
            // Text chunk CRC follows its data. Chunks which were read above
            // need to skip it before parsing the next chunk.
            if (!file.seek(file.pos() + 4)) {
                return false;
            }
        } else if (!file.seek(file.pos() + 4)) {
            return false;
        }
        if (foundUri && foundMtime) {
            return true;
        }
    }
    return foundUri && foundMtime;
}

QString videoExtractorObjectName(const QString &operationKey, quint64 generation) {
    const QString token = QString::fromLatin1(
        QCryptographicHash::hash(operationKey.toUtf8(), QCryptographicHash::Sha1).toHex());
    return QStringLiteral("native-asset-video-%1-%2").arg(token, QString::number(generation));
}

} // namespace

NativeAssetCache::NativeAssetCache(QObject *parent)
    : QObject(parent), m_cacheDirectory(appCacheDirectory()) {
    m_images.setSizeFunction(imageCost);
    m_transientImages.setSizeFunction(imageCost);
    m_thumbnails.setSizeFunction(imageCost);
    m_workers.setMaxThreadCount(m_maxThreads);
    m_workers.setExpiryTimeout(30000);
    setCapacity(m_capacity);
    setMemoryBudget(m_memoryBudget);
}

NativeAssetCache::~NativeAssetCache() {
    for (auto it = m_pending.begin(); it != m_pending.end(); ++it) {
        if (it->reply) {
            it->reply->abort();
        }
        if (it->thumbnailProcess) {
            it->thumbnailProcess->kill();
            it->thumbnailProcess->waitForFinished(1000);
        }
    }
    m_workers.clear();
    m_workers.waitForDone();
}

QString NativeAssetCache::cacheDirectory() const {
    return m_cacheDirectory;
}

void NativeAssetCache::setCacheDirectory(const QString &directory) {
    if (directory.trimmed().isEmpty()) {
        return;
    }
    const QString cleaned = QDir::cleanPath(directory.trimmed());
    if (cleaned.isEmpty() || cleaned == m_cacheDirectory) {
        return;
    }
    m_cacheDirectory = cleaned;
    emit cacheDirectoryChanged();
}

int NativeAssetCache::capacity() const {
    return m_capacity;
}

void NativeAssetCache::setCapacity(int capacityValue) {
    const int clamped = qMax(0, capacityValue);
    if (clamped == m_capacity && m_images.capacity() == clamped) {
        return;
    }
    m_capacity = clamped;
    m_images.setCapacity(m_capacity);
    m_transientImages.setCapacity(m_capacity);
    m_thumbnails.setCapacity(m_capacity);
    emit capacityChanged();
    updateCacheBytes();
}

int NativeAssetCache::maxThreads() const {
    return m_maxThreads;
}

void NativeAssetCache::setMaxThreads(int threads) {
    const int clamped = qMax(1, threads);
    if (clamped == m_maxThreads) {
        return;
    }
    m_maxThreads = clamped;
    m_workers.setMaxThreadCount(m_maxThreads);
    emit maxThreadsChanged();
}

int NativeAssetCache::pendingCount() const {
    return static_cast<int>(m_pending.size());
}

qint64 NativeAssetCache::memoryBudget() const {
    return m_memoryBudget;
}

void NativeAssetCache::setMemoryBudget(qint64 bytes) {
    const qint64 clamped = qMax<qint64>(1, bytes);
    if (clamped == m_memoryBudget && m_images.byteBudget() > 0) {
        return;
    }
    m_memoryBudget = clamped;

    const qint64 imageBudget = m_memoryBudget / 2;
    const qint64 transientBudget = m_memoryBudget / 4;
    const qint64 thumbnailBudget = m_memoryBudget - imageBudget - transientBudget;
    m_images.setByteBudget(imageBudget);
    m_transientImages.setByteBudget(transientBudget);
    m_thumbnails.setByteBudget(thumbnailBudget);

    emit memoryBudgetChanged();
    updateCacheBytes();
}

qint64 NativeAssetCache::bytesUsed() const {
    return m_images.bytesUsed() + m_transientImages.bytesUsed() + m_thumbnails.bytesUsed();
}

qint64 NativeAssetCache::maxDownloadBytes() const {
    return m_maxDownloadBytes;
}

void NativeAssetCache::setMaxDownloadBytes(qint64 bytes) {
    const qint64 clamped = qMax<qint64>(0, bytes);
    if (clamped == m_maxDownloadBytes) {
        return;
    }
    m_maxDownloadBytes = clamped;
    emit maxDownloadBytesChanged();
}

int NativeAssetCache::maxImageWidth() const {
    return m_maxImageWidth;
}

void NativeAssetCache::setMaxImageWidth(int width) {
    const int clamped = qMax(0, width);
    if (clamped == m_maxImageWidth) {
        return;
    }
    m_maxImageWidth = clamped;
    emit maxImageWidthChanged();
}

QSize NativeAssetCache::thumbnailSize() const {
    return m_thumbnailSize;
}

void NativeAssetCache::setThumbnailSize(const QSize &size) {
    if (!size.isValid() || size.isEmpty() || size == m_thumbnailSize) {
        return;
    }
    m_thumbnailSize = size;
    emit thumbnailSizeChanged();
}

bool NativeAssetCache::thumbnailGeneration() const {
    return m_thumbnailGeneration;
}

void NativeAssetCache::setThumbnailGeneration(bool enabled) {
    if (enabled == m_thumbnailGeneration) {
        return;
    }
    m_thumbnailGeneration = enabled;
    emit thumbnailGenerationChanged();
}

QJSValue NativeAssetCache::diskPathResolver() const {
    return m_diskPathResolver;
}

void NativeAssetCache::setDiskPathResolver(const QJSValue &resolver) {
    if (m_diskPathResolver.strictlyEquals(resolver)) {
        return;
    }
    m_diskPathResolver = resolver.isCallable() ? resolver : QJSValue();
    emit diskPathResolverChanged();
}

QJSValue NativeAssetCache::cachePathResolver() const {
    return m_cachePathResolver;
}

void NativeAssetCache::setCachePathResolver(const QJSValue &resolver) {
    if (m_cachePathResolver.strictlyEquals(resolver)) {
        return;
    }
    m_cachePathResolver = resolver.isCallable() ? resolver : QJSValue();
    emit cachePathResolverChanged();
}

quint64 NativeAssetCache::request(const QUrl &url, const QString &id, bool permanent) {
    QString key = normalizeKey(id);
    if (key.isEmpty() && url.isValid() && !url.isEmpty()) {
        key = QString::fromLatin1(
            QCryptographicHash::hash(url.toEncoded(), QCryptographicHash::Sha1).toHex());
    }
    if (key.isEmpty() || !url.isValid() || url.isEmpty()) {
        const quint64 requestId = ++m_nextRequestId;
        emitFailure(requestId, id, QStringLiteral("A valid image URL and cache key are required"));
        return requestId;
    }

    if (permanent) {
        if (auto image = m_images.get(key)) {
            Q_UNUSED(image);
            const quint64 requestId = ++m_nextRequestId;
            emitCached(requestId, key, cacheKey(key, false), false,
                       QUrl::fromLocalFile(cachedUrl(key)));
            return requestId;
        }
    } else {
        if (auto image = m_transientImages.get(key)) {
            Q_UNUSED(image);
            const quint64 requestId = ++m_nextRequestId;
            emitCached(requestId, key, cacheKey(key, false), false,
                       QUrl::fromLocalFile(cachedUrl(key)));
            return requestId;
        }
    }

    if (const QString path = validDiskPath(key, false); !path.isEmpty()) {
        const quint64 requestId = ++m_nextRequestId;
        emitCached(requestId, key, cacheKey(key, false), false, QUrl::fromLocalFile(path));
        return requestId;
    }

    const QString resolvedPath = url.isLocalFile() ? url.toLocalFile() : resolveDiskPath(url);

    const QString operationKey = cacheKey(key, false);
    const quint64 requestId = beginRequest(key, operationKey, false, permanent);
    const auto pending = m_pending.constFind(operationKey);
    if (pending != m_pending.cend() && pending->generation == m_generations.value(operationKey)
        && !pending->reply && pending->subscribers.size() == 1) {
        if (!resolvedPath.isEmpty()) {
            startDecode(operationKey, pending->generation, {}, resolvedPath);
        } else {
            startNetworkRequest(url, operationKey, pending->generation);
        }
    }
    return requestId;
}

quint64 NativeAssetCache::requestTransient(const QUrl &url, const QString &id) {
    return request(url, id, false);
}

quint64 NativeAssetCache::requestThumbnail(const QString &id) {
    const QString key = normalizeKey(id);
    if (key.isEmpty()) {
        const quint64 requestId = ++m_nextRequestId;
        emitFailure(requestId, id, QStringLiteral("A non-empty cache key is required"));
        return requestId;
    }

    if (auto thumbnail = m_thumbnails.get(key)) {
        Q_UNUSED(thumbnail);
        const quint64 requestId = ++m_nextRequestId;
        const QString path = cachedThumbnailUrl(key);
        emitCached(requestId, key, cacheKey(key, true), true, QUrl::fromLocalFile(path));
        return requestId;
    }

    if (const QString path = validDiskPath(key, true); !path.isEmpty()) {
        const quint64 requestId = ++m_nextRequestId;
        emitCached(requestId, key, cacheKey(key, true), true, QUrl::fromLocalFile(path));
        return requestId;
    }

    const QString operationKey = cacheKey(key, true);
    const quint64 requestId = beginRequest(key, operationKey, true, true);
    const auto pending = m_pending.constFind(operationKey);
    if (pending == m_pending.cend() || pending->generation != m_generations.value(operationKey)
        || pending->subscribers.size() != 1) {
        return requestId;
    }

    if (auto image = m_images.get(key)) {
        startThumbnailFromImage(key, operationKey, pending->generation, *image);
        return requestId;
    }
    if (auto image = m_transientImages.get(key)) {
        startThumbnailFromImage(key, operationKey, pending->generation, *image);
        return requestId;
    }
    if (const QString path = validDiskPath(key, false); !path.isEmpty()) {
        startDecode(operationKey, pending->generation, {}, path);
        return requestId;
    }

    finishFailure(operationKey, pending->generation,
                  QStringLiteral("No cached image exists for this key"));
    return requestId;
}

quint64 NativeAssetCache::requestLocalThumbnail(const QString &filePath) {
    const QString cleanedPath = QFileInfo(filePath).absoluteFilePath();
    if (cleanedPath.isEmpty() || !QFileInfo::exists(cleanedPath)) {
        const quint64 requestId = ++m_nextRequestId;
        emitFailure(requestId, filePath, QStringLiteral("The image file does not exist"));
        return requestId;
    }

    const QString key = normalizeKey(cleanedPath);
    const QString operationKey = cacheKey(key, true);
    const QFileInfo sourceInfo(cleanedPath);
    const QString existingPath = cachedThumbnailUrl(key);
    if (!existingPath.isEmpty()
        && QFileInfo(existingPath).lastModified() >= sourceInfo.lastModified()) {
        if (m_thumbnails.contains(key)) {
            m_thumbnails.get(key);
        }
        const quint64 requestId = ++m_nextRequestId;
        emitCached(requestId, key, operationKey, true, QUrl::fromLocalFile(existingPath));
        return requestId;
    }
    if (!existingPath.isEmpty()) {
        invalidate(key);
    }

    const QString xdgPath = xdgThumbnailPath(cleanedPath);
    if (!xdgPath.isEmpty()) {
        const quint64 requestId = beginRequest(key, operationKey, true, true);
        const auto pending = m_pending.constFind(operationKey);
        if (pending != m_pending.cend()
            && pending->generation == m_generations.value(operationKey)
            && pending->subscribers.size() == 1) {
            startDecode(operationKey, pending->generation, {}, xdgPath);
        }
        return requestId;
    }

    const quint64 requestId = beginRequest(key, operationKey, true, true);
    const auto pending = m_pending.constFind(operationKey);
    if (pending != m_pending.cend() && pending->generation == m_generations.value(operationKey)
        && pending->subscribers.size() == 1) {
        startDecode(operationKey, pending->generation, {}, cleanedPath);
    }
    return requestId;
}

void NativeAssetCache::cancel(quint64 requestId) {
    const auto operation = m_requestOperations.find(requestId);
    if (operation == m_requestOperations.end()) {
        return;
    }
    const QString operationKey = operation.value();
    m_requestOperations.erase(operation);
    const QString id = operationKey.section(QLatin1Char(':'), 1);

    auto pending = m_pending.find(operationKey);
    if (pending != m_pending.end()) {
        auto &subscribers = pending->subscribers;
        subscribers.erase(std::remove_if(subscribers.begin(), subscribers.end(),
                                         [requestId](const Subscriber &subscriber) {
                                             return subscriber.requestId == requestId;
                                         }),
                          subscribers.end());
        if (subscribers.isEmpty()) {
            cancelOperation(operationKey, id);
        }
    }
    emit requestCancelled(requestId, id);
}

void NativeAssetCache::invalidate(const QString &id) {
    const QString key = normalizeKey(id);
    if (key.isEmpty()) {
        return;
    }

    for (const bool thumbnail : {false, true}) {
        const QString operationKey = cacheKey(key, thumbnail);
        m_generations.insert(operationKey, m_generations.value(operationKey) + 1);
        if (m_pending.contains(operationKey)) {
            cancelOperation(operationKey, key);
        }
    }

    m_images.remove(key);
    m_transientImages.remove(key);
    m_thumbnails.remove(key);
    m_transientKeys.remove(key);
    QFile::remove(permanentImagePath(key));
    QFile::remove(permanentThumbnailPath(key));
    QFile::remove(runtimeImagePath(key, false));
    QFile::remove(runtimeImagePath(key, true));
    updateCacheBytes();
}

void NativeAssetCache::clearMemory() {
    const QStringList pendingKeys = m_pending.keys();
    for (const QString &operationKey : pendingKeys) {
        const auto pending = m_pending.constFind(operationKey);
        if (pending != m_pending.cend() && pending->thumbnail) {
            cancelOperation(operationKey, pending->id);
        }
    }
    m_images.clear();
    m_transientImages.clear();
    m_thumbnails.clear();
    m_transientKeys.clear();
    updateCacheBytes();
}

void NativeAssetCache::promoteToPermanent(const QString &id) {
    const QString key = normalizeKey(id);
    if (key.isEmpty()) {
        return;
    }
    const auto image = m_transientImages.get(key);
    if (!image) {
        return;
    }
    if (!writeJpeg(permanentImagePath(key), *image, 85)) {
        return;
    }
    m_images.insert(key, *image);
    m_transientImages.remove(key);
    m_transientKeys.remove(key);
    if (m_thumbnailGeneration) {
        const auto thumbnail = m_thumbnails.peek(key);
        if (thumbnail.has_value()) {
            writeJpeg(permanentThumbnailPath(key), *thumbnail, 82);
        }
    }
    updateCacheBytes();
}

void NativeAssetCache::pruneMemory(const QStringList &keepIds) {
    QSet<QString> keep;
    keep.reserve(keepIds.size());
    for (const QString &id : keepIds) {
        const QString key = normalizeKey(id);
        if (!key.isEmpty()) {
            keep.insert(key);
        }
    }
    m_images.removeIf([&keep](const QString &key) { return !keep.contains(key); });
    updateCacheBytes();
}

void NativeAssetCache::setPinnedThumbnails(const QStringList &ids) {
    QSet<QString> pinned;
    pinned.reserve(ids.size());
    for (const QString &id : ids) {
        const QString key = normalizeKey(id);
        if (!key.isEmpty()) {
            pinned.insert(key);
        }
    }
    m_thumbnails.setPinnedKeys(std::move(pinned));
    updateCacheBytes();
}

bool NativeAssetCache::saveImageDirect(const QString &id, const QImage &image, bool permanent) {
    QString key = normalizeKey(id);
    if (key.isEmpty() || image.isNull()) {
        return false;
    }
    QImage saved = image;
    const int widthLimit = m_maxImageWidth > 0 ? m_maxImageWidth : 4096;
    if (saved.width() > widthLimit) {
        saved = saved.scaledToWidth(widthLimit, Qt::SmoothTransformation);
    }
    const QUrl imageSource = saveResult(key, saved, false, permanent);
    if (imageSource.isEmpty()) {
        return false;
    }

    if (permanent) {
        m_images.insert(key, saved);
        m_transientImages.remove(key);
        m_transientKeys.remove(key);
    } else {
        m_transientImages.insert(key, saved);
        m_transientKeys.insert(key);
    }

    const QImage thumb = makeThumbnail(saved, m_thumbnailSize);
    if (!thumb.isNull()) {
        m_thumbnails.insert(key, thumb);
        saveResult(key, thumb, true, permanent && m_thumbnailGeneration);
    }
    updateCacheBytes();
    return !permanent || QFile::exists(permanentImagePath(key));
}

QString NativeAssetCache::cachedUrl(const QString &id) const {
    const QString key = normalizeKey(id);
    if (key.isEmpty()) {
        return {};
    }
    const QString runtime = runtimeImagePath(key, false);
    if (QFile::exists(runtime)) {
        return runtime;
    }
    return validDiskPath(key, false);
}

QString NativeAssetCache::cachedThumbnailUrl(const QString &id) const {
    const QString key = normalizeKey(id);
    if (key.isEmpty()) {
        return {};
    }
    const QString runtime = runtimeImagePath(key, true);
    if (QFile::exists(runtime)) {
        return runtime;
    }
    return validDiskPath(key, true);
}

QString NativeAssetCache::diskPath(const QString &id, bool thumbnail) const {
    return validDiskPath(normalizeKey(id), thumbnail);
}

bool NativeAssetCache::isInMemory(const QString &id) const {
    const QString key = normalizeKey(id);
    return !key.isEmpty() && (m_images.contains(key) || m_transientImages.contains(key));
}

bool NativeAssetCache::isOnDisk(const QString &id) const {
    return !validDiskPath(normalizeKey(id), false).isEmpty();
}

bool NativeAssetCache::isTransient(const QString &id) const {
    const QString key = normalizeKey(id);
    return !key.isEmpty() && m_transientKeys.contains(key);
}

QString NativeAssetCache::normalizeKey(const QString &id) {
    return id.trimmed().toLower();
}

QString NativeAssetCache::cacheKey(const QString &id, bool thumbnail) {
    return (thumbnail ? QStringLiteral("thumb:") : QStringLiteral("image:")) + id;
}

QString NativeAssetCache::fileToken(const QString &key) {
    return QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha1).toHex());
}

QString NativeAssetCache::xdgThumbnailPath(const QString &filePath) {
    const QFileInfo sourceInfo(filePath);
    if (!sourceInfo.exists() || !sourceInfo.isFile()) {
        return {};
    }

    QString cacheHome = qEnvironmentVariable("XDG_CACHE_HOME");
    if (cacheHome.isEmpty() || !QDir::isAbsolutePath(cacheHome)) {
        cacheHome = QDir::home().filePath(QStringLiteral(".cache"));
    }

    const QString fileUrl = QUrl::fromLocalFile(sourceInfo.absoluteFilePath())
                                .toString(QUrl::FullyEncoded);
    const QByteArray hash = QCryptographicHash::hash(fileUrl.toUtf8(), QCryptographicHash::Md5)
                                .toHex();
    const QStringList sizes{QStringLiteral("xx-large"), QStringLiteral("x-large"),
                            QStringLiteral("large"), QStringLiteral("normal")};
    const qint64 sourceMtime = sourceInfo.lastModified().toSecsSinceEpoch();
    for (const QString &size : sizes) {
        const QString candidate = QDir(cacheHome).filePath(
            QStringLiteral("thumbnails/%1/%2.png").arg(size, QString::fromLatin1(hash)));
        if (!QFileInfo::exists(candidate)) {
            continue;
        }

        QImageReader reader(candidate);
        QString thumbnailUri;
        QString thumbnailMtimeText;
        if (!reader.canRead()
            || !readXdgThumbnailText(candidate, &thumbnailUri, &thumbnailMtimeText)
            || thumbnailUri != fileUrl) {
            continue;
        }
        bool validMtime = false;
        const qint64 thumbnailMtime = thumbnailMtimeText.toLongLong(&validMtime);
        if (validMtime && thumbnailMtime == sourceMtime) {
            return candidate;
        }
    }
    return {};
}

QString NativeAssetCache::resolveDiskPath(const QUrl &url) const {
    if (!m_diskPathResolver.isCallable() || QThread::currentThread() != thread()) {
        return {};
    }

    const QJSValue result = m_diskPathResolver.call({url.toString(QUrl::FullyEncoded)});
    if (result.isError()) {
        qWarning().noquote() << "NativeAssetCache diskPathResolver failed:" << result.toString();
        return {};
    }
    if (!result.isString()) {
        return {};
    }

    const QString candidate = result.toString().trimmed();
    if (candidate.isEmpty()) {
        return {};
    }
    const QUrl candidateUrl(candidate);
    const QString path = candidateUrl.isLocalFile() ? candidateUrl.toLocalFile() : candidate;
    const QFileInfo info(path);
    return info.exists() && info.isFile() ? info.absoluteFilePath() : QString();
}

NativeAssetCache::DecodeResult NativeAssetCache::decode(const QByteArray &data,
                                                        int maxImageWidth,
                                                        const QSize &thumbnailSize,
                                                        bool includeThumbnail) {
    DecodeResult result;
    if (data.isEmpty()) {
        result.error = QStringLiteral("Image response is empty");
        return result;
    }

    QBuffer buffer;
    buffer.setData(data);
    if (!buffer.open(QIODevice::ReadOnly)) {
        result.error = QStringLiteral("Failed to read image data");
        return result;
    }

    QImageReader reader(&buffer);
    reader.setAutoTransform(true);
    const QSize sourceSize = reader.size();
    const int widthLimit = maxImageWidth > 0 ? maxImageWidth : 4096;
    if (sourceSize.isValid()) {
        const qint64 sourcePixels = static_cast<qint64>(sourceSize.width()) * sourceSize.height();
        qreal scale = 1.0;
        if (sourceSize.width() > widthLimit) {
            scale = qMin(scale, static_cast<qreal>(widthLimit) / sourceSize.width());
        }
        if (sourcePixels > kMaxDecodedPixels) {
            scale = qMin(scale, std::sqrt(static_cast<qreal>(kMaxDecodedPixels) / sourcePixels));
        }
        if (scale < 1.0) {
            if (!reader.supportsOption(QImageIOHandler::ScaledSize)
                && sourcePixels > kMaxDecodedPixels) {
                result.error = QStringLiteral("Image dimensions exceed the decoder memory limit");
                return result;
            }
            if (reader.supportsOption(QImageIOHandler::ScaledSize)) {
                reader.setScaledSize(QSize(qMax(1, qRound(sourceSize.width() * scale)),
                                           qMax(1, qRound(sourceSize.height() * scale))));
            }
        }
    }

    result.image = reader.read();
    if (result.image.isNull()) {
        result.error = reader.errorString().isEmpty()
            ? QStringLiteral("Failed to decode image data") : reader.errorString();
        return result;
    }
    if (result.image.width() > widthLimit) {
        result.image = result.image.scaledToWidth(widthLimit, Qt::SmoothTransformation);
    }
    const qint64 decodedPixels = static_cast<qint64>(result.image.width()) * result.image.height();
    if (decodedPixels > kMaxDecodedPixels) {
        result.image = {};
        result.error = QStringLiteral("Image dimensions exceed the decoder memory limit");
        return result;
    }
    if (includeThumbnail) {
        result.thumbnail = makeThumbnail(result.image, thumbnailSize);
    }
    return result;
}

NativeAssetCache::DecodeResult NativeAssetCache::decodeFile(const QString &path,
                                                            int maxImageWidth,
                                                            const QSize &thumbnailSize,
                                                            bool includeThumbnail,
                                                            qint64 maxEncodedBytes) {
    QFileInfo info(path);
    if (!info.exists() || !info.isFile() || info.size() > maxEncodedBytes) {
        DecodeResult result;
        result.error = info.size() > maxEncodedBytes
            ? QStringLiteral("Image response exceeds the %1 byte limit").arg(maxEncodedBytes)
            : QStringLiteral("The image file does not exist");
        return result;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        DecodeResult result;
        result.error = file.errorString();
        return result;
    }
    return decode(file.readAll(), maxImageWidth, thumbnailSize, includeThumbnail);
}

QImage NativeAssetCache::makeThumbnail(const QImage &image, const QSize &size) {
    if (image.isNull() || !size.isValid() || size.isEmpty()) {
        return {};
    }
    const QImage scaled = image.scaled(size, Qt::KeepAspectRatioByExpanding,
                                       Qt::SmoothTransformation);
    const int left = (scaled.width() - size.width()) / 2;
    const int top = (scaled.height() - size.height()) / 2;
    return scaled.copy(left, top, size.width(), size.height());
}

qint64 NativeAssetCache::imageCost(const QString &key, const QImage &image) {
    return static_cast<qint64>(image.sizeInBytes()) + static_cast<qint64>(key.size()) * 2;
}

QString NativeAssetCache::permanentImagePath(const QString &key) const {
    if (key.isEmpty()) {
        return {};
    }
    if (m_cachePathResolver.isCallable()) {
        return resolveCachePath(key, false);
    }
    if (m_cacheDirectory.isEmpty()) {
        return {};
    }
    const QString fileKey = QString::fromLatin1(key.toUtf8().toHex());
    return QDir(m_cacheDirectory).filePath(fileKey + QStringLiteral(".jpg"));
}

QString NativeAssetCache::permanentThumbnailPath(const QString &key) const {
    if (key.isEmpty()) {
        return {};
    }
    if (m_cachePathResolver.isCallable()) {
        return resolveCachePath(key, true);
    }
    if (m_cacheDirectory.isEmpty()) {
        return {};
    }
    const QString fileKey = QString::fromLatin1(key.toUtf8().toHex());
    return QDir(m_cacheDirectory).filePath(QStringLiteral("thumbnails/%1.jpg").arg(fileKey));
}

QString NativeAssetCache::resolveCachePath(const QString &key, bool thumbnail) const {
    if (!m_cachePathResolver.isCallable() || QThread::currentThread() != thread()) {
        return {};
    }
    const QJSValue result = m_cachePathResolver.call({key, thumbnail});
    if (result.isError()) {
        qWarning().noquote() << "NativeAssetCache cachePathResolver failed:" << result.toString();
        return {};
    }
    return result.isString() ? result.toString().trimmed() : QString();
}

QString NativeAssetCache::runtimeImagePath(const QString &key, bool thumbnail) const {
    if (key.isEmpty() || !m_runtimeDirectory.isValid()) {
        return {};
    }
    const QString dir = thumbnail ? QStringLiteral("thumbnails") : QStringLiteral("images");
    return QDir(m_runtimeDirectory.path()).filePath(
        QStringLiteral("%1/%2.png").arg(dir, fileToken(key)));
}

QUrl NativeAssetCache::saveResult(const QString &key, const QImage &image, bool thumbnail,
                                  bool permanent) {
    if (image.isNull()) {
        return {};
    }
    const QString persistentPath = thumbnail ? permanentThumbnailPath(key) : permanentImagePath(key);
    if (permanent && writeJpeg(persistentPath, image, thumbnail ? 82 : 85)) {
        return QUrl::fromLocalFile(persistentPath);
    }
    const QString runtimePath = runtimeImagePath(key, thumbnail);
    if (!writePng(runtimePath, image)) {
        return {};
    }
    return QUrl::fromLocalFile(runtimePath);
}

bool NativeAssetCache::writeJpeg(const QString &path, const QImage &image, int quality) const {
    if (path.isEmpty() || image.isNull() || !QDir().mkpath(QFileInfo(path).absolutePath())) {
        return false;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    QImageWriter writer(&file, "JPEG");
    writer.setQuality(quality);
    if (!writer.write(image)) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

bool NativeAssetCache::writePng(const QString &path, const QImage &image) const {
    if (path.isEmpty() || image.isNull() || !QDir().mkpath(QFileInfo(path).absolutePath())) {
        return false;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    QImageWriter writer(&file, "PNG");
    if (!writer.write(image)) {
        file.cancelWriting();
        return false;
    }
    return file.commit();
}

QString NativeAssetCache::validDiskPath(const QString &key, bool thumbnail) const {
    if (key.isEmpty()) {
        return {};
    }
    const QString path = thumbnail ? permanentThumbnailPath(key) : permanentImagePath(key);
    if (!QFile::exists(path)) {
        return {};
    }
    QImageReader reader(path);
    if (reader.canRead()) {
        return path;
    }
    QFile::remove(path);
    return {};
}

void NativeAssetCache::emitCached(quint64 requestId, const QString &id,
                                 const QString &operationKey, bool thumbnail,
                                 const QUrl &source) {
    m_requestOperations.insert(requestId, operationKey);
    QMetaObject::invokeMethod(this, [this, requestId, id, operationKey, thumbnail, source]() {
        if (!m_requestOperations.contains(requestId)) {
            return;
        }
        m_requestOperations.remove(requestId);
        if (thumbnail) {
            emit thumbnailReady(requestId, id, source);
        } else {
            emit imageReady(requestId, id, source);
        }
    }, Qt::QueuedConnection);
}

void NativeAssetCache::emitFailure(quint64 requestId, const QString &id,
                                   const QString &message) {
    m_requestOperations.insert(requestId, QStringLiteral("invalid:") + id);
    QMetaObject::invokeMethod(this, [this, requestId, id, message]() {
        if (!m_requestOperations.contains(requestId)) {
            return;
        }
        m_requestOperations.remove(requestId);
        emit loadFailed(requestId, id, message);
    }, Qt::QueuedConnection);
}

void NativeAssetCache::addSubscriber(const QString &operationKey,
                                    const Subscriber &subscriber) {
    auto it = m_pending.find(operationKey);
    if (it != m_pending.end()) {
        it->subscribers.append(subscriber);
    }
}

quint64 NativeAssetCache::beginRequest(const QString &id, const QString &operationKey,
                                       bool thumbnail, bool permanent) {
    const quint64 requestId = ++m_nextRequestId;
    m_requestOperations.insert(requestId, operationKey);
    const Subscriber subscriber{requestId, id};
    auto it = m_pending.find(operationKey);
    if (it != m_pending.end()) {
        it->subscribers.append(subscriber);
        return requestId;
    }

    const quint64 generation = m_generations.value(operationKey) + 1;
    m_generations.insert(operationKey, generation);
    PendingRequest pending;
    pending.key = id;
    pending.id = id;
    pending.thumbnail = thumbnail;
    pending.permanent = permanent;
    pending.generation = generation;
    pending.subscribers.append(subscriber);
    m_pending.insert(operationKey, pending);
    updatePendingCount();
    return requestId;
}

void NativeAssetCache::startNetworkRequest(const QUrl &url, const QString &operationKey,
                                          quint64 generation) {
    auto it = m_pending.find(operationKey);
    if (it == m_pending.end() || it->generation != generation) {
        return;
    }
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("Mozilla/5.0"));
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    QNetworkReply *reply = m_network.get(request);
    const qint64 downloadLimit = m_maxDownloadBytes;
    auto oversized = std::make_shared<bool>(false);
    it->reply = reply;
    it->oversized = oversized;

    connect(reply, &QNetworkReply::metaDataChanged, this,
            [reply, oversized, downloadLimit]() {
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
            [this, operationKey, generation, reply, oversized]() {
                finishNetwork(operationKey, generation, reply, *oversized);
            });
}

void NativeAssetCache::startDecode(const QString &operationKey, quint64 generation,
                                   const QByteArray &data, const QString &filePath,
                                   bool removeFileWhenDone) {
    const auto it = m_pending.constFind(operationKey);
    if (it == m_pending.cend() || it->generation != generation) {
        return;
    }
    const int maxWidth = m_maxImageWidth;
    const QSize thumbSize = m_thumbnailSize;
    const bool includeThumbnail = !it->thumbnail;
    const qint64 maxBytes = m_maxDownloadBytes;
    if (!filePath.isEmpty() && it->thumbnail && isVideoFile(filePath)) {
        startVideoThumbnailer(operationKey, generation, filePath);
        return;
    }
    auto *task = QRunnable::create([this, operationKey, generation, data, filePath,
                                    maxWidth, thumbSize, includeThumbnail, maxBytes,
                                    removeFileWhenDone]() {
        DecodeResult result = filePath.isEmpty()
            ? decode(data, maxWidth, thumbSize, includeThumbnail)
            : decodeFile(filePath, maxWidth, thumbSize,
                         includeThumbnail || operationKey.startsWith(QStringLiteral("thumb:")),
                         maxBytes);
        if (removeFileWhenDone) {
            QFile::remove(filePath);
        }
        QMetaObject::invokeMethod(this,
            [this, operationKey, generation, result = std::move(result)]() mutable {
                finishDecode(operationKey, generation, std::move(result));
            }, Qt::QueuedConnection);
    });
    m_workers.start(task);
}

void NativeAssetCache::startVideoThumbnailer(const QString &operationKey, quint64 generation,
                                             const QString &filePath) {
    auto pending = m_pending.find(operationKey);
    if (pending == m_pending.end() || pending->generation != generation) {
        return;
    }

    if (!m_runtimeDirectory.isValid()) {
        startVideoFrameExtractor(operationKey, generation, filePath);
        return;
    }

    const QString outputDirectory =
        QDir(m_runtimeDirectory.path()).filePath(QStringLiteral("video-thumbnail-work"));
    if (!QDir().mkpath(outputDirectory)) {
        startVideoFrameExtractor(operationKey, generation, filePath);
        return;
    }
    const QString outputPath = QDir(outputDirectory).filePath(
        QStringLiteral("%1-%2.jpg")
            .arg(fileToken(operationKey), QString::number(generation)));
    QFile::remove(outputPath);

    auto *process = new QProcess(this);
    pending->thumbnailProcess = process;
    const auto fallbackStarted = std::make_shared<bool>(false);
    const auto fallback = [this, operationKey, generation, filePath, outputPath, process,
                           fallbackStarted]() {
        if (*fallbackStarted) {
            return;
        }
        *fallbackStarted = true;
        auto current = m_pending.find(operationKey);
        if (current == m_pending.end() || current->generation != generation) {
            QFile::remove(outputPath);
            process->deleteLater();
            return;
        }
        if (current->thumbnailProcess == process) {
            current->thumbnailProcess.clear();
        }
        QFile::remove(outputPath);
        process->deleteLater();
        startVideoFrameExtractor(operationKey, generation, filePath);
    };

    connect(process, &QProcess::errorOccurred, this,
            [fallback](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart) {
                    fallback();
                }
            });
    connect(process, &QProcess::finished, this,
            [this, process, operationKey, generation, outputPath, fallback]
            (int exitCode, QProcess::ExitStatus exitStatus) {
                const auto current = m_pending.find(operationKey);
                if (current == m_pending.end() || current->generation != generation) {
                    QFile::remove(outputPath);
                    process->deleteLater();
                    return;
                }
                current->thumbnailProcess.clear();
                if (exitStatus == QProcess::NormalExit && exitCode == 0
                    && QFileInfo(outputPath).isFile() && QFileInfo(outputPath).size() > 0) {
                    QImageReader reader(outputPath);
                    if (reader.canRead()) {
                        process->deleteLater();
                        startDecode(operationKey, generation, {}, outputPath, true);
                        return;
                    }
                }
                fallback();
            });

    QTimer::singleShot(15000, process, [process]() {
        if (process->state() != QProcess::NotRunning) {
            process->kill();
        }
    });
    process->start(QStringLiteral("ffmpegthumbnailer"),
                   {QStringLiteral("-i"), filePath, QStringLiteral("-o"), outputPath,
                    QStringLiteral("-s"),
                    QString::number(qMax(m_thumbnailSize.width(), m_thumbnailSize.height()))});
}

void NativeAssetCache::startVideoFrameExtractor(const QString &operationKey,
                                                quint64 generation,
                                                const QString &filePath) {
    const auto pending = m_pending.constFind(operationKey);
    if (pending == m_pending.cend() || pending->generation != generation) {
        return;
    }

    const QSize thumbSize = m_thumbnailSize;
    const QString objectName = videoExtractorObjectName(operationKey, generation);
    auto *extractor = new CommonUi::AsyncVideoFrameExtractor(this);
    extractor->setObjectName(objectName);
    connect(extractor, &CommonUi::AsyncVideoFrameExtractor::frameReady, this,
            [this, operationKey, generation, extractor, thumbSize](const QString &, double,
                                                                    const QImage &frame) {
                DecodeResult result;
                if (frame.isNull()) {
                    result.error = QStringLiteral("Could not load video thumbnail");
                } else {
                    result.thumbnail = makeThumbnail(frame, thumbSize);
                }
                finishDecode(operationKey, generation, std::move(result));
                extractor->deleteLater();
            });
    extractor->extractFrame(filePath, 5.0, qMax(1, thumbSize.width()));
}

void NativeAssetCache::startThumbnailFromImage(const QString &, const QString &operationKey,
                                              quint64 generation, const QImage &image) {
    const QSize size = m_thumbnailSize;
    auto *task = QRunnable::create([this, operationKey, generation, image, size]() {
        DecodeResult result;
        result.image = makeThumbnail(image, size);
        if (result.image.isNull()) {
            result.error = QStringLiteral("Thumbnail could not be generated");
        }
        QMetaObject::invokeMethod(this,
            [this, operationKey, generation, result = std::move(result)]() mutable {
                finishDecode(operationKey, generation, std::move(result));
            }, Qt::QueuedConnection);
    });
    m_workers.start(task);
}

void NativeAssetCache::finishNetwork(const QString &operationKey, quint64 generation,
                                     QNetworkReply *reply, bool oversized) {
    if (!reply) {
        return;
    }
    const auto it = m_pending.constFind(operationKey);
    if (it == m_pending.cend() || it->generation != generation) {
        reply->deleteLater();
        return;
    }
    reply->deleteLater();
    if (oversized) {
        finishFailure(operationKey, generation,
                      QStringLiteral("Image response exceeds the %1 byte limit")
                          .arg(m_maxDownloadBytes));
        return;
    }
    if (reply->error() != QNetworkReply::NoError) {
        finishFailure(operationKey, generation, reply->errorString());
        return;
    }
    const QByteArray data = reply->readAll();
    if (data.size() > m_maxDownloadBytes) {
        finishFailure(operationKey, generation,
                      QStringLiteral("Image response exceeds the %1 byte limit")
                          .arg(m_maxDownloadBytes));
        return;
    }
    startDecode(operationKey, generation, data);
}

void NativeAssetCache::finishDecode(const QString &operationKey, quint64 generation,
                                    DecodeResult result) {
    const auto it = m_pending.constFind(operationKey);
    if (it == m_pending.cend() || it->generation != generation) {
        return;
    }
    const PendingRequest pending = it.value();
    if (!result.error.isEmpty()) {
        finishFailure(operationKey, generation, result.error);
        return;
    }

    QImage image;
    QImage thumbnail;
    if (pending.thumbnail) {
        thumbnail = result.thumbnail.isNull()
            ? (result.image.size() == m_thumbnailSize ? result.image
                                                      : makeThumbnail(result.image, m_thumbnailSize))
            : result.thumbnail;
        image = thumbnail;
    } else {
        image = result.image;
        thumbnail = result.thumbnail;
    }
    if (image.isNull()) {
        finishFailure(operationKey, generation,
                      pending.thumbnail ? QStringLiteral("Thumbnail could not be decoded")
                                        : QStringLiteral("Image could not be decoded"));
        return;
    }

    const QUrl source = saveResult(pending.key, image, pending.thumbnail, pending.permanent);
    if (source.isEmpty()) {
        finishFailure(operationKey, generation,
                      QStringLiteral("Could not store image for QML display"));
        return;
    }

    QUrl thumbnailSource;
    if (pending.thumbnail) {
        m_thumbnails.insert(pending.key, image);
        thumbnailSource = source;
    } else if (pending.permanent) {
        m_images.insert(pending.key, image);
        m_transientImages.remove(pending.key);
        m_transientKeys.remove(pending.key);
        if (!thumbnail.isNull()) {
            m_thumbnails.insert(pending.key, thumbnail);
            thumbnailSource = saveResult(pending.key, thumbnail, true,
                                         m_thumbnailGeneration);
        }
    } else {
        m_transientImages.insert(pending.key, image);
        m_transientKeys.insert(pending.key);
        if (!thumbnail.isNull()) {
            m_thumbnails.insert(pending.key, thumbnail);
            thumbnailSource = saveResult(pending.key, thumbnail, true, false);
        }
    }

    QList<Subscriber> subscribers;
    removePending(operationKey, generation, &subscribers);
    updateCacheBytes();
    for (const Subscriber &subscriber : subscribers) {
        if (!m_requestOperations.contains(subscriber.requestId)) {
            continue;
        }
        m_requestOperations.remove(subscriber.requestId);
        if (pending.thumbnail) {
            emit thumbnailReady(subscriber.requestId, subscriber.id, source);
        } else {
            emit imageReady(subscriber.requestId, subscriber.id, source);
            if (!thumbnailSource.isEmpty()) {
                emit thumbnailReady(subscriber.requestId, subscriber.id, thumbnailSource);
            }
        }
    }
}

void NativeAssetCache::finishFailure(const QString &operationKey, quint64 generation,
                                     const QString &message) {
    QList<Subscriber> subscribers;
    removePending(operationKey, generation, &subscribers);
    for (const Subscriber &subscriber : subscribers) {
        if (!m_requestOperations.contains(subscriber.requestId)) {
            continue;
        }
        m_requestOperations.remove(subscriber.requestId);
        emit loadFailed(subscriber.requestId, subscriber.id, message);
    }
}

void NativeAssetCache::removePending(const QString &operationKey, quint64 generation,
                                     QList<Subscriber> *subscribers) {
    auto it = m_pending.find(operationKey);
    if (it == m_pending.end() || it->generation != generation) {
        return;
    }
    if (subscribers) {
        *subscribers = it->subscribers;
    }
    m_pending.erase(it);
    updatePendingCount();
}

void NativeAssetCache::cancelOperation(const QString &operationKey, const QString &id) {
    auto it = m_pending.find(operationKey);
    if (it == m_pending.end()) {
        return;
    }
    PendingRequest pending = it.value();
    m_pending.erase(it);
    if (pending.reply) {
        pending.reply->abort();
    }
    if (pending.thumbnailProcess) {
        pending.thumbnailProcess->kill();
    }
    const QString extractorName = videoExtractorObjectName(operationKey, pending.generation);
    if (auto *extractor = findChild<CommonUi::AsyncVideoFrameExtractor *>(extractorName)) {
        extractor->cancel();
        extractor->deleteLater();
    }
    updatePendingCount();
    for (const Subscriber &subscriber : pending.subscribers) {
        if (!m_requestOperations.contains(subscriber.requestId)) {
            continue;
        }
        m_requestOperations.remove(subscriber.requestId);
        emit requestCancelled(subscriber.requestId, id.isEmpty() ? subscriber.id : id);
    }
}

void NativeAssetCache::updateCacheBytes() {
    const qint64 current = bytesUsed();
    if (current == m_reportedBytesUsed) {
        return;
    }
    m_reportedBytesUsed = current;
    emit bytesUsedChanged();
}

void NativeAssetCache::updatePendingCount() {
    const int current = pendingCount();
    if (current == m_reportedPendingCount) {
        return;
    }
    m_reportedPendingCount = current;
    emit pendingCountChanged();
}
