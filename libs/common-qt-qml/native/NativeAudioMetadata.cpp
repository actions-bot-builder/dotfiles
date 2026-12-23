#include "NativeAudioMetadata.h"

#include <common-qt/audio_metadata_io.h>

#include <QBuffer>
#include <QImage>
#include <QJSValue>
#include <QThreadPool>
#include <QtConcurrent/QtConcurrentRun>

#include <exception>
#include <utility>

namespace {

QStringList stringList(const QVariant &value) {
    if (value.metaType().id() == QMetaType::QStringList) {
        return value.toStringList();
    }

    QStringList result;
    if (value.metaType().id() == QMetaType::QVariantList) {
        const QVariantList values = value.toList();
        result.reserve(values.size());
        for (const QVariant &entry : values) {
            result.append(entry.toString());
        }
    } else if (value.isValid() && !value.isNull()) {
        result.append(value.toString());
    }
    return result;
}

QByteArray bytesFromPictureMap(const QVariantMap &map) {
    const QVariant base64Value = map.value(QStringLiteral("dataBase64"));
    if (base64Value.isValid()) {
        return QByteArray::fromBase64(base64Value.toString().toLatin1());
    }

    const QVariant dataValue = map.value(QStringLiteral("data"));
    if (dataValue.metaType().id() == QMetaType::QByteArray) {
        return dataValue.toByteArray();
    }
    if (dataValue.metaType().id() == QMetaType::QVariantList) {
        const QVariantList values = dataValue.toList();
        QByteArray bytes;
        bytes.reserve(values.size());
        for (const QVariant &value : values) {
            bytes.append(static_cast<char>(value.toInt()));
        }
        return bytes;
    }

    QString dataUrl = dataValue.toString();
    const qsizetype comma = dataUrl.indexOf(QLatin1Char(','));
    if (dataUrl.startsWith(QLatin1String("data:")) && comma >= 0) {
        dataUrl = dataUrl.mid(comma + 1);
    }
    return QByteArray::fromBase64(dataUrl.toLatin1());
}

QVariantMap resultMap(bool ok, const QString &error = QString()) {
    return {{QStringLiteral("ok"), ok}, {QStringLiteral("error"), error}};
}

QThreadPool &audioMetadataPool() {
    static QThreadPool pool;
    static const bool configured = []() {
        pool.setMaxThreadCount(1);
        pool.setExpiryTimeout(-1);
        return true;
    }();
    Q_UNUSED(configured);
    return pool;
}

} // namespace

NativeAudioMetadata::NativeAudioMetadata(QObject *parent) : QObject(parent) {}

QVariantMap NativeAudioMetadata::metadata() const {
    return toMap(m_metadata);
}

void NativeAudioMetadata::setMetadata(const QVariantMap &metadata) {
    const CommonUi::AudioMetadata next = fromMap(metadata);
    if (m_metadata == next) {
        return;
    }
    m_metadata = next;
    emit metadataChanged();
}

QString NativeAudioMetadata::sourceContainer() const {
    return m_metadata.sourceContainer;
}

bool NativeAudioMetadata::isEmpty() const {
    return m_metadata.isEmpty();
}

int NativeAudioMetadata::pendingRequestCount() const {
    return m_watchers.size();
}

QStringList NativeAudioMetadata::values(const QString &key) const {
    return m_metadata.values(key);
}

QString NativeAudioMetadata::value(const QString &key) const {
    return m_metadata.value(key);
}

void NativeAudioMetadata::setValues(const QString &key, const QStringList &values) {
    m_metadata.setValues(key, values);
    emit metadataChanged();
}

void NativeAudioMetadata::setValue(const QString &key, const QString &value) {
    m_metadata.setValue(key, value);
    emit metadataChanged();
}

void NativeAudioMetadata::removeKey(const QString &key) {
    m_metadata.removeKey(key);
    emit metadataChanged();
}

QString NativeAudioMetadata::title() const {
    return m_metadata.title();
}

void NativeAudioMetadata::setTitle(const QString &value) {
    m_metadata.setTitle(value);
    emit metadataChanged();
}

