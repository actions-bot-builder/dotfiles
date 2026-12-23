#include "NativeMprisService.h"

#include <QCoreApplication>
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QWindow>
#include <QUrl>

#include <algorithm>

namespace {

constexpr auto kObjectPath = "/org/mpris/MediaPlayer2";
constexpr auto kRootInterface = "org.mpris.MediaPlayer2";
constexpr auto kPlayerInterface = "org.mpris.MediaPlayer2.Player";
constexpr auto kPropertiesInterface = "org.freedesktop.DBus.Properties";

} // namespace

class NativeMprisRootAdaptor final : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2")
    Q_PROPERTY(bool CanQuit READ canQuit CONSTANT)
    Q_PROPERTY(bool CanRaise READ canRaise CONSTANT)
    Q_PROPERTY(bool Fullscreen READ fullscreen WRITE setFullscreen)
    Q_PROPERTY(bool CanSetFullscreen READ canSetFullscreen CONSTANT)
    Q_PROPERTY(QString Identity READ identity CONSTANT)
    Q_PROPERTY(QString DesktopEntry READ desktopEntry CONSTANT)
    Q_PROPERTY(QStringList SupportedUriSchemes READ supportedUriSchemes CONSTANT)
    Q_PROPERTY(QStringList SupportedMimeTypes READ supportedMimeTypes CONSTANT)

public:
    explicit NativeMprisRootAdaptor(NativeMprisService *service)
        : QDBusAbstractAdaptor(service), m_service(service) {}

    bool canQuit() const { return true; }
    bool canRaise() const { return true; }
    bool fullscreen() const { return false; }
    void setFullscreen(bool) {}
    bool canSetFullscreen() const { return false; }
    QString identity() const { return m_service ? m_service->identity() : QString(); }
    QString desktopEntry() const { return m_service ? m_service->appId() : QString(); }
    QStringList supportedUriSchemes() const { return {QStringLiteral("file")}; }
    QStringList supportedMimeTypes() const {
        return {QStringLiteral("audio/mpeg"), QStringLiteral("audio/flac"),
                QStringLiteral("audio/ogg"), QStringLiteral("audio/mp4"),
                QStringLiteral("audio/x-wav")};
    }

public slots:
    void Raise() {
        if (m_service) {
            m_service->raiseWindow();
            emit m_service->raiseRequested();
        }
    }

    void Quit() {
        if (m_service) {
            emit m_service->quitRequested();
        }
        QCoreApplication::quit();
    }

private:
    NativeMprisService *m_service = nullptr;
};

class NativeMprisPlayerAdaptor final : public QDBusAbstractAdaptor {
    Q_OBJECT
    Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2.Player")
    Q_PROPERTY(QString PlaybackStatus READ playbackStatus NOTIFY playbackStatusChanged)
    Q_PROPERTY(QString LoopStatus READ loopStatus WRITE requestLoopStatus NOTIFY loopStatusChanged)
    Q_PROPERTY(double Rate READ rate WRITE setRate)
    Q_PROPERTY(bool Shuffle READ shuffle WRITE setShuffle)
    Q_PROPERTY(QVariantMap Metadata READ metadata NOTIFY metadataChanged)
    Q_PROPERTY(double Volume READ volume WRITE requestVolume NOTIFY volumeChanged)
    Q_PROPERTY(qlonglong Position READ position NOTIFY positionChanged)
    Q_PROPERTY(double MinimumRate READ minimumRate CONSTANT)
    Q_PROPERTY(double MaximumRate READ maximumRate CONSTANT)
    Q_PROPERTY(bool CanGoNext READ canGoNext CONSTANT)
    Q_PROPERTY(bool CanGoPrevious READ canGoPrevious CONSTANT)
    Q_PROPERTY(bool CanPlay READ canPlay CONSTANT)
    Q_PROPERTY(bool CanPause READ canPause CONSTANT)
    Q_PROPERTY(bool CanSeek READ canSeek CONSTANT)
    Q_PROPERTY(bool CanControl READ canControl CONSTANT)

public:
    explicit NativeMprisPlayerAdaptor(NativeMprisService *service)
        : QDBusAbstractAdaptor(service), m_service(service) {}

