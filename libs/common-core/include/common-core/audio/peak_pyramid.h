#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace CommonCore {

struct PeakSample {
  float minL = 0.0f;
  float maxL = 0.0f;
  float minR = 0.0f;
  float maxR = 0.0f;
};

/// Multi-resolution peak cache for stereo float32 PCM.
class PeakPyramid {
public:
  static constexpr std::array<int, 3> kLevelBucketSizes = {64, 512, 4096};

  void build(const float *interleavedStereo, std::int64_t frameCount,
             float *absolutePeak = nullptr);

  /// Aggregates extrema for `[startFrame, endFrame)` using cached buckets
  /// when they cover at least 64 frames.
  PeakSample queryRange(const float *interleavedStereo,
                        std::int64_t totalFrames, std::int64_t startFrame,
                        std::int64_t endFrame) const;

  bool isEmpty() const { return m_levels[0].empty(); }

private:
  std::array<std::vector<PeakSample>, 3> m_levels;
};

} // namespace CommonCore
