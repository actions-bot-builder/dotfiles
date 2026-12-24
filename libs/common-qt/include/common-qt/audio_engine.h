#pragma once

#include <common-qt/audio_effects.h>

#include <QObject>
#include <memory>
#include <QString>
#include <QTimer>
#include <mpv/client.h>

namespace CommonUi {

enum class RepeatMode { Off = 0, One = 1, All = 2 };

enum class PlaybackState { Stopped, Playing, Paused };

/// Whether a freshly loaded file starts rolling. Restoring the last session on
/// launch loads paused, so opening the player never blares the previous song.
enum class StartMode { Play, Paused };

struct PlaybackOptions {
  static constexpr int kMinBufferMs = 100;
  static constexpr int kDefaultBufferMs = 200;
  static constexpr int kMaxBufferMs = 1000;

  int bufferMs = kDefaultBufferMs;
  bool lowCpuPitch = false;
  /// Name the audio stream carries in the mixer.
  QString clientName = QStringLiteral("common-qt");
};

/// libmpv-backed audio playback: queue-free single-stream control that any
/// application can own, including the file preview pane.
class AudioEngine : public QObject {
  Q_OBJECT

public:
  explicit AudioEngine(QObject *parent = nullptr, PlaybackOptions options = {});
  ~AudioEngine() override;

  bool loadFile(const QString &filePath, StartMode mode = StartMode::Play);
  bool loadFileWithTemp(const QString &filePath, const QString &actualPathToPlay,
                        StartMode mode = StartMode::Play, qint64 initialDurationMs = 0);
  /// Seamlessly swaps the backing file of the currently loaded track (preserving
  /// playback state, A-B loop proportion, and position) while updating realtime effects.
  bool swapActiveFile(const QString &filePath, const QString &actualPathToPlay,
                      const AudioEffects &realtimeEffects);
  void play();
  void pause();
  void togglePause();
  void stop();
  void seek(qint64 positionMs);

  qint64 positionMs() const { return m_positionMs; }
  qint64 durationMs() const { return m_durationMs; }
  PlaybackState state() const { return m_state; }
  QString currentFilePath() const { return m_currentFilePath; }

  int volume() const { return m_volume; }
  void setVolume(int volume);

  AudioEffects audioEffects() const { return m_audioEffects; }
  /// Replaces the live equalizer/pitch/tempo chain. mpv keeps the filters
  /// across files, so one call covers every track loaded afterwards.
  void setAudioEffects(const AudioEffects &effects);

  RepeatMode repeatMode() const { return m_repeatMode; }
  void setRepeatMode(RepeatMode mode);

  /// Shuffle changes only how the queue is walked; it does not alter repeat.
  bool shuffleEnabled() const { return m_shuffleEnabled; }
  void setShuffleEnabled(bool enabled);

  void setLoopA(qint64 ms);
  void setLoopB(qint64 ms);
  void clearLoop();
  /// Advances the A/B loop state at `ms`: sets A, then B, then clears both.
  /// The A button and a middle click on the seek bar share this transition.
  void toggleLoopAt(qint64 ms);
  bool hasLoopA() const { return m_loopAMs >= 0; }
  bool hasLoopB() const { return m_loopBMs >= 0; }
  qint64 loopAMs() const { return m_loopAMs; }
  qint64 loopBMs() const { return m_loopBMs; }

  void simulatePosition(qint64 posMs);
  void simulateEof();

signals:
  void positionChanged(qint64 positionMs);
  void durationChanged(qint64 durationMs);
  void stateChanged(PlaybackState state);
  void repeatModeChanged(RepeatMode mode);
  void shuffleEnabledChanged(bool enabled);
  void loopPointsChanged(qint64 aMs, qint64 bMs);
  void volumeChanged(int volume);
  void audioEffectsChanged(const AudioEffects &effects);
  void trackChanged(const QString &filePath);
  void trackFinished();

public slots:
  void onMpvEvents();

private slots:
  void pollMpvStatus();

private:
  struct WakeupBridge;
  static void wakeupCallback(void *context);
  void initMpv();
  void applyAudioEffects();
  void checkLoopBoundaries(qint64 posMs);

  mpv_handle *m_mpv = nullptr;
  std::unique_ptr<WakeupBridge> m_wakeupBridge;
  QTimer *m_pollTimer = nullptr;
  PlaybackState m_state = PlaybackState::Stopped;
  // Start mode the pending MPV_EVENT_FILE_LOADED must honour; mpv clears the
  // pause flag itself once the file is loaded.
  StartMode m_pendingStart = StartMode::Paused;
  qint64 m_pendingSeekMs = -1;
  double m_pendingSeekRatio = -1.0;
  qint64 m_swapOldDurationMs = 0;
  bool m_fileLoading = false;
  bool m_isSwappingFile = false;
  RepeatMode m_repeatMode = RepeatMode::Off;
  bool m_shuffleEnabled = false;
  QString m_currentFilePath;
  qint64 m_positionMs = 0;
  qint64 m_durationMs = 0;
  qint64 m_loopAMs = -1;
  qint64 m_loopBMs = -1;
  int m_volume = 100;
  AudioEffects m_audioEffects = AudioEffects::flat();
  PlaybackOptions m_options;
  QString m_appliedAudioFilter;
  QByteArray m_appliedTempo;
  bool m_hasAppliedAudioFilter = false;
  bool m_hasAppliedTempo = false;
};

} // namespace CommonUi
