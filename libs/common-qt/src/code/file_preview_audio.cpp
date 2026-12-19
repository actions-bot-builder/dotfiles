#include "file_preview_audio.h"

#include <common-qt/audio_engine.h>
#include <common-qt/file_preview_audio_provider.h>
#include <common-qt/small_button.h>
#include <common-qt/text_utils.h>
#include <common-qt/theme.h>
#include <common-qt/waveform_bar.h>

#ifdef COMMON_QT_HAS_MEDIA_TAGS
#include <common-qt/audio_metadata.h>
#include <common-qt/audio_metadata_io.h>
#endif

#include <common-qt/widgets.h>

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QVBoxLayout>

namespace CommonUi {

namespace {

constexpr int kArtworkSide = 132;

QImage readEmbeddedArtwork(const QString &path) {
#ifdef COMMON_QT_HAS_MEDIA_TAGS
  bool ok = false;
  const AudioMetadata metadata = AudioMetadataIo::read(path, &ok);
  if (!ok || metadata.frontCover().isEmpty()) {
    return QImage();
  }
  return AudioMetadataUtils::thumbnailFromPicture(metadata.frontCover(),
                                                  kArtworkSide * 2);
#else
  Q_UNUSED(path);
  return QImage();
#endif
}

qint64 readDurationMs(const QString &path) {
#ifdef COMMON_QT_HAS_MEDIA_TAGS
  qint64 durationMs = 0;
  if (AudioMetadataIo::readAudioDurationMs(path, &durationMs)) {
    return durationMs;
  }
#else
  Q_UNUSED(path);
#endif
  return 0;
}

QString clockText(qint64 positionMs, qint64 durationMs) {
  const qint64 positionSec = positionMs > 0 ? (positionMs + 500) / 1000 : 0;
  if (durationMs <= 0) {
    return Text::formatClockSeconds(positionSec);
  }
  return QStringLiteral("%1 / %2").arg(
      Text::formatClockSeconds(positionSec),
      Text::formatClockSeconds((durationMs + 500) / 1000));
}

} // namespace

FilePreviewAudioPanel::FilePreviewAudioPanel(QWidget *parent)
    : QWidget(parent) {
  auto *row = new QHBoxLayout(this);
  row->setContentsMargins(0, 0, 0, 0);
  row->setSpacing(8);

  m_art = new QLabel(this);
  m_art->setObjectName(QStringLiteral("previewAudioArt"));
  m_art->setAlignment(Qt::AlignCenter);
  QSizePolicy artPolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
  m_art->setSizePolicy(artPolicy);
  m_art->setMinimumSize(kArtworkSide, kArtworkSide);
  m_art->setScaledContents(false);
  m_art->hide();
  row->addWidget(m_art);

  auto *column = new QVBoxLayout();
  column->setContentsMargins(0, 0, 0, 0);
  column->setSpacing(6);

  m_waveform = new WaveformBar(this);
  m_waveform->setObjectName(QStringLiteral("previewAudioWaveform"));
  m_waveform->setRangeSelectionEnabled(false);
  m_waveform->setMinimumHeight(56);
  column->addWidget(m_waveform, 1);

  m_seek = new QSlider(Qt::Horizontal, this);
  m_seek->setObjectName(QStringLiteral("previewAudioSeekSlider"));
  m_seek->setRange(0, 0);
  m_seek->hide();
  column->addWidget(m_seek);

  auto *transport = new QHBoxLayout();
  transport->setContentsMargins(0, 0, 0, 0);
  transport->setSpacing(8);
  m_playButton = new SmallButton(tr("Play"), this);
  m_playButton->setObjectName(QStringLiteral("previewAudioPlayButton"));
  transport->addWidget(m_playButton);
  m_timeLabel = new QLabel(this);
  m_timeLabel->setObjectName(QStringLiteral("previewAudioTime"));
  setTextStyle(m_timeLabel, TextStyles::Caption);
  transport->addWidget(m_timeLabel, 1);
  column->addLayout(transport);

  row->addLayout(column, 1);

  connect(m_playButton, &QPushButton::clicked, this, [this]() {
    AudioEngine *engine = ensureEngine();
    if (engine->state() == PlaybackState::Stopped && !m_path.isEmpty()) {
      engine->loadFile(m_path, StartMode::Play);
      return;
    }
    engine->togglePause();
  });
  connect(m_waveform, &WaveformBar::seekRequested, this,
          [this](qint64 positionMs) { seekTo(positionMs); });
  connect(m_seek, &QSlider::sliderMoved, this, [this](int seconds) {
    m_timeLabel->setText(
        clockText(static_cast<qint64>(seconds) * 1000, m_durationMs));
  });
  connect(m_seek, &QSlider::sliderReleased, this,
          [this]() { seekTo(static_cast<qint64>(m_seek->value()) * 1000); });
  // A click on the groove moves the value without a drag: seek there too.
  connect(m_seek, &QSlider::valueChanged, this, [this](int seconds) {
    if (m_updatingSeek || m_seek->isSliderDown()) {
      return;
    }
    seekTo(static_cast<qint64>(seconds) * 1000);
  });

  updateTransport();
}

FilePreviewAudioPanel::~FilePreviewAudioPanel() = default;

AudioEngine *FilePreviewAudioPanel::ensureEngine() {
  if (m_engine) {
    return m_engine;
  }
  m_engine =
      new AudioEngine(this, {200, false, QStringLiteral("common-qt-preview")});
  connect(m_engine, &AudioEngine::positionChanged, this,
          [this](qint64 positionMs) { updatePosition(positionMs); });
  connect(m_engine, &AudioEngine::durationChanged, this,
          [this](qint64 durationMs) { applyDuration(durationMs); });
  connect(m_engine, &AudioEngine::stateChanged, this,
          [this](PlaybackState) { updateTransport(); });
  return m_engine;
}

void FilePreviewAudioPanel::setArtworkProvider(ArtworkProvider provider) {
  m_artworkProvider = std::move(provider);
}

void FilePreviewAudioPanel::showAudio(const QString &filePath,
                                      qint64 durationMs) {
  m_path = filePath;
  m_durationMs = durationMs < 0 ? readDurationMs(filePath) : durationMs;

  if (m_durationMs <= 0 || prefersWaveform(m_durationMs)) {
    m_seek->hide();
    m_waveform->show();
    m_waveform->setAudioFile(filePath);
    m_waveform->setDuration(m_durationMs);
    m_waveform->setPosition(0);
  } else {
    m_waveform->setAudioFile(QString());
    m_waveform->hide();
    m_seek->setRange(0, static_cast<int>(m_durationMs / 1000));
    m_seek->setValue(0);
    m_seek->show();
  }

  showArtwork(filePath);
  m_timeLabel->setText(clockText(0, m_durationMs));
  ensureEngine()->loadFile(filePath, StartMode::Paused);
  updateTransport();
}

void FilePreviewAudioPanel::stop() {
  m_path.clear();
  m_durationMs = 0;
  if (m_engine) {
    m_engine->stop();
  }
  m_waveform->setAudioFile(QString());
  m_seek->setValue(0);
  m_timeLabel->clear();
  updateTransport();
}

void FilePreviewAudioPanel::applyDuration(qint64 durationMs) {
  if (durationMs <= 0) {
    return;
  }
  const bool hadDuration = m_durationMs > 0;
  m_durationMs = durationMs;
  if (hadDuration) {
    m_seek->setRange(0, static_cast<int>(durationMs / 1000));
    m_waveform->setDuration(durationMs);
    return;
  }
  // The container did not report a duration: now that playback knows it, a
  // long recording still switches to the slider without reloading the file.
  m_seek->setRange(0, static_cast<int>(durationMs / 1000));
  if (!prefersWaveform(durationMs)) {
    m_waveform->setAudioFile(QString());
    m_waveform->hide();
    m_updatingSeek = true;
    m_seek->setValue(
        static_cast<int>((m_engine ? m_engine->positionMs() : 0) / 1000));
    m_updatingSeek = false;
    m_seek->show();
  }
}

void FilePreviewAudioPanel::updatePosition(qint64 positionMs) {
  if (m_waveform->isVisible()) {
    m_waveform->setPosition(positionMs);
  } else if (!m_seek->isSliderDown()) {
    m_updatingSeek = true;
    m_seek->setValue(static_cast<int>(positionMs / 1000));
    m_updatingSeek = false;
  }
  if (!m_seek->isSliderDown()) {
    m_timeLabel->setText(clockText(positionMs, m_durationMs));
  }
}

void FilePreviewAudioPanel::seekTo(qint64 positionMs) {
  ensureEngine()->seek(positionMs);
  updatePosition(positionMs);
}

void FilePreviewAudioPanel::updateTransport() {
  const PlaybackState state =
      m_engine ? m_engine->state() : PlaybackState::Stopped;
  m_playButton->setText(state == PlaybackState::Playing ? tr("Pause")
                                                        : tr("Play"));
}

void FilePreviewAudioPanel::showArtwork(const QString &path) {
  const QImage art =
      m_artworkProvider ? m_artworkProvider(path) : readEmbeddedArtwork(path);
  if (art.isNull()) {
    m_art->clear();
    m_art->hide();
    return;
  }
  m_art->setPixmap(QPixmap::fromImage(art).scaled(kArtworkSide, kArtworkSide,
                                                  Qt::KeepAspectRatio,
                                                  Qt::SmoothTransformation));
  m_art->show();
}

FilePreviewAudioBinding createFilePreviewAudioBinding(QWidget *parent) {
  auto *panel = new FilePreviewAudioPanel(parent);
  return {
      panel,
      [panel](const QString &path, qint64 durationMs) {
        panel->showAudio(path, durationMs);
      },
      [panel]() { panel->stop(); },
  };
}

} // namespace CommonUi
