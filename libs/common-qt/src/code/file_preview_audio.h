#pragma once

#include <QImage>
#include <QString>
#include <QWidget>

#include <functional>

class QLabel;
class QPushButton;
class QSlider;

namespace CommonUi {

class AudioEngine;
class WaveformBar;

/// Plays one audio file inside the preview pane: album art beside the waveform,
/// or a plain seek slider for recordings long enough that decoding peaks costs
/// more than the shape is worth.
class FilePreviewAudioPanel : public QWidget {
  Q_OBJECT
public:
  /// Recordings longer than this get the slider instead of the waveform.
  static constexpr qint64 kWaveformLimitMs = 20 * 60 * 1000;

  explicit FilePreviewAudioPanel(QWidget *parent = nullptr);
  ~FilePreviewAudioPanel() override;

  /// Supplies the album art for a file. Without one the panel reads the
  /// container's embedded cover itself; a provider that returns a null image
  /// hides the artwork.
  using ArtworkProvider = std::function<QImage(const QString &path)>;
  void setArtworkProvider(ArtworkProvider provider);

  /// Loads `filePath` paused. A negative `durationMs` reads the duration from
  /// the container; 0 means unknown, which keeps the waveform.
  void showAudio(const QString &filePath, qint64 durationMs = -1);
  void stop();

  QString currentFilePath() const { return m_path; }

  /// True when a recording of `durationMs` is short enough for a waveform.
  static bool prefersWaveform(qint64 durationMs) {
    return durationMs <= 0 || durationMs <= kWaveformLimitMs;
  }

private:
  /// Created on the first audio preview: a pane that never shows one never pays
  /// for an mpv context.
  AudioEngine *ensureEngine();
  void applyDuration(qint64 durationMs);
  void updatePosition(qint64 positionMs);
  void updateTransport();
  void seekTo(qint64 positionMs);
  void showArtwork(const QString &path);

  AudioEngine *m_engine = nullptr;
  WaveformBar *m_waveform = nullptr;
  QSlider *m_seek = nullptr;
  QPushButton *m_playButton = nullptr;
  QLabel *m_art = nullptr;
  QLabel *m_timeLabel = nullptr;
  ArtworkProvider m_artworkProvider;
  QString m_path;
  qint64 m_durationMs = 0;
  /// Set while the position writes into the slider, so its own signal cannot
  /// seek the engine back to where it already is.
  bool m_updatingSeek = false;
};

} // namespace CommonUi
