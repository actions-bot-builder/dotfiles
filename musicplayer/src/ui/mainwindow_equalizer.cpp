#include "mainwindow.h"

#include "../audio/audio_edit_manager.h"
#include "equalizer_button.h"

#include <common-qt/async_task.h>
#include <common-qt/audio_effects.h>
using CommonUi::AudioEffects;
using CommonUi::renderAudioFile;
using CommonUi::renderAudioFilter;

#include <common-qt/audio_format_info.h>
#include <common-qt/equalizer_panel.h>
#include <common-qt/equalizer_presets.h>
#include <common-qt/dialog_helpers.h>
#include <common-qt/icons.h>
#include <common-qt/in_app_toast.h>
#include <common-qt/process_runner.h>
#include <common-qt/splitter.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QPointer>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTimer>

void MainWindow::updateShuffleButton() {
  if (!m_shuffleBtn || !m_audio) {
    return;
  }
  const bool shuffled = m_audio->shuffleEnabled();
  m_shuffleBtn->setChecked(shuffled);
  m_shuffleBtn->setIcon(shuffled ? CommonUi::Icons::shuffle() : CommonUi::Icons::shuffleOff());
  m_shuffleBtn->setToolTip(shuffled ? QStringLiteral("Shuffle: On")
                                    : QStringLiteral("Shuffle: Off"));
}

void MainWindow::updateEqualizerButton() {
  if (!m_equalizerBtn) {
    return;
  }
  m_equalizerBtn->setChangesPending(!m_audioEffects.isDefault());
  m_equalizerBtn->setBypassed(m_audioEffectsBypassed);
  m_equalizerBtn->setChecked(m_equalizerPanel != nullptr);
  if (m_audioEffectsBypassed) {
    m_equalizerBtn->setToolTip(QStringLiteral("Effects bypassed (right-click to restore)"));
  } else if (m_audioEffects.isDefault()) {
    m_equalizerBtn->setToolTip(QStringLiteral("Equalizer (right-click to bypass effects)"));
  } else {
    m_equalizerBtn->setToolTip(
        QStringLiteral("Equalizer (modified; right-click to bypass effects)"));
  }
}

void MainWindow::onEqualizerClicked() {
  if (m_equalizerPanel) {
    hideEqualizerPanel();
  } else {
    showEqualizerPanel();
  }
}

void MainWindow::toggleAudioEffectsBypass() {
  m_audioEffectsBypassed = !m_audioEffectsBypassed;
  onAudioEffectsChanged(m_audioEffects);
}

void MainWindow::showEqualizerPanel() {
  if (m_equalizerPanel || !m_contentSplitter) {
    return;
  }

  m_equalizerPanel = new CommonUi::EqualizerPanel(m_audioEffects, m_contentSplitter);
  connect(m_equalizerPanel, &CommonUi::EqualizerPanel::effectsChanged, this,
          &MainWindow::onAudioEffectsChanged);
  connect(m_equalizerPanel, &CommonUi::EqualizerPanel::downloadRequested, this,
          &MainWindow::onDownloadAudioEffects);
  m_contentSplitter->insertWidget(0, m_equalizerPanel);

  // The deck takes the top half of the table's height; the table keeps the
  // lower half.
  const int height = m_contentSplitter->height() > 0 ? m_contentSplitter->height()
                                                     : qMax(300, m_trackTable->height());
  const int half = height / 2;
  m_contentSplitter->setSizes({half, half});
  updateEqualizerButton();
}

void MainWindow::hideEqualizerPanel() {
  if (!m_equalizerPanel) {
    return;
  }
  // Destroying the deck (rather than hiding it) releases the sliders and their
  // styles; the window keeps the effects, so reopening restores them.
  delete m_equalizerPanel;
  m_equalizerPanel = nullptr;
  updateEqualizerButton();
}

void MainWindow::clearRenderedEffectsTemp(bool deleteFile) {
  ++m_effectsRenderGeneration;
  if (m_effectsRenderDebounceTimer) {
    m_effectsRenderDebounceTimer->stop();
  }
  if (m_effectsRenderCancel) {
    m_effectsRenderCancel->store(true);
    m_effectsRenderCancel.reset();
  }
  m_playingRenderedEffectsTemp = false;
  m_effectsRenderedSourceFile.clear();
  if (deleteFile && !m_effectsRenderedTempFile.isEmpty()) {
    QFile::remove(m_effectsRenderedTempFile);
    m_effectsRenderedTempFile.clear();
  }
}

