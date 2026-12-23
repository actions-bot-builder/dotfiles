#include "clip_playback_engine.h"

#include "../debuglog.h"

#include <QAudioDevice>
#include <QMediaDevices>
#include <QtDebug>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace {

/// Samples above this magnitude are over digital full scale. Resampling and
/// lossy codecs overshoot by a fraction of a dB on isolated transients, so a
/// handful of samples is tolerated before the warning is raised.
constexpr float kFullScale = 1.0f;
constexpr qint64 kMinOverFullScaleSamples = 4;

/// How long the CLIPPING label stays lit after the last hot block, so short
/// peaks are readable instead of flickering for one 25 ms tick.
constexpr qint64 kClipWarningHoldMs = 1500;

void encodeStereoFloatToSinkFormat(const float *srcStereo, qint64 frames,
                                   const QAudioFormat &format, char *dst) {
  const int channels = std::max(1, format.channelCount());
  const QAudioFormat::SampleFormat sampleFmt = format.sampleFormat();

  for (qint64 f = 0; f < frames; ++f) {
    const float l = std::clamp(srcStereo[f * 2], -1.0f, 1.0f);
    const float r = std::clamp(srcStereo[f * 2 + 1], -1.0f, 1.0f);
    const float mono = 0.5f * (l + r);

    for (int ch = 0; ch < channels; ++ch) {
      const float val = (channels == 1) ? mono : ((ch == 0) ? l : (ch == 1 ? r : 0.0f));
      switch (sampleFmt) {
      case QAudioFormat::Float: {
        auto *out = reinterpret_cast<float *>(dst);
        out[f * channels + ch] = val;
        break;
      }
      case QAudioFormat::Int32: {
        auto *out = reinterpret_cast<qint32 *>(dst);
        const double scaled =
            static_cast<double>(val) * static_cast<double>(std::numeric_limits<qint32>::max());
        out[f * channels + ch] = static_cast<qint32>(std::llround(scaled));
        break;
      }
      case QAudioFormat::Int16: {
        auto *out = reinterpret_cast<qint16 *>(dst);
        const double scaled = static_cast<double>(val) * 32767.0;
        out[f * channels + ch] = static_cast<qint16>(std::lround(scaled));
        break;
      }
      case QAudioFormat::UInt8: {
        auto *out = reinterpret_cast<quint8 *>(dst);
        out[f * channels + ch] =
            static_cast<quint8>(std::clamp(qRound((val + 1.0f) * 127.5f), 0, 255));
        break;
      }
      default:
        break;
      }
    }
  }
}

} // namespace

ClipPlaybackEngine::ClipPlaybackEngine(TimelineDocument *timeline, QObject *parent)
    : QObject(parent), m_timeline(timeline) {
  m_pollTimer.setInterval(25);
  connect(&m_pollTimer, &QTimer::timeout, this, &ClipPlaybackEngine::onPollTick);
}

ClipPlaybackEngine::~ClipPlaybackEngine() {
  tearDownSink();
}

void ClipPlaybackEngine::setVolumePercent(int percent) {
  m_volumePercent = std::clamp(percent, 0, 100);
}

void ClipPlaybackEngine::setLoopRange(qint64 startFrame, qint64 endFrame) {
  const qint64 s = std::max<qint64>(0, std::min(startFrame, endFrame));
  const qint64 e = std::max<qint64>(s, std::max(startFrame, endFrame));
  if (e <= s) {
    clearLoopRange();
    return;
  }
  m_loopStartFrame.store(s);
  m_loopEndFrame.store(e);
  m_loopEnabled.store(true);
}

void ClipPlaybackEngine::clearLoopRange() {
  m_loopEnabled.store(false);
}

void ClipPlaybackEngine::resetFilterStates() {
  QMutexLocker locker(&m_filterMutex);
  for (auto it = m_trackFilters.begin(); it != m_trackFilters.end(); ++it) {
    it->reset();
  }
}

void ClipPlaybackEngine::play() {
  if (!m_timeline || m_timeline->totalFrames() <= 0) {
    return;
  }
  if (m_state == State::Playing) {
    return;
  }

  const qint64 total = m_timeline->totalFrames();
  if (m_loopEnabled.load()) {
    const qint64 s = m_loopStartFrame.load();
    const qint64 e = m_loopEndFrame.load();
    if (m_positionFrame.load() < s || m_positionFrame.load() >= e) {
      m_positionFrame.store(s);
    }
  } else if (m_positionFrame.load() >= total) {
    m_positionFrame.store(0);
  }

  m_reachedEnd.store(false);
  m_endTimerStarted = false;
  m_clipDetected.store(false);
  m_clipPeak.store(0.0f);
  setClipWarning(false, 0.0);

  setupSink();
  if (m_sink) {
    if (m_state == State::Paused && m_sink->state() == QAudio::SuspendedState) {
      m_sink->resume();
    } else {
      if (m_sink->state() != QAudio::StoppedState) {
        m_sink->stop();
      }
      resetFilterStates();
      m_outputDevice = m_sink->start();
      m_state = State::Playing;
      feedAudio();
    }
  }

  m_state = State::Playing;
  m_pollTimer.start();
  emit stateChanged(m_state);
}