QStringList NativeAudioMetadata::artists() const {
    return m_metadata.artists();
}

QString NativeAudioMetadata::artist() const {
    return m_metadata.artist();
}

void NativeAudioMetadata::setArtist(const QString &value) {
    m_metadata.setArtist(value);
    emit metadataChanged();
}

QString NativeAudioMetadata::album() const {
    return m_metadata.album();
}

void NativeAudioMetadata::setAlbum(const QString &value) {
    m_metadata.setAlbum(value);
    emit metadataChanged();
}

QString NativeAudioMetadata::genre() const {
    return m_metadata.genre();
}

void NativeAudioMetadata::setGenre(const QString &value) {
    m_metadata.setGenre(value);
    emit metadataChanged();
}

QString NativeAudioMetadata::date() const {
    return m_metadata.date();
}

void NativeAudioMetadata::setDate(const QString &value) {
    m_metadata.setDate(value);
    emit metadataChanged();
}

int NativeAudioMetadata::year() const {
    return m_metadata.year();
}

void NativeAudioMetadata::setYear(int value) {
    m_metadata.setYear(value);
    emit metadataChanged();
}

int NativeAudioMetadata::trackNumber() const {
    return m_metadata.trackNumber();
}

void NativeAudioMetadata::setTrackNumber(int value) {
    m_metadata.setTrackNumber(value);
    emit metadataChanged();
}

QString NativeAudioMetadata::comment() const {
    return m_metadata.comment();
}

void NativeAudioMetadata::setComment(const QString &value) {
    m_metadata.setComment(value);
    emit metadataChanged();
}

QVariantMap NativeAudioMetadata::frontCover() const {
    const CommonUi::EmbeddedPicture picture = m_metadata.frontCover();
    QVariantMap map = pictureToMap(picture);
    map.insert(QStringLiteral("found"), !picture.isEmpty());
    return map;
}

void NativeAudioMetadata::replaceFrontCover(const QVariantMap &picture) {
    m_metadata.replaceFrontCover(pictureFromMap(picture));
    emit metadataChanged();
}

void NativeAudioMetadata::removeFrontCover() {
    m_metadata.removeFrontCover();
    emit metadataChanged();
}

void NativeAudioMetadata::removeAllPictures() {
    m_metadata.removeAllPictures();
    emit metadataChanged();
}

void NativeAudioMetadata::stripInvalidatedAudioTags(bool keepAlbumReplayGain) {
    m_metadata.stripInvalidatedAudioTags(keepAlbumReplayGain);
    emit metadataChanged();
}

QString NativeAudioMetadata::detectImageMimeType(const QString &dataBase64) const {
    return CommonUi::AudioMetadataUtils::detectImageMimeType(
        QByteArray::fromBase64(dataBase64.toLatin1()));
}

QVariantMap NativeAudioMetadata::populateImageDimensions(const QVariantMap &picture) const {
    CommonUi::EmbeddedPicture value = pictureFromMap(picture);
    CommonUi::AudioMetadataUtils::populateImageDimensions(&value);
    QVariantMap result = pictureToMap(value);
    for (auto it = picture.constBegin(); it != picture.constEnd(); ++it) {
        if (!result.contains(it.key())) {
            result.insert(it.key(), it.value());
        }
    }
    return result;
}

QVariantMap NativeAudioMetadata::thumbnailFromBytes(const QString &dataBase64, int sidePx) const {
    const QImage thumbnail = CommonUi::AudioMetadataUtils::thumbnailFromBytes(
        QByteArray::fromBase64(dataBase64.toLatin1()), sidePx);
    if (thumbnail.isNull()) {
        return resultMap(false, QStringLiteral("Cannot decode picture thumbnail"));
    }

    QByteArray pngBytes;
    QBuffer buffer(&pngBytes);
    if (!buffer.open(QIODevice::WriteOnly) || !thumbnail.save(&buffer, "PNG")) {
        return resultMap(false, QStringLiteral("Cannot encode picture thumbnail"));
    }
    return {{QStringLiteral("ok"), true},
            {QStringLiteral("dataBase64"), QString::fromLatin1(pngBytes.toBase64())},
            {QStringLiteral("mimeType"), QStringLiteral("image/png")},
            {QStringLiteral("width"), thumbnail.width()},
            {QStringLiteral("height"), thumbnail.height()}};
}

