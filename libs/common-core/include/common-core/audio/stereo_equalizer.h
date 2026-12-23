#pragma once

#include <cstdint>
#include <span>

namespace CommonCore {

struct EqualizerBandSetting {
  double frequencyHz = 0.0;
  double gainDb = 0.0;
};

/// Stateful, ten-band stereo peaking equalizer for interleaved float32 PCM.
class StereoEqualizer {
public:
  static constexpr int kMaxBands = 10;

  void configure(std::span<const EqualizerBandSetting> bands, double preampDb,
                 int sampleRate);
  void reset();
  void processBlock(float *interleavedStereo, std::int64_t frames);
  bool isBypassed() const { return m_bypassed; }

private:
  struct Biquad {
    bool active = false;
    double b0 = 1.0;
    double b1 = 0.0;
    double b2 = 0.0;
    double a1 = 0.0;
    double a2 = 0.0;
    double z1L = 0.0;
    double z2L = 0.0;
    double z1R = 0.0;
    double z2R = 0.0;
  };

  Biquad m_bands[kMaxBands]{};
  double m_preampLinear = 1.0;
  bool m_bypassed = true;
  int m_sampleRate = 0;
};

} // namespace CommonCore