void MainWindow::onTrackLoadedForEffects(const QString &filePath) {
  if (filePath.isEmpty() || !m_audio) {
    return;
  }
  if (m_audioEffectsBypassed || m_audioEffects.isDefault()) {
    m_audio->setAudioEffects(AudioEffects::flat());
    return;
  }
  m_audio->setAudioEffects(m_audioEffects);
  scheduleEffectsTempRender();
}

void MainWindow::scheduleEffectsTempRender() {
  if (!m_effectsRenderDebounceTimer) {
    m_effectsRenderDebounceTimer = new QTimer(this);
    m_effectsRenderDebounceTimer->setSingleShot(true);
    m_effectsRenderDebounceTimer->setInterval(200);
    connect(m_effectsRenderDebounceTimer, &QTimer::timeout, this,
            &MainWindow::startEffectsTempRender);
  }
  m_effectsRenderDebounceTimer->start(200);
}

void MainWindow::startEffectsTempRender() {
  if (!m_audio || m_audioEffectsBypassed || m_audioEffects.isDefault()) {
    return;
  }
  const QString currentOriginal = m_audio->currentFilePath();
  if (currentOriginal.isEmpty()) {
    return;
  }
  const QString baseFile = AudioEditManager::instance()->getActiveFilePath(currentOriginal);
  if (baseFile.isEmpty() || !QFileInfo::exists(baseFile)) {
    return;
  }
  const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
  if (ffmpeg.isEmpty()) {
    return;
  }

  if (m_effectsRenderCancel) {
    m_effectsRenderCancel->store(true);
    m_effectsRenderCancel.reset();
  }

  auto cancel = std::make_shared<std::atomic_bool>(false);
  m_effectsRenderCancel = cancel;
  const quint64 generation = m_effectsRenderGeneration;
  const AudioEffects effects = m_audioEffects;

  QString tempOut = QDir::tempPath() + QStringLiteral("/musicplayer_fx_") +
                    QString::number(QDateTime::currentMSecsSinceEpoch()) + QLatin1Char('_') +
                    QString::number(QRandomGenerator::global()->generate64(), 16) +
                    QStringLiteral(".wav");

  const QStringList args = {
      QStringLiteral("-nostdin"),
      QStringLiteral("-y"),
      QStringLiteral("-v"),
      QStringLiteral("error"),
      QStringLiteral("-i"),
      baseFile,
      QStringLiteral("-vn"),
      QStringLiteral("-filter_complex"),
      renderAudioFilter(effects),
      QStringLiteral("-map"),
      QStringLiteral("[aout]"),
      QStringLiteral("-c:a"),
      QStringLiteral("pcm_s16le"),
      tempOut,
  };

  QPointer<MainWindow> self(this);
  CommonUi::AsyncTask<QString>::run(
      this,
      [ffmpeg, args, tempOut, cancel](const auto &) mutable -> QString {
        const CommonUi::ProcessResult proc =
            CommonUi::ProcessRunner::runSync(ffmpeg, args, cancel, 0);
        if (cancel->load() || !proc.succeeded() || !QFileInfo::exists(tempOut) ||
            QFileInfo(tempOut).size() == 0) {
          QFile::remove(tempOut);
          return {};
        }
        return tempOut;
      },
      [self, generation, currentOriginal, baseFile](const QString &renderedPath) {
        if (renderedPath.isEmpty()) {
          return;
        }
        if (!self || self->m_effectsRenderGeneration != generation ||
            !self->m_audio || self->m_audio->currentFilePath() != currentOriginal ||
            AudioEditManager::instance()->getActiveFilePath(currentOriginal) != baseFile ||
            self->m_audioEffects.isDefault()) {
          QFile::remove(renderedPath);
          return;
        }

        const QString oldTemp = self->m_effectsRenderedTempFile;
        self->m_effectsRenderedTempFile = renderedPath;
        self->m_effectsRenderedSourceFile = baseFile;
        self->m_playingRenderedEffectsTemp = true;
        self->m_audio->swapActiveFile(currentOriginal, renderedPath, AudioEffects::flat());
        if (!oldTemp.isEmpty() && oldTemp != renderedPath) {
          QFile::remove(oldTemp);
        }
      },
      [tempOut](const QString &) { QFile::remove(tempOut); });
}

