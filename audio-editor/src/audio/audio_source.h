#pragma once

#include "tag_metadata.h"

#include <common-core/audio/peak_pyramid.h>
#include <common-qt/audio_format_info.h>

#include <QString>

#include <array>
#include <cmath>
#include <limits>
#include <memory>
#include <vector>

using PeakSample = CommonCore::PeakSample;
using PeakPyramid = CommonCore::PeakPyramid;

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
    return sampleRate > 0 ? static_cast<double>(totalFrames()) / sampleRate
                          : 0.0;
  }

  static std::shared_ptr<AudioSource>
  fromInterleaved(const QString &filePath, const QString &displayName,
                  int sampleRate, std::vector<float> interleavedStereo,
                  TrackMetadata metadata = {},
                  CommonUi::AudioFormatInfo originalFormat = {});
};
