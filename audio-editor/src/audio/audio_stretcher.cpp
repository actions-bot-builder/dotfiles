#include "audio_stretcher.h"

#include <QMutex>
#include <QMutexLocker>
#include <QSemaphore>
#include <QThread>

#include <rubberband/RubberBandStretcher.h>

#include <algorithm>
#include <cmath>

namespace {

constexpr int kBlockFrames = 2048;
constexpr int kCurveBlockFrames = 512;

/// Rubber Band's FFT backend (FFTW on Linux) uses non-thread-safe planner
/// state, so building and tearing down a stretcher has to be serialized. The
/// plans belong to the instance that made them: once constructed, a stretcher
/// processes on its own thread (`OptionThreadingNever`), which is what lets
/// independent clips render in parallel.
QMutex &stretcherPlannerMutex() {
  static QMutex mutex;
  return mutex;
}

/// A render holds its whole output buffer (about 23 MB per minute of 48 kHz
/// stereo float), so parallel renders are capped instead of following the core
/// count: a tall session must not keep one full-length buffer per track alive.
int renderPermitCount() {
  static const int permits = std::clamp(QThread::idealThreadCount() / 2, 2, 4);
  return permits;
}

QSemaphore &renderPermits() {
  static QSemaphore permits(renderPermitCount());
  return permits;
}

/// Queues for one of the render slots, giving up when the job is cancelled.
class RenderPermit {
public:
  explicit RenderPermit(const std::atomic_bool *cancel) {
    while (!renderPermits().tryAcquire(1, 50)) {
      if (cancel && cancel->load()) {
        return;
      }
    }
    m_acquired = true;
  }
  ~RenderPermit() {
    if (m_acquired) {
      renderPermits().release(1);
    }
  }
  RenderPermit(const RenderPermit &) = delete;
  RenderPermit &operator=(const RenderPermit &) = delete;

  bool acquired() const { return m_acquired; }

private:
  bool m_acquired = false;
};

std::atomic<int> &concurrentRenders() {
  static std::atomic<int> count{0};
  return count;
}

std::atomic<int> &concurrencyHighWaterMark() {
  static std::atomic<int> peak{0};
  return peak;
}

/// Tracks how many renders are inside their processing loop at once.
class ConcurrencyProbe {
public:
  ConcurrencyProbe() {
    const int now = ++concurrentRenders();
    int seen = concurrencyHighWaterMark().load();
    while (now > seen && !concurrencyHighWaterMark().compare_exchange_weak(seen, now)) {
    }
  }
  ~ConcurrencyProbe() { --concurrentRenders(); }
};

/// Owns one Rubber Band instance: the planner mutex is held only for the
/// constructor and destructor, never for processing.
class StretcherHandle {
public:
  StretcherHandle(size_t sampleRate, size_t channels,
                  RubberBand::RubberBandStretcher::Options options, double timeRatio,
                  double pitchScale) {
    QMutexLocker lock(&stretcherPlannerMutex());
    m_stretcher = std::make_unique<RubberBand::RubberBandStretcher>(
        sampleRate, channels, options, timeRatio, pitchScale);
  }
  ~StretcherHandle() {
    QMutexLocker lock(&stretcherPlannerMutex());
    m_stretcher.reset();
  }
  StretcherHandle(const StretcherHandle &) = delete;
  StretcherHandle &operator=(const StretcherHandle &) = delete;

  RubberBand::RubberBandStretcher &get() { return *m_stretcher; }

private:
  std::unique_ptr<RubberBand::RubberBandStretcher> m_stretcher;
};

} // namespace

int AudioStretcher::maxConcurrentRenders() {
  return renderPermitCount();
}

int AudioStretcher::concurrencyPeak() {
  return concurrencyHighWaterMark().load();
}

void AudioStretcher::resetConcurrencyPeak() {
  concurrencyHighWaterMark().store(concurrentRenders().load());
}