void ClipPlaybackEngine::pause() {
  if (m_state != State::Playing) {
    return;
  }
  if (m_sink && m_sink->state() == QAudio::ActiveState) {
    m_sink->suspend();
  }
  m_pollTimer.stop();
  m_clipDetected.store(false);
  m_clipPeak.store(0.0f);
  setClipWarning(false, 0.0);
  m_state = State::Paused;
  emit stateChanged(m_state);
}

void ClipPlaybackEngine::togglePlayPause() {
  if (m_state == State::Playing) {
    pause();
  } else {
    play();
  }
}

void ClipPlaybackEngine::stop() {
  m_pollTimer.stop();
  if (m_sink) {
    m_sink->stop();
  }
  m_outputDevice = nullptr;
  resetFilterStates();
  m_state = State::Stopped;
  m_reachedEnd.store(false);
  m_endTimerStarted = false;
  m_clipDetected.store(false);
  m_clipPeak.store(0.0f);
  setClipWarning(false, 0.0);
  emit stateChanged(m_state);
}

void ClipPlaybackEngine::clearLastPlayStartFrame() {
  if (m_lastPlayStartFrame.has_value()) {
    m_lastPlayStartFrame.reset();
    emit lastPlayStartFrameChanged(std::nullopt);
  }
}

void ClipPlaybackEngine::seekFrame(qint64 frame) {
  const qint64 maxFrame = m_timeline ? m_timeline->totalFrames() : 0;
  const qint64 clamped = std::clamp<qint64>(frame, 0, maxFrame);
  m_positionFrame.store(clamped);
  m_reachedEnd.store(false);
  m_endTimerStarted = false;
  m_clipDetected.store(false);
  m_clipPeak.store(0.0f);
  setClipWarning(false, 0.0);
  resetFilterStates();
  if (m_sink) {
    if (m_state == State::Playing) {
      if (m_sink->state() != QAudio::StoppedState) {
        m_sink->stop();
      }
      m_outputDevice = m_sink->start();
      feedAudio();
    } else if (m_sink->state() != QAudio::StoppedState) {
      m_sink->stop();
      m_outputDevice = nullptr;
    }
  }
  emit positionFrameChanged(clamped);
}

void ClipPlaybackEngine::setupSink() {
  const int targetRate = m_timeline ? m_timeline->sampleRate() : 48000;
  if (m_sink && m_timelineSampleRate == targetRate) {
    return;
  }
  tearDownSink();

  const QAudioDevice device = QMediaDevices::defaultAudioOutput();
  if (device.isNull()) {
    qWarning() << "[ClipPlaybackEngine] No audio output device found";
    return;
  }

  auto makeFormat = [](int rate, int channels, QAudioFormat::SampleFormat fmt) {
    QAudioFormat f;
    f.setSampleRate(rate);
    f.setChannelCount(channels);
    if (channels == 2) {
      f.setChannelConfig(QAudioFormat::ChannelConfigStereo);
    } else if (channels == 1) {
      f.setChannelConfig(QAudioFormat::ChannelConfigMono);
    }
    f.setSampleFormat(fmt);
    return f;
  };

  QAudioFormat chosen;
  bool found = false;
  for (QAudioFormat::SampleFormat fmt :
       {QAudioFormat::Float, QAudioFormat::Int32, QAudioFormat::Int16}) {
    const QAudioFormat candidate = makeFormat(targetRate, AudioSource::kChannels, fmt);
    if (device.isFormatSupported(candidate)) {
      chosen = candidate;
      found = true;
      break;
    }
  }

  if (!found) {
    const QAudioFormat pref = device.preferredFormat();
    const int prefRate = pref.sampleRate() > 0 ? pref.sampleRate() : targetRate;
    for (QAudioFormat::SampleFormat fmt :
         {QAudioFormat::Float, QAudioFormat::Int32, QAudioFormat::Int16}) {
      const QAudioFormat candidate = makeFormat(prefRate, AudioSource::kChannels, fmt);
      if (device.isFormatSupported(candidate)) {
        chosen = candidate;
        found = true;
        break;
      }
    }
    if (!found && pref.isValid()) {
      chosen = pref;
      found = true;
    }
  }

  if (!found) {
    qWarning() << "[ClipPlaybackEngine] No supported QAudioFormat on" << device.description();
    return;
  }

  m_sinkFormat = chosen;
  m_timelineSampleRate = targetRate;
  m_sink = new QAudioSink(device, m_sinkFormat, this);
  m_sink->setVolume(1.0);
  m_sink->setBufferSize(std::max<qint64>(16384, m_sinkFormat.bytesForDuration(200000)));
}