    QString playbackStatus() const {
        return m_service ? m_service->playbackStatus() : QString();
    }
    QString loopStatus() const { return m_service ? m_service->loopStatus() : QString(); }
    void requestLoopStatus(const QString &status) {
        if (m_service) {
            emit m_service->loopStatusChangeRequested(status);
        }
    }
    double rate() const { return 1.0; }
    void setRate(double) {}
    bool shuffle() const { return false; }
    void setShuffle(bool) {}
    QVariantMap metadata() const { return m_service ? m_service->metadata() : QVariantMap(); }
    double volume() const { return m_service ? m_service->volume() : 0.0; }
    void requestVolume(double volume) {
        if (m_service) {
            emit m_service->volumeChangeRequested(std::clamp(volume, 0.0, 1.0));
        }
    }
    qlonglong position() const { return m_service ? m_service->positionUs() : 0; }
    double minimumRate() const { return 1.0; }
    double maximumRate() const { return 1.0; }
    bool canGoNext() const { return true; }
    bool canGoPrevious() const { return true; }
    bool canPlay() const { return true; }
    bool canPause() const { return true; }
    bool canSeek() const { return true; }
    bool canControl() const { return true; }

signals:
    void Seeked(qlonglong positionUs);
    void playbackStatusChanged();
    void loopStatusChanged();
    void metadataChanged();
    void volumeChanged();
    void positionChanged();

public slots:
    void Next() {
        if (m_service) {
            emit m_service->nextRequested();
        }
    }
    void Previous() {
        if (m_service) {
            emit m_service->previousRequested();
        }
    }
    void Pause() {
        if (m_service) {
            emit m_service->pauseRequested();
        }
    }
    void PlayPause() {
        if (m_service) {
            emit m_service->playPauseRequested();
        }
    }
    void Stop() {
        if (m_service) {
            emit m_service->stopRequested();
        }
    }
    void Play() {
        if (m_service) {
            emit m_service->playRequested();
        }
    }
    void Seek(qlonglong offsetUs) {
        if (!m_service) {
            return;
        }
        const qlonglong targetUs = std::max<qlonglong>(0, m_service->positionUs() + offsetUs);
        emit m_service->seekRequested(offsetUs);
        emit Seeked(targetUs);
    }
    void SetPosition(const QDBusObjectPath &, qlonglong positionUs) {
        if (!m_service) {
            return;
        }
        emit m_service->setPositionRequested(positionUs);
        emit Seeked(positionUs);
    }

private:
    NativeMprisService *m_service = nullptr;
};

NativeMprisService::NativeMprisService(QObject *parent)
    : QObject(parent) {}

NativeMprisService::~NativeMprisService() {
    unregisterService();
}

QString NativeMprisService::appId() const { return m_appId; }
QString NativeMprisService::identity() const { return m_identity; }
QString NativeMprisService::serviceName() const { return m_serviceName; }
QString NativeMprisService::objectPath() const { return QString::fromLatin1(kObjectPath); }
bool NativeMprisService::isRegistered() const { return m_registered; }
QString NativeMprisService::lastError() const { return m_lastError; }
QString NativeMprisService::playbackStatus() const { return m_playbackStatus; }
QString NativeMprisService::loopStatus() const { return m_loopStatus; }
double NativeMprisService::volume() const { return m_volume; }
qlonglong NativeMprisService::positionUs() const { return m_positionUs; }
QVariantMap NativeMprisService::metadata() const { return m_metadata; }
QObject *NativeMprisService::window() const { return m_window.data(); }

void NativeMprisService::setWindow(QObject *window) {
    if (m_window == window) {
        return;
    }
    m_window = window;
    emit windowChanged();
}

bool NativeMprisService::registerService(const QString &appId, const QString &identity) {
    if (m_registered) {
        if (m_appId == appId && m_identity == identity) {
            return true;
        }
        setLastError(QStringLiteral("An MPRIS service is already registered by this object."));
        return false;
    }
    if (appId.trimmed().isEmpty()) {
        setLastError(QStringLiteral("The MPRIS application id cannot be empty."));
        return false;
    }

    const QString nextServiceName = QStringLiteral("org.mpris.MediaPlayer2.") + appId;
    if (m_appId != appId || m_identity != identity) {
        m_appId = appId;
        m_identity = identity;
        emit identityChanged();
    }
    m_serviceName = nextServiceName;
    emit registrationChanged();
    setLastError(QString());

    QDBusConnection bus = QDBusConnection::sessionBus();
    if (!bus.isConnected()) {
        setLastError(bus.lastError().message());
        emit registrationChanged();
        return false;
    }

    createAdaptors();
    if (!bus.registerService(m_serviceName)) {
        setLastError(bus.lastError().message());
        emit registrationChanged();
        return false;
    }
    if (!bus.registerObject(objectPath(), this, QDBusConnection::ExportAdaptors)) {
        setLastError(bus.lastError().message());
        bus.unregisterService(m_serviceName);
        emit registrationChanged();
        return false;
    }

    m_registered = true;
    emit registrationChanged();
    return true;
}

