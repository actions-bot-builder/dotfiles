#pragma once

#include "clip_timeline.h"
#include "track_eq_filter.h"

#include <QAudio>
#include <QAudioFormat>
#include <QAudioSink>
#include <QElapsedTimer>
#include <QHash>
#include <QIODevice>
#include <QMutex>
#include <QObject>
#include <QTimer>

#include <atomic>
#include <optional>
#include <vector>

// Clip playback engine and gain reporting.

class ClipPlaybackEngine : public QObject {
  Q_OBJECT

public:
  enum class State { Stopped, Playing, Paused };

  explicit ClipPlaybackEngine(TimelineDocument *timeline, QObject *parent = nullptr);
  ~ClipPlaybackEngine() override;

  State state() const { return m_state; }
  qint64 positionFrame() const { return m_positionFrame.load(); }
  std::optional<qint64> lastPlayStartFrame() const { return m_lastPlayStartFrame; }
  void clearLastPlayStartFrame();

  void setVolumePercent(int percent);
  int volumePercent() const { return m_volumePercent; }

  void setLoopRange(qint64 startFrame, qint64 endFrame);
  void clearLoopRange();
  bool isLoopEnabled() const { return m_loopEnabled.load(); }

  void play();
  void pause();
  void togglePlayPause();
  void stop();
  void seekFrame(qint64 frame);

  /// What the Vol slider did to a float mix, and how far over full scale it
  /// left it. Exposed so the detector can be tested without an audio device.
  struct GainReport {
    float peak = 0.0f;
    qint64 overFullScale = 0;
  };

  /// Scales an interleaved stereo mix by `volumePercent` in place (before any
  /// limiting) and reports its peak. This is why lowering Vol clears the
  /// clipping warning: detection sees the signal that reaches the device.
  static GainReport applyMasterGain(float *interleavedStereo, qint64 frames,
                                    int volumePercent);

  /// Peak in dBFS worth warning about, or `std::nullopt` for a block whose only
  /// over-full-scale samples are isolated overshoot (resampler ringing, codec
  /// pre-echo) rather than sustained limiting.
  static std::optional<double> clippingPeakDb(const GainReport &report);

signals:
  void stateChanged(State state);
  void positionFrameChanged(qint64 frame);
  void lastPlayStartFrameChanged(std::optional<qint64> frame);
  /// The mix, after the Vol slider, exceeded digital full scale and was
  /// limited. `peakDb` is how far over 0 dBFS the loudest sample was.
  void clippingDetected(bool clipped, double peakDb);

private:
  void setupSink();
  void tearDownSink();
  void onPollTick();
  void feedAudio();
  void resetFilterStates();
  qint64 readAudioBytes(char *outBytes, qint64 maxOutFrames);
  qint64 mixSourceFrames(float *outStereo, qint64 maxFrames);
  void meterMix(float *interleavedStereo, qint64 frames);
  void setClipWarning(bool visible, double peakDb);

  TimelineDocument *m_timeline = nullptr;
  QAudioSink *m_sink = nullptr;
  QIODevice *m_outputDevice = nullptr;
  QAudioFormat m_sinkFormat;
  QTimer m_pollTimer;
  std::vector<char> m_outputBuffer;

  State m_state = State::Stopped;
  int m_volumePercent = 100;
  std::atomic<qint64> m_positionFrame{0};
  std::optional<qint64> m_lastPlayStartFrame;
  std::atomic<bool> m_loopEnabled{false};
  std::atomic<qint64> m_loopStartFrame{0};
  std::atomic<qint64> m_loopEndFrame{0};
  std::atomic<bool> m_reachedEnd{false};
  /// Set by the mixer when the last block went over full scale; consumed by
  /// the poll tick so the status label updates a few dozen times a second.
  std::atomic<bool> m_clipDetected{false};
  std::atomic<float> m_clipPeak{0.0f};
  QElapsedTimer m_clipHoldTimer;
  bool m_clipWarningVisible = false;
  int m_timelineSampleRate = 0;
  QElapsedTimer m_endGraceTimer;
  bool m_endTimerStarted = false;

  QMutex m_filterMutex;
  QHash<quint64, TrackEqFilter> m_trackFilters;
  std::vector<float> m_mixScratch;
  std::vector<float> m_resampleScratch;
};
