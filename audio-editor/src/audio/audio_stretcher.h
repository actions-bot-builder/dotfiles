#pragma once

#include "audio_clip.h"
#include "audio_source.h"

#include <QList>
#include <QtGlobal>

#include <atomic>
#include <memory>
#include <vector>

struct StretchResult {
  bool cancelled = false;
  std::shared_ptr<const std::vector<float>> samples;
  std::shared_ptr<const PeakPyramid> peaks;
};

/// High-quality stereo time-stretching and pitch-shifting backed by Rubber Band
/// R3 (OptionEngineFiner) in two-pass offline mode with preserved formants.
///
/// Calls run concurrently: the FFT planner is only serialized while a stretcher
/// is constructed and destroyed, so clips that do not depend on each other
/// render at the same time (the timeline schedules one job per clip).
class AudioStretcher {
public:
  /// How many renders may run at the same time. Capped below the core count
  /// because every render keeps a full-length output buffer alive.
  static int maxConcurrentRenders();

  /// Highest number of renders that were processing at the same moment since
  /// the last `resetConcurrencyPeak()`. Diagnostic for the parallel scheduling.
  static int concurrencyPeak();
  static void resetConcurrencyPeak();

  static StretchResult stretch(const float *interleavedStereo,
                               qint64 sourceStartFrame,
                               qint64 sourceFrameCount,
                               int sampleRate,
                               double tempoRatio,
                               double pitchSemitones,
                               const std::atomic_bool *cancel = nullptr);

  static StretchResult stretchCurve(const float *interleavedStereo,
                                    qint64 sourceStartFrame,
                                    qint64 sourceFrameCount,
                                    int sampleRate,
                                    const QList<StretchCurveNode> &curve,
                                    const std::atomic_bool *cancel = nullptr);
};
