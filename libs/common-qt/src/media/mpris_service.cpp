#include "common-qt/mpris_service.h"

#include <common-qt/audio_engine.h>
#include <common-qt/widgets.h>
#include <QDBusAbstractAdaptor>
#include <QDBusConnection>
#include <QCryptographicHash>
#include <QDBusMessage>
#include <QDBusObjectPath>


namespace CommonUi {

namespace {

constexpr auto kObjectPath = "/org/mpris/MediaPlayer2";

QString playerInterface() {
  return QStringLiteral("org.mpris.MediaPlayer2.Player");
}

}
namespace MprisDetail {

class RootAdaptor : public QDBusAbstractAdaptor {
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
  RootAdaptor(MprisService *service, QWidget *window)
      : QDBusAbstractAdaptor(window), m_service(service), m_window(window) {}

  bool canQuit() const { return true; }
  bool canRaise() const { return true; }
  bool fullscreen() const { return false; }
  void setFullscreen(bool) {}
  bool canSetFullscreen() const { return false; }
  QString identity() const { return m_service ? m_service->m_identity : QString(); }
  QString desktopEntry() const { return m_service ? m_service->m_appId : QString(); }
  QStringList supportedUriSchemes() const { return {QStringLiteral("file")}; }
  QStringList supportedMimeTypes() const {
    return {QStringLiteral("audio/mpeg"), QStringLiteral("audio/flac"), QStringLiteral("audio/ogg"),
            QStringLiteral("audio/mp4"), QStringLiteral("audio/x-wav")};
  }

public slots:
  void Raise() {
    if (m_window) {
      // A headless start keeps the window hidden; Raise is how a desktop shell
      // or the widget brings that same backend's UI to the front.
      m_window->show();
      m_window->raise();
      m_window->activateWindow();
    }
    if (m_service) {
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
  MprisService *m_service = nullptr;
  QWidget *m_window = nullptr;
};

class PlayerAdaptor : public QDBusAbstractAdaptor {
  Q_OBJECT
  Q_CLASSINFO("D-Bus Interface", "org.mpris.MediaPlayer2.Player")

  Q_PROPERTY(QString PlaybackStatus READ playbackStatus NOTIFY playbackStatusChanged)
  Q_PROPERTY(QString LoopStatus READ loopStatus WRITE setLoopStatus NOTIFY loopStatusChanged)
  Q_PROPERTY(double Rate READ rate WRITE setRate)
  Q_PROPERTY(bool Shuffle READ shuffle WRITE setShuffle)
  Q_PROPERTY(QVariantMap Metadata READ metadata NOTIFY metadataChanged)
  Q_PROPERTY(double Volume READ volume WRITE setVolume NOTIFY volumeChanged)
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
  explicit PlayerAdaptor(MprisService *service, QWidget *window)
      : QDBusAbstractAdaptor(window), m_service(service) {}

  QString playbackStatus() const { return m_service ? m_service->m_playbackStatus : QString(); }
  QString loopStatus() const { return m_service ? m_service->m_loopStatus : QString(); }
  void setLoopStatus(const QString &status) {
    if (m_service) {
      emit m_service->loopStatusChangeRequested(status);
    }
  }
  double rate() const { return 1.0; }
  void setRate(double) {}
  bool shuffle() const { return false; }
  void setShuffle(bool) {}
  QVariantMap metadata() const { return m_service ? m_service->m_metadata : QVariantMap(); }
  double volume() const { return m_service ? m_service->m_volume : 0.0; }
  void setVolume(double volume) {
    if (m_service) {
      emit m_service->volumeChangeRequested(std::clamp(volume, 0.0, 1.0));
    }
  }
  qlonglong position() const { return m_service ? m_service->m_positionUs : 0; }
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
    const qlonglong targetUs = std::max<qlonglong>(0, m_service->m_positionUs + offsetUs);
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
  MprisService *m_service = nullptr;
};

}
MprisService::MprisService(const QString &appId, const QString &identity, QWidget *mainWindow,
                           QObject *parent)
    : QObject(parent), m_appId(appId), m_identity(identity), m_window(mainWindow) {
  if (!mainWindow) {
    return;
  }

  QDBusConnection bus = QDBusConnection::sessionBus();
  if (!bus.isConnected()) {
    return;
  }

  const QString serviceName = QStringLiteral("org.mpris.MediaPlayer2.") + m_appId;
  new MprisDetail::RootAdaptor(this, mainWindow);
  new MprisDetail::PlayerAdaptor(this, mainWindow);

  if (bus.registerService(serviceName)) {
    if (bus.registerObject(QString::fromLatin1(kObjectPath), mainWindow,
                           QDBusConnection::ExportAdaptors)) {
      m_registered = true;
    } else {
      bus.unregisterService(serviceName);
    }
  }
}

MprisService::~MprisService() {
  if (!m_registered) {
    return;
  }
  QDBusConnection bus = QDBusConnection::sessionBus();
  bus.unregisterObject(QString::fromLatin1(kObjectPath));
  bus.unregisterService(QStringLiteral("org.mpris.MediaPlayer2.") + m_appId);
  m_registered = false;
}

QString mprisPlaybackStatus(PlaybackState state) {
  switch (state) {
  case PlaybackState::Playing:
    return QStringLiteral("Playing");
  case PlaybackState::Paused:
    return QStringLiteral("Paused");
  case PlaybackState::Stopped:
    break;
  }
  return QStringLiteral("Stopped");
}

QString mprisLoopStatus(RepeatMode mode) {
  switch (mode) {
  case RepeatMode::One:
    return QStringLiteral("Track");
  case RepeatMode::All:
    return QStringLiteral("Playlist");
  case RepeatMode::Off:
    break;
  }
  return QStringLiteral("None");
}

RepeatMode mprisRepeatMode(const QString &status) {
  if (status == QLatin1String("Track")) {
    return RepeatMode::One;
  }
  if (status == QLatin1String("Playlist")) {
    return RepeatMode::All;
  }
  return RepeatMode::Off;
}

void MprisService::setPlaybackStatus(const QString &status) {
  if (m_playbackStatus == status) {
    return;
  }
  m_playbackStatus = status;
  notifyPropertiesChanged({{QStringLiteral("PlaybackStatus"), status}});
}

void MprisService::setPlaybackStatus(PlaybackState state) {
  setPlaybackStatus(mprisPlaybackStatus(state));
}

void MprisService::setLoopStatus(const QString &status) {
  if (m_loopStatus == status) {
    return;
  }
  m_loopStatus = status;
  notifyPropertiesChanged({{QStringLiteral("LoopStatus"), status}});
}

void MprisService::setLoopStatus(RepeatMode mode) {
  setLoopStatus(mprisLoopStatus(mode));
}

void MprisService::setVolume(double volume) {
  const double clamped = std::clamp(volume, 0.0, 1.0);
  if (qFuzzyCompare(m_volume, clamped)) {
    return;
  }
  m_volume = clamped;
  notifyPropertiesChanged({{QStringLiteral("Volume"), clamped}});
}

void MprisService::setPositionUs(qlonglong positionUs) {
  m_positionUs = std::max<qlonglong>(0, positionUs);
}

void MprisService::setMetadata(const MprisMetadata &metadata) {
  QVariantMap map;
  const QByteArray trackDigest = QCryptographicHash::hash(
      metadata.localFilePath.toUtf8(), QCryptographicHash::Sha256).toHex();
  map[QStringLiteral("mpris:trackid")] =
      QVariant::fromValue(QDBusObjectPath(QStringLiteral("/org/mpris/MediaPlayer2/Track/%1")
                                               .arg(QString::fromLatin1(trackDigest))));
  map[QStringLiteral("mpris:length")] = metadata.durationUs;
  if (!metadata.localFilePath.isEmpty()) {
    map[QStringLiteral("xesam:url")] = QUrl::fromLocalFile(metadata.localFilePath).toString();
  }
  map[QStringLiteral("xesam:title")] = metadata.title;
  if (!metadata.artist.isEmpty()) {
    map[QStringLiteral("xesam:artist")] = QStringList{metadata.artist};
  }
  if (!metadata.album.isEmpty()) {
    map[QStringLiteral("xesam:album")] = metadata.album;
  }
  if (!metadata.genre.isEmpty()) {
    map[QStringLiteral("xesam:genre")] = QStringList{metadata.genre};
  }
  if (metadata.trackNumber > 0) {
    map[QStringLiteral("xesam:trackNumber")] = metadata.trackNumber;
  }
  if (!metadata.coverArtPath.isEmpty()) {
    map[QStringLiteral("mpris:artUrl")] = QUrl::fromLocalFile(metadata.coverArtPath).toString();
  }

  m_metadata = map;
  notifyPropertiesChanged({{QStringLiteral("Metadata"), m_metadata}});
}

void MprisService::notifyPropertiesChanged(const QVariantMap &changedProperties) {
  if (!m_registered) {
    return;
  }
  QDBusMessage message = QDBusMessage::createSignal(
      QString::fromLatin1(kObjectPath), QStringLiteral("org.freedesktop.DBus.Properties"),
      QStringLiteral("PropertiesChanged"));
  message << playerInterface() << changedProperties << QStringList();
  QDBusConnection::sessionBus().send(message);
}

}
#include "mpris_service.moc"