StretchResult AudioStretcher::stretch(const float *interleavedStereo,
                                      qint64 sourceStartFrame,
                                      qint64 sourceFrameCount,
                                      int sampleRate,
                                      double tempoRatio,
                                      double pitchSemitones,
                                      const std::atomic_bool *cancel) {
  StretchResult result;
  if (!interleavedStereo || sourceFrameCount <= 0 || sampleRate <= 0) {
    return result;
  }
  if (cancel && cancel->load()) {
    result.cancelled = true;
    return result;
  }

  if (cancel && cancel->load()) {
    result.cancelled = true;
    return result;
  }

  RenderPermit permit(cancel);
  if (!permit.acquired()) {
    result.cancelled = true;
    return result;
  }

  const double clampedTempo = std::clamp(tempoRatio, 0.25, 4.0);
  const double timeRatio = 1.0 / clampedTempo;
  const double pitchScale = std::pow(2.0, std::clamp(pitchSemitones, -24.0, 24.0) / 12.0);

  const RubberBand::RubberBandStretcher::Options options =
      RubberBand::RubberBandStretcher::OptionProcessOffline |
      RubberBand::RubberBandStretcher::OptionEngineFiner |
      RubberBand::RubberBandStretcher::OptionChannelsTogether |
      RubberBand::RubberBandStretcher::OptionPitchHighQuality |
      RubberBand::RubberBandStretcher::OptionFormantPreserved |
      RubberBand::RubberBandStretcher::OptionSmoothingOn |
      RubberBand::RubberBandStretcher::OptionThreadingNever;

  ConcurrencyProbe probe;
  StretcherHandle handle(static_cast<size_t>(sampleRate), 2, options, timeRatio, pitchScale);
  RubberBand::RubberBandStretcher &stretcher = handle.get();

  stretcher.setMaxProcessSize(kBlockFrames);
  stretcher.setExpectedInputDuration(static_cast<size_t>(sourceFrameCount));

  std::vector<float> inL(kBlockFrames);
  std::vector<float> inR(kBlockFrames);
  const float *inPtrs[2] = {inL.data(), inR.data()};

  // Pass 1: offline analysis / transient study.
  qint64 cursor = 0;
  while (cursor < sourceFrameCount) {
    if (cancel && cancel->load()) {
      result.cancelled = true;
      return result;
    }
    const qint64 count = std::min<qint64>(kBlockFrames, sourceFrameCount - cursor);
    for (qint64 i = 0; i < count; ++i) {
      const qint64 srcIdx = (sourceStartFrame + cursor + i) * 2;
      inL[static_cast<size_t>(i)] = interleavedStereo[srcIdx];
      inR[static_cast<size_t>(i)] = interleavedStereo[srcIdx + 1];
    }
    const bool final = (cursor + count) >= sourceFrameCount;
    stretcher.study(inPtrs, static_cast<size_t>(count), final);
    cursor += count;
  }

  // Pass 2: synthesis.
  auto output = std::make_shared<std::vector<float>>();
  output->reserve(static_cast<size_t>(
      std::max<qint64>(1, qRound64(static_cast<double>(sourceFrameCount) * timeRatio))) * 2);

  std::vector<float> outL;
  std::vector<float> outR;
  auto drainAvailable = [&]() {
    while (true) {
      const int available = stretcher.available();
      if (available <= 0) {
        break;
      }
      if (static_cast<int>(outL.size()) < available) {
        outL.resize(static_cast<size_t>(available));
        outR.resize(static_cast<size_t>(available));
      }
      float *outPtrs[2] = {outL.data(), outR.data()};
      const size_t retrieved = stretcher.retrieve(outPtrs, static_cast<size_t>(available));
      if (retrieved == 0) {
        break;
      }
      const size_t base = output->size();
      output->resize(base + retrieved * 2);
      for (size_t i = 0; i < retrieved; ++i) {
        (*output)[base + i * 2] = outL[i];
        (*output)[base + i * 2 + 1] = outR[i];
      }
    }
  };

  cursor = 0;
  while (cursor < sourceFrameCount) {
    if (cancel && cancel->load()) {
      result.cancelled = true;
      return result;
    }
    const qint64 count = std::min<qint64>(kBlockFrames, sourceFrameCount - cursor);
    for (qint64 i = 0; i < count; ++i) {
      const qint64 srcIdx = (sourceStartFrame + cursor + i) * 2;
      inL[static_cast<size_t>(i)] = interleavedStereo[srcIdx];
      inR[static_cast<size_t>(i)] = interleavedStereo[srcIdx + 1];
    }
    const bool final = (cursor + count) >= sourceFrameCount;
    stretcher.process(inPtrs, static_cast<size_t>(count), final);
    drainAvailable();
    cursor += count;
  }
  drainAvailable();

  auto peaks = std::make_shared<PeakPyramid>();
  peaks->build(output->data(), static_cast<qint64>(output->size() / 2));
  result.samples = std::move(output);
  result.peaks = std::move(peaks);
  return result;
}