void NativeMprisService::unregisterService() {
    if (!m_registered) {
        return;
    }
    QDBusConnection bus = QDBusConnection::sessionBus();
    bus.unregisterObject(objectPath());
    bus.unregisterService(m_serviceName);
    m_registered = false;
    emit registrationChanged();
}

void NativeMprisService::setPlaybackStatus(const QString &status) {
    if (m_playbackStatus == status) {
        return;
    }
    m_playbackStatus = status;
    emit playbackStatusChanged();
    notifyPropertiesChanged({{QStringLiteral("PlaybackStatus"), status}});
}

void NativeMprisService::setLoopStatus(const QString &status) {
    if (m_loopStatus == status) {
        return;
    }
    m_loopStatus = status;
    emit loopStatusChanged();
    notifyPropertiesChanged({{QStringLiteral("LoopStatus"), status}});
}

void NativeMprisService::setVolume(double volume) {
    const double clamped = std::clamp(volume, 0.0, 1.0);
    if (qFuzzyCompare(m_volume, clamped)) {
        return;
    }
    m_volume = clamped;
    emit volumeChanged();
    notifyPropertiesChanged({{QStringLiteral("Volume"), clamped}});
}

void NativeMprisService::setPositionUs(qlonglong positionUs) {
    const qlonglong clamped = std::max<qlonglong>(0, positionUs);
    if (m_positionUs == clamped) {
        return;
    }
    m_positionUs = clamped;
    emit positionChanged();
}

void NativeMprisService::setTrackMetadata(const QVariantMap &track) {
    QVariantMap map;
    map.insert(QStringLiteral("mpris:trackid"), QVariant::fromValue(
        QDBusObjectPath(QStringLiteral("/org/mpris/MediaPlayer2/Track/1"))));
    map.insert(QStringLiteral("mpris:length"), track.value(QStringLiteral("durationUs")).toLongLong());

    const QString localFilePath = track.value(QStringLiteral("localFilePath")).toString();
    if (!localFilePath.isEmpty()) {
        map.insert(QStringLiteral("xesam:url"), QUrl::fromLocalFile(localFilePath).toString());
    }
    map.insert(QStringLiteral("xesam:title"), track.value(QStringLiteral("title")).toString());

    const QString artist = track.value(QStringLiteral("artist")).toString();
    if (!artist.isEmpty()) {
        map.insert(QStringLiteral("xesam:artist"), QStringList{artist});
    }
    const QString album = track.value(QStringLiteral("album")).toString();
    if (!album.isEmpty()) {
        map.insert(QStringLiteral("xesam:album"), album);
    }
    const QString genre = track.value(QStringLiteral("genre")).toString();
    if (!genre.isEmpty()) {
        map.insert(QStringLiteral("xesam:genre"), QStringList{genre});
    }
    const int trackNumber = track.value(QStringLiteral("trackNumber")).toInt();
    if (trackNumber > 0) {
        map.insert(QStringLiteral("xesam:trackNumber"), trackNumber);
    }
    const QString coverArtPath = track.value(QStringLiteral("coverArtPath")).toString();
    if (!coverArtPath.isEmpty()) {
        map.insert(QStringLiteral("mpris:artUrl"), QUrl::fromLocalFile(coverArtPath).toString());
    }

    m_metadata = map;
    emit metadataChanged();
    notifyPropertiesChanged({{QStringLiteral("Metadata"), m_metadata}});
}

void NativeMprisService::setLastError(const QString &error) {
    if (m_lastError == error) {
        return;
    }
    m_lastError = error;
    emit lastErrorChanged();
}

void NativeMprisService::raiseWindow() {
    auto *quickWindow = qobject_cast<QWindow *>(m_window.data());
    if (!quickWindow) {
        return;
    }
    quickWindow->raise();
    quickWindow->requestActivate();
}

void NativeMprisService::notifyPropertiesChanged(const QVariantMap &changedProperties) {
    if (!m_registered) {
        return;
    }
    QDBusMessage message = QDBusMessage::createSignal(
        objectPath(), QString::fromLatin1(kPropertiesInterface), QStringLiteral("PropertiesChanged"));
    message << QString::fromLatin1(kPlayerInterface) << changedProperties << QStringList();
    QDBusConnection::sessionBus().send(message);
}

void NativeMprisService::createAdaptors() {
    if (m_adaptorsCreated) {
        return;
    }
    new NativeMprisRootAdaptor(this);
    new NativeMprisPlayerAdaptor(this);
    m_adaptorsCreated = true;
}

#include "NativeMprisService.moc"
