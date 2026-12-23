#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <common-qt/audio_metadata.h>

#include <QFutureWatcher>
#include <QHash>
#include <QJSValue>
#include <QObject>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

class NativeAudioMetadata : public QObject {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeAudioMetadata)
    Q_PROPERTY(QVariantMap metadata READ metadata WRITE setMetadata NOTIFY metadataChanged)
    Q_PROPERTY(QString sourceContainer READ sourceContainer NOTIFY metadataChanged)
    Q_PROPERTY(bool empty READ isEmpty NOTIFY metadataChanged)
    Q_PROPERTY(int pendingRequestCount READ pendingRequestCount NOTIFY pendingRequestCountChanged)

public:
    explicit NativeAudioMetadata(QObject *parent = nullptr);
    ~NativeAudioMetadata() override = default;

    QVariantMap metadata() const;
    void setMetadata(const QVariantMap &metadata);
    QString sourceContainer() const;
    bool isEmpty() const;
    int pendingRequestCount() const;

    Q_INVOKABLE QStringList values(const QString &key) const;
    Q_INVOKABLE QString value(const QString &key) const;
    Q_INVOKABLE void setValues(const QString &key, const QStringList &values);
    Q_INVOKABLE void setValue(const QString &key, const QString &value);
    Q_INVOKABLE void removeKey(const QString &key);

    Q_INVOKABLE QString title() const;
    Q_INVOKABLE void setTitle(const QString &value);
    Q_INVOKABLE QStringList artists() const;
    Q_INVOKABLE QString artist() const;
    Q_INVOKABLE void setArtist(const QString &value);
    Q_INVOKABLE QString album() const;
    Q_INVOKABLE void setAlbum(const QString &value);
    Q_INVOKABLE QString genre() const;
    Q_INVOKABLE void setGenre(const QString &value);
    Q_INVOKABLE QString date() const;
    Q_INVOKABLE void setDate(const QString &value);
    Q_INVOKABLE int year() const;
    Q_INVOKABLE void setYear(int value);
    Q_INVOKABLE int trackNumber() const;
    Q_INVOKABLE void setTrackNumber(int value);
    Q_INVOKABLE QString comment() const;
    Q_INVOKABLE void setComment(const QString &value);

    Q_INVOKABLE QVariantMap frontCover() const;
    Q_INVOKABLE void replaceFrontCover(const QVariantMap &picture);
    Q_INVOKABLE void removeFrontCover();
    Q_INVOKABLE void removeAllPictures();
    Q_INVOKABLE void stripInvalidatedAudioTags(bool keepAlbumReplayGain = false);

    Q_INVOKABLE QString detectImageMimeType(const QString &dataBase64) const;
    Q_INVOKABLE QVariantMap populateImageDimensions(const QVariantMap &picture) const;
    Q_INVOKABLE QVariantMap thumbnailFromBytes(const QString &dataBase64, int sidePx) const;
    Q_INVOKABLE QVariantMap thumbnailFromPicture(const QVariantMap &picture, int sidePx) const;
    Q_INVOKABLE void silenceTagLibWarnings() const;

    Q_INVOKABLE int readFileAsync(const QString &filePath);
    Q_INVOKABLE int readPicturesAsync(const QString &filePath);
    Q_INVOKABLE int writeFileAsync(const QString &filePath, bool atomic = true,
                                   bool preserveMtime = true);
    Q_INVOKABLE int writeMetadataAsync(const QString &filePath, const QVariantMap &metadata,
                                       bool atomic = true, bool preserveMtime = true);
    Q_INVOKABLE int replaceFrontCoverFileAsync(const QString &filePath,
                                               const QString &dataBase64,
                                               const QString &mimeType = QString(),
                                               const QString &description = QString(),
                                               bool preserveMtime = true);
    Q_INVOKABLE int removeFrontCoverFileAsync(const QString &filePath,
                                              bool preserveMtime = true);
    Q_INVOKABLE int removeAllPicturesFileAsync(const QString &filePath,
                                               bool preserveMtime = true);
    Q_INVOKABLE int replacePicturesFileAsync(const QString &filePath,
                                             const QVariantList &pictures,
                                             bool preserveMtime = true);
    Q_INVOKABLE int verifyFileAsync(const QString &filePath, const QVariantMap &expected,
                                    const QStringList &ignoredUnsupportedFields = {});
    Q_INVOKABLE int readAudioDurationAsync(const QString &filePath);

    /// Runs a synchronous QML mutation callback against an atomic sibling copy.
    /// The callback receives the temporary path and returns bool or {ok, error}.
    Q_INVOKABLE QVariantMap atomicRewriteFile(const QString &filePath,
                                              const QJSValue &mutate,
                                              bool preserveMtime = true);

signals:
    void metadataChanged();
    void pendingRequestCountChanged();
    void operationFinished(int requestId, const QString &operation,
                           const QVariantMap &result);

private:
    using Task = std::function<QVariantMap()>;

    int enqueue(const QString &operation, Task task);
    static CommonUi::AudioMetadata fromMap(const QVariantMap &map);
    static QVariantMap toMap(const CommonUi::AudioMetadata &metadata);
    static CommonUi::EmbeddedPicture pictureFromMap(const QVariantMap &map);
    static QVariantMap pictureToMap(const CommonUi::EmbeddedPicture &picture);
    static QVariantMap writeResultToMap(const CommonUi::AudioMetadataWriteResult &result);
    static QVariantMap verificationToMap(const CommonUi::AudioMetadataVerification &result);
    static QVariantMap errorResult(const QString &error);

    CommonUi::AudioMetadata m_metadata;
    QHash<int, QFutureWatcher<QVariantMap> *> m_watchers;
    int m_nextRequestId = 1;
};
