#include <common-qt/audio_engine.h>

#include <common-qt/prelude.h>
#include <QMutex>
#include <QMutexLocker>
#include <QPointer>
#include <clocale>

namespace CommonUi {

struct AudioEngine::WakeupBridge {
  QMutex mutex;
  QPointer<AudioEngine> engine;
};

void AudioEngine::wakeupCallback(void *context) {
  auto *bridge = static_cast<WakeupBridge *>(context);
  QMutexLocker locker(&bridge->mutex);
  if (bridge->engine) {
    QMetaObject::invokeMethod(bridge->engine.data(), "onMpvEvents", Qt::QueuedConnection);
  }
}

AudioEngine::AudioEngine(QObject *parent, PlaybackOptions options)
    : QObject(parent), m_options(options) {
  m_options.bufferMs = std::clamp(m_options.bufferMs, PlaybackOptions::kMinBufferMs,
                                  PlaybackOptions::kMaxBufferMs);
  // libmpv requires LC_NUMERIC=C for its lifetime. This is a process-wide C
  // library requirement, not a locale preference for the Qt UI.
  std::setlocale(LC_NUMERIC, "C");
  m_wakeupBridge = std::make_unique<WakeupBridge>();
  m_wakeupBridge->engine = this;
  initMpv();
  m_pollTimer = new QTimer(this);
  m_pollTimer->setInterval(30);
  connect(m_pollTimer, &QTimer::timeout, this, &AudioEngine::pollMpvStatus);
}

AudioEngine::~AudioEngine() {
  if (m_pollTimer) {
    m_pollTimer->stop();
  }
  if (m_mpv) {
    mpv_set_wakeup_callback(m_mpv, nullptr, nullptr);
  }
  if (m_wakeupBridge) {
    QMutexLocker locker(&m_wakeupBridge->mutex);
    m_wakeupBridge->engine = nullptr;
  }
  if (m_mpv) {
    mpv_terminate_destroy(m_mpv);
    m_mpv = nullptr;
  }
}

void AudioEngine::initMpv() {
  m_mpv = mpv_create();
  if (!m_mpv) {
    qWarning() << "[AudioEngine] Failed to create mpv context";
    return;
  }

  mpv_set_option_string(m_mpv, "vo", "null");
  if (qEnvironmentVariableIsSet("COMMON_QT_TEST_SANDBOX_ACTIVE")) {
    // Keep real decoding and playback timing in the sandbox without opening a sound device.
    mpv_set_option_string(m_mpv, "ao", "null");
  }
  // This player never renders video; refusing the stream keeps mpv from
  // allocating decoders and frame buffers for files with embedded artwork.
  mpv_set_option_string(m_mpv, "vid", "no");
  mpv_set_option_string(m_mpv, "audio-display", "no");
  const QByteArray audioBuffer = QByteArray::number(m_options.bufferMs / 1000.0, 'f', 3);
  const int bufferResult = mpv_set_option_string(m_mpv, "audio-buffer", audioBuffer.constData());
  if (bufferResult < 0) {
    qWarning() << "[AudioEngine] Failed to set audio-buffer:" << mpv_error_string(bufferResult);
  }
  mpv_set_option_string(m_mpv, "keep-open", "yes");
  mpv_set_option_string(m_mpv, "idle", "yes");
  mpv_set_option_string(m_mpv, "pause", "yes");
  // Local audio needs only a short read-ahead; cap mpv's demuxer caches.
  mpv_set_option_string(m_mpv, "demuxer-max-bytes", "4MiB");
  mpv_set_option_string(m_mpv, "demuxer-max-back-bytes", "1MiB");
  mpv_set_option_string(m_mpv, "audio-client-name", m_options.clientName.toUtf8().constData());
  mpv_set_wakeup_callback(m_mpv, wakeupCallback, m_wakeupBridge.get());

  const int initRes = mpv_initialize(m_mpv);
  if (initRes < 0) {
    qWarning() << "[AudioEngine] mpv_initialize failed:" << mpv_error_string(initRes);
    mpv_set_wakeup_callback(m_mpv, nullptr, nullptr);
    mpv_destroy(m_mpv);
    m_mpv = nullptr;
    return;
  }

  mpv_observe_property(m_mpv, 0, "time-pos", MPV_FORMAT_DOUBLE);
  mpv_observe_property(m_mpv, 0, "duration", MPV_FORMAT_DOUBLE);
  mpv_observe_property(m_mpv, 0, "pause", MPV_FORMAT_FLAG);
  mpv_observe_property(m_mpv, 0, "eof-reached", MPV_FORMAT_FLAG);

  applyAudioEffects();
}

bool AudioEngine::loadFile(const QString &filePath, StartMode mode) {
  return loadFileWithTemp(filePath, filePath, mode);
}

bool AudioEngine::loadFileWithTemp(const QString &filePath, const QString &actualPathToPlay,
                                   StartMode mode, qint64 initialDurationMs) {
  m_pollTimer->stop();
  m_currentFilePath = filePath;
  m_positionMs = 0;
  m_durationMs = std::max<qint64>(0, initialDurationMs);
  m_pendingStart = mode;
  m_pendingSeekMs = -1;
  m_pendingSeekRatio = -1.0;
  m_swapOldDurationMs = 0;
  m_isSwappingFile = false;
  m_fileLoading = (m_mpv != nullptr);
  clearLoop();
  emit trackChanged(filePath);
  emit durationChanged(m_durationMs);

  if (!m_mpv) {
    m_state = (mode == StartMode::Paused) ? PlaybackState::Paused : PlaybackState::Playing;
    emit stateChanged(m_state);
    return true;
  }

  // mpv resumes playback when it loads a file, so a paused load has to ask for
  // it before the demuxer starts rather than pause after the fact.
  if (mode == StartMode::Paused) {
    mpv_set_property_string(m_mpv, "pause", "yes");
  }

  QString pathToPlay = actualPathToPlay.isEmpty() ? filePath : actualPathToPlay;
  const QByteArray pathUtf8 = pathToPlay.toUtf8();
  const char *cmd[] = {"loadfile", pathUtf8.constData(), "replace", nullptr};
  const int err = mpv_command(m_mpv, cmd);
  if (err < 0) {
    qWarning() << "[AudioEngine] loadfile error:" << mpv_error_string(err) << filePath;
    m_fileLoading = false;
    m_isSwappingFile = false;
    m_pendingStart = StartMode::Paused;
    m_pendingSeekMs = -1;
    m_pendingSeekRatio = -1.0;
    m_swapOldDurationMs = 0;
    m_state = PlaybackState::Stopped;
    emit stateChanged(m_state);
    return false;
  }

  if (mode == StartMode::Paused) {
    m_state = PlaybackState::Paused;
  } else {
    mpv_set_property_string(m_mpv, "pause", "no");
    m_state = PlaybackState::Playing;
  }
  emit stateChanged(m_state);

  return true;
}

bool AudioEngine::swapActiveFile(const QString &filePath, const QString &actualPathToPlay,
                                 const AudioEffects &realtimeEffects) {
  if (filePath.isEmpty() || filePath != m_currentFilePath) {
    return false;
  }

  qint64 curPosMs = m_positionMs;
  qint64 curDurMs = m_durationMs;
  if (m_mpv && !m_fileLoading) {
    double posSec = 0.0;
    if (mpv_get_property(m_mpv, "time-pos", MPV_FORMAT_DOUBLE, &posSec) >= 0 && posSec >= 0.0) {
      curPosMs = qRound64(posSec * 1000.0);
    }
    double durSec = 0.0;
    if (mpv_get_property(m_mpv, "duration", MPV_FORMAT_DOUBLE, &durSec) >= 0 && durSec > 0.0) {
      curDurMs = qRound64(durSec * 1000.0);
    }
  }

  m_audioEffects = realtimeEffects;
  emit audioEffectsChanged(m_audioEffects);

  if (!m_mpv) {
    return true;
  }

  m_pollTimer->stop();
  m_pendingStart = (m_state == PlaybackState::Playing) ? StartMode::Play : StartMode::Paused;
  m_pendingSeekMs = -1;
  m_swapOldDurationMs = curDurMs;
  m_pendingSeekRatio =
      (curDurMs > 0) ? std::clamp(static_cast<double>(curPosMs) / static_cast<double>(curDurMs),
                                  0.0, 1.0)
                     : -1.0;
  m_isSwappingFile = true;
  m_fileLoading = true;

  mpv_set_property_string(m_mpv, "pause", "yes");

  const QString pathToPlay = actualPathToPlay.isEmpty() ? filePath : actualPathToPlay;
  const QByteArray pathUtf8 = pathToPlay.toUtf8();
  const char *cmd[] = {"loadfile", pathUtf8.constData(), "replace", nullptr};
  const int err = mpv_command(m_mpv, cmd);
  if (err < 0) {
    qWarning() << "[AudioEngine] swapActiveFile loadfile error:" << mpv_error_string(err)
               << pathToPlay;
    m_fileLoading = false;
    m_isSwappingFile = false;
    m_pendingSeekRatio = -1.0;
    m_swapOldDurationMs = 0;
    if (m_state == PlaybackState::Playing) {
      mpv_set_property_string(m_mpv, "pause", "no");
      m_pollTimer->start();
    }
    return false;
  }
  return true;
}

void AudioEngine::play() {
  if (m_state == PlaybackState::Playing) {
    return;
  }
  // A load that has not finished yet must not re-pause the file afterwards.
  m_pendingStart = StartMode::Play;
  if (m_mpv) {
    mpv_set_property_string(m_mpv, "pause", "no");
  }
  m_state = PlaybackState::Playing;
  emit stateChanged(m_state);
  m_pollTimer->start();
}

void AudioEngine::pause() {
  // Always record the paused intent so any in-flight FILE_LOADED or queued
  // pause/eof notification cannot resume playback after pause().
  m_pendingStart = StartMode::Paused;
  if (m_state == PlaybackState::Paused) {
    return;
  }
  if (m_mpv) {
    mpv_set_property_string(m_mpv, "pause", "yes");
  }
  m_pollTimer->stop();
  m_state = PlaybackState::Paused;
  emit stateChanged(m_state);
}

void AudioEngine::togglePause() {
  if (m_state == PlaybackState::Playing) {
    pause();
  } else {
    play();
  }
}

void AudioEngine::stop() {
  m_pendingStart = StartMode::Paused;
  m_fileLoading = false;
  m_isSwappingFile = false;
  m_pendingSeekMs = -1;
  m_pendingSeekRatio = -1.0;
  m_swapOldDurationMs = 0;
  if (m_mpv) {
    mpv_set_property_string(m_mpv, "pause", "yes");
    const char *cmd[] = {"stop", nullptr};
    mpv_command(m_mpv, cmd);
  }
  m_pollTimer->stop();
  m_state = PlaybackState::Stopped;
  m_positionMs = 0;
  emit positionChanged(0);
  emit stateChanged(m_state);
}

void AudioEngine::seek(qint64 positionMs) {
  m_positionMs = std::max<qint64>(0, positionMs);
  if (m_durationMs > 0 && m_positionMs > m_durationMs) {
    m_positionMs = m_durationMs;
  }
  if (m_mpv) {
    if (m_fileLoading) {
      // mpv ignores seeks issued before MPV_EVENT_FILE_LOADED, so hold the
      // target and apply it once the demuxer is ready.
      m_pendingSeekMs = m_positionMs;
      m_pendingSeekRatio = -1.0;
    } else {
      const double sec = static_cast<double>(m_positionMs) / 1000.0;
      const QByteArray secStr = QByteArray::number(sec, 'f', 3);
      const char *cmd[] = {"seek", secStr.constData(), "absolute+exact", nullptr};
      mpv_command(m_mpv, cmd);
    }
  }
  emit positionChanged(m_positionMs);
}

void AudioEngine::setVolume(int volume) {
  m_volume = std::clamp(volume, 0, 100);
  if (m_mpv) {
    mpv_set_property_string(m_mpv, "volume", QByteArray::number(m_volume).constData());
  }
  emit volumeChanged(m_volume);
}

void AudioEngine::setAudioEffects(const AudioEffects &effects) {
  m_audioEffects = effects;
  applyAudioEffects();
  emit audioEffectsChanged(m_audioEffects);
}

void AudioEngine::applyAudioEffects() {
  if (!m_mpv) {
    return;
  }
  // An empty af string removes every filter, restoring the untouched signal.
  const QString filter = mpvAudioFilter(m_audioEffects, m_options.lowCpuPitch);
  if (!m_hasAppliedAudioFilter || filter != m_appliedAudioFilter) {
    const QByteArray filterUtf8 = filter.toUtf8();
    const int result = mpv_set_property_string(m_mpv, "af", filterUtf8.constData());
    if (result < 0) {
      qWarning() << "[AudioEngine] Failed to set audio filters:" << mpv_error_string(result)
                 << filter;
    } else {
      m_appliedAudioFilter = filter;
      m_hasAppliedAudioFilter = true;
    }
  }
  const QByteArray speed = QByteArray::number(m_audioEffects.tempoScale(), 'f', 3);
  if (!m_hasAppliedTempo || speed != m_appliedTempo) {
    const int result = mpv_set_property_string(m_mpv, "speed", speed.constData());
    if (result < 0) {
      qWarning() << "[AudioEngine] Failed to set playback speed:" << mpv_error_string(result)
                 << speed;
    } else {
      m_appliedTempo = speed;
      m_hasAppliedTempo = true;
    }
  }
}

void AudioEngine::setRepeatMode(RepeatMode mode) {
  if (m_repeatMode != mode) {
    m_repeatMode = mode;
    emit repeatModeChanged(mode);
  }
}

void AudioEngine::setShuffleEnabled(bool enabled) {
  if (m_shuffleEnabled != enabled) {
    m_shuffleEnabled = enabled;
    emit shuffleEnabledChanged(enabled);
  }
}

void AudioEngine::setLoopA(qint64 ms) {
  m_loopAMs = std::max<qint64>(0, ms);
  if (m_loopBMs >= 0 && m_loopBMs <= m_loopAMs) {
    m_loopBMs = -1;
  }
  if (m_mpv) {
    const double aSec = m_loopAMs / 1000.0;
    mpv_set_property_string(m_mpv, "ab-loop-a", QByteArray::number(aSec, 'f', 3).constData());
    if (m_loopBMs < 0) {
      mpv_set_property_string(m_mpv, "ab-loop-b", "no");
    }
  }
  emit loopPointsChanged(m_loopAMs, m_loopBMs);
}

void AudioEngine::setLoopB(qint64 ms) {
  if (m_loopAMs < 0 || ms <= m_loopAMs) {
    return;
  }
  m_loopBMs = ms;
  if (m_mpv) {
    const double bSec = m_loopBMs / 1000.0;
    mpv_set_property_string(m_mpv, "ab-loop-b", QByteArray::number(bSec, 'f', 3).constData());
  }
  emit loopPointsChanged(m_loopAMs, m_loopBMs);
  seek(m_loopAMs);
}

void AudioEngine::toggleLoopAt(qint64 ms) {
  if (!hasLoopA()) {
    setLoopA(ms);
  } else if (!hasLoopB()) {
    // A second click before A moves A instead of creating an empty loop.
    if (ms > m_loopAMs) {
      setLoopB(ms);
    } else {
      setLoopA(ms);
    }
  } else {
    clearLoop();
  }
}

void AudioEngine::clearLoop() {
  m_loopAMs = -1;
  m_loopBMs = -1;
  if (m_mpv) {
    mpv_set_property_string(m_mpv, "ab-loop-a", "no");
    mpv_set_property_string(m_mpv, "ab-loop-b", "no");
  }
  emit loopPointsChanged(m_loopAMs, m_loopBMs);
}

void AudioEngine::checkLoopBoundaries(qint64 posMs) {
  if (m_loopAMs >= 0 && m_loopBMs > m_loopAMs && posMs >= m_loopBMs) {
    seek(m_loopAMs);
  }
}

void AudioEngine::simulatePosition(qint64 posMs) {
  m_positionMs = posMs;
  checkLoopBoundaries(posMs);
  emit positionChanged(m_positionMs);
}

void AudioEngine::simulateEof() {
  if (m_repeatMode == RepeatMode::One) {
    seek(0);
    play();
  } else {
    emit trackFinished();
  }
}

void AudioEngine::pollMpvStatus() {
  if (!m_mpv || m_state != PlaybackState::Playing) {
    return;
  }

  if (!m_fileLoading && m_pendingSeekMs < 0) {
    double pos = 0.0;
    if (mpv_get_property(m_mpv, "time-pos", MPV_FORMAT_DOUBLE, &pos) >= 0) {
      const qint64 ms = static_cast<qint64>(pos * 1000.0);
      if (ms != m_positionMs) {
        m_positionMs = ms;
        checkLoopBoundaries(ms);
        emit positionChanged(ms);
      }
    }
  }

  double dur = 0.0;
  if (mpv_get_property(m_mpv, "duration", MPV_FORMAT_DOUBLE, &dur) >= 0 && dur > 0) {
    const qint64 ms = static_cast<qint64>(dur * 1000.0);
    if (ms != m_durationMs) {
      m_durationMs = ms;
      emit durationChanged(m_durationMs);
    }
  }
}

void AudioEngine::onMpvEvents() {
  if (!m_mpv) {
    return;
  }

  while (true) {
    mpv_event *event = mpv_wait_event(m_mpv, 0);
    if (!event || event->event_id == MPV_EVENT_NONE) {
      break;
    }

    if (event->event_id == MPV_EVENT_FILE_LOADED) {
      const bool wasSwapping = m_isSwappingFile;
      m_fileLoading = false;
      m_isSwappingFile = false;
      if (m_state == PlaybackState::Stopped) {
        // A stop() issued while loadfile was queued or in flight must win over
        // the late FILE_LOADED notification.
        m_pendingStart = StartMode::Paused;
        m_pendingSeekMs = -1;
        m_pendingSeekRatio = -1.0;
        m_swapOldDurationMs = 0;
        mpv_set_property_string(m_mpv, "pause", "yes");
        m_pollTimer->stop();
        continue;
      }
      m_hasAppliedAudioFilter = false;
      m_hasAppliedTempo = false;
      applyAudioEffects();

      double dur = 0.0;
      if (mpv_get_property(m_mpv, "duration", MPV_FORMAT_DOUBLE, &dur) >= 0 && dur > 0) {
        const qint64 ms = static_cast<qint64>(dur * 1000.0);
        if (ms != m_durationMs) {
          m_durationMs = ms;
          emit durationChanged(m_durationMs);
        }
      }
      if (wasSwapping && m_swapOldDurationMs > 0 && m_durationMs > 0 && m_loopAMs >= 0) {
        const double scale =
            static_cast<double>(m_durationMs) / static_cast<double>(m_swapOldDurationMs);
        m_loopAMs = std::clamp<qint64>(qRound64(m_loopAMs * scale), 0, m_durationMs);
        if (m_loopBMs >= 0) {
          m_loopBMs =
              std::clamp<qint64>(qRound64(m_loopBMs * scale), m_loopAMs + 1, m_durationMs);
        }
        emit loopPointsChanged(m_loopAMs, m_loopBMs);
      }
      m_swapOldDurationMs = 0;

      if (m_loopAMs >= 0) {
        const double aSec = m_loopAMs / 1000.0;
        mpv_set_property_string(m_mpv, "ab-loop-a", QByteArray::number(aSec, 'f', 3).constData());
        if (m_loopBMs > m_loopAMs) {
          const double bSec = m_loopBMs / 1000.0;
          mpv_set_property_string(m_mpv, "ab-loop-b", QByteArray::number(bSec, 'f', 3).constData());
        }
      }
      if (m_pendingSeekRatio >= 0.0 && m_durationMs > 0) {
        const qint64 targetMs = std::clamp<qint64>(qRound64(m_pendingSeekRatio * m_durationMs),
                                                   0, m_durationMs);
        m_pendingSeekRatio = -1.0;
        m_pendingSeekMs = -1;
        seek(targetMs);
      } else if (m_pendingSeekMs >= 0) {
        m_pendingSeekRatio = -1.0;
        qint64 targetMs = m_pendingSeekMs;
        m_pendingSeekMs = -1;
        if (m_durationMs > 0 && targetMs >= m_durationMs) {
          targetMs = 0;
        }
        seek(targetMs);
      } else {
        m_pendingSeekRatio = -1.0;
      }

      // Preserve the requested pause state instead of resetting to Play so a
      // stale FILE_LOADED from an earlier queued load cannot unpause the next.
      const bool startPaused = (m_pendingStart == StartMode::Paused) ||
                               (m_state != PlaybackState::Playing);
      m_pendingStart = startPaused ? StartMode::Paused : StartMode::Play;
      mpv_set_property_string(m_mpv, "pause", startPaused ? "yes" : "no");
      const PlaybackState newState = startPaused ? PlaybackState::Paused : PlaybackState::Playing;
      if (!wasSwapping || m_state != newState) {
        m_state = newState;
        emit stateChanged(m_state);
      }
      if (m_state == PlaybackState::Playing) {
        m_pollTimer->start();
      } else {
        m_pollTimer->stop();
      }
    } else if (event->event_id == MPV_EVENT_END_FILE) {
      auto *end = static_cast<mpv_event_end_file *>(event->data);
      if (!end || end->reason == MPV_END_FILE_REASON_ERROR) {
        m_fileLoading = false;
        m_isSwappingFile = false;
        m_pendingSeekMs = -1;
        m_pendingSeekRatio = -1.0;
        m_swapOldDurationMs = 0;
      }
    } else if (event->event_id == MPV_EVENT_PROPERTY_CHANGE) {
      auto *prop = static_cast<mpv_event_property *>(event->data);
      if (!prop || !prop->name) {
        continue;
      }

      if (strcmp(prop->name, "time-pos") == 0 && prop->format == MPV_FORMAT_DOUBLE) {
        // A paused seek is already reflected by seek(). Property changes
        // queued during load can still describe the old position, before
        // libmpv applies the restored seek.
        if (m_state == PlaybackState::Playing && !m_fileLoading && m_pendingSeekMs < 0) {
          const double sec = *static_cast<double *>(prop->data);
          const qint64 ms = static_cast<qint64>(sec * 1000.0);
          m_positionMs = ms;
          checkLoopBoundaries(ms);
          emit positionChanged(ms);
        }
      } else if (strcmp(prop->name, "duration") == 0 && prop->format == MPV_FORMAT_DOUBLE) {
        const double sec = *static_cast<double *>(prop->data);
        const qint64 ms = static_cast<qint64>(sec * 1000.0);
        if (ms > 0 && ms != m_durationMs) {
          m_durationMs = ms;
          emit durationChanged(m_durationMs);
          if (m_positionMs > m_durationMs) {
            seek(m_durationMs);
          }
        }
      } else if (strcmp(prop->name, "pause") == 0 && prop->format == MPV_FORMAT_FLAG) {
        if (m_fileLoading || m_isSwappingFile || m_state == PlaybackState::Stopped) {
          continue;
        }
        const int isPaused = *static_cast<int *>(prop->data);
        const PlaybackState newState = isPaused ? PlaybackState::Paused : PlaybackState::Playing;
        if (newState == PlaybackState::Playing && m_pendingStart == StartMode::Paused) {
          mpv_set_property_string(m_mpv, "pause", "yes");
          continue;
        }
        if (m_state != newState) {
          m_state = newState;
          emit stateChanged(m_state);
        }
        if (newState == PlaybackState::Playing) {
          m_pollTimer->start();
        } else {
          m_pollTimer->stop();
        }
      } else if (strcmp(prop->name, "eof-reached") == 0 && prop->format == MPV_FORMAT_FLAG) {
        if (m_fileLoading || m_isSwappingFile || m_state == PlaybackState::Stopped ||
            m_pendingStart == StartMode::Paused) {
          continue;
        }
        const int eof = *static_cast<int *>(prop->data);
        if (eof) {
          if (m_repeatMode == RepeatMode::One) {
            seek(0);
          } else {
            emit trackFinished();
          }
        }
      }
    }
  }
}

} // namespace CommonUi