void ClipPlaybackEngine::tearDownSink() {
  if (m_sink) {
    m_sink->stop();
    delete m_sink;
    m_sink = nullptr;
  }
  m_outputDevice = nullptr;
  m_sinkFormat = QAudioFormat();
  m_timelineSampleRate = 0;
}

qint64 ClipPlaybackEngine::mixSourceFrames(float *outStereo, qint64 maxFrames) {
  if (!m_timeline || !outStereo || maxFrames <= 0) {
    return 0;
  }

  const qint64 total = m_timeline->totalFrames();
  if (total <= 0) {
    m_reachedEnd.store(true);
    return 0;
  }

  const bool looping = m_loopEnabled.load();
  const qint64 loopStart = std::clamp<qint64>(m_loopStartFrame.load(), 0, total);
  const qint64 loopEnd = std::clamp<qint64>(m_loopEndFrame.load(), loopStart, total);
  const int tlRate = m_timeline->sampleRate();

  qint64 written = 0;

  while (written < maxFrames) {
    qint64 pos = m_positionFrame.load();
    const qint64 endBound = (looping && loopEnd > loopStart) ? loopEnd : total;
    if (pos >= endBound) {
      if (looping && loopEnd > loopStart) {
        pos = loopStart;
        m_positionFrame.store(pos);
        resetFilterStates();
      } else {
        m_reachedEnd.store(true);
        break;
      }
    }

    const qint64 chunk = std::min(maxFrames - written, endBound - pos);
    {
      QMutexLocker locker(&m_filterMutex);
      m_timeline->mixBlockWithTrackProcessor(
          pos, chunk,
          [this, tlRate](const AudioTrack &track, float *trackStereo, qint64 frames) {
            if (track.effects.equalizerIsFlat()) {
              m_trackFilters.remove(track.id);
              return;
            }
            TrackEqFilter &filter = m_trackFilters[track.id];
            filter.configure(track.effects, tlRate);
            filter.processBlock(trackStereo, frames);
          },
          outStereo + written * 2, nullptr);
    }

    m_positionFrame.store(pos + chunk);
    written += chunk;
  }

  return written;
}

ClipPlaybackEngine::GainReport ClipPlaybackEngine::applyMasterGain(float *interleavedStereo,
                                                                     qint64 frames,
                                                                     int volumePercent) {
  GainReport report;
  if (!interleavedStereo || frames <= 0) {
    return report;
  }
  const float gain = static_cast<float>(std::clamp(volumePercent, 0, 100)) / 100.0f;
  const qint64 sampleCount = frames * AudioSource::kChannels;
  for (qint64 i = 0; i < sampleCount; ++i) {
    const float scaled = interleavedStereo[i] * gain;
    interleavedStereo[i] = scaled;
    const float magnitude = std::abs(scaled);
    report.peak = std::max(report.peak, magnitude);
    if (magnitude > kFullScale) {
      ++report.overFullScale;
    }
  }
  return report;
}

std::optional<double> ClipPlaybackEngine::clippingPeakDb(const GainReport &report) {
  if (report.overFullScale < kMinOverFullScaleSamples || report.peak <= kFullScale) {
    return std::nullopt;
  }
  return 20.0 * std::log10(static_cast<double>(report.peak));
}

void ClipPlaybackEngine::meterMix(float *interleavedStereo, qint64 frames) {
  const GainReport report = applyMasterGain(interleavedStereo, frames, m_volumePercent);
  if (!clippingPeakDb(report)) {
    return;
  }
  m_clipDetected.store(true);
  float seen = m_clipPeak.load();
  while (report.peak > seen && !m_clipPeak.compare_exchange_weak(seen, report.peak)) {
  }
}

void ClipPlaybackEngine::setClipWarning(bool visible, double peakDb) {
  m_clipWarningVisible = visible;
  m_clipHoldTimer.restart();
  emit clippingDetected(visible, visible ? peakDb : 0.0);
}

