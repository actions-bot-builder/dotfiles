#include "track_eq_filter.h"

#include <algorithm>
#include <cmath>

namespace {

constexpr double kPi = 3.14159265358979323846;

} // namespace

void TrackEqFilter::reset() {
  for (Biquad &band : m_bands) {
    band.z1L = 0.0;
    band.z2L = 0.0;
    band.z1R = 0.0;
    band.z2R = 0.0;
  }
}

void TrackEqFilter::configure(const CommonUi::AudioEffects &effects, int sampleRate) {
  if (sampleRate != m_sampleRate) {
    reset();
    m_sampleRate = sampleRate;
  }

  if (sampleRate <= 0 || effects.equalizerIsFlat()) {
    m_bypassed = true;
    m_preampLinear = 1.0;
    for (Biquad &band : m_bands) {
      band.active = false;
    }
    return;
  }

  m_bypassed = false;
  m_preampLinear = std::pow(10.0, effects.preampDb / 20.0);

  const QList<CommonUi::EqualizerBand> &defs = CommonUi::equalizerBands();
  const int count = std::min<int>(kMaxBands, static_cast<int>(defs.size()));
  for (int i = 0; i < kMaxBands; ++i) {
    Biquad &b = m_bands[static_cast<size_t>(i)];
    if (i >= count) {
      b.active = false;
      continue;
    }
    const double gainDb = i < effects.gains.size() ? effects.gains.at(i) : 0.0;
    const double f0 = static_cast<double>(defs.at(i).frequencyHz);
    if (std::abs(gainDb) < 0.01 || f0 <= 0.0 || f0 >= 0.48 * sampleRate) {
      b.active = false;
      b.z1L = b.z2L = b.z1R = b.z2R = 0.0;
      continue;
    }

    const double a = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * kPi * f0 / static_cast<double>(sampleRate);
    const double sinW0 = std::sin(w0);
    const double cosW0 = std::cos(w0);
    constexpr double kBandwidthOctaves = 1.0;
    const double alpha =
        sinW0 * std::sinh((std::log(2.0) / 2.0) * kBandwidthOctaves * (w0 / sinW0));

    const double b0 = 1.0 + alpha * a;
    const double b1 = -2.0 * cosW0;
    const double b2 = 1.0 - alpha * a;
    const double a0 = 1.0 + alpha / a;
    const double a1 = -2.0 * cosW0;
    const double a2 = 1.0 - alpha / a;

    b.b0 = b0 / a0;
    b.b1 = b1 / a0;
    b.b2 = b2 / a0;
    b.a1 = a1 / a0;
    b.a2 = a2 / a0;
    b.active = true;
  }
}

void TrackEqFilter::processBlock(float *interleavedStereo, qint64 frames) {
  if (m_bypassed || !interleavedStereo || frames <= 0) {
    return;
  }

  for (qint64 f = 0; f < frames; ++f) {
    double l = static_cast<double>(interleavedStereo[f * 2]) * m_preampLinear;
    double r = static_cast<double>(interleavedStereo[f * 2 + 1]) * m_preampLinear;
    for (Biquad &b : m_bands) {
      if (!b.active) {
        continue;
      }
      const double yL = b.b0 * l + b.z1L;
      b.z1L = b.b1 * l - b.a1 * yL + b.z2L;
      b.z2L = b.b2 * l - b.a2 * yL;
      l = yL;

      const double yR = b.b0 * r + b.z1R;
      b.z1R = b.b1 * r - b.a1 * yR + b.z2R;
      b.z2R = b.b2 * r - b.a2 * yR;
      r = yR;
    }
    interleavedStereo[f * 2] = static_cast<float>(l);
    interleavedStereo[f * 2 + 1] = static_cast<float>(r);
  }
}