StretchResult AudioStretcher::stretchCurve(const float *interleavedStereo,
                                           qint64 sourceStartFrame,
                                           qint64 sourceFrameCount,
                                           int sampleRate,
                                           const QList<StretchCurveNode> &curve,
                                           const std::atomic_bool *cancel) {
  if (!interleavedStereo || sourceFrameCount <= 0 || sampleRate <= 0) {
    return {};
  }
  if (curve.isEmpty()) {
    return stretch(interleavedStereo, sourceStartFrame, sourceFrameCount, sampleRate, 1.0, 0.0,
                   cancel);
  }
  if (curve.size() == 1) {
    return stretch(interleavedStereo, sourceStartFrame, sourceFrameCount, sampleRate,
                   curve.first().tempoRatio, curve.first().pitchSemitones, cancel);
  }

  bool uniform = true;
  const double firstTempo = curve.first().tempoRatio;
  const double firstPitch = curve.first().pitchSemitones;
  for (const StretchCurveNode &node : curve) {
    if (std::abs(node.tempoRatio - firstTempo) > 1e-4 ||
        std::abs(node.pitchSemitones - firstPitch) > 1e-4) {
      uniform = false;
      break;
    }
  }
  if (uniform) {
    return stretch(interleavedStereo, sourceStartFrame, sourceFrameCount, sampleRate,
                   firstTempo, firstPitch, cancel);
  }

  if (cancel && cancel->load()) {
    StretchResult cancelled;
    cancelled.cancelled = true;
    return cancelled;
  }

  if (cancel && cancel->load()) {
    StretchResult cancelled;
    cancelled.cancelled = true;
    return cancelled;
  }

  RenderPermit permit(cancel);
  if (!permit.acquired()) {
    StretchResult cancelled;
    cancelled.cancelled = true;
    return cancelled;
  }

  const double initTempo = std::clamp(AudioClip::evaluateCurveValue(curve, 0.0, false), 0.25, 4.0);
  const double initPitch =
      std::pow(2.0, std::clamp(AudioClip::evaluateCurveValue(curve, 0.0, true), -24.0, 24.0) / 12.0);

  const RubberBand::RubberBandStretcher::Options options =
      RubberBand::RubberBandStretcher::OptionProcessRealTime |
      RubberBand::RubberBandStretcher::OptionEngineFiner |
      RubberBand::RubberBandStretcher::OptionChannelsTogether |
      RubberBand::RubberBandStretcher::OptionPitchHighConsistency |
      RubberBand::RubberBandStretcher::OptionFormantPreserved |
      RubberBand::RubberBandStretcher::OptionSmoothingOn |
      RubberBand::RubberBandStretcher::OptionThreadingNever;

  ConcurrencyProbe probe;
  StretcherHandle handle(static_cast<size_t>(sampleRate), 2, options, 1.0 / initTempo, initPitch);
  RubberBand::RubberBandStretcher &stretcher = handle.get();

  stretcher.setMaxProcessSize(kCurveBlockFrames);

  auto output = std::make_shared<std::vector<float>>();
  std::vector<float> inL(kCurveBlockFrames, 0.0f);
  std::vector<float> inR(kCurveBlockFrames, 0.0f);
  const float *inPtrs[2] = {inL.data(), inR.data()};
  std::vector<float> outL;
  std::vector<float> outR;

  size_t delayToDrop = stretcher.getStartDelay();
  auto drainAvailable = [&]() {
    while (true) {
      const int available = stretcher.available();
      if (available <= 0) {
        break;
      }
      if (static_cast<int>(outL.size()) < available) {
        outL.resize(static_cast<size_t>(available));
        outR.resize(static_cast<size_t>(available));
      }
      float *outPtrs[2] = {outL.data(), outR.data()};
      const size_t retrieved = stretcher.retrieve(outPtrs, static_cast<size_t>(available));
      if (retrieved == 0) {
        break;
      }
      const size_t skip = std::min(delayToDrop, retrieved);
      delayToDrop -= skip;
      const size_t keep = retrieved - skip;
      if (keep == 0) {
        continue;
      }
      const size_t base = output->size();
      output->resize(base + keep * 2);
      for (size_t i = 0; i < keep; ++i) {
        (*output)[base + i * 2] = outL[skip + i];
        (*output)[base + i * 2 + 1] = outR[skip + i];
      }
    }
  };

  size_t startPad = stretcher.getPreferredStartPad();
  while (startPad > 0) {
    if (cancel && cancel->load()) {
      StretchResult cancelled;
      cancelled.cancelled = true;
      return cancelled;
    }
    const size_t count = std::min<size_t>(kCurveBlockFrames, startPad);
    std::fill_n(inL.begin(), count, 0.0f);
    std::fill_n(inR.begin(), count, 0.0f);
    stretcher.process(inPtrs, count, false);
    drainAvailable();
    startPad -= count;
  }

  qint64 cursor = 0;
  while (cursor < sourceFrameCount) {
    if (cancel && cancel->load()) {
      StretchResult cancelled;
      cancelled.cancelled = true;
      return cancelled;
    }
    const qint64 count = std::min<qint64>(kCurveBlockFrames, sourceFrameCount - cursor);
    const double normPos = static_cast<double>(cursor + count * 0.5) /
                           static_cast<double>(std::max<qint64>(1, sourceFrameCount));
    const double blockTempo =
        std::clamp(AudioClip::evaluateCurveValue(curve, normPos, false), 0.25, 4.0);
    const double blockPitch = std::pow(
        2.0, std::clamp(AudioClip::evaluateCurveValue(curve, normPos, true), -24.0, 24.0) / 12.0);
    stretcher.setTimeRatio(1.0 / blockTempo);
    stretcher.setPitchScale(blockPitch);

    for (qint64 i = 0; i < count; ++i) {
      const qint64 srcIdx = (sourceStartFrame + cursor + i) * 2;
      inL[static_cast<size_t>(i)] = interleavedStereo[srcIdx];
      inR[static_cast<size_t>(i)] = interleavedStereo[srcIdx + 1];
    }
    const bool final = (cursor + count) >= sourceFrameCount;
    stretcher.process(inPtrs, static_cast<size_t>(count), final);
    drainAvailable();
    cursor += count;
  }
  drainAvailable();

  StretchResult result;
  auto peaks = std::make_shared<PeakPyramid>();
  peaks->build(output->data(), static_cast<qint64>(output->size() / 2));
  result.samples = std::move(output);
  result.peaks = std::move(peaks);
  return result;
}