qint64 ClipPlaybackEngine::readAudioBytes(char *outBytes, qint64 maxOutFrames) {
  if (!m_timeline || !outBytes || maxOutFrames <= 0 || !m_sinkFormat.isValid()) {
    return 0;
  }

  const int tlRate = m_timeline->sampleRate();
  const int outRate = std::max(8000, m_sinkFormat.sampleRate());

  if (tlRate == outRate) {
    m_mixScratch.resize(static_cast<size_t>(maxOutFrames) * AudioSource::kChannels);
    const qint64 produced = mixSourceFrames(m_mixScratch.data(), maxOutFrames);
    if (produced <= 0) {
      return 0;
    }
    meterMix(m_mixScratch.data(), produced);
    encodeStereoFloatToSinkFormat(m_mixScratch.data(), produced, m_sinkFormat, outBytes);
    return produced;
  }

  const double ratio = static_cast<double>(tlRate) / static_cast<double>(outRate);
  const qint64 neededSrc = std::max<qint64>(2, static_cast<qint64>(std::ceil(maxOutFrames * ratio)) + 1);
  m_mixScratch.resize(static_cast<size_t>(neededSrc) * AudioSource::kChannels);
  const qint64 gotSrc = mixSourceFrames(m_mixScratch.data(), neededSrc);
  if (gotSrc <= 0) {
    return 0;
  }
  meterMix(m_mixScratch.data(), gotSrc);

  const qint64 outFrames =
      std::min(maxOutFrames, std::max<qint64>(1, static_cast<qint64>(std::floor(gotSrc / ratio))));
  m_resampleScratch.resize(static_cast<size_t>(outFrames) * AudioSource::kChannels);

  for (qint64 i = 0; i < outFrames; ++i) {
    const double srcPos = static_cast<double>(i) * ratio;
    const qint64 idx0 = std::clamp<qint64>(static_cast<qint64>(srcPos), 0, gotSrc - 1);
    const qint64 idx1 = std::min(gotSrc - 1, idx0 + 1);
    const float frac = static_cast<float>(srcPos - static_cast<double>(idx0));
    m_resampleScratch[static_cast<size_t>(i * 2)] =
        m_mixScratch[static_cast<size_t>(idx0 * 2)] * (1.0f - frac) +
        m_mixScratch[static_cast<size_t>(idx1 * 2)] * frac;
    m_resampleScratch[static_cast<size_t>(i * 2 + 1)] =
        m_mixScratch[static_cast<size_t>(idx0 * 2 + 1)] * (1.0f - frac) +
        m_mixScratch[static_cast<size_t>(idx1 * 2 + 1)] * frac;
  }

  encodeStereoFloatToSinkFormat(m_resampleScratch.data(), outFrames, m_sinkFormat, outBytes);
  return outFrames;
}

void ClipPlaybackEngine::feedAudio() {
  if (!m_sink || !m_outputDevice || m_state != State::Playing) {
    return;
  }
  if (m_sink->state() == QAudio::StoppedState) {
    return;
  }
  const qint64 bytesPerFrame = m_sinkFormat.bytesPerFrame();
  if (bytesPerFrame <= 0) {
    return;
  }
  qint64 bytesFree = m_sink->bytesFree();
  if (m_sink->bufferSize() > 0) {
    bytesFree = std::min<qint64>(bytesFree, m_sink->bufferSize());
  }
  if (bytesFree < bytesPerFrame) {
    return;
  }
  const qint64 framesToProduce = bytesFree / bytesPerFrame;
  m_outputBuffer.resize(static_cast<size_t>(framesToProduce * bytesPerFrame));
  const qint64 framesProduced = readAudioBytes(m_outputBuffer.data(), framesToProduce);
  if (framesProduced > 0) {
    m_outputDevice->write(m_outputBuffer.data(), framesProduced * bytesPerFrame);
  }
}

void ClipPlaybackEngine::onPollTick() {
  feedAudio();
  emit positionFrameChanged(m_positionFrame.load());
  if (m_clipDetected.exchange(false)) {
    const float peak = m_clipPeak.exchange(0.0f);
    const double peakDb =
        peak > kFullScale ? 20.0 * std::log10(static_cast<double>(peak)) : 0.0;
    if (!m_clipWarningVisible) {
      qCDebug(lcAudioEditor) << "mix peaks above full scale:" << peakDb
                             << "dBFS at volume" << m_volumePercent;
    }
    setClipWarning(true, peakDb);
  } else if (m_clipWarningVisible && m_clipHoldTimer.elapsed() > kClipWarningHoldMs) {
    setClipWarning(false, 0.0);
  }
  if (m_reachedEnd.load()) {
    if (!m_endTimerStarted) {
      m_endGraceTimer.start();
      m_endTimerStarted = true;
    }
    const bool sinkDrained = !m_sink || m_sink->state() != QAudio::ActiveState ||
                             m_endGraceTimer.elapsed() > 400;
    if (sinkDrained) {
      stop();
      seekFrame(0);
    }
  }
}
