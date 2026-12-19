#pragma once

#include <common-core/audio/stereo_equalizer.h>
#include <common-qt/audio_effects.h>

#include <QtGlobal>

/// 10-band stereo peaking EQ + preamp matching CommonUi::AudioEffects.
class TrackEqFilter {
public:
  void configure(const CommonUi::AudioEffects &effects, int sampleRate);
  void reset();
  void processBlock(float *interleavedStereo, qint64 frames);
  bool isBypassed() const { return m_filter.isBypassed(); }

private:
  CommonCore::StereoEqualizer m_filter;
};
