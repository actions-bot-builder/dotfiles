#pragma once

#include <QObject>
#include <QString>
#include <QVariantMap>

class QWidget;

namespace CommonUi {

enum class PlaybackState;
enum class RepeatMode;
namespace MprisDetail {
class RootAdaptor;
class PlayerAdaptor;
}
/// What the desktop shows for the current track.
struct MprisMetadata {
  QString title;
  QString artist;
  QString album;
  QString genre;
  int trackNumber = 0;
  qlonglong durationUs = 0;
  /// Local file being played; exported as xesam:url.
  QString localFilePath;
  /// Local cover file; exported as mpris:artUrl when it exists.
  QString coverArtPath;
};

/// Standard freedesktop MPRIS2 D-Bus service.
///
/// Registers `org.mpris.MediaPlayer2.<appId>` on the session bus and exposes
/// both the root and player interfaces, so media keys, the desktop's media
/// widget and playerctl work without any application-specific code. The service
/// owns the D-Bus adaptors; the application only pushes state in (status, loop
/// mode, volume, position, metadata) and reacts to the request signals.
///
/// State setters are for the host. The adaptor never calls them directly: an
/// external `SetLoopStatus`/`SetVolume` emits a request signal, the host applies
/// it to its engine, and the engine's own change notification calls the setter.
class MprisService : public QObject {
  Q_OBJECT

public:
  /// `appId` is the D-Bus name suffix ("my-player"), `identity` the display
  /// name, and `mainWindow` the object the interfaces are exported on.
  MprisService(const QString &appId, const QString &identity, QWidget *mainWindow,
               QObject *parent = nullptr);
  ~MprisService() override;

  bool isRegistered() const { return m_registered; }

  /// "Playing", "Paused" or "Stopped".
  void setPlaybackStatus(const QString &status);
  void setPlaybackStatus(PlaybackState state);
  QString playbackStatus() const { return m_playbackStatus; }

  /// "None", "Track" or "Playlist".
  void setLoopStatus(const QString &status);
  void setLoopStatus(RepeatMode mode);
  QString loopStatus() const { return m_loopStatus; }

  /// 0.0 to 1.0.
  void setVolume(double volume);
  double volume() const { return m_volume; }

  void setPositionUs(qlonglong positionUs);
  qlonglong positionUs() const { return m_positionUs; }

  void setMetadata(const MprisMetadata &metadata);
  const QVariantMap &metadataMap() const { return m_metadata; }

signals:
  void playRequested();
  void pauseRequested();
  void playPauseRequested();
  void stopRequested();
  void nextRequested();
  void previousRequested();
  void seekRequested(qlonglong offsetUs);
  void setPositionRequested(qlonglong positionUs);
  void volumeChangeRequested(double volume);
  void loopStatusChangeRequested(const QString &loopStatus);
  void raiseRequested();
  void quitRequested();

private:
  friend class MprisDetail::RootAdaptor;
  friend class MprisDetail::PlayerAdaptor;

  /// Sends org.freedesktop.DBus.Properties.PropertiesChanged for the player.
  void notifyPropertiesChanged(const QVariantMap &changedProperties);

  QString m_appId;
  QString m_identity;
  QString m_playbackStatus = QStringLiteral("Stopped");
  QString m_loopStatus = QStringLiteral("None");
  double m_volume = 1.0;
  qlonglong m_positionUs = 0;
  QVariantMap m_metadata;
  QWidget *m_window = nullptr;
  bool m_registered = false;
};

/// MPRIS2 string spellings of the audio engine's state and repeat enums.
QString mprisPlaybackStatus(PlaybackState state);
QString mprisLoopStatus(RepeatMode mode);
RepeatMode mprisRepeatMode(const QString &status);

}