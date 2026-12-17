#pragma once

#include "tag_metadata.h"

#include <common-qt/audio_format_info.h>

#include <QString>

#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

struct PeakSample {
  float minL = 0.0f;
  float maxL = 0.0f;
  float minR = 0.0f;
  float maxR = 0.0f;
};

/// Multi-resolution peak cache so waveform painting stays fast from full-track
/// overview down to sample-level zoom.
class PeakPyramid {
public:
  static constexpr std::array<int, 3> kLevelBucketSizes = {64, 512, 4096};

  void build(const float *interleavedStereo, qint64 frameCount,
             float *absolutePeak = nullptr);

  /// Aggregates peak extrema over `[startFrame, endFrame)` using the coarsest
  /// mipmap level whose bucket fits within the requested span.
  PeakSample queryRange(const float *interleavedStereo, qint64 totalFrames,
                        qint64 startFrame, qint64 endFrame) const;

  bool isEmpty() const { return m_levels[0].empty(); }

private:
  std::array<std::vector<PeakSample>, 3> m_levels;
};

/// Immutable decoded stereo float32 PCM audio owned by one or more clips.
struct AudioSource {
  static constexpr int kChannels = 2;

  QString filePath;
  QString displayName;
  qint64 sourceFileSize = -1;
  qint64 sourceFileMtimeMs = -1;
  int sampleRate = 48000;
  std::vector<float> samples;
  PeakPyramid peaks;
  TrackMetadata metadata;
  CommonUi::AudioFormatInfo originalFormat;
  /// Absolute peak of the decoded samples. Above `1.0` the file already
  /// exceeds digital full scale (32-bit float exports and clamped masters
  /// keep those samples), so the mixer would have to hard-limit it.
  float peakAmplitude = 0.0f;

  /// Peak in dBFS; `-inf` for silence.
  double peakDbfs() const {
    return peakAmplitude > 0.0f
               ? 20.0 * std::log10(static_cast<double>(peakAmplitude))
               : -std::numeric_limits<double>::infinity();
  }

  bool exceedsFullScale() const { return peakAmplitude > 1.0f; }

  qint64 totalFrames() const {
    return static_cast<qint64>(samples.size() / kChannels);
  }

  double durationSeconds() const {
    return sampleRate > 0 ? static_cast<double>(totalFrames()) / sampleRate : 0.0;
  }

  static std::shared_ptr<AudioSource> fromInterleaved(const QString &filePath,
                                                      const QString &displayName,
                                                      int sampleRate,
                                                      std::vector<float> interleavedStereo,
                                                      TrackMetadata metadata = {},
                                                      CommonUi::AudioFormatInfo originalFormat = {});
};
