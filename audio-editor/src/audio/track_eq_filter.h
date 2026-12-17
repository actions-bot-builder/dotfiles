#pragma once

#include <common-qt/audio_effects.h>

#include <QtGlobal>

#include <array>

/// 10-band stereo peaking EQ + preamp matching CommonUi::AudioEffects.
class TrackEqFilter {
public:
  static constexpr int kMaxBands = 10;

  void configure(const CommonUi::AudioEffects &effects, int sampleRate);
  void reset();
  void processBlock(float *interleavedStereo, qint64 frames);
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

  std::array<Biquad, kMaxBands> m_bands{};
  double m_preampLinear = 1.0;
  bool m_bypassed = true;
  int m_sampleRate = 0;
};
