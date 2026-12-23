#include "track_eq_filter.h"

#include <array>

void TrackEqFilter::configure(const CommonUi::AudioEffects &effects,
                              int sampleRate) {
  const QList<CommonUi::EqualizerBand> &defs = CommonUi::equalizerBands();
  const std::size_t count =
      std::min<std::size_t>(CommonCore::StereoEqualizer::kMaxBands,
                            static_cast<std::size_t>(defs.size()));
  std::array<CommonCore::EqualizerBandSetting,
             CommonCore::StereoEqualizer::kMaxBands>
      bands{};
  for (std::size_t i = 0; i < count; ++i) {
    bands[i] = {
        static_cast<double>(defs.at(static_cast<qsizetype>(i)).frequencyHz),
        i < static_cast<std::size_t>(effects.gains.size())
            ? effects.gains.at(static_cast<qsizetype>(i))
            : 0.0};
  }
  m_filter.configure(
      std::span<const CommonCore::EqualizerBandSetting>(bands.data(), count),
      effects.preampDb, sampleRate);
}

void TrackEqFilter::reset() { m_filter.reset(); }

void TrackEqFilter::processBlock(float *interleavedStereo, qint64 frames) {
  m_filter.processBlock(interleavedStereo, frames);
}
