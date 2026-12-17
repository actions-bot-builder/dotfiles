#include "audio_source.h"

#include <QFileInfo>

#include <algorithm>
#include <cmath>

namespace {

PeakSample mergePeaks(const PeakSample &a, const PeakSample &b) {
  return {
      std::min(a.minL, b.minL),
      std::max(a.maxL, b.maxL),
      std::min(a.minR, b.minR),
      std::max(a.maxR, b.maxR),
  };
}

} // namespace

void PeakPyramid::build(const float *interleavedStereo, qint64 frameCount,
                        float *absolutePeak) {
  for (auto &level : m_levels) {
    level.clear();
  }
  if (absolutePeak) {
    *absolutePeak = 0.0f;
  }
  if (!interleavedStereo || frameCount <= 0) {
    return;
  }

  const qint64 baseBucket = kLevelBucketSizes[0];
  const qint64 baseCount = (frameCount + baseBucket - 1) / baseBucket;
  m_levels[0].resize(static_cast<size_t>(baseCount));

  for (qint64 b = 0; b < baseCount; ++b) {
    const qint64 start = b * baseBucket;
    const qint64 end = std::min(frameCount, start + baseBucket);
    PeakSample sample{1.0f, -1.0f, 1.0f, -1.0f};
    for (qint64 f = start; f < end; ++f) {
      const float l = interleavedStereo[f * 2];
      const float r = interleavedStereo[f * 2 + 1];
      sample.minL = std::min(sample.minL, l);
      sample.maxL = std::max(sample.maxL, l);
      sample.minR = std::min(sample.minR, r);
      sample.maxR = std::max(sample.maxR, r);
      if (absolutePeak) {
        *absolutePeak = std::max(*absolutePeak, std::max(std::abs(l), std::abs(r)));
      }
    }
    m_levels[0][static_cast<size_t>(b)] = sample;
  }

  for (size_t lvl = 1; lvl < m_levels.size(); ++lvl) {
    const int ratio = kLevelBucketSizes[lvl] / kLevelBucketSizes[lvl - 1];
    const auto &prev = m_levels[lvl - 1];
    const size_t count = (prev.size() + static_cast<size_t>(ratio) - 1) /
                         static_cast<size_t>(ratio);
    m_levels[lvl].resize(count);
    for (size_t i = 0; i < count; ++i) {
      const size_t first = i * static_cast<size_t>(ratio);
      const size_t last = std::min(prev.size(), first + static_cast<size_t>(ratio));
      PeakSample acc = prev[first];
      for (size_t j = first + 1; j < last; ++j) {
        acc = mergePeaks(acc, prev[j]);
      }
      m_levels[lvl][i] = acc;
    }
  }
}

PeakSample PeakPyramid::queryRange(const float *interleavedStereo, qint64 totalFrames,
                                   qint64 startFrame, qint64 endFrame) const {
  if (!interleavedStereo || totalFrames <= 0) {
    return {};
  }
  const qint64 clampedStart = std::clamp<qint64>(startFrame, 0, totalFrames);
  const qint64 clampedEnd = std::clamp<qint64>(endFrame, clampedStart, totalFrames);
  if (clampedEnd <= clampedStart) {
    return {};
  }

  const qint64 span = clampedEnd - clampedStart;
  if (span < kLevelBucketSizes[0] || m_levels[0].empty()) {
    PeakSample sample{1.0f, -1.0f, 1.0f, -1.0f};
    for (qint64 f = clampedStart; f < clampedEnd; ++f) {
      const float l = interleavedStereo[f * 2];
      const float r = interleavedStereo[f * 2 + 1];
      sample.minL = std::min(sample.minL, l);
      sample.maxL = std::max(sample.maxL, l);
      sample.minR = std::min(sample.minR, r);
      sample.maxR = std::max(sample.maxR, r);
    }
    return sample;
  }

  int chosenLevel = 0;
  for (int lvl = static_cast<int>(kLevelBucketSizes.size()) - 1; lvl >= 0; --lvl) {
    if (span >= kLevelBucketSizes[static_cast<size_t>(lvl)] * 2 &&
        !m_levels[static_cast<size_t>(lvl)].empty()) {
      chosenLevel = lvl;
      break;
    }
  }

  const int bucketSize = kLevelBucketSizes[static_cast<size_t>(chosenLevel)];
  const auto &buckets = m_levels[static_cast<size_t>(chosenLevel)];
  const qint64 firstBucket = clampedStart / bucketSize;
  const qint64 lastBucket = std::min<qint64>(
      static_cast<qint64>(buckets.size()) - 1, (clampedEnd - 1) / bucketSize);

  PeakSample result = buckets[static_cast<size_t>(firstBucket)];
  for (qint64 b = firstBucket + 1; b <= lastBucket; ++b) {
    result = mergePeaks(result, buckets[static_cast<size_t>(b)]);
  }
  return result;
}

std::shared_ptr<AudioSource> AudioSource::fromInterleaved(const QString &filePath,
                                                          const QString &displayName,
                                                          int sampleRate,
                                                          std::vector<float> interleavedStereo,
                                                          TrackMetadata metadata,
                                                          CommonUi::AudioFormatInfo originalFormat) {
  auto source = std::make_shared<AudioSource>();
  source->filePath = filePath;
  source->displayName = displayName.isEmpty() ? QFileInfo(filePath).fileName() : displayName;
  const QFileInfo fileInfo(filePath);
  if (fileInfo.exists()) {
    source->sourceFileSize = fileInfo.size();
    source->sourceFileMtimeMs = fileInfo.lastModified().toMSecsSinceEpoch();
  }
  source->sampleRate = std::max(8000, sampleRate);
  if (interleavedStereo.size() % kChannels != 0) {
    interleavedStereo.pop_back();
  }
  source->samples = std::move(interleavedStereo);
  // Accumulate the file-wide peak during pyramid construction, avoiding a
  // second full memory-bandwidth pass over long source buffers.
  source->peaks.build(source->samples.data(), source->totalFrames(),
                      &source->peakAmplitude);
  source->metadata = std::move(metadata);
  source->originalFormat = std::move(originalFormat);
  return source;
}
