#include <common-core/audio/peak_pyramid.h>

#include <algorithm>
#include <cmath>
#include <limits>

namespace CommonCore {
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

namespace {

PeakSample scanRange(const float *interleavedStereo, std::int64_t startFrame,
                     std::int64_t endFrame) {
  if (endFrame <= startFrame) {
    return {};
  }
  PeakSample sample{std::numeric_limits<float>::max(),
                    std::numeric_limits<float>::lowest(),
                    std::numeric_limits<float>::max(),
                    std::numeric_limits<float>::lowest()};
  for (std::int64_t frame = startFrame; frame < endFrame; ++frame) {
    const float left = interleavedStereo[frame * 2];
    const float right = interleavedStereo[frame * 2 + 1];
    sample.minL = std::min(sample.minL, left);
    sample.maxL = std::max(sample.maxL, left);
    sample.minR = std::min(sample.minR, right);
    sample.maxR = std::max(sample.maxR, right);
  }
  return sample;
}

} // namespace

void PeakPyramid::build(const float *interleavedStereo, std::int64_t frameCount,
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

  const std::int64_t baseBucket = kLevelBucketSizes[0];
  const std::int64_t baseCount = (frameCount + baseBucket - 1) / baseBucket;
  m_levels[0].resize(static_cast<std::size_t>(baseCount));

  for (std::int64_t b = 0; b < baseCount; ++b) {
    const std::int64_t start = b * baseBucket;
    const std::int64_t end = std::min(frameCount, start + baseBucket);
    PeakSample sample{std::numeric_limits<float>::max(),
                      std::numeric_limits<float>::lowest(),
                      std::numeric_limits<float>::max(),
                      std::numeric_limits<float>::lowest()};
    for (std::int64_t f = start; f < end; ++f) {
      const float l = interleavedStereo[f * 2];
      const float r = interleavedStereo[f * 2 + 1];
      sample.minL = std::min(sample.minL, l);
      sample.maxL = std::max(sample.maxL, l);
      sample.minR = std::min(sample.minR, r);
      sample.maxR = std::max(sample.maxR, r);
      if (absolutePeak) {
        *absolutePeak =
            std::max(*absolutePeak, std::max(std::abs(l), std::abs(r)));
      }
    }
    m_levels[0][static_cast<std::size_t>(b)] = sample;
  }

  for (std::size_t level = 1; level < m_levels.size(); ++level) {
    const int ratio = kLevelBucketSizes[level] / kLevelBucketSizes[level - 1];
    const auto &previous = m_levels[level - 1];
    const std::size_t count =
        (previous.size() + static_cast<std::size_t>(ratio) - 1) /
        static_cast<std::size_t>(ratio);
    m_levels[level].resize(count);
    for (std::size_t i = 0; i < count; ++i) {
      const std::size_t first = i * static_cast<std::size_t>(ratio);
      const std::size_t last =
          std::min(previous.size(), first + static_cast<std::size_t>(ratio));
      PeakSample accumulated = previous[first];
      for (std::size_t j = first + 1; j < last; ++j) {
        accumulated = mergePeaks(accumulated, previous[j]);
      }
      m_levels[level][i] = accumulated;
    }
  }
}

PeakSample PeakPyramid::queryRange(const float *interleavedStereo,
                                   std::int64_t totalFrames,
                                   std::int64_t startFrame,
                                   std::int64_t endFrame) const {
  if (!interleavedStereo || totalFrames <= 0) {
    return {};
  }
  const std::int64_t clampedStart =
      std::clamp<std::int64_t>(startFrame, 0, totalFrames);
  const std::int64_t clampedEnd =
      std::clamp<std::int64_t>(endFrame, clampedStart, totalFrames);
  if (clampedEnd <= clampedStart) {
    return {};
  }

  const std::int64_t span = clampedEnd - clampedStart;
  if (span < kLevelBucketSizes[0] || m_levels[0].empty()) {
    return scanRange(interleavedStereo, clampedStart, clampedEnd);
  }

  int chosenLevel = 0;
  for (int level = static_cast<int>(kLevelBucketSizes.size()) - 1; level >= 0;
       --level) {
    if (span >= kLevelBucketSizes[static_cast<std::size_t>(level)] * 2 &&
        !m_levels[static_cast<std::size_t>(level)].empty()) {
      chosenLevel = level;
      break;
    }
  }

  const int bucketSize =
      kLevelBucketSizes[static_cast<std::size_t>(chosenLevel)];
  const auto &buckets = m_levels[static_cast<std::size_t>(chosenLevel)];
  const std::int64_t firstFullBucket =
      (clampedStart + bucketSize - 1) / bucketSize;
  const std::int64_t endFullBucket = std::min<std::int64_t>(
      clampedEnd / bucketSize, static_cast<std::int64_t>(buckets.size()));
  if (firstFullBucket >= endFullBucket) {
    return scanRange(interleavedStereo, clampedStart, clampedEnd);
  }

  const std::int64_t prefixEnd = firstFullBucket * bucketSize;
  PeakSample result = scanRange(interleavedStereo, clampedStart, prefixEnd);
  bool hasResult = prefixEnd > clampedStart;
  for (std::int64_t bucket = firstFullBucket; bucket < endFullBucket; ++bucket) {
    const PeakSample &sample = buckets[static_cast<std::size_t>(bucket)];
    result = hasResult ? mergePeaks(result, sample) : sample;
    hasResult = true;
  }

  const std::int64_t suffixStart = endFullBucket * bucketSize;
  if (suffixStart < clampedEnd) {
    result = mergePeaks(
        result, scanRange(interleavedStereo, suffixStart, clampedEnd));
  }
  return result;
}

} // namespace CommonCore