QVariantMap NativeAudioMetadata::thumbnailFromPicture(const QVariantMap &picture,
                                                      int sidePx) const {
    return thumbnailFromBytes(picture.value(QStringLiteral("dataBase64")).toString(), sidePx);
}

void NativeAudioMetadata::silenceTagLibWarnings() const {
    CommonUi::AudioMetadataIo::silenceTagLibWarnings();
}

int NativeAudioMetadata::readFileAsync(const QString &filePath) {
    return enqueue(QStringLiteral("read"), [filePath]() {
        CommonUi::AudioMetadata metadata;
        QString error;
        const bool ok = CommonUi::AudioMetadataIo::read(filePath, &metadata, &error);
        QVariantMap result = resultMap(ok, error);
        if (ok) {
            result.insert(QStringLiteral("metadata"), toMap(metadata));
        }
        return result;
    });
}

int NativeAudioMetadata::readPicturesAsync(const QString &filePath) {
    return enqueue(QStringLiteral("readPictures"), [filePath]() {
        bool ok = false;
        QString error;
        const QList<CommonUi::EmbeddedPicture> pictures =
            CommonUi::AudioMetadataIo::readPictures(filePath, &ok, &error);
        QVariantList resultPictures;
        resultPictures.reserve(pictures.size());
        for (const CommonUi::EmbeddedPicture &picture : pictures) {
            resultPictures.append(pictureToMap(picture));
        }
        QVariantMap result = resultMap(ok, error);
        result.insert(QStringLiteral("pictures"), resultPictures);
        return result;
    });
}

int NativeAudioMetadata::writeFileAsync(const QString &filePath, bool atomic,
                                        bool preserveMtime) {
    const CommonUi::AudioMetadata metadata = m_metadata;
    return enqueue(QStringLiteral("write"), [filePath, metadata, atomic, preserveMtime]() {
        return writeResultToMap(
            CommonUi::AudioMetadataIo::write(filePath, metadata, atomic, preserveMtime));
    });
}

int NativeAudioMetadata::writeMetadataAsync(const QString &filePath,
                                            const QVariantMap &metadata,
                                            bool atomic, bool preserveMtime) {
    return enqueue(QStringLiteral("write"), [filePath, metadata, atomic, preserveMtime]() {
        return writeResultToMap(CommonUi::AudioMetadataIo::write(
            filePath, fromMap(metadata), atomic, preserveMtime));
    });
}

int NativeAudioMetadata::replaceFrontCoverFileAsync(const QString &filePath,
                                                    const QString &dataBase64,
                                                    const QString &mimeType,
                                                    const QString &description,
                                                    bool preserveMtime) {
    return enqueue(QStringLiteral("replaceFrontCover"),
                   [filePath, dataBase64, mimeType, description, preserveMtime]() {
        QString error;
        const bool ok = CommonUi::AudioMetadataIo::replaceFrontCover(
            filePath, QByteArray::fromBase64(dataBase64.toLatin1()), mimeType,
            description, preserveMtime, &error);
        return resultMap(ok, error);
    });
}

int NativeAudioMetadata::removeFrontCoverFileAsync(const QString &filePath,
                                                   bool preserveMtime) {
    return enqueue(QStringLiteral("removeFrontCover"), [filePath, preserveMtime]() {
        QString error;
        const bool ok = CommonUi::AudioMetadataIo::removeFrontCover(
            filePath, preserveMtime, &error);
        return resultMap(ok, error);
    });
}

int NativeAudioMetadata::removeAllPicturesFileAsync(const QString &filePath,
                                                    bool preserveMtime) {
    return enqueue(QStringLiteral("removeAllPictures"), [filePath, preserveMtime]() {
        QString error;
        const bool ok = CommonUi::AudioMetadataIo::removeAllPictures(
            filePath, preserveMtime, &error);
        return resultMap(ok, error);
    });
}

