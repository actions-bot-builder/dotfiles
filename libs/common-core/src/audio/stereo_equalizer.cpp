#include <common-core/audio/stereo_equalizer.h>

#include <algorithm>
#include <cmath>

namespace CommonCore {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kSilentGainDb = 0.01;

} // namespace

void StereoEqualizer::reset() {
  for (Biquad &band : m_bands) {
    band.z1L = 0.0;
    band.z2L = 0.0;
    band.z1R = 0.0;
    band.z2R = 0.0;
  }
}

void StereoEqualizer::configure(std::span<const EqualizerBandSetting> bands,
                                double preampDb, int sampleRate) {
  if (sampleRate != m_sampleRate) {
    reset();
    m_sampleRate = sampleRate;
  }

  const bool flat = std::abs(preampDb) < kSilentGainDb &&
                    std::all_of(
                        bands.begin(), bands.end(),
                        [](const EqualizerBandSetting &band) {
                          return std::abs(band.gainDb) < kSilentGainDb;
                        });
  if (sampleRate <= 0 || flat) {
    m_bypassed = true;
    m_preampLinear = 1.0;
    for (Biquad &band : m_bands) {
      band.active = false;
    }
    return;
  }

  m_bypassed = false;
  m_preampLinear = std::pow(10.0, preampDb / 20.0);

  const std::size_t count = std::min<std::size_t>(kMaxBands, bands.size());
  for (int i = 0; i < kMaxBands; ++i) {
    Biquad &biquad = m_bands[i];
    if (static_cast<std::size_t>(i) >= count) {
      biquad.active = false;
      continue;
    }
    const EqualizerBandSetting &setting = bands[static_cast<std::size_t>(i)];
    const double gainDb = setting.gainDb;
    const double frequencyHz = setting.frequencyHz;
    if (std::abs(gainDb) < kSilentGainDb || frequencyHz <= 0.0 ||
        frequencyHz >= 0.48 * sampleRate) {
      biquad.active = false;
      biquad.z1L = biquad.z2L = biquad.z1R = biquad.z2R = 0.0;
      continue;
    }

    const double a = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * kPi * frequencyHz / static_cast<double>(sampleRate);
    const double sinW0 = std::sin(w0);
    const double cosW0 = std::cos(w0);
    constexpr double kBandwidthOctaves = 1.0;
    const double alpha = sinW0 * std::sinh((std::log(2.0) / 2.0) *
                                           kBandwidthOctaves * (w0 / sinW0));

    const double b0 = 1.0 + alpha * a;
    const double b1 = -2.0 * cosW0;
    const double b2 = 1.0 - alpha * a;
    const double a0 = 1.0 + alpha / a;
    const double a1 = -2.0 * cosW0;
    const double a2 = 1.0 - alpha / a;

    biquad.b0 = b0 / a0;
    biquad.b1 = b1 / a0;
    biquad.b2 = b2 / a0;
    biquad.a1 = a1 / a0;
    biquad.a2 = a2 / a0;
    biquad.active = true;
  }
}

void StereoEqualizer::processBlock(float *interleavedStereo,
                                   std::int64_t frames) {
  if (m_bypassed || !interleavedStereo || frames <= 0) {
    return;
  }

  for (std::int64_t frame = 0; frame < frames; ++frame) {
    double left =
        static_cast<double>(interleavedStereo[frame * 2]) * m_preampLinear;
    double right =
        static_cast<double>(interleavedStereo[frame * 2 + 1]) * m_preampLinear;
    for (Biquad &band : m_bands) {
      if (!band.active) {
        continue;
      }
      const double yLeft = band.b0 * left + band.z1L;
      band.z1L = band.b1 * left - band.a1 * yLeft + band.z2L;
      band.z2L = band.b2 * left - band.a2 * yLeft;
      left = yLeft;

      const double yRight = band.b0 * right + band.z1R;
      band.z1R = band.b1 * right - band.a1 * yRight + band.z2R;
      band.z2R = band.b2 * right - band.a2 * yRight;
      right = yRight;
    }
    interleavedStereo[frame * 2] = static_cast<float>(left);
    interleavedStereo[frame * 2 + 1] = static_cast<float>(right);
  }
}

} // namespace CommonCore
