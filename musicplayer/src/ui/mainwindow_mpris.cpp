#include "mainwindow.h"
using CommonUi::AudioEngine;


#include <common-qt/mpris_service.h>

#include "mainwindow_helpers.h"

void MainWindow::updateMprisTrack(const TrackItem &item) {
  if (!m_mpris) {
    return;
  }
  CommonUi::MprisMetadata metadata;
  metadata.title = item.displayTitle();
  metadata.artist = item.artist;
  metadata.album = item.album;
  metadata.genre = item.genre;
  metadata.trackNumber = item.trackNumber;
  metadata.durationUs = static_cast<qlonglong>(item.durationMs) * 1000;
  metadata.localFilePath = item.filePath;
  metadata.coverArtPath = mprisArtworkPath(item.filePath);
  m_mpris->setMetadata(metadata);
}

void MainWindow::wireMprisRequests() {
  if (!m_mpris) {
    return;
  }
  connect(m_mpris, &CommonUi::MprisService::playRequested, m_audio, &AudioEngine::play);
  connect(m_mpris, &CommonUi::MprisService::pauseRequested, m_audio, &AudioEngine::pause);
  connect(m_mpris, &CommonUi::MprisService::playPauseRequested, m_audio, &AudioEngine::togglePause);
  connect(m_mpris, &CommonUi::MprisService::stopRequested, m_audio, &AudioEngine::stop);
  connect(m_mpris, &CommonUi::MprisService::nextRequested, this, &MainWindow::onNextClicked);
  connect(m_mpris, &CommonUi::MprisService::previousRequested, this, &MainWindow::onPrevClicked);
  connect(m_mpris, &CommonUi::MprisService::seekRequested, this, [this](qlonglong offsetUs) {
    const qint64 targetMs = qMax<qint64>(0, m_audio->positionMs() + offsetUs / 1000);
    m_audio->seek(targetMs);
  });
  connect(m_mpris, &CommonUi::MprisService::setPositionRequested, this,
          [this](qlonglong positionUs) { m_audio->seek(positionUs / 1000); });
  connect(m_mpris, &CommonUi::MprisService::volumeChangeRequested, this,
          [this](double volume) { m_audio->setVolume(qRound(volume * 100.0)); });
  connect(m_mpris, &CommonUi::MprisService::loopStatusChangeRequested, this,
          [this](const QString &status) { m_audio->setRepeatMode(CommonUi::mprisRepeatMode(status)); });
  connect(m_mpris, &CommonUi::MprisService::quitRequested, this, &QWidget::close);
  m_mpris->setPlaybackStatus(m_audio->state());
  m_mpris->setLoopStatus(m_audio->repeatMode());
  m_mpris->setVolume(m_audio->volume() / 100.0);
  m_mpris->setPositionUs(static_cast<qlonglong>(m_audio->positionMs()) * 1000);
}