int NativeAudioMetadata::replacePicturesFileAsync(const QString &filePath,
                                                  const QVariantList &pictures,
                                                  bool preserveMtime) {
    return enqueue(QStringLiteral("replacePictures"), [filePath, pictures, preserveMtime]() {
        QList<CommonUi::EmbeddedPicture> values;
        values.reserve(pictures.size());
        for (const QVariant &picture : pictures) {
            values.append(pictureFromMap(picture.toMap()));
        }
        QString error;
        const bool ok = CommonUi::AudioMetadataIo::replacePictures(
            filePath, values, preserveMtime, &error);
        return resultMap(ok, error);
    });
}

int NativeAudioMetadata::verifyFileAsync(const QString &filePath,
                                         const QVariantMap &expected,
                                         const QStringList &ignoredUnsupportedFields) {
    return enqueue(QStringLiteral("verify"), [filePath, expected, ignoredUnsupportedFields]() {
        return verificationToMap(CommonUi::AudioMetadataIo::verify(
            filePath, fromMap(expected), ignoredUnsupportedFields));
    });
}

int NativeAudioMetadata::readAudioDurationAsync(const QString &filePath) {
    return enqueue(QStringLiteral("readAudioDuration"), [filePath]() {
        qint64 durationMs = 0;
        const bool ok = CommonUi::AudioMetadataIo::readAudioDurationMs(filePath, &durationMs);
        QVariantMap result = resultMap(
            ok, ok ? QString() : QStringLiteral("Cannot read audio duration from %1").arg(filePath));
        result.insert(QStringLiteral("durationMs"), durationMs);
        return result;
    });
}

QVariantMap NativeAudioMetadata::atomicRewriteFile(const QString &filePath,
                                                   const QJSValue &mutate,
                                                   bool preserveMtime) {
    if (!mutate.isCallable()) {
        return resultMap(false, QStringLiteral("Mutation callback is not callable"));
    }

    QString error;
    const bool ok = CommonUi::AudioMetadataUtils::atomicRewriteFile(
        filePath,
        [&mutate, &error](const QString &tempPath, QString *mutationError) {
            QJSValue outcome = mutate.call({QJSValue(tempPath)});
            if (outcome.isError()) {
                error = outcome.toString();
                if (mutationError) {
                    *mutationError = error;
                }
                return false;
            }

            bool accepted = false;
            if (outcome.isBool()) {
                accepted = outcome.toBool();
            } else if (outcome.isObject() && outcome.property(QStringLiteral("ok")).isBool()) {
                accepted = outcome.property(QStringLiteral("ok")).toBool();
                error = outcome.property(QStringLiteral("error")).toString();
            } else {
                error = QStringLiteral("Mutation callback must return bool or {ok, error}");
            }

            if (!accepted && mutationError) {
                *mutationError = error;
            }
            return accepted;
        },
        preserveMtime, &error);
    return resultMap(ok, error);
}

int NativeAudioMetadata::enqueue(const QString &operation, Task task) {
    int requestId = m_nextRequestId++;
    if (requestId <= 0) {
        m_nextRequestId = 2;
        requestId = 1;
    }

    auto *watcher = new QFutureWatcher<QVariantMap>(this);
    m_watchers.insert(requestId, watcher);
    emit pendingRequestCountChanged();

    connect(watcher, &QFutureWatcher<QVariantMap>::finished, this,
            [this, watcher, requestId, operation]() {
        const QVariantMap result = watcher->result();
        m_watchers.remove(requestId);
        watcher->deleteLater();

        if (operation == QLatin1String("read") && result.value(QStringLiteral("ok")).toBool()) {
            setMetadata(result.value(QStringLiteral("metadata")).toMap());
        }

        emit pendingRequestCountChanged();
        emit operationFinished(requestId, operation, result);
    });

    watcher->setFuture(QtConcurrent::run(&audioMetadataPool(), [task = std::move(task)]() mutable {
        try {
            return task();
        } catch (const std::exception &exception) {
            return errorResult(QString::fromUtf8(exception.what()));
        } catch (...) {
            return errorResult(QStringLiteral("Unknown audio metadata operation failure"));
        }
    }));
    return requestId;
}