void MainWindow::onAudioEffectsChanged(const AudioEffects &effects) {
  m_audioEffects = effects;
  updateEqualizerButton();

  ++m_effectsRenderGeneration;
  if (m_effectsRenderCancel) {
    m_effectsRenderCancel->store(true);
    m_effectsRenderCancel.reset();
  }
  if (m_effectsRenderDebounceTimer) {
    m_effectsRenderDebounceTimer->stop();
  }
  if (m_effectsApplyTimer) {
    m_effectsApplyTimer->stop();
  }

  const QString curFile = m_audio ? m_audio->currentFilePath() : QString();
  const QString baseFile =
      curFile.isEmpty() ? QString() : AudioEditManager::instance()->getActiveFilePath(curFile);

  if (m_audioEffectsBypassed || effects.isDefault()) {
    const QString oldTemp = m_effectsRenderedTempFile;
    const bool wasPlayingTemp = m_playingRenderedEffectsTemp;
    m_playingRenderedEffectsTemp = false;
    m_effectsRenderedSourceFile.clear();
    m_effectsRenderedTempFile.clear();
    if (!curFile.isEmpty() && wasPlayingTemp) {
      m_audio->swapActiveFile(curFile, baseFile, AudioEffects::flat());
    } else if (m_audio) {
      m_audio->setAudioEffects(AudioEffects::flat());
    }
    if (!oldTemp.isEmpty()) {
      QFile::remove(oldTemp);
    }
    return;
  }

  if (!curFile.isEmpty() && m_playingRenderedEffectsTemp) {
    const QString oldTemp = m_effectsRenderedTempFile;
    m_playingRenderedEffectsTemp = false;
    m_effectsRenderedSourceFile.clear();
    m_effectsRenderedTempFile.clear();
    m_audio->swapActiveFile(curFile, baseFile, m_audioEffects);
    if (!oldTemp.isEmpty()) {
      QFile::remove(oldTemp);
    }
  } else if (m_audio) {
    // A slider drag reports every step; rebuilding mpv's filter graph for each
    // one would stutter. Apply realtime preview once the values settle briefly.
    if (!m_effectsApplyTimer) {
      m_effectsApplyTimer = new QTimer(this);
      m_effectsApplyTimer->setSingleShot(true);
      m_effectsApplyTimer->setInterval(15);
      connect(m_effectsApplyTimer, &QTimer::timeout, this,
              [this]() { m_audio->setAudioEffects(m_audioEffects); });
    }
    m_effectsApplyTimer->start();
  }

  if (!curFile.isEmpty()) {
    scheduleEffectsTempRender();
  }
}

void MainWindow::onDownloadAudioEffects() {
  const QString currentFile = m_audio->currentFilePath();
  if (currentFile.isEmpty()) {
    CommonUi::showWarning(this, QStringLiteral("Nothing to save"),
                          QStringLiteral("Open a song before downloading an equalized copy."));
    return;
  }

  // Bake from what is actually playing, so staged trims and fades are kept.
  const QString sourceFile = AudioEditManager::instance()->getActiveFilePath(currentFile);
  const QFileInfo sourceInfo(sourceFile);
  const QString suffix = sourceInfo.suffix().isEmpty() ? QStringLiteral("mp3")
                                                       : sourceInfo.suffix();

  QString suggested = QDir(CommonUi::EqualizerPresets::exportDir())
                          .filePath(sourceInfo.completeBaseName() + QStringLiteral(" (equalized)"));
  suggested += QLatin1Char('.') + suffix;

  QStringList audioPatterns;
  const QStringList audioExtensions = CommonUi::AudioFormat::supportedExtensions();
  for (const QString &extension : audioExtensions) {
    audioPatterns.append(QStringLiteral("*.") + extension);
  }
  QString target = QFileDialog::getSaveFileName(
      this, QStringLiteral("Save equalized copy"), suggested,
      QStringLiteral("Audio files (%1)").arg(audioPatterns.join(QLatin1Char(' '))));
  if (target.isEmpty()) {
    return;
  }
  if (QFileInfo(target).suffix().isEmpty()) {
    target += QLatin1Char('.') + suffix;
  }
  CommonUi::EqualizerPresets::setExportDir(QFileInfo(target).absolutePath());

  const AudioEffects effects = m_audioEffects;
  QPointer<MainWindow> self(this);
  CommonUi::AsyncTask<bool>::run(
      this,
      [effects, sourceFile, target](const auto &) {
        return renderAudioFile(effects, sourceFile, target);
      },
      [self, target](bool ok) {
        if (!self) {
          return;
        }
        if (ok) {
          CommonUi::InAppToast::post(self, QStringLiteral("Equalized copy saved"),
                                     QFileInfo(target).fileName());
        } else {
          CommonUi::showWarning(
              self, QStringLiteral("Download failed"),
              QStringLiteral("The equalized copy could not be written to %1.")
                  .arg(QFileInfo(target).absolutePath()));
        }
      });
}