CommonUi::AudioMetadata NativeAudioMetadata::fromMap(const QVariantMap &map) {
    CommonUi::AudioMetadata metadata;
    metadata.sourceContainer = map.value(QStringLiteral("sourceContainer")).toString();

    const QVariantMap properties = map.value(QStringLiteral("properties")).toMap();
    for (auto it = properties.constBegin(); it != properties.constEnd(); ++it) {
        metadata.setValues(it.key(), stringList(it.value()));
    }

    const QVariantList pictures = map.value(QStringLiteral("pictures")).toList();
    metadata.pictures.reserve(pictures.size());
    for (const QVariant &picture : pictures) {
        metadata.pictures.append(pictureFromMap(picture.toMap()));
    }
    return metadata;
}

QVariantMap NativeAudioMetadata::toMap(const CommonUi::AudioMetadata &metadata) {
    QVariantMap properties;
    for (auto it = metadata.properties.constBegin(); it != metadata.properties.constEnd(); ++it) {
        properties.insert(it.key(), it.value());
    }

    QVariantList pictures;
    pictures.reserve(metadata.pictures.size());
    for (const CommonUi::EmbeddedPicture &picture : metadata.pictures) {
        pictures.append(pictureToMap(picture));
    }

    return {{QStringLiteral("properties"), properties},
            {QStringLiteral("pictures"), pictures},
            {QStringLiteral("sourceContainer"), metadata.sourceContainer}};
}

CommonUi::EmbeddedPicture NativeAudioMetadata::pictureFromMap(const QVariantMap &map) {
    CommonUi::EmbeddedPicture picture;
    picture.data = bytesFromPictureMap(map);
    picture.mimeType = map.value(QStringLiteral("mimeType")).toString();
    picture.description = map.value(QStringLiteral("description")).toString();
    picture.type = map.value(QStringLiteral("type"), CommonUi::EmbeddedPicture::kTypeOther).toInt();
    picture.width = map.value(QStringLiteral("width")).toInt();
    picture.height = map.value(QStringLiteral("height")).toInt();
    picture.colorDepth = map.value(QStringLiteral("colorDepth")).toInt();
    picture.indexedColors = map.value(QStringLiteral("indexedColors")).toInt();
    if (picture.mimeType.isEmpty()) {
        picture.mimeType = CommonUi::AudioMetadataUtils::detectImageMimeType(picture.data);
    }
    CommonUi::AudioMetadataUtils::populateImageDimensions(&picture);
    return picture;
}

QVariantMap NativeAudioMetadata::pictureToMap(const CommonUi::EmbeddedPicture &picture) {
    return {{QStringLiteral("dataBase64"), QString::fromLatin1(picture.data.toBase64())},
            {QStringLiteral("mimeType"), picture.mimeType},
            {QStringLiteral("description"), picture.description},
            {QStringLiteral("type"), picture.type},
            {QStringLiteral("width"), picture.width},
            {QStringLiteral("height"), picture.height},
            {QStringLiteral("colorDepth"), picture.colorDepth},
            {QStringLiteral("indexedColors"), picture.indexedColors}};
}

QVariantMap NativeAudioMetadata::writeResultToMap(
    const CommonUi::AudioMetadataWriteResult &result) {
    return {{QStringLiteral("ok"), result.ok},
            {QStringLiteral("error"), result.error},
            {QStringLiteral("unsupportedFields"), result.unsupportedFields},
            {QStringLiteral("allMetadataWritten"), result.allMetadataWritten()}};
}

QVariantMap NativeAudioMetadata::verificationToMap(
    const CommonUi::AudioMetadataVerification &result) {
    return {{QStringLiteral("ok"), result.ok},
            {QStringLiteral("mismatches"), result.mismatches},
            {QStringLiteral("warnings"), result.warnings}};
}

QVariantMap NativeAudioMetadata::errorResult(const QString &error) {
    return resultMap(false, error);
}
