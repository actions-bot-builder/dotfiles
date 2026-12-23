#include "clip_timeline.h"

#include "../debuglog.h"
#include "audio_repair.h"
#include "audio_stretcher.h"
#include "track_eq_filter.h"

#include <QFutureWatcher>
#include <QPointer>
#include <QSet>
#include <QVarLengthArray>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace {

constexpr double kMinTempo = 0.25;
constexpr double kMaxTempo = 4.0;
constexpr double kMinPitchSt = -24.0;
constexpr double kMaxPitchSt = 24.0;

bool trackIsInScope(const QList<quint64> &trackIds, quint64 trackId) {
  return trackIds.isEmpty() || trackIds.contains(trackId);
}

QList<quint64> trackScope(quint64 trackId) {
  return trackId == 0 ? QList<quint64>{} : QList<quint64>{trackId};
}

void clampFades(AudioClip &clip) {
  const qint64 maxLen = clip.timelineFrameCount();
  clip.fadeInFrames = std::clamp<qint64>(clip.fadeInFrames, 0, maxLen);
  clip.fadeOutFrames = std::clamp<qint64>(clip.fadeOutFrames, 0, maxLen);
  clip.fadeInIntensity = std::clamp(clip.fadeInIntensity, 0.0, 1.0);
  clip.fadeOutIntensity = std::clamp(clip.fadeOutIntensity, 0.0, 1.0);
  for (int i = clip.customFades.size() - 1; i >= 0; --i) {
    ClipFadeRegion &reg = clip.customFades[i];
    reg.startFrame = std::clamp<qint64>(reg.startFrame, 0, maxLen);
    reg.endFrame = std::clamp<qint64>(reg.endFrame, reg.startFrame, maxLen);
    reg.intensity = std::clamp(reg.intensity, 0.0, 1.0);
    if (reg.endFrame <= reg.startFrame) {
      clip.customFades.removeAt(i);
    }
  }
}

QList<StretchCurveNode> normalizeCurve(QList<StretchCurveNode> nodes) {
  for (StretchCurveNode &n : nodes) {
    n.position = std::clamp(n.position, 0.0, 1.0);
    n.tempoRatio = std::clamp(n.tempoRatio, kMinTempo, kMaxTempo);
    n.pitchSemitones = std::clamp(n.pitchSemitones, kMinPitchSt, kMaxPitchSt);
  }
  std::stable_sort(nodes.begin(), nodes.end(),
                   [](const StretchCurveNode &a, const StretchCurveNode &b) {
                     return a.position < b.position;
                   });
  return nodes;
}

void applyTargetStretchToClip(AudioClip &clip, double tempoRatio,
                              double pitchSemitones) {
  const double clampedTempo = std::clamp(tempoRatio, kMinTempo, kMaxTempo);
  const double clampedPitch =
      std::clamp(pitchSemitones, kMinPitchSt, kMaxPitchSt);
  clip.tempoRatio = clampedTempo;
  clip.pitchSemitones = clampedPitch;

  const bool targetIsFlat =
      std::abs(clampedTempo - 1.0) < 1e-4 && std::abs(clampedPitch) < 1e-4;

  if (targetIsFlat) {
    if (clip.activeCurve == CurveMode::None) {
      clip.stretchCurve.clear();
    } else {
      clip.ensurePredefinedNodes();
      for (StretchCurveNode &n : clip.stretchCurve) {
        n.tempoRatio = 1.0;
        n.pitchSemitones = 0.0;
      }
    }
  } else {
    const double durSec = clip.sourceDurationSeconds();
    const QList<double> positions = AudioClip::predefinedNodePositions(durSec);
    clip.stretchCurve.clear();
    clip.stretchCurve.reserve(positions.size());
    for (double pos : positions) {
      const double t = 1.0 + pos * (clampedTempo - 1.0);
      const double p = pos * clampedPitch;
      clip.stretchCurve.append(StretchCurveNode{pos, t, p});
    }
  }
  clip.stretchedSamples.reset();
  clip.stretchedPeaks.reset();
  clip.repairedSamples.reset();
  clip.repairedPeaks.reset();
  clip.previewMap.reset();
  clip.stretchPending = clip.hasStretch();
}

void adjustClipsAfterResize(QList<AudioClip> &clips, quint64 trackId,
                            quint64 resizedClipId, qint64 resizedStart,
                            qint64 oldEnd, qint64 newEnd) {
  if (oldEnd == newEnd) {
    return;
  }
  constexpr qint64 kTouchToleranceFrames = 2;

  QList<qint64> indices;
  for (qint64 i = 0; i < clips.size(); ++i) {
    const AudioClip &c = clips[i];
    if (c.id != resizedClipId && c.trackId == trackId &&
        c.timelineStartFrame >= resizedStart) {
      indices.append(i);
    }
  }
  std::sort(indices.begin(), indices.end(), [&clips](qint64 a, qint64 b) {
    if (clips[a].timelineStartFrame != clips[b].timelineStartFrame) {
      return clips[a].timelineStartFrame < clips[b].timelineStartFrame;
    }
    return clips[a].id < clips[b].id;
  });

  qint64 boundaryOldEnd = oldEnd;
  qint64 boundaryNewEnd = newEnd;

  for (qint64 idx : indices) {
    AudioClip &other = clips[idx];
    const qint64 otherOldStart = other.timelineStartFrame;
    const qint64 otherLen = other.timelineFrameCount();
    const qint64 otherOldEnd = otherOldStart + otherLen;

    if (otherOldStart < boundaryOldEnd - kTouchToleranceFrames) {
      continue;
    }

    const bool wasTouching =
        std::abs(otherOldStart - boundaryOldEnd) <= kTouchToleranceFrames;
    const bool newlyOverlapped = (boundaryNewEnd > otherOldStart);
    if (!wasTouching && !newlyOverlapped) {
      break;
    }

    other.timelineStartFrame = std::max<qint64>(0, boundaryNewEnd);
    boundaryOldEnd = otherOldEnd;
    boundaryNewEnd = other.timelineStartFrame + otherLen;
  }
}

void splitCustomFades(const AudioClip &original, qint64 splitLocal,
                      AudioClip &left, AudioClip &right) {
  left.customFades.clear();
  right.customFades.clear();
  for (const ClipFadeRegion &reg : original.customFades) {
    if (reg.endFrame <= splitLocal) {
      left.customFades.append(reg);
    } else if (reg.startFrame >= splitLocal) {
      ClipFadeRegion shifted = reg;
      shifted.startFrame -= splitLocal;
      shifted.endFrame -= splitLocal;
      right.customFades.append(shifted);
    } else {
      ClipFadeRegion leftPart = reg;
      leftPart.endFrame = splitLocal;
      left.customFades.append(leftPart);

      ClipFadeRegion rightPart = reg;
      rightPart.startFrame = 0;
      rightPart.endFrame = reg.endFrame - splitLocal;
      right.customFades.append(rightPart);
    }
  }
}

void sliceStretchedBufferForSplit(const AudioClip &original, AudioClip &left,
                                  AudioClip &right, double splitFraction) {
  if (!original.stretchedSamples || original.stretchedSamples->empty()) {
    return;
  }
  const qint64 totalStretched =
      static_cast<qint64>(original.stretchedSamples->size() / 2);
  if (totalStretched < 2) {
    return;
  }
  const qint64 splitStretched = std::clamp<qint64>(
      qRound64(splitFraction * totalStretched), 1, totalStretched - 1);

  auto leftSamples = std::make_shared<std::vector<float>>(
      original.stretchedSamples->begin(),
      original.stretchedSamples->begin() + splitStretched * 2);
  auto leftPeaks = std::make_shared<PeakPyramid>();
  leftPeaks->build(leftSamples->data(), splitStretched);
  left.stretchedSamples = std::move(leftSamples);
  left.stretchedPeaks = std::move(leftPeaks);

  const qint64 rightStretched = totalStretched - splitStretched;
  auto rightSamples = std::make_shared<std::vector<float>>(
      original.stretchedSamples->begin() + splitStretched * 2,
      original.stretchedSamples->end());
  auto rightPeaks = std::make_shared<PeakPyramid>();
  rightPeaks->build(rightSamples->data(), rightStretched);
  right.stretchedSamples = std::move(rightSamples);
  right.stretchedPeaks = std::move(rightPeaks);
}

qreal sourceFractionForOutput(const AudioClip &clip, qreal outputFraction) {
  if (!clip.hasStretchCurve()) {
    return std::clamp<qreal>(outputFraction, 0.0, 1.0);
  }
  return AudioClip::buildPreviewMap(clip).sourcePosition(outputFraction);
}

qreal outputFractionForSource(const AudioClip &clip, qreal sourceFraction) {
  if (!clip.hasStretchCurve()) {
    return std::clamp<qreal>(sourceFraction, 0.0, 1.0);
  }
  return AudioClip::buildPreviewMap(clip).outputPosition(sourceFraction);
}

QList<AudioClip> clipsAfterRemovingRange(const QList<AudioClip> &clips,
                                         qint64 rangeStart, qint64 rangeEnd,
                                         bool ripple,
                                         const QList<quint64> &trackIds,
                                         quint64 *nextClipId, bool *changed) {
  QList<AudioClip> after;
  bool anyChanged = false;
  for (const AudioClip &clip : clips) {
    if (!trackIsInScope(trackIds, clip.trackId)) {
      after.append(clip);
      continue;
    }

    const qint64 cStart = clip.timelineStartFrame;
    const qint64 cEnd = clip.timelineEndFrame();
    if (cEnd <= rangeStart) {
      after.append(clip);
      continue;
    }
    if (cStart >= rangeEnd) {
      AudioClip shifted = clip;
      if (ripple) {
        shifted.timelineStartFrame =
            std::max<qint64>(0, cStart - (rangeEnd - rangeStart));
        anyChanged = true;
      }
      after.append(shifted);
      continue;
    }

    anyChanged = true;
    const qint64 cLen = clip.timelineFrameCount();
    if (cStart >= rangeStart && cEnd <= rangeEnd) {
      continue;
    }

    if (cStart < rangeStart && cEnd > rangeEnd) {
      const qint64 leftLocal = rangeStart - cStart;
      const qint64 rightLocal = rangeEnd - cStart;
      const double leftFrac =
          static_cast<double>(leftLocal) / static_cast<double>(cLen);
      const double rightFrac =
          static_cast<double>(rightLocal) / static_cast<double>(cLen);
      const qreal leftSrcFrac = sourceFractionForOutput(clip, leftFrac);
      const qreal rightSrcFrac = sourceFractionForOutput(clip, rightFrac);
      const qint64 leftSrcCount =
          std::max<qint64>(1, qRound64(leftSrcFrac * clip.sourceFrameCount));
      const qint64 rightSrcOffset =
          std::min(clip.sourceFrameCount - 1,
                   qRound64(rightSrcFrac * clip.sourceFrameCount));

      AudioClip left = clip;
      left.sourceFrameCount = leftSrcCount;
      left.fadeOutFrames = 0;
      left.remapStretchCurve(0.0, leftSrcFrac);
      left.stretchedSamples.reset();
      left.stretchedPeaks.reset();
      AudioClip dummyRight = clip;
      splitCustomFades(clip, leftLocal, left, dummyRight);
      left.remapGainRegions(0.0, leftFrac);
      left.remapRepairRegions(0.0, leftFrac);
      left.repairedSamples.reset();
      left.repairedPeaks.reset();
      if (clip.hasStretch()) {
        sliceStretchedBufferForSplit(clip, left, dummyRight, leftFrac);
      }
      clampFades(left);
      after.append(left);

      AudioClip right = clip;
      right.id = (*nextClipId)++;
      right.timelineStartFrame = ripple ? rangeStart : rangeEnd;
      right.sourceStartFrame = clip.sourceStartFrame + rightSrcOffset;
      right.sourceFrameCount =
          std::max<qint64>(1, clip.sourceFrameCount - rightSrcOffset);
      right.fadeInFrames = 0;
      right.remapStretchCurve(rightSrcFrac, 1.0);
      right.stretchedSamples.reset();
      right.stretchedPeaks.reset();
      AudioClip dummyLeft = clip;
      splitCustomFades(clip, rightLocal, dummyLeft, right);
      right.remapGainRegions(rightFrac, 1.0);
      right.remapRepairRegions(rightFrac, 1.0);
      right.repairedSamples.reset();
      right.repairedPeaks.reset();
      if (clip.hasStretch() && clip.stretchedSamples &&
          clip.stretchedSamples->size() >= 4) {
        const qint64 totalS =
            static_cast<qint64>(clip.stretchedSamples->size() / 2);
        const qint64 keepFrom =
            std::clamp<qint64>(qRound64(rightFrac * totalS), 0, totalS - 1);
        auto rSamp = std::make_shared<std::vector<float>>(
            clip.stretchedSamples->begin() + keepFrom * 2,
            clip.stretchedSamples->end());
        auto rPeaks = std::make_shared<PeakPyramid>();
        rPeaks->build(rSamp->data(), static_cast<qint64>(rSamp->size() / 2));
        right.stretchedSamples = std::move(rSamp);
        right.stretchedPeaks = std::move(rPeaks);
      }
      clampFades(right);
      after.append(right);
    } else if (cStart < rangeStart) {
      const double keepFrac =
          static_cast<double>(rangeStart - cStart) / static_cast<double>(cLen);
      const qreal keepSrcFrac = sourceFractionForOutput(clip, keepFrac);
      AudioClip trimmed = clip;
      trimmed.sourceFrameCount =
          std::max<qint64>(1, qRound64(keepSrcFrac * clip.sourceFrameCount));
      trimmed.remapStretchCurve(0.0, keepSrcFrac);
      trimmed.remapGainRegions(0.0, keepFrac);
      trimmed.remapRepairRegions(0.0, keepFrac);
      trimmed.repairedSamples.reset();
      trimmed.repairedPeaks.reset();
      trimmed.fadeOutFrames = 0;
      if (clip.hasStretch() && clip.stretchedSamples &&
          clip.stretchedSamples->size() >= 2) {
        const qint64 totalS =
            static_cast<qint64>(clip.stretchedSamples->size() / 2);
        const qint64 keepFrames =
            std::clamp<qint64>(qRound64(keepFrac * totalS), 1, totalS);
        auto lSamp = std::make_shared<std::vector<float>>(
            clip.stretchedSamples->begin(),
            clip.stretchedSamples->begin() + keepFrames * 2);
        auto lPeaks = std::make_shared<PeakPyramid>();
        lPeaks->build(lSamp->data(), keepFrames);
        trimmed.stretchedSamples = std::move(lSamp);
        trimmed.stretchedPeaks = std::move(lPeaks);
      }
      clampFades(trimmed);
      after.append(trimmed);
    } else {
      if (clip.sourceFrameCount <= 1) {
        AudioClip shifted = clip;
        shifted.timelineStartFrame = ripple ? rangeStart : rangeEnd;
        after.append(shifted);
        continue;
      }
      const qint64 dropLocal = rangeEnd - cStart;
      const double dropFrac =
          static_cast<double>(dropLocal) / static_cast<double>(cLen);
      const qreal dropSrcFrac = sourceFractionForOutput(clip, dropFrac);
      const qint64 dropSrc =
          std::clamp<qint64>(qRound64(dropSrcFrac * clip.sourceFrameCount), 1,
                             clip.sourceFrameCount - 1);
      AudioClip trimmed = clip;
      trimmed.timelineStartFrame = ripple ? rangeStart : rangeEnd;
      trimmed.sourceStartFrame = clip.sourceStartFrame + dropSrc;
      trimmed.sourceFrameCount = clip.sourceFrameCount - dropSrc;
      trimmed.fadeInFrames = 0;
      trimmed.remapStretchCurve(dropSrcFrac, 1.0);
      trimmed.remapGainRegions(dropFrac, 1.0);
      trimmed.remapRepairRegions(dropFrac, 1.0);
      trimmed.repairedSamples.reset();
      trimmed.repairedPeaks.reset();
      AudioClip dummyLeft = clip;
      splitCustomFades(clip, dropLocal, dummyLeft, trimmed);
      if (clip.hasStretch() && clip.stretchedSamples &&
          clip.stretchedSamples->size() >= 4) {
        const qint64 totalS =
            static_cast<qint64>(clip.stretchedSamples->size() / 2);
        const qint64 dropFrames =
            std::clamp<qint64>(qRound64(dropFrac * totalS), 1, totalS - 1);
        auto rSamp = std::make_shared<std::vector<float>>(
            clip.stretchedSamples->begin() + dropFrames * 2,
            clip.stretchedSamples->end());
        auto rPeaks = std::make_shared<PeakPyramid>();
        rPeaks->build(rSamp->data(), static_cast<qint64>(rSamp->size() / 2));
        trimmed.stretchedSamples = std::move(rSamp);
        trimmed.stretchedPeaks = std::move(rPeaks);
      }
      clampFades(trimmed);
      after.append(trimmed);
    }
  }
  if (changed) {
    *changed = anyChanged;
  }
  if (anyChanged) {
    std::sort(after.begin(), after.end(),
              [](const AudioClip &a, const AudioClip &b) {
                if (a.timelineStartFrame != b.timelineStartFrame) {
                  return a.timelineStartFrame < b.timelineStartFrame;
                }
                return a.id < b.id;
              });
  }
  return after;
}

void mixSingleClip(const AudioClip &clip, qint64 startFrame, qint64 frameCount,
                   float *outInterleavedStereo) {
  if (clip.muted || !clip.source) {
    return;
  }
  const qint64 clipLen = clip.timelineFrameCount();
  const qint64 clipEnd = clip.timelineStartFrame + clipLen;
  const qint64 blockEnd = startFrame + frameCount;
  if (clipLen <= 0 || clipEnd <= startFrame ||
      clip.timelineStartFrame >= blockEnd) {
    return;
  }

  const float *pcm = nullptr;
  qint64 pcmOffset = 0;
  qint64 pcmTotal = 0;
  bool gainAlreadyApplied = false;
  if (clip.repairedSamples && !clip.repairedSamples->empty()) {
    pcm = clip.repairedSamples->data();
    pcmOffset = 0;
    pcmTotal = static_cast<qint64>(clip.repairedSamples->size() / 2);
    gainAlreadyApplied = true;
  } else if (clip.stretchedSamples && !clip.stretchedSamples->empty()) {
    pcm = clip.stretchedSamples->data();
    pcmOffset = 0;
    pcmTotal = static_cast<qint64>(clip.stretchedSamples->size() / 2);
  } else {
    pcm = clip.source->samples.data();
    pcmOffset = clip.sourceStartFrame;
    pcmTotal = clip.source->totalFrames();
  }
  if (!pcm || pcmTotal <= 0) {
    return;
  }

  const qint64 overlapStart = std::max(startFrame, clip.timelineStartFrame);
  const qint64 overlapEnd = std::min(blockEnd, clipEnd);
  const float gain = static_cast<float>(clip.linearGain());
  QVarLengthArray<ClipGainRegion, 16> blockGainRegions;
  if (!gainAlreadyApplied && !clip.gainRegions.isEmpty()) {
    const double minPos =
        static_cast<double>(overlapStart - clip.timelineStartFrame) / static_cast<double>(clipLen);
    const double maxPos =
        static_cast<double>(overlapEnd - clip.timelineStartFrame) / static_cast<double>(clipLen);
    for (const ClipGainRegion &reg : clip.gainRegions) {
      if (reg.end > minPos && reg.start < maxPos) {
        blockGainRegions.append(reg);
      }
    }
  }
  auto blockRangeGain = [&](qint64 localFrame) {
    if (blockGainRegions.isEmpty()) {
      return 1.0f;
    }
    const double pos = static_cast<double>(localFrame) / static_cast<double>(clipLen);
    double totalDb = 0.0;
    bool inside = false;
    for (const ClipGainRegion &reg : blockGainRegions) {
      if (pos >= reg.start && pos < reg.end) {
        totalDb += reg.gainDb;
        inside = true;
      }
    }
    return inside ? static_cast<float>(std::pow(
                        10.0, std::clamp(totalDb, AudioClip::kMinGainDb, AudioClip::kMaxGainDb) /
                                  20.0))
                  : 1.0f;
  };

  if (clip.usesStretchPreview() && pcmOffset < pcmTotal) {
    AudioClip::PreviewMap fallback;
    const AudioClip::PreviewMap *map = clip.previewMap.get();
    if (!map) {
      fallback = AudioClip::buildPreviewMap(clip);
      map = &fallback;
    }
    const qint64 sliceFrames = std::max<qint64>(
        1, std::min<qint64>(clip.sourceFrameCount, pcmTotal - pcmOffset));
    const double firstSourceFrame = static_cast<double>(pcmOffset);
    const double lastSourceFrame =
        firstSourceFrame + static_cast<double>(sliceFrames - 1);
    const double lastLocalFrame =
        static_cast<double>(std::max<qint64>(1, clipLen - 1));
    for (qint64 f = overlapStart; f < overlapEnd; ++f) {
      const qint64 localFrame = f - clip.timelineStartFrame;
      const double normPos = static_cast<double>(localFrame) / lastLocalFrame;
      const double srcPos =
          firstSourceFrame +
          map->sourcePosition(normPos) * (lastSourceFrame - firstSourceFrame);
      const qint64 idx0 = std::clamp<qint64>(
          static_cast<qint64>(srcPos), pcmOffset, pcmOffset + sliceFrames - 1);
      const qint64 idx1 = std::min(pcmOffset + sliceFrames - 1, idx0 + 1);
      const float frac = static_cast<float>(
          std::clamp(srcPos - static_cast<double>(idx0), 0.0, 1.0));
      const float weight =
          gainAlreadyApplied
              ? clip.envelopeAt(localFrame, clipLen)
              : (gain * clip.envelopeAt(localFrame, clipLen) * blockRangeGain(localFrame));
      const qint64 outIdx = (f - startFrame) * 2;
      outInterleavedStereo[outIdx] +=
          (pcm[idx0 * 2] * (1.0f - frac) + pcm[idx1 * 2] * frac) * weight;
      outInterleavedStereo[outIdx + 1] +=
          (pcm[idx0 * 2 + 1] * (1.0f - frac) + pcm[idx1 * 2 + 1] * frac) *
          weight;
    }
    return;
  }

  for (qint64 f = overlapStart; f < overlapEnd; ++f) {
    const qint64 localFrame = f - clip.timelineStartFrame;
    const qint64 srcFrame = pcmOffset + localFrame;
    if (srcFrame < 0 || srcFrame >= pcmTotal) {
      continue;
    }
    const float weight =
        gainAlreadyApplied
            ? clip.envelopeAt(localFrame, clipLen)
            : (gain * clip.envelopeAt(localFrame, clipLen) * blockRangeGain(localFrame));
    const qint64 outIdx = (f - startFrame) * 2;
    const qint64 inIdx = srcFrame * 2;
    outInterleavedStereo[outIdx] += pcm[inIdx] * weight;
    outInterleavedStereo[outIdx + 1] += pcm[inIdx + 1] * weight;
  }
}

QList<quint64> normalizedSelectedTracks(const QList<AudioTrack> &tracks,
                                        const QList<quint64> &requested) {
  QList<quint64> result;
  for (quint64 id : requested) {
    if (id == 0 || result.contains(id)) {
      continue;
    }
    for (const AudioTrack &t : tracks) {
      if (t.id == id) {
        result.append(id);
        break;
      }
    }
  }
  return result;
}

void mixTrackBlockIgnoringMute(const AudioTrack &track, quint64 orphanTrackId,
                               const QList<AudioClip> &clips,
                               TrackEqFilter *eqFilter, qint64 startFrame,
                               qint64 frameCount, float *outInterleavedStereo) {
  const size_t sampleCount =
      static_cast<size_t>(frameCount) * AudioSource::kChannels;
  std::memset(outInterleavedStereo, 0, sampleCount * sizeof(float));
  bool hasAudio = false;
  for (const AudioClip &clip : clips) {
    const bool matchesTrack = clip.trackId == track.id ||
                              (clip.trackId == 0 && track.id == orphanTrackId);
    if (!matchesTrack || clip.muted || !clip.source) {
      continue;
    }
    const qint64 clipLen = clip.timelineFrameCount();
    const qint64 clipEnd = clip.timelineStartFrame + clipLen;
    if (clipLen <= 0 || clipEnd <= startFrame ||
        clip.timelineStartFrame >= startFrame + frameCount) {
      continue;
    }
    mixSingleClip(clip, startFrame, frameCount, outInterleavedStereo);
    hasAudio = true;
  }
  if (hasAudio && eqFilter && !eqFilter->isBypassed()) {
    eqFilter->processBlock(outInterleavedStereo, frameCount);
  }
}

double windowLevelLinear(const float *interleavedStereo, qint64 offsetFrames,
                         qint64 frameCount, bool useRms) {
  if (frameCount <= 0) {
    return 0.0;
  }
  const qint64 startSample = offsetFrames * AudioSource::kChannels;
  const qint64 sampleCount = frameCount * AudioSource::kChannels;
  if (useRms) {
    double sumSq = 0.0;
    for (qint64 i = 0; i < sampleCount; ++i) {
      const double s = static_cast<double>(interleavedStereo[startSample + i]);
      sumSq += s * s;
    }
    return std::sqrt(sumSq / static_cast<double>(sampleCount));
  }
  float peak = 0.0f;
  for (qint64 i = 0; i < sampleCount; ++i) {
    peak = std::max(peak, std::abs(interleavedStereo[startSample + i]));
  }
  return static_cast<double>(peak);
}

void applyEdgeFadeAfterRippleCut(const QList<AudioClip> &before,
                                 QList<AudioClip> &after,
                                 const QList<quint64> &trackIds,
                                 qint64 cutStart, qint64 cutEnd,
                                 qint64 fadeFrames) {
  if (fadeFrames <= 0) {
    return;
  }
  bool hadClipCutOnLeft = false;
  bool hadClipCutOnRight = false;
  for (const AudioClip &orig : before) {
    if (!trackIsInScope(trackIds, orig.trackId)) {
      continue;
    }
    if (orig.timelineStartFrame < cutStart &&
        orig.timelineEndFrame() > cutStart) {
      hadClipCutOnLeft = true;
    }
    if (orig.timelineStartFrame < cutEnd && orig.timelineEndFrame() > cutEnd) {
      hadClipCutOnRight = true;
    }
  }
  for (AudioClip &clip : after) {
    if (!trackIsInScope(trackIds, clip.trackId)) {
      continue;
    }
    const qint64 len = clip.timelineFrameCount();
    if (len < 2) {
      continue;
    }
    const qint64 capped = std::min(fadeFrames, len / 2);
    if (hadClipCutOnLeft && clip.timelineEndFrame() == cutStart) {
      clip.fadeOutFrames = std::max(clip.fadeOutFrames, capped);
      clampFades(clip);
    }
    if (hadClipCutOnRight && clip.timelineStartFrame == cutStart) {
      clip.fadeInFrames = std::max(clip.fadeInFrames, capped);
      clampFades(clip);
    }
  }
}

struct TrackBoostSpan {
  quint64 trackId = 0;
  qint64 startFrame = 0;
  qint64 endFrame = 0;
  double gainDb = 0.0;
};

QList<TrackBoostSpan>
computeAmplifySilenceSpans(const QList<AudioTrack> &tracks,
                           const QList<AudioClip> &clips, int sampleRate,
                           const AmplifySilenceOptions &options,
                           const std::atomic_bool *cancel = nullptr) {
  const QList<quint64> targetTracks =
      normalizedSelectedTracks(tracks, options.selectedTrackIds);
  const qint64 selStart = std::max<qint64>(
      0, std::min(options.rangeStartFrame, options.rangeEndFrame));
  const qint64 selEnd =
      std::max(options.rangeStartFrame, options.rangeEndFrame);
  if (targetTracks.isEmpty() || clips.isEmpty() || selEnd <= selStart) {
    return {};
  }

  const double thresholdDb = std::clamp(options.thresholdDb, -96.0, 0.0);
  const double targetDb = std::clamp(options.targetBaselineDb, -96.0, 0.0);
  const double floorDb = std::clamp(options.floorDb, -120.0, thresholdDb);
  const double maxGainDb =
      std::clamp(options.maxGainDb, 0.0, AudioClip::kMaxGainDb);
  if (maxGainDb <= 0.05) {
    return {};
  }

  const double thresholdLinear = std::pow(10.0, thresholdDb / 20.0);
  const double floorLinear = std::pow(10.0, floorDb / 20.0);
  const qint64 windowFrames = std::max<qint64>(
      1, qRound64((std::clamp(options.analysisWindowMs, 1.0, 500.0) / 1000.0) *
                  sampleRate));
  const qint64 minDurationFrames = std::max<qint64>(
      1, qRound64((std::clamp(options.minDurationMs, 1.0, 60000.0) / 1000.0) *
                  sampleRate));

  const quint64 orphanTrackId = tracks.isEmpty() ? 0 : tracks.first().id;
  const qint64 windowsPerChunk = std::max<qint64>(1, 16384 / windowFrames);
  const qint64 chunkMaxFrames = windowsPerChunk * windowFrames;
  std::vector<float> chunkBuf(static_cast<size_t>(chunkMaxFrames) *
                              AudioSource::kChannels);

  QList<TrackBoostSpan> allSpans;

  for (quint64 trackId : targetTracks) {
    const AudioTrack *trackPtr = nullptr;
    for (const AudioTrack &t : tracks) {
      if (t.id == trackId) {
        trackPtr = &t;
        break;
      }
    }
    if (!trackPtr) {
      continue;
    }

    qint64 trackEnd = 0;
    for (const AudioClip &clip : clips) {
      const quint64 effectiveTrack =
          clip.trackId == 0 ? orphanTrackId : clip.trackId;
      if (effectiveTrack == trackId) {
        trackEnd = std::max(trackEnd, clip.timelineEndFrame());
      }
    }
    const qint64 scanEnd = std::min(selEnd, trackEnd);
    if (scanEnd <= selStart) {
      continue;
    }

    TrackEqFilter filter;
    filter.configure(trackPtr->effects, sampleRate);

    struct WindowBoost {
      qint64 startFrame = 0;
      qint64 endFrame = 0;
      double gainDb = 0.0;
    };
    QList<WindowBoost> currentRun;
    auto flushRun = [&]() {
      if (currentRun.isEmpty()) {
        return;
      }
      const qint64 runDuration =
          currentRun.last().endFrame - currentRun.first().startFrame;
      if (runDuration >= minDurationFrames) {
        for (const WindowBoost &wb : currentRun) {
          if (!allSpans.isEmpty() && allSpans.last().trackId == trackId &&
              allSpans.last().endFrame == wb.startFrame &&
              qFuzzyCompare(allSpans.last().gainDb + 100.0,
                            wb.gainDb + 100.0)) {
            allSpans.last().endFrame = wb.endFrame;
          } else {
            allSpans.append({trackId, wb.startFrame, wb.endFrame, wb.gainDb});
          }
        }
      }
      currentRun.clear();
    };

    for (qint64 chunkStart = selStart; chunkStart < scanEnd;
         chunkStart += chunkMaxFrames) {
      if (cancel && cancel->load()) {
        return {};
      }
      const qint64 chunkLen = std::min(chunkMaxFrames, scanEnd - chunkStart);
      mixTrackBlockIgnoringMute(*trackPtr, orphanTrackId, clips, &filter,
                                chunkStart, chunkLen, chunkBuf.data());
      for (qint64 offset = 0; offset < chunkLen; offset += windowFrames) {
        const qint64 winLen = std::min(windowFrames, chunkLen - offset);
        const qint64 winStart = chunkStart + offset;
        const double level =
            windowLevelLinear(chunkBuf.data(), offset, winLen, options.useRms);
        if (level > 0.0 && level >= floorLinear && level <= thresholdLinear) {
          const double measuredDb = 20.0 * std::log10(level);
          const double rawBoost =
              std::clamp(targetDb - measuredDb, 0.0, maxGainDb);
          const double quantizedBoost = std::round(rawBoost * 2.0) / 2.0;
          if (quantizedBoost > 0.05) {
            currentRun.append({winStart, winStart + winLen, quantizedBoost});
            continue;
          }
        }
        flushRun();
      }
    }
    flushRun();
  }

  return allSpans;
}

} // namespace

TimelineDocument::TimelineDocument(QObject *parent) : QObject(parent) {
  ensureDefaultTrack();
  syncMixSnapshot();
}

TimelineDocument::~TimelineDocument() {
  cancelAllStretches();
  cancelAllRepairs();
}

bool TimelineDocument::setClipCurveMode(quint64 clipId, CurveMode mode) {
  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx < 0) {
    return false;
  }
  if (m_clips[idx].activeCurve == mode) {
    return false;
  }
  Snapshot after{m_tracks, m_clips};
  after.clips[idx].activeCurve = mode;
  if (mode != CurveMode::None) {
    after.clips[idx].ensurePredefinedNodes();
  }
  pushSnapshot({m_tracks, m_clips}, after,
               mode == CurveMode::Pitch ? QStringLiteral("Show pitch curve")
               : mode == CurveMode::Tempo
                   ? QStringLiteral("Show tempo curve")
                   : QStringLiteral("Hide stretch curve"));
  return true;
}

void TimelineDocument::ensureDefaultTrack() {
  if (m_tracks.isEmpty()) {
    AudioTrack track;
    track.id = m_nextTrackId++;
    track.name = QStringLiteral("Track %1").arg(track.id);
    m_tracks.append(track);
  }
}

void TimelineDocument::setSampleRate(int sampleRate) {
  m_sampleRate = std::clamp(sampleRate, 8000, 192000);
}

const AudioTrack *TimelineDocument::trackById(quint64 trackId) const {
  for (const AudioTrack &track : m_tracks) {
    if (track.id == trackId) {
      return &track;
    }
  }
  return nullptr;
}

quint64 TimelineDocument::defaultTrackId() const {
  return m_tracks.isEmpty() ? 0 : m_tracks.first().id;
}

quint64 TimelineDocument::addTrack(const QString &name) {
  AudioTrack track;
  track.id = m_nextTrackId++;
  track.name = name.trimmed().isEmpty()
                   ? QStringLiteral("Track %1").arg(track.id)
                   : name.trimmed();

  Snapshot after{m_tracks, m_clips};
  after.tracks.append(track);
  pushSnapshot({m_tracks, m_clips}, after, QStringLiteral("Add track section"));
  return track.id;
}

bool TimelineDocument::removeTrack(quint64 trackId) {
  const qint64 idx = findTrackIndex(m_tracks, trackId);
  if (idx < 0) {
    return false;
  }
  Snapshot after{m_tracks, m_clips};
  after.tracks.removeAt(idx);
  for (int i = after.clips.size() - 1; i >= 0; --i) {
    if (after.clips.at(i).trackId == trackId) {
      after.clips.removeAt(i);
    }
  }
  if (after.tracks.isEmpty()) {
    AudioTrack replacement;
    replacement.id = m_nextTrackId++;
    replacement.name = QStringLiteral("Track %1").arg(replacement.id);
    after.tracks.append(replacement);
  }
  pushSnapshot({m_tracks, m_clips}, after,
               QStringLiteral("Remove track section"));
  return true;
}

bool TimelineDocument::setTrackName(quint64 trackId, const QString &name) {
  const qint64 idx = findTrackIndex(m_tracks, trackId);
  if (idx < 0) {
    return false;
  }
  const QString trimmed = name.trimmed();
  const QString nextName =
      trimmed.isEmpty() ? QStringLiteral("Track %1").arg(trackId) : trimmed;
  if (m_tracks[idx].name == nextName) {
    return false;
  }
  Snapshot after{m_tracks, m_clips};
  after.tracks[idx].name = nextName;
  pushSnapshot({m_tracks, m_clips}, after,
               QStringLiteral("Rename track section"));
  return true;
}

bool TimelineDocument::setTrackMuted(quint64 trackId, bool muted) {
  const qint64 idx = findTrackIndex(m_tracks, trackId);
  if (idx < 0 || m_tracks[idx].muted == muted) {
    return false;
  }
  Snapshot after{m_tracks, m_clips};
  after.tracks[idx].muted = muted;
  pushSnapshot({m_tracks, m_clips}, after,
               muted ? QStringLiteral("Mute track")
                     : QStringLiteral("Unmute track"));
  return true;
}

bool TimelineDocument::setTrackEffects(quint64 trackId,
                                       const CommonUi::AudioEffects &effects,
                                       bool undoable) {
  const qint64 idx = findTrackIndex(m_tracks, trackId);
  if (idx < 0 || m_tracks[idx].effects == effects) {
    return false;
  }
  if (!undoable) {
    m_tracks[idx].effects = effects;
    syncMixSnapshot();
    emit timelineChanged();
    return true;
  }
  Snapshot after{m_tracks, m_clips};
  after.tracks[idx].effects = effects;
  pushSnapshot({m_tracks, m_clips}, after,
               QStringLiteral("Change track equalizer"));
  return true;
}

void TimelineDocument::commitTrackEffects(
    quint64 trackId, const CommonUi::AudioEffects &beforeEffects) {
  const qint64 idx = findTrackIndex(m_tracks, trackId);
  if (idx < 0 || m_tracks[idx].effects == beforeEffects) {
    return;
  }
  Snapshot before{m_tracks, m_clips};
  before.tracks[idx].effects = beforeEffects;
  pushSnapshot(before, {m_tracks, m_clips},
               QStringLiteral("Change track equalizer"));
}

QList<AudioClip> TimelineDocument::clipsOnTrack(quint64 trackId) const {
  QList<AudioClip> result;
  for (const AudioClip &clip : m_clips) {
    if (clip.trackId == trackId) {
      result.append(clip);
    }
  }
  return result;
}

const AudioClip *TimelineDocument::clipById(quint64 clipId) const {
  for (const AudioClip &clip : m_clips) {
    if (clip.id == clipId) {
      return &clip;
    }
  }
  return nullptr;
}

bool TimelineDocument::setClipName(quint64 clipId, const QString &name) {
  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx < 0) {
    return false;
  }
  QString nextName = name.trimmed();
  if (nextName.isEmpty()) {
    nextName = m_clips[idx].source ? m_clips[idx].source->displayName.trimmed()
                                   : QString();
    if (nextName.isEmpty()) {
      nextName = QStringLiteral("Clip %1").arg(clipId);
    }
  }
  if (m_clips[idx].name == nextName) {
    return false;
  }
  Snapshot after{m_tracks, m_clips};
  after.clips[idx].name = nextName;
  pushSnapshot({m_tracks, m_clips}, after, QStringLiteral("Rename clip"));
  return true;
}

const AudioClip *TimelineDocument::clipAtFrame(qint64 timelineFrame,
                                               quint64 trackId) const {
  const AudioClip *hit = nullptr;
  for (const AudioClip &clip : m_clips) {
    if (trackId != 0 && clip.trackId != trackId) {
      continue;
    }
    if (timelineFrame < clip.timelineStartFrame ||
        timelineFrame >= clip.timelineEndFrame()) {
      continue;
    }
    // m_clips stays sorted by timeline position, so equal stack orders retain
    // the same back-to-front order they had before stack ordering was added.
    if (!hit || clip.stackOrder >= hit->stackOrder) {
      hit = &clip;
    }
  }
  return hit;
}

qint64 TimelineDocument::totalFrames() const {
  qint64 maxFrame = 0;
  for (const AudioClip &clip : m_clips) {
    maxFrame = std::max(maxFrame, clip.timelineEndFrame());
  }
  return maxFrame;
}

qint64 TimelineDocument::trackEndFrame(quint64 trackId) const {
  qint64 maxFrame = 0;
  for (const AudioClip &clip : m_clips) {
    if (clip.trackId == trackId) {
      maxFrame = std::max(maxFrame, clip.timelineEndFrame());
    }
  }
  return maxFrame;
}

double TimelineDocument::totalSeconds() const {
  return m_sampleRate > 0 ? static_cast<double>(totalFrames()) / m_sampleRate
                          : 0.0;
}

void TimelineDocument::clear() {
  cancelAllStretches();
  cancelAllRepairs();
  m_undoStack.clear();
  m_clips.clear();
  m_tracks.clear();
  ensureDefaultTrack();
  syncMixSnapshot();
  emit timelineChanged();
  emit historyEvent(TimelineHistoryEventKind::Reset,
                    QStringLiteral("Clear timeline"));
}

void TimelineDocument::restoreState(const TimelineState &state, int sampleRate,
                                    quint64 nextTrackId, quint64 nextClipId) {
  cancelAllStretches();
  cancelAllRepairs();
  m_undoStack.clear();
  setSampleRate(sampleRate);
  m_nextTrackId = std::max<quint64>(1, nextTrackId);
  m_nextClipId = std::max<quint64>(1, nextClipId);
  for (const AudioTrack &track : state.tracks) {
    m_nextTrackId = std::max(m_nextTrackId, track.id + 1);
  }
  for (const AudioClip &clip : state.clips) {
    m_nextClipId = std::max(m_nextClipId, clip.id + 1);
  }
  applySnapshot(state);
  emit historyEvent(TimelineHistoryEventKind::Reset,
                    QStringLiteral("Open project"));
}

quint64
TimelineDocument::appendSource(const std::shared_ptr<const AudioSource> &source,
                               quint64 trackId) {
  ensureDefaultTrack();
  const quint64 targetTrack =
      (trackId != 0 && trackById(trackId)) ? trackId : m_tracks.first().id;
  return insertSourceAt(source, trackEndFrame(targetTrack), targetTrack);
}

quint64 TimelineDocument::appendSourceToNewTrack(
    const std::shared_ptr<const AudioSource> &source) {
  if (!source || source->totalFrames() <= 0) {
    return 0;
  }
  AudioTrack track;
  track.id = m_nextTrackId++;
  track.name = QStringLiteral("Track %1").arg(track.id);

  AudioClip clip;
  clip.id = m_nextClipId++;
  clip.trackId = track.id;
  clip.source = source;
  clip.name = source->displayName;
  clip.timelineStartFrame = 0;
  clip.sourceStartFrame = 0;
  clip.sourceFrameCount = source->totalFrames();

  Snapshot after{m_tracks, m_clips};
  if (after.clips.isEmpty() && after.tracks.size() == 1 &&
      !after.tracks.first().muted && after.tracks.first().effects.isDefault() &&
      after.tracks.first().name ==
          QStringLiteral("Track %1").arg(after.tracks.first().id)) {
    after.tracks.clear();
  }
  after.tracks.append(track);
  after.clips.append(clip);
  sortClipsByStart(after.clips);
  pushSnapshot({m_tracks, m_clips}, after,
               QStringLiteral("Add track with audio"));
  return clip.id;
}

quint64 TimelineDocument::insertSourceAt(
    const std::shared_ptr<const AudioSource> &source, qint64 timelineFrame,
    quint64 trackId) {
  if (!source || source->totalFrames() <= 0) {
    return 0;
  }
  ensureDefaultTrack();
  const quint64 targetTrack =
      (trackId != 0 && trackById(trackId)) ? trackId : m_tracks.first().id;

  AudioClip clip;
  clip.id = m_nextClipId++;
  clip.trackId = targetTrack;
  clip.source = source;
  clip.name = source->displayName;
  clip.timelineStartFrame = std::max<qint64>(0, timelineFrame);
  clip.stackOrder = nextStackOrder(targetTrack);
  clip.sourceStartFrame = 0;
  clip.sourceFrameCount = source->totalFrames();

  Snapshot after{m_tracks, m_clips};
  after.clips.append(clip);
  sortClipsByStart(after.clips);
  pushSnapshot({m_tracks, m_clips}, after, QStringLiteral("Add clip"));
  return clip.id;
}

bool TimelineDocument::moveClip(quint64 clipId, qint64 newTimelineStartFrame,
                                const QString &undoText) {
  const AudioClip *clip = clipById(clipId);
  if (!clip) {
    return false;
  }
  return moveClipToTrack(clipId, clip->trackId, newTimelineStartFrame,
                         undoText);
}

bool TimelineDocument::moveClipToTrack(quint64 clipId, quint64 newTrackId,
                                       qint64 newTimelineStartFrame,
                                       const QString &undoText) {
  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx < 0) {
    return false;
  }
  const quint64 targetTrack = (newTrackId != 0 && trackById(newTrackId))
                                  ? newTrackId
                                  : m_clips[idx].trackId;
  const qint64 clamped = std::max<qint64>(0, newTimelineStartFrame);
  if (m_clips[idx].timelineStartFrame == clamped &&
      m_clips[idx].trackId == targetTrack) {
    return false;
  }
  Snapshot after{m_tracks, m_clips};
  after.clips[idx].trackId = targetTrack;
  after.clips[idx].timelineStartFrame = clamped;
  sortClipsByStart(after.clips);
  pushSnapshot({m_tracks, m_clips}, after, undoText);
  return true;
}

bool TimelineDocument::moveClipsBy(const QList<quint64> &clipIds,
                                   qint64 frameDelta, int trackDelta,
                                   const QString &undoText) {
  QSet<quint64> movingIds;
  qint64 earliestStart = std::numeric_limits<qint64>::max();
  int firstTrack = static_cast<int>(m_tracks.size());
  int lastTrack = -1;

  for (quint64 clipId : clipIds) {
    if (movingIds.contains(clipId)) {
      continue;
    }
    const AudioClip *clip = clipById(clipId);
    if (!clip) {
      continue;
    }
    const int trackIndex =
        static_cast<int>(findTrackIndex(m_tracks, clip->trackId));
    if (trackIndex < 0) {
      continue;
    }
    movingIds.insert(clipId);
    earliestStart = std::min(earliestStart, clip->timelineStartFrame);
    firstTrack = std::min(firstTrack, trackIndex);
    lastTrack = std::max(lastTrack, trackIndex);
  }
  if (movingIds.isEmpty()) {
    return false;
  }

  frameDelta = std::max(frameDelta, -earliestStart);
  trackDelta = std::clamp(trackDelta, -firstTrack,
                          static_cast<int>(m_tracks.size()) - 1 - lastTrack);

  Snapshot after{m_tracks, m_clips};
  bool changed = false;
  for (AudioClip &clip : after.clips) {
    if (!movingIds.contains(clip.id)) {
      continue;
    }
    const int trackIndex =
        static_cast<int>(findTrackIndex(after.tracks, clip.trackId));
    if (trackIndex < 0) {
      continue;
    }
    const quint64 targetTrack = after.tracks.at(trackIndex + trackDelta).id;
    const qint64 targetStart = clip.timelineStartFrame + frameDelta;
    changed = changed || clip.trackId != targetTrack ||
              clip.timelineStartFrame != targetStart;
    clip.trackId = targetTrack;
    clip.timelineStartFrame = targetStart;
  }
  if (!changed) {
    return false;
  }

  sortClipsByStart(after.clips);
  pushSnapshot({m_tracks, m_clips}, after, undoText);
  return true;
}

bool TimelineDocument::moveClipsInStack(const QList<quint64> &clipIds,
                                        bool forward) {
  QSet<quint64> selectedIds;
  QSet<quint64> trackIds;
  for (quint64 clipId : clipIds) {
    if (const AudioClip *clip = clipById(clipId)) {
      selectedIds.insert(clipId);
      trackIds.insert(clip->trackId);
    }
  }
  if (selectedIds.isEmpty()) {
    return false;
  }

  Snapshot after{m_tracks, m_clips};
  bool reordered = false;
  for (quint64 trackId : trackIds) {
    QList<int> order;
    for (int i = 0; i < after.clips.size(); ++i) {
      if (after.clips.at(i).trackId == trackId) {
        order.append(i);
      }
    }
    std::stable_sort(order.begin(), order.end(), [&after](int a, int b) {
      return after.clips.at(a).stackOrder < after.clips.at(b).stackOrder;
    });

    const QList<int> previousOrder = order;
    if (forward) {
      for (int i = order.size() - 2; i >= 0; --i) {
        const int below = order.at(i);
        const int above = order.at(i + 1);
        if (selectedIds.contains(after.clips.at(below).id) &&
            !selectedIds.contains(after.clips.at(above).id)) {
          std::swap(order[i], order[i + 1]);
        }
      }
    } else {
      for (int i = 1; i < order.size(); ++i) {
        const int above = order.at(i);
        const int below = order.at(i - 1);
        if (selectedIds.contains(after.clips.at(above).id) &&
            !selectedIds.contains(after.clips.at(below).id)) {
          std::swap(order[i], order[i - 1]);
        }
      }
    }
    if (order == previousOrder) {
      continue;
    }

    reordered = true;
    for (int i = 0; i < order.size(); ++i) {
      after.clips[order.at(i)].stackOrder = i;
    }
  }

  if (!reordered) {
    return false;
  }
  pushSnapshot({m_tracks, m_clips}, after,
               forward ? QStringLiteral("Bring clips forward")
                       : QStringLiteral("Send clips backward"));
  return true;
}

qint64 TimelineDocument::nextStackOrder(quint64 trackId) const {
  bool found = false;
  qint64 maximum = std::numeric_limits<qint64>::min();
  for (const AudioClip &clip : m_clips) {
    if (clip.trackId == trackId) {
      maximum = std::max(maximum, clip.stackOrder);
      found = true;
    }
  }
  return found ? maximum + 1 : 0;
}

qint64 TimelineDocument::snapFrameForMove(quint64 movingClipId,
                                          qint64 proposedStartFrame,
                                          qint64 toleranceFrames,
                                          qint64 *snappedEdgeFrame) const {
  return snapFrameForMove(QList<quint64>{movingClipId}, movingClipId,
                          proposedStartFrame, toleranceFrames,
                          snappedEdgeFrame);
}

qint64 TimelineDocument::snapFrameForMove(const QList<quint64> &movingClipIds,
                                          quint64 anchorClipId,
                                          qint64 proposedAnchorStartFrame,
                                          qint64 toleranceFrames,
                                          qint64 *snappedEdgeFrame) const {
  const AudioClip *anchor = clipById(anchorClipId);
  if (!anchor) {
    if (snappedEdgeFrame) {
      *snappedEdgeFrame = -1;
    }
    return std::max<qint64>(0, proposedAnchorStartFrame);
  }

  QSet<quint64> movingIds;
  QList<const AudioClip *> movingClips;
  for (quint64 clipId : movingClipIds) {
    if (movingIds.contains(clipId)) {
      continue;
    }
    if (const AudioClip *clip = clipById(clipId)) {
      movingIds.insert(clipId);
      movingClips.append(clip);
    }
  }
  if (!movingIds.contains(anchorClipId)) {
    movingIds.insert(anchorClipId);
    movingClips.append(anchor);
  }

  qint64 earliestStart = anchor->timelineStartFrame;
  for (const AudioClip *clip : movingClips) {
    earliestStart = std::min(earliestStart, clip->timelineStartFrame);
  }
  const qint64 rawStart = std::max<qint64>(0, proposedAnchorStartFrame);
  const qint64 rawDelta =
      std::max(rawStart - anchor->timelineStartFrame, -earliestStart);
  if (toleranceFrames <= 0) {
    if (snappedEdgeFrame) {
      *snappedEdgeFrame = -1;
    }
    return anchor->timelineStartFrame + rawDelta;
  }

  qint64 bestDistance = toleranceFrames + 1;
  qint64 bestDelta = rawDelta;
  qint64 bestEdge = -1;

  auto considerDelta = [&](qint64 candidateDelta, qint64 target) {
    if (candidateDelta < -earliestStart) {
      return;
    }
    const qint64 distance = std::abs(candidateDelta - rawDelta);
    if (distance <= toleranceFrames && distance < bestDistance) {
      bestDistance = distance;
      bestDelta = candidateDelta;
      bestEdge = target;
    }
  };

  for (const AudioClip *moving : movingClips) {
    considerDelta(-moving->timelineStartFrame, 0);
  }
  for (const AudioClip &other : m_clips) {
    if (movingIds.contains(other.id)) {
      continue;
    }
    for (const AudioClip *moving : movingClips) {
      considerDelta(other.timelineStartFrame - moving->timelineStartFrame,
                    other.timelineStartFrame);
      considerDelta(other.timelineEndFrame() - moving->timelineStartFrame,
                    other.timelineEndFrame());
      considerDelta(other.timelineStartFrame - moving->timelineEndFrame(),
                    other.timelineStartFrame);
      considerDelta(other.timelineEndFrame() - moving->timelineEndFrame(),
                    other.timelineEndFrame());
    }
  }

  if (snappedEdgeFrame) {
    *snappedEdgeFrame = bestEdge;
  }
  return anchor->timelineStartFrame + bestDelta;
}

bool TimelineDocument::trimClip(quint64 clipId, qint64 newTimelineStartFrame,
                                qint64 newSourceStartFrame,
                                qint64 newSourceFrameCount) {
  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx < 0) {
    return false;
  }
  const AudioClip &orig = m_clips[idx];
  if (!orig.source) {
    return false;
  }

  const qint64 maxSource = orig.source->totalFrames();
  const qint64 clampedSourceStart =
      std::clamp<qint64>(newSourceStartFrame, 0, maxSource - 1);
  const qint64 clampedSourceCount = std::clamp<qint64>(
      newSourceFrameCount, 1, maxSource - clampedSourceStart);
  const qint64 clampedTimelineStart =
      std::max<qint64>(0, newTimelineStartFrame);

  if (clampedTimelineStart == orig.timelineStartFrame &&
      clampedSourceStart == orig.sourceStartFrame &&
      clampedSourceCount == orig.sourceFrameCount) {
    return false;
  }

  Snapshot after{m_tracks, m_clips};
  AudioClip &edited = after.clips[idx];
  const qint64 origCount = std::max<qint64>(1, orig.sourceFrameCount);
  const double keptFrom =
      static_cast<double>(clampedSourceStart - orig.sourceStartFrame) /
      origCount;
  const double keptTo =
      keptFrom + static_cast<double>(clampedSourceCount) / origCount;
  const qint64 timelineShift = clampedTimelineStart - orig.timelineStartFrame;
  edited.timelineStartFrame = clampedTimelineStart;
  edited.sourceStartFrame = clampedSourceStart;
  edited.sourceFrameCount = clampedSourceCount;
  edited.remapStretchCurve(keptFrom, keptTo);
  {
    const qint64 oldStartAbs = orig.sourceStartFrame;
    const qint64 oldEndAbs = orig.sourceStartFrame + orig.sourceFrameCount;
    const qint64 newStartAbs = clampedSourceStart;
    const qint64 newEndAbs = clampedSourceStart + clampedSourceCount;
    const qint64 sharedStart = std::max(oldStartAbs, newStartAbs);
    const qint64 sharedEnd = std::min(oldEndAbs, newEndAbs);
    if (sharedEnd <= sharedStart) {
      edited.gainRegions.clear();
      edited.repairRegions.clear();
    } else {
      const qreal oldFrom = outputFractionForSource(
          orig, static_cast<qreal>(sharedStart - oldStartAbs) / origCount);
      const qreal oldTo = outputFractionForSource(
          orig, static_cast<qreal>(sharedEnd - oldStartAbs) / origCount);
      const qreal newFrom = outputFractionForSource(
          edited,
          static_cast<qreal>(sharedStart - newStartAbs) / clampedSourceCount);
      const qreal newTo = outputFractionForSource(
          edited,
          static_cast<qreal>(sharedEnd - newStartAbs) / clampedSourceCount);
      edited.remapGainRegions(oldFrom, oldTo, newFrom, newTo);
      edited.remapRepairRegions(oldFrom, oldTo, newFrom, newTo);
    }
  }
  edited.stretchedSamples.reset();
  edited.stretchedPeaks.reset();
  edited.repairedSamples.reset();
  edited.repairedPeaks.reset();
  if (timelineShift != 0) {
    for (ClipFadeRegion &reg : edited.customFades) {
      reg.startFrame -= timelineShift;
      reg.endFrame -= timelineShift;
    }
  }
  edited.stretchPending = edited.hasStretch();
  clampFades(edited);
  sortClipsByStart(after.clips);
  pushSnapshot({m_tracks, m_clips}, after, QStringLiteral("Trim clip"));
  return true;
}

bool TimelineDocument::splitClipAt(quint64 clipId, qint64 timelineFrame) {
  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx < 0) {
    return false;
  }
  const AudioClip orig = m_clips[idx];
  const qint64 count = orig.timelineFrameCount();
  if (timelineFrame <= orig.timelineStartFrame ||
      timelineFrame >= orig.timelineEndFrame() || count < 2 ||
      orig.sourceFrameCount < 2) {
    return false;
  }

  const qint64 splitLocal = timelineFrame - orig.timelineStartFrame;
  const double fraction =
      static_cast<double>(splitLocal) / static_cast<double>(count);
  const double sourceFraction =
      std::min(0.999, sourceFractionForOutput(orig, fraction));
  const qint64 leftSourceCount =
      std::clamp<qint64>(qRound64(sourceFraction * orig.sourceFrameCount), 1,
                         orig.sourceFrameCount - 1);

  AudioClip left = orig;
  left.sourceFrameCount = leftSourceCount;
  left.fadeOutFrames = 0;

  AudioClip right = orig;
  right.id = m_nextClipId++;
  right.timelineStartFrame = timelineFrame;
  right.sourceStartFrame = orig.sourceStartFrame + leftSourceCount;
  right.sourceFrameCount = orig.sourceFrameCount - leftSourceCount;
  right.fadeInFrames = 0;

  left.remapStretchCurve(0.0, sourceFraction);
  right.remapStretchCurve(sourceFraction, 1.0);

  splitCustomFades(orig, splitLocal, left, right);
  left.remapGainRegions(0.0, fraction);
  right.remapGainRegions(fraction, 1.0);
  left.remapRepairRegions(0.0, fraction);
  right.remapRepairRegions(fraction, 1.0);
  left.repairedSamples.reset();
  left.repairedPeaks.reset();
  right.repairedSamples.reset();
  right.repairedPeaks.reset();
  if (orig.hasStretch()) {
    sliceStretchedBufferForSplit(orig, left, right, fraction);
  }
  clampFades(left);
  clampFades(right);

  Snapshot after{m_tracks, m_clips};
  after.clips[idx] = left;
  after.clips.insert(idx + 1, right);
  pushSnapshot({m_tracks, m_clips}, after, QStringLiteral("Split clip"));
  return true;
}

bool TimelineDocument::splitAtSelection(qint64 startFrame, qint64 endFrame,
                                        quint64 trackId) {
  return splitAtSelection(startFrame, endFrame, trackScope(trackId));
}

bool TimelineDocument::splitAtSelection(qint64 startFrame, qint64 endFrame,
                                        const QList<quint64> &trackIds) {
  const qint64 s = std::min(startFrame, endFrame);
  const qint64 e = std::max(startFrame, endFrame);
  if (e <= s) {
    return false;
  }

  QList<quint64> candidateIds;
  for (const AudioClip &c : m_clips) {
    if (!trackIsInScope(trackIds, c.trackId)) {
      continue;
    }
    if ((s > c.timelineStartFrame && s < c.timelineEndFrame()) ||
        (e > c.timelineStartFrame && e < c.timelineEndFrame())) {
      candidateIds.append(c.id);
    }
  }
  if (candidateIds.isEmpty()) {
    return false;
  }

  m_undoStack.beginMacro(QStringLiteral("Split selection"));
  bool any = false;

  QList<quint64> currentIds;
  for (const AudioClip &c : m_clips) {
    if (trackIsInScope(trackIds, c.trackId)) {
      currentIds.append(c.id);
    }
  }
  for (quint64 id : currentIds) {
    const AudioClip *c = clipById(id);
    if (c && s > c->timelineStartFrame && s < c->timelineEndFrame()) {
      any = splitClipAt(id, s) || any;
    }
  }

  currentIds.clear();
  for (const AudioClip &c : m_clips) {
    if (trackIsInScope(trackIds, c.trackId)) {
      currentIds.append(c.id);
    }
  }
  for (quint64 id : currentIds) {
    const AudioClip *c = clipById(id);
    if (c && e > c->timelineStartFrame && e < c->timelineEndFrame()) {
      any = splitClipAt(id, e) || any;
    }
  }

  m_undoStack.endMacro();
  return any;
}

bool TimelineDocument::removeClip(quint64 clipId) {
  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx < 0) {
    return false;
  }
  Snapshot after{m_tracks, m_clips};
  after.clips.removeAt(idx);
  pushSnapshot({m_tracks, m_clips}, after, QStringLiteral("Remove clip"));
  return true;
}

bool TimelineDocument::deleteRange(qint64 startFrame, qint64 endFrame,
                                   bool ripple, quint64 trackId) {
  return deleteRange(startFrame, endFrame, ripple, trackScope(trackId));
}

bool TimelineDocument::deleteRange(qint64 startFrame, qint64 endFrame,
                                   bool ripple,
                                   const QList<quint64> &trackIds) {
  const qint64 rangeStart = std::max<qint64>(0, std::min(startFrame, endFrame));
  const qint64 rangeEnd = std::max(startFrame, endFrame);
  if (rangeEnd <= rangeStart || m_clips.isEmpty()) {
    return false;
  }

  quint64 nextClipId = m_nextClipId;
  bool changed = false;
  QList<AudioClip> after = clipsAfterRemovingRange(
      m_clips, rangeStart, rangeEnd, ripple, trackIds, &nextClipId, &changed);
  if (!changed) {
    return false;
  }
  m_nextClipId = nextClipId;
  pushSnapshot({m_tracks, m_clips}, {m_tracks, after},
               ripple ? QStringLiteral("Cut selection")
                      : QStringLiteral("Delete selection"));
  return true;
}

QList<SilenceRegion> TimelineDocument::detectSilenceRegions(
    const RemoveSilenceOptions &options) const {
  const QList<quint64> selectedTracks =
      normalizedSelectedTracks(m_tracks, options.selectedTrackIds);
  if (selectedTracks.isEmpty() || m_clips.isEmpty()) {
    return {};
  }

  const quint64 orphanTrackId = m_tracks.isEmpty() ? 0 : m_tracks.first().id;
  qint64 selectedEndFrame = 0;
  for (const AudioClip &clip : m_clips) {
    const quint64 effectiveTrack =
        clip.trackId == 0 ? orphanTrackId : clip.trackId;
    if (selectedTracks.contains(effectiveTrack)) {
      selectedEndFrame = std::max(selectedEndFrame, clip.timelineEndFrame());
    }
  }
  if (selectedEndFrame <= 0) {
    return {};
  }

  const qint64 searchStart = std::max<qint64>(0, options.rangeStartFrame);
  const qint64 searchEnd =
      options.rangeEndFrame >= 0
          ? std::min<qint64>(options.rangeEndFrame, selectedEndFrame)
          : selectedEndFrame;
  if (searchEnd <= searchStart) {
    return {};
  }

  const double thresholdLinear =
      std::pow(10.0, std::clamp(options.thresholdDb, -96.0, 0.0) / 20.0);
  const qint64 windowFrames = std::max<qint64>(
      1, qRound64((std::clamp(options.analysisWindowMs, 1.0, 500.0) / 1000.0) *
                  m_sampleRate));
  const qint64 minSilenceFrames = std::max<qint64>(
      1, qRound64((std::clamp(options.minSilenceMs, 1.0, 60000.0) / 1000.0) *
                  m_sampleRate));
  const qint64 padFrames = std::max<qint64>(
      0, qRound64((std::clamp(options.paddingMs, 0.0, 10000.0) / 1000.0) *
                  m_sampleRate));

  struct TrackScanState {
    AudioTrack track;
    TrackEqFilter filter;
  };
  QList<TrackScanState> scanTracks;
  scanTracks.reserve(selectedTracks.size());
  for (quint64 trackId : selectedTracks) {
    if (const AudioTrack *t = trackById(trackId)) {
      TrackScanState state;
      state.track = *t;
      state.filter.configure(t->effects, m_sampleRate);
      scanTracks.append(state);
    }
  }
  if (scanTracks.isEmpty()) {
    return {};
  }

  const qint64 windowsPerChunk = std::max<qint64>(1, 16384 / windowFrames);
  const qint64 chunkMaxFrames = windowsPerChunk * windowFrames;
  std::vector<std::vector<float>> trackChunkBufs(
      static_cast<size_t>(scanTracks.size()),
      std::vector<float>(static_cast<size_t>(chunkMaxFrames) *
                         AudioSource::kChannels));
  std::vector<std::vector<float>> prevWindowBufs(
      static_cast<size_t>(scanTracks.size()),
      std::vector<float>(static_cast<size_t>(windowFrames) *
                         AudioSource::kChannels));

  qint64 prevWinStart = searchStart;
  qint64 prevWinLen = 0;
  bool inSilence = false;
  qint64 currentSilenceStart = 0;

  QList<SilenceRegion> rawRegions;
  for (qint64 chunkStart = searchStart; chunkStart < searchEnd;
       chunkStart += chunkMaxFrames) {
    const qint64 chunkLen = std::min(chunkMaxFrames, searchEnd - chunkStart);
    for (int t = 0; t < scanTracks.size(); ++t) {
      mixTrackBlockIgnoringMute(scanTracks[t].track, orphanTrackId, m_clips,
                                &scanTracks[t].filter, chunkStart, chunkLen,
                                trackChunkBufs[static_cast<size_t>(t)].data());
    }

    for (qint64 offset = 0; offset < chunkLen; offset += windowFrames) {
      const qint64 winLen = std::min(windowFrames, chunkLen - offset);
      const qint64 winStart = chunkStart + offset;
      bool allSilent = true;
      for (int t = 0; t < scanTracks.size(); ++t) {
        if (windowLevelLinear(trackChunkBufs[static_cast<size_t>(t)].data(),
                              offset, winLen,
                              options.useRms) > thresholdLinear) {
          allSilent = false;
          break;
        }
      }

      if (allSilent) {
        if (!inSilence) {
          qint64 refinedStart = winStart;
          if (!options.useRms && prevWinLen > 0) {
            for (qint64 f = prevWinLen - 1; f >= 0; --f) {
              bool loud = false;
              for (int t = 0; t < scanTracks.size(); ++t) {
                const auto &buf = prevWindowBufs[static_cast<size_t>(t)];
                const float l = std::abs(buf[static_cast<size_t>(f * 2)]);
                const float r = std::abs(buf[static_cast<size_t>(f * 2 + 1)]);
                if (static_cast<double>(std::max(l, r)) > thresholdLinear) {
                  loud = true;
                  break;
                }
              }
              if (loud) {
                refinedStart = prevWinStart + f + 1;
                break;
              }
              if (f == 0) {
                refinedStart = prevWinStart;
              }
            }
          }
          currentSilenceStart = refinedStart;
          inSilence = true;
        }
      } else {
        if (inSilence) {
          qint64 refinedEnd = winStart;
          if (!options.useRms) {
            for (qint64 f = 0; f < winLen; ++f) {
              bool loud = false;
              for (int t = 0; t < scanTracks.size(); ++t) {
                const auto &buf = trackChunkBufs[static_cast<size_t>(t)];
                const qint64 idx = (offset + f) * 2;
                const float l = std::abs(buf[static_cast<size_t>(idx)]);
                const float r = std::abs(buf[static_cast<size_t>(idx + 1)]);
                if (static_cast<double>(std::max(l, r)) > thresholdLinear) {
                  loud = true;
                  break;
                }
              }
              if (loud) {
                refinedEnd = winStart + f;
                break;
              }
            }
          }
          if (refinedEnd > currentSilenceStart) {
            rawRegions.append({currentSilenceStart, refinedEnd});
          }
          inSilence = false;
        }

        if (!options.useRms) {
          for (int t = 0; t < scanTracks.size(); ++t) {
            std::memcpy(prevWindowBufs[static_cast<size_t>(t)].data(),
                        trackChunkBufs[static_cast<size_t>(t)].data() +
                            offset * AudioSource::kChannels,
                        static_cast<size_t>(winLen * AudioSource::kChannels) *
                            sizeof(float));
          }
          prevWinStart = winStart;
          prevWinLen = winLen;
        }
      }
    }
  }
  if (inSilence && searchEnd > currentSilenceStart) {
    rawRegions.append({currentSilenceStart, searchEnd});
  }

  QList<SilenceRegion> regions;
  regions.reserve(rawRegions.size());
  for (const SilenceRegion &reg : rawRegions) {
    if (options.ignoreEdgeSilence &&
        (reg.startFrame <= searchStart || reg.endFrame >= searchEnd)) {
      continue;
    }
    if (reg.frameCount() < minSilenceFrames) {
      continue;
    }
    qint64 s = reg.startFrame;
    qint64 e = reg.endFrame;
    if (padFrames > 0) {
      if (e - s <= padFrames) {
        continue;
      }
      const qint64 padLeft = padFrames / 2;
      const qint64 padRight = padFrames - padLeft;
      s += padLeft;
      e -= padRight;
    }
    if (e > s) {
      regions.append({s, e});
    }
  }
  return regions;
}

bool TimelineDocument::removeSilence(const RemoveSilenceOptions &options,
                                     RemoveSilenceResult *outResult) {
  const QList<quint64> selectedTracks =
      normalizedSelectedTracks(m_tracks, options.selectedTrackIds);
  if (selectedTracks.isEmpty() || m_clips.isEmpty()) {
    return false;
  }

  const QList<SilenceRegion> regions = detectSilenceRegions(options);
  if (regions.isEmpty()) {
    return false;
  }

  QList<quint64> nonSelectedTracks;
  for (const AudioTrack &track : m_tracks) {
    if (!selectedTracks.contains(track.id)) {
      nonSelectedTracks.append(track.id);
    }
  }

  const qint64 offsetFrames =
      qRound64((std::clamp(options.offsetMs, -60000.0, 60000.0) / 1000.0) *
               m_sampleRate);
  const qint64 edgeFadeFrames = std::max<qint64>(
      0, qRound64((std::clamp(options.edgeFadeMs, 0.0, 500.0) / 1000.0) *
                  m_sampleRate));

  QList<AudioClip> workingClips = m_clips;
  quint64 nextClipId = m_nextClipId;
  qint64 removedSoFar = 0;
  bool anyChanged = false;

  for (const SilenceRegion &reg : regions) {
    const qint64 length = reg.frameCount();
    if (length <= 0) {
      continue;
    }
    const qint64 selStart = reg.startFrame - removedSoFar;
    const qint64 selEnd = reg.endFrame - removedSoFar;

    const QList<AudioClip> beforeSel = workingClips;
    bool selChanged = false;
    workingClips =
        clipsAfterRemovingRange(workingClips, selStart, selEnd, /*ripple=*/true,
                                selectedTracks, &nextClipId, &selChanged);
    if (selChanged && edgeFadeFrames > 0) {
      applyEdgeFadeAfterRippleCut(beforeSel, workingClips, selectedTracks,
                                  selStart, selEnd, edgeFadeFrames);
    }
    anyChanged = anyChanged || selChanged;

    if (!nonSelectedTracks.isEmpty()) {
      const qint64 anchor = selStart + offsetFrames;
      const qint64 otherStart = (anchor >= length) ? (anchor - length) : 0;
      const qint64 otherEnd = otherStart + length;
      const QList<AudioClip> beforeOther = workingClips;
      bool otherChanged = false;
      workingClips = clipsAfterRemovingRange(workingClips, otherStart, otherEnd,
                                             /*ripple=*/true, nonSelectedTracks,
                                             &nextClipId, &otherChanged);
      if (otherChanged && edgeFadeFrames > 0) {
        applyEdgeFadeAfterRippleCut(beforeOther, workingClips,
                                    nonSelectedTracks, otherStart, otherEnd,
                                    edgeFadeFrames);
      }
      anyChanged = anyChanged || otherChanged;
    }

    removedSoFar += length;
  }

  if (!anyChanged) {
    return false;
  }

  m_nextClipId = nextClipId;
  pushSnapshot({m_tracks, m_clips}, {m_tracks, workingClips},
               QStringLiteral("Remove silence"));
  if (outResult) {
    outResult->regions = regions;
    outResult->totalFramesRemoved = removedSoFar;
  }
  return true;
}

int TimelineDocument::previewAmplifySilenceSnapshot(
    const QList<AudioTrack> &tracks, const QList<AudioClip> &clips,
    int sampleRate, const AmplifySilenceOptions &options,
    double *outMaxBoostDb, const std::atomic_bool *cancel) {
  const QList<TrackBoostSpan> spans =
      computeAmplifySilenceSpans(tracks, clips, sampleRate, options, cancel);
  if (outMaxBoostDb) {
    double maxDb = 0.0;
    for (const TrackBoostSpan &span : spans) {
      maxDb = std::max(maxDb, span.gainDb);
    }
    *outMaxBoostDb = maxDb;
  }
  return static_cast<int>(spans.size());
}

int TimelineDocument::previewAmplifySilence(
    const AmplifySilenceOptions &options, double *outMaxBoostDb) const {
  return previewAmplifySilenceSnapshot(m_tracks, m_clips, m_sampleRate, options,
                                       outMaxBoostDb);
}

bool TimelineDocument::amplifySilence(const AmplifySilenceOptions &options,
                                      AmplifySilenceResult *outResult) {
  const QList<TrackBoostSpan> spans =
      computeAmplifySilenceSpans(m_tracks, m_clips, m_sampleRate, options);
  if (spans.isEmpty()) {
    return false;
  }

  Snapshot after{m_tracks, m_clips};
  QSet<quint64> touchedClips;
  int appliedRegions = 0;
  double maxBoostDb = 0.0;
  const quint64 orphanTrackId = m_tracks.isEmpty() ? 0 : m_tracks.first().id;

  for (const TrackBoostSpan &span : spans) {
    for (AudioClip &clip : after.clips) {
      const quint64 effectiveTrack =
          clip.trackId == 0 ? orphanTrackId : clip.trackId;
      if (effectiveTrack != span.trackId || clip.muted || !clip.source) {
        continue;
      }
      const qint64 cStart = clip.timelineStartFrame;
      const qint64 cLen = clip.timelineFrameCount();
      const qint64 cEnd = cStart + cLen;
      if (cLen <= 0 || span.endFrame <= cStart || span.startFrame >= cEnd) {
        continue;
      }
      const qint64 localStart =
          std::clamp<qint64>(span.startFrame - cStart, 0, cLen);
      const qint64 localEnd =
          std::clamp<qint64>(span.endFrame - cStart, localStart, cLen);
      if (localEnd <= localStart) {
        continue;
      }
      const double startNorm =
          static_cast<double>(localStart) / static_cast<double>(cLen);
      const double endNorm =
          static_cast<double>(localEnd) / static_cast<double>(cLen);
      auto existing = std::find_if(
          clip.gainRegions.begin(), clip.gainRegions.end(),
          [startNorm, endNorm](const ClipGainRegion &reg) {
            return qFuzzyCompare(reg.start + 1.0, startNorm + 1.0) &&
                   qFuzzyCompare(reg.end + 1.0, endNorm + 1.0);
          });
      if (existing != clip.gainRegions.end()) {
        existing->gainDb =
            std::clamp(existing->gainDb + span.gainDb, AudioClip::kMinGainDb,
                       AudioClip::kMaxGainDb);
      } else {
        clip.gainRegions.append({startNorm, endNorm, span.gainDb});
      }
      clip.repairedSamples.reset();
      clip.repairedPeaks.reset();
      touchedClips.insert(clip.id);
      ++appliedRegions;
      maxBoostDb = std::max(maxBoostDb, span.gainDb);
    }
  }

  if (appliedRegions == 0) {
    return false;
  }

  pushSnapshot({m_tracks, m_clips}, after, QStringLiteral("Amplify silence"));
  if (outResult) {
    outResult->regionsModified = appliedRegions;
    outResult->clipsModified = static_cast<int>(touchedClips.size());
    outResult->maxBoostAppliedDb = maxBoostDb;
  }
  return true;
}

AudioRepair::ScanSummary TimelineDocument::previewRemoveClipping(
    const RemoveClippingOptions &options) const {
  const QList<quint64> selectedTracks =
      normalizedSelectedTracks(m_tracks, options.selectedTrackIds);
  return AudioRepair::analyzeRange(m_tracks, m_clips, selectedTracks,
                                   options.rangeStartFrame,
                                   options.rangeEndFrame, options.repair,
                                   m_sampleRate);
}

bool TimelineDocument::removeClipping(const RemoveClippingOptions &options,
                                      AudioRepair::ScanSummary *outSummary) {
  Q_UNUSED(outSummary);
  const QList<quint64> selectedTracks =
      normalizedSelectedTracks(m_tracks, options.selectedTrackIds);
  if (selectedTracks.isEmpty() || m_clips.isEmpty()) {
    return false;
  }

  const qint64 selStart = std::max<qint64>(0, options.rangeStartFrame);
  const quint64 orphanTrackId = m_tracks.isEmpty() ? 0 : m_tracks.first().id;
  Snapshot after{m_tracks, m_clips};
  bool anyChanged = false;

  for (AudioClip &clip : after.clips) {
    const quint64 effectiveTrack =
        clip.trackId == 0 ? orphanTrackId : clip.trackId;
    if (!selectedTracks.contains(effectiveTrack) || clip.muted || !clip.source) {
      continue;
    }
    const qint64 cStart = clip.timelineStartFrame;
    const qint64 cLen = clip.timelineFrameCount();
    const qint64 cEnd = cStart + cLen;
    const qint64 selEnd = options.rangeEndFrame >= 0 ? options.rangeEndFrame : cEnd;
    if (cLen <= 0 || selEnd <= cStart || selStart >= cEnd) {
      continue;
    }
    const qint64 localStart = std::clamp<qint64>(selStart - cStart, 0, cLen);
    const qint64 localEnd = std::clamp<qint64>(selEnd - cStart, localStart, cLen);
    if (localEnd <= localStart) {
      continue;
    }
    const double startNorm =
        static_cast<double>(localStart) / static_cast<double>(cLen);
    const double endNorm =
        static_cast<double>(localEnd) / static_cast<double>(cLen);
    clip.repairRegions.append({startNorm, endNorm, options.repair});
    clip.repairedSamples.reset();
    clip.repairedPeaks.reset();
    anyChanged = true;
  }

  if (!anyChanged) {
    return false;
  }
  pushSnapshot({m_tracks, m_clips}, after,
               QStringLiteral("Remove clipping & distortion"));
  return true;
}

qint64 TimelineDocument::snapDeltaForRangeMove(qint64 startFrame,
                                               qint64 endFrame,
                                               const QList<quint64> &trackIds,
                                               qint64 proposedDelta,
                                               qint64 toleranceFrames,
                                               qint64 *snappedEdgeFrame) const {
  if (snappedEdgeFrame) {
    *snappedEdgeFrame = -1;
  }
  const qint64 selectionStart =
      std::max<qint64>(0, std::min(startFrame, endFrame));
  const qint64 selectionEnd = std::max(startFrame, endFrame);
  if (selectionEnd <= selectionStart) {
    return 0;
  }
  const qint64 requestedDelta = std::max(proposedDelta, -selectionStart);
  qint64 bestDelta = requestedDelta;
  qint64 bestEdge = -1;
  const qint64 tolerance = std::max<qint64>(0, toleranceFrames);
  qint64 bestDistance = tolerance + 1;

  for (const AudioClip &clip : m_clips) {
    if (!trackIsInScope(trackIds, clip.trackId)) {
      continue;
    }
    const qint64 clipStart = clip.timelineStartFrame;
    const qint64 clipEnd = clip.timelineEndFrame();
    if (clipEnd > selectionStart && clipStart < selectionEnd) {
      continue;
    }
    for (qint64 edge : {clipStart, clipEnd}) {
      for (qint64 anchor : {selectionStart, selectionEnd}) {
        const qint64 candidate = std::max(edge - anchor, -selectionStart);
        const qint64 distance = std::abs(candidate - requestedDelta);
        if (distance <= tolerance && distance < bestDistance) {
          bestDelta = candidate;
          bestEdge = edge;
          bestDistance = distance;
        }
      }
    }
  }
  if (snappedEdgeFrame) {
    *snappedEdgeFrame = bestEdge;
  }
  return bestDelta;
}

bool TimelineDocument::moveRangeBy(qint64 startFrame, qint64 endFrame,
                                   const QList<quint64> &trackIds,
                                   qint64 frameDelta) {
  const qint64 selectionStart =
      std::max<qint64>(0, std::min(startFrame, endFrame));
  const qint64 selectionEnd = std::max(startFrame, endFrame);
  const qint64 safeDelta = std::max(frameDelta, -selectionStart);
  if (selectionEnd <= selectionStart || safeDelta == 0) {
    return false;
  }

  const QList<AudioClip> fragments =
      copyRange(selectionStart, selectionEnd, trackIds);
  if (fragments.isEmpty()) {
    return false;
  }
  qint64 firstFragmentFrame = std::numeric_limits<qint64>::max();
  for (const AudioClip &clip : m_clips) {
    if (!trackIsInScope(trackIds, clip.trackId) ||
        clip.timelineEndFrame() <= selectionStart ||
        clip.timelineStartFrame >= selectionEnd) {
      continue;
    }
    firstFragmentFrame = std::min(
        firstFragmentFrame, std::max(selectionStart, clip.timelineStartFrame));
  }
  if (firstFragmentFrame == std::numeric_limits<qint64>::max()) {
    return false;
  }

  m_undoStack.beginMacro(QStringLiteral("Move selected audio"));
  const bool removed =
      deleteRange(selectionStart, selectionEnd, false, trackIds);
  const bool inserted =
      removed && pasteClips(fragments, firstFragmentFrame + safeDelta, 0);
  m_undoStack.endMacro();
  return inserted;
}

QList<AudioClip> TimelineDocument::copyRange(qint64 startFrame, qint64 endFrame,
                                             quint64 trackId,
                                             quint64 fallbackClipId) const {
  QList<AudioClip> copied =
      copyRange(startFrame, endFrame, trackScope(trackId), fallbackClipId);
  for (AudioClip &clip : copied) {
    clip.trackId = 0;
  }
  return copied;
}

QList<AudioClip> TimelineDocument::copyRange(qint64 startFrame, qint64 endFrame,
                                             const QList<quint64> &trackIds,
                                             quint64 fallbackClipId) const {
  const qint64 s = std::min(startFrame, endFrame);
  const qint64 e = std::max(startFrame, endFrame);

  QList<AudioClip> copied;
  if (e > s) {
    qint64 earliestStart = -1;
    for (const AudioClip &clip : m_clips) {
      if (!trackIsInScope(trackIds, clip.trackId)) {
        continue;
      }
      const qint64 cStart = clip.timelineStartFrame;
      const qint64 cEnd = clip.timelineEndFrame();
      if (cEnd <= s || cStart >= e) {
        continue;
      }
      const qint64 ovStart = std::max(s, cStart);
      const qint64 ovEnd = std::min(e, cEnd);
      const qint64 cLen = clip.timelineFrameCount();
      if (cLen <= 0 || ovEnd <= ovStart) {
        continue;
      }

      const qint64 localStart = ovStart - cStart;
      const qint64 localEnd = ovEnd - cStart;
      const double fracStart =
          static_cast<double>(localStart) / static_cast<double>(cLen);
      const double fracEnd =
          static_cast<double>(localEnd) / static_cast<double>(cLen);
      const qreal srcFracStart = sourceFractionForOutput(clip, fracStart);
      const qreal srcFracEnd = sourceFractionForOutput(clip, fracEnd);

      AudioClip slice = clip;
      slice.id = 0;
      slice.trackId = clip.trackId;
      slice.timelineStartFrame = ovStart;
      const qint64 srcOff = qRound64(srcFracStart * clip.sourceFrameCount);
      slice.sourceStartFrame = clip.sourceStartFrame + srcOff;
      slice.sourceFrameCount = std::max<qint64>(
          1, qRound64((srcFracEnd - srcFracStart) * clip.sourceFrameCount));
      slice.remapStretchCurve(srcFracStart, srcFracEnd);
      slice.remapGainRegions(fracStart, fracEnd);
      slice.remapRepairRegions(fracStart, fracEnd);
      slice.repairedSamples.reset();
      slice.repairedPeaks.reset();

      slice.fadeInFrames =
          (localStart == 0) ? std::min(clip.fadeInFrames, localEnd) : 0;
      slice.fadeOutFrames = (localEnd == cLen) ? std::min(clip.fadeOutFrames,
                                                          localEnd - localStart)
                                               : 0;
      slice.customFades.clear();
      for (const ClipFadeRegion &reg : clip.customFades) {
        const qint64 fStart = std::max(reg.startFrame, localStart);
        const qint64 fEnd = std::min(reg.endFrame, localEnd);
        if (fEnd > fStart) {
          slice.customFades.append({fStart - localStart, fEnd - localStart,
                                    reg.fadeIn, reg.curve, reg.intensity});
        }
      }

      if (clip.hasStretch() && clip.stretchedSamples &&
          clip.stretchedSamples->size() >= 2) {
        const qint64 totalS =
            static_cast<qint64>(clip.stretchedSamples->size() / 2);
        const qint64 sFrom =
            std::clamp<qint64>(qRound64(fracStart * totalS), 0, totalS - 1);
        const qint64 sTo =
            std::clamp<qint64>(qRound64(fracEnd * totalS), sFrom + 1, totalS);
        auto sub = std::make_shared<std::vector<float>>(
            clip.stretchedSamples->begin() + sFrom * 2,
            clip.stretchedSamples->begin() + sTo * 2);
        auto subPeaks = std::make_shared<PeakPyramid>();
        subPeaks->build(sub->data(), static_cast<qint64>(sub->size() / 2));
        slice.stretchedSamples = std::move(sub);
        slice.stretchedPeaks = std::move(subPeaks);
      }

      clampFades(slice);
      if (earliestStart < 0 || ovStart < earliestStart) {
        earliestStart = ovStart;
      }
      copied.append(slice);
    }

    if (earliestStart > 0) {
      for (AudioClip &c : copied) {
        c.timelineStartFrame -= earliestStart;
      }
    }
    return copied;
  }

  if (fallbackClipId != 0) {
    if (const AudioClip *clip = clipById(fallbackClipId)) {
      AudioClip copy = *clip;
      copy.id = 0;
      copy.trackId = 0;
      copy.timelineStartFrame = 0;
      copied.append(copy);
    }
  }
  return copied;
}

bool TimelineDocument::pasteClips(const QList<AudioClip> &clipboardClips,
                                  qint64 targetStartFrame,
                                  quint64 targetTrackId) {
  if (clipboardClips.isEmpty()) {
    return false;
  }
  ensureDefaultTrack();
  const quint64 destTrack = (targetTrackId != 0 && trackById(targetTrackId))
                                ? targetTrackId
                                : m_tracks.first().id;
  const qint64 baseFrame = std::max<qint64>(0, targetStartFrame);

  Snapshot after{m_tracks, m_clips};
  QHash<quint64, qint64> nextStackOrders;
  for (AudioClip clip : clipboardClips) {
    clip.id = m_nextClipId++;
    clip.trackId = (targetTrackId == 0 && trackById(clip.trackId))
                       ? clip.trackId
                       : destTrack;
    if (!nextStackOrders.contains(clip.trackId)) {
      nextStackOrders.insert(clip.trackId, nextStackOrder(clip.trackId));
    }
    clip.stackOrder = nextStackOrders.value(clip.trackId);
    nextStackOrders[clip.trackId] = clip.stackOrder + 1;
    clip.timelineStartFrame =
        std::max<qint64>(0, baseFrame + clip.timelineStartFrame);
    after.clips.append(clip);
  }
  sortClipsByStart(after.clips);
  pushSnapshot({m_tracks, m_clips}, after, QStringLiteral("Paste audio"));
  return true;
}

bool TimelineDocument::setClipGainDb(quint64 clipId, double gainDb) {
  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx < 0) {
    return false;
  }
  const double clamped =
      std::clamp(gainDb, AudioClip::kMinGainDb, AudioClip::kMaxGainDb);
  if (qFuzzyCompare(m_clips[idx].gainDb + 100.0, clamped + 100.0)) {
    return false;
  }
  Snapshot after{m_tracks, m_clips};
  after.clips[idx].gainDb = clamped;
  after.clips[idx].repairedSamples.reset();
  after.clips[idx].repairedPeaks.reset();
  pushSnapshot({m_tracks, m_clips}, after, QStringLiteral("Amplify clip"));
  return true;
}

bool TimelineDocument::amplifyRange(qint64 startFrame, qint64 endFrame,
                                    double gainDb, quint64 trackId) {
  return amplifyRange(startFrame, endFrame, gainDb, trackScope(trackId));
}

bool TimelineDocument::amplifyRange(qint64 startFrame, qint64 endFrame,
                                    double gainDb,
                                    const QList<quint64> &trackIds) {
  const qint64 s = std::min(startFrame, endFrame);
  const qint64 e = std::max(startFrame, endFrame);
  if (e <= s) {
    return false;
  }
  const double clampedGain =
      std::clamp(gainDb, AudioClip::kMinGainDb, AudioClip::kMaxGainDb);
  if (qFuzzyIsNull(clampedGain)) {
    return false;
  }

  Snapshot after{m_tracks, m_clips};
  bool any = false;
  for (AudioClip &clip : after.clips) {
    if (!trackIsInScope(trackIds, clip.trackId)) {
      continue;
    }
    const qint64 cStart = clip.timelineStartFrame;
    const qint64 cLen = clip.timelineFrameCount();
    const qint64 cEnd = cStart + cLen;
    if (cLen <= 0 || e <= cStart || s >= cEnd) {
      continue;
    }
    const qint64 localStart = std::clamp<qint64>(s - cStart, 0, cLen);
    const qint64 localEnd = std::clamp<qint64>(e - cStart, localStart, cLen);
    if (localEnd <= localStart) {
      continue;
    }

    if (localStart == 0 && localEnd == cLen) {
      const double newGain =
          std::clamp(clip.gainDb + clampedGain, AudioClip::kMinGainDb,
                     AudioClip::kMaxGainDb);
      if (!qFuzzyCompare(newGain + 100.0, clip.gainDb + 100.0)) {
        clip.gainDb = newGain;
        clip.repairedSamples.reset();
        clip.repairedPeaks.reset();
        any = true;
      }
      continue;
    }

    const double startNorm =
        static_cast<double>(localStart) / static_cast<double>(cLen);
    const double endNorm =
        static_cast<double>(localEnd) / static_cast<double>(cLen);
    auto existing =
        std::find_if(clip.gainRegions.begin(), clip.gainRegions.end(),
                     [startNorm, endNorm](const ClipGainRegion &reg) {
                       return qFuzzyCompare(reg.start + 1.0, startNorm + 1.0) &&
                              qFuzzyCompare(reg.end + 1.0, endNorm + 1.0);
                     });
    if (existing != clip.gainRegions.end()) {
      existing->gainDb =
          std::clamp(existing->gainDb + clampedGain, AudioClip::kMinGainDb,
                     AudioClip::kMaxGainDb);
    } else {
      clip.gainRegions.append({startNorm, endNorm, clampedGain});
    }
    clip.repairedSamples.reset();
    clip.repairedPeaks.reset();
    any = true;
  }

  if (!any) {
    return false;
  }
  pushSnapshot({m_tracks, m_clips}, after, QStringLiteral("Amplify selection"));
  return true;
}

bool TimelineDocument::normalizeClip(quint64 clipId, double targetPeakDb) {
  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx < 0) {
    return false;
  }
  const AudioClip &clip = m_clips[idx];
  if (!clip.source || clip.timelineFrameCount() <= 0) {
    return false;
  }

  float maxAbs = 0.0f;
  const bool usesRepaired = clip.repairedSamples && !clip.repairedSamples->empty();
  if (usesRepaired) {
    for (float s : *clip.repairedSamples) {
      maxAbs = std::max(maxAbs, std::abs(s));
    }
  } else if (clip.stretchedSamples && !clip.stretchedSamples->empty()) {
    for (float s : *clip.stretchedSamples) {
      maxAbs = std::max(maxAbs, std::abs(s));
    }
  } else {
    const qint64 start = clip.sourceStartFrame * 2;
    const qint64 end =
        std::min<qint64>(static_cast<qint64>(clip.source->samples.size()),
                         (clip.sourceStartFrame + clip.sourceFrameCount) * 2);
    for (qint64 i = start; i < end; ++i) {
      maxAbs = std::max(maxAbs,
                        std::abs(clip.source->samples[static_cast<size_t>(i)]));
    }
  }
  if (maxAbs < 1e-6f) {
    return false;
  }

  const double targetLinear = std::pow(10.0, targetPeakDb / 20.0);
  const double neededDb =
      20.0 * std::log10(targetLinear / static_cast<double>(maxAbs));
  return setClipGainDb(clipId, usesRepaired ? (clip.gainDb + neededDb) : neededDb);
}

bool TimelineDocument::setClipMuted(quint64 clipId, bool muted) {
  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx < 0 || m_clips[idx].muted == muted) {
    return false;
  }
  Snapshot after{m_tracks, m_clips};
  after.clips[idx].muted = muted;
  pushSnapshot({m_tracks, m_clips}, after,
               muted ? QStringLiteral("Mute clip")
                     : QStringLiteral("Unmute clip"));
  return true;
}

bool TimelineDocument::setClipFades(quint64 clipId, qint64 fadeInFrames,
                                    qint64 fadeOutFrames, FadeCurve fadeInCurve,
                                    FadeCurve fadeOutCurve,
                                    double fadeInIntensity,
                                    double fadeOutIntensity) {
  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx < 0) {
    return false;
  }
  Snapshot after{m_tracks, m_clips};
  AudioClip &edited = after.clips[idx];
  edited.fadeInFrames = std::max<qint64>(0, fadeInFrames);
  edited.fadeOutFrames = std::max<qint64>(0, fadeOutFrames);
  edited.fadeInCurve = fadeInCurve;
  edited.fadeOutCurve = fadeOutCurve;
  edited.fadeInIntensity = std::clamp(fadeInIntensity, 0.0, 1.0);
  edited.fadeOutIntensity = std::clamp(fadeOutIntensity, 0.0, 1.0);
  clampFades(edited);
  if (edited.fadeInFrames == m_clips[idx].fadeInFrames &&
      edited.fadeOutFrames == m_clips[idx].fadeOutFrames &&
      edited.fadeInCurve == m_clips[idx].fadeInCurve &&
      edited.fadeOutCurve == m_clips[idx].fadeOutCurve &&
      std::abs(edited.fadeInIntensity - m_clips[idx].fadeInIntensity) < 1e-4 &&
      std::abs(edited.fadeOutIntensity - m_clips[idx].fadeOutIntensity) <
          1e-4) {
    return false;
  }
  pushSnapshot({m_tracks, m_clips}, after, QStringLiteral("Adjust clip fades"));
  return true;
}

bool TimelineDocument::setCustomFade(quint64 clipId, int index,
                                     qint64 startFrame, qint64 endFrame,
                                     double intensity) {
  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx < 0 || index < 0 || index >= m_clips[idx].customFades.size()) {
    return false;
  }
  Snapshot after{m_tracks, m_clips};
  AudioClip &edited = after.clips[idx];
  ClipFadeRegion &reg = edited.customFades[index];
  reg.startFrame = startFrame;
  reg.endFrame = endFrame;
  reg.intensity = std::clamp(intensity, 0.0, 1.0);
  clampFades(edited);
  if (edited.customFades == m_clips[idx].customFades) {
    return false;
  }
  pushSnapshot({m_tracks, m_clips}, after, QStringLiteral("Adjust clip fade"));
  return true;
}

bool TimelineDocument::applyFadeToRange(qint64 startFrame, qint64 endFrame,
                                        bool fadeIn, FadeCurve curve,
                                        quint64 trackId) {
  return applyFadeToRange(startFrame, endFrame, fadeIn, curve,
                          trackScope(trackId));
}

bool TimelineDocument::applyFadeToRange(qint64 startFrame, qint64 endFrame,
                                        bool fadeIn, FadeCurve curve,
                                        const QList<quint64> &trackIds) {
  const qint64 s = std::min(startFrame, endFrame);
  const qint64 e = std::max(startFrame, endFrame);
  if (e <= s) {
    return false;
  }

  Snapshot after{m_tracks, m_clips};
  bool any = false;

  for (AudioClip &clip : after.clips) {
    if (!trackIsInScope(trackIds, clip.trackId)) {
      continue;
    }
    const qint64 cStart = clip.timelineStartFrame;
    const qint64 cLen = clip.timelineFrameCount();
    const qint64 cEnd = cStart + cLen;
    if (cLen <= 0 || e <= cStart || s >= cEnd) {
      continue;
    }

    const qint64 localStart = std::clamp<qint64>(s - cStart, 0, cLen);
    const qint64 localEnd = std::clamp<qint64>(e - cStart, localStart, cLen);
    if (localEnd <= localStart) {
      continue;
    }

    any = true;
    if (fadeIn && localStart == 0) {
      clip.fadeInFrames = localEnd;
      clip.fadeInCurve = curve;
    } else if (!fadeIn && localEnd == cLen) {
      clip.fadeOutFrames = cLen - localStart;
      clip.fadeOutCurve = curve;
    } else {
      for (int i = clip.customFades.size() - 1; i >= 0; --i) {
        if (clip.customFades.at(i).startFrame == localStart &&
            clip.customFades.at(i).endFrame == localEnd &&
            clip.customFades.at(i).fadeIn == fadeIn) {
          clip.customFades.removeAt(i);
        }
      }
      clip.customFades.append({localStart, localEnd, fadeIn, curve, 1.0});
    }
    clampFades(clip);
  }

  if (!any) {
    return false;
  }
  pushSnapshot({m_tracks, m_clips}, after,
               fadeIn ? QStringLiteral("Fade in selection")
                      : QStringLiteral("Fade out selection"));
  return true;
}

bool TimelineDocument::setClipStretch(quint64 clipId, double tempoRatio,
                                      double pitchSemitones) {
  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx < 0) {
    return false;
  }
  Snapshot after{m_tracks, m_clips};
  AudioClip &edited = after.clips[idx];
  const qint64 oldEnd = edited.timelineEndFrame();
  applyTargetStretchToClip(edited, tempoRatio, pitchSemitones);
  if (std::abs(edited.tempoRatio - m_clips[idx].tempoRatio) < 1e-4 &&
      std::abs(edited.pitchSemitones - m_clips[idx].pitchSemitones) < 1e-4 &&
      edited.stretchCurve == m_clips[idx].stretchCurve) {
    return false;
  }
  clampFades(edited);
  const quint64 trackId = edited.trackId;
  const qint64 editedStart = edited.timelineStartFrame;
  const qint64 newEnd = edited.timelineEndFrame();
  adjustClipsAfterResize(after.clips, trackId, clipId, editedStart, oldEnd,
                         newEnd);
  sortClipsByStart(after.clips);
  pushSnapshot({m_tracks, m_clips}, after,
               QStringLiteral("Change pitch / tempo"));
  return true;
}

bool TimelineDocument::setClipStretchCurve(
    quint64 clipId, const QList<StretchCurveNode> &curve) {
  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx < 0) {
    return false;
  }
  Snapshot after{m_tracks, m_clips};
  AudioClip &edited = after.clips[idx];
  const qint64 oldEnd = edited.timelineEndFrame();
  QList<StretchCurveNode> normalized = normalizeCurve(curve);
  bool allFlat = true;
  for (const StretchCurveNode &n : normalized) {
    if (std::abs(n.tempoRatio - 1.0) > 1e-4 ||
        std::abs(n.pitchSemitones) > 1e-4) {
      allFlat = false;
      break;
    }
  }
  if (allFlat) {
    if (edited.activeCurve == CurveMode::None) {
      edited.stretchCurve.clear();
    } else {
      edited.stretchCurve = std::move(normalized);
    }
    edited.tempoRatio = 1.0;
    edited.pitchSemitones = 0.0;
  } else {
    edited.stretchCurve = std::move(normalized);
    edited.tempoRatio = edited.stretchCurve.last().tempoRatio;
    edited.pitchSemitones = edited.stretchCurve.last().pitchSemitones;
  }
  if (edited.stretchCurve == m_clips[idx].stretchCurve &&
      std::abs(edited.tempoRatio - m_clips[idx].tempoRatio) < 1e-4 &&
      std::abs(edited.pitchSemitones - m_clips[idx].pitchSemitones) < 1e-4) {
    return false;
  }
  edited.stretchedSamples.reset();
  edited.stretchedPeaks.reset();
  edited.repairedSamples.reset();
  edited.repairedPeaks.reset();
  edited.previewMap.reset();
  edited.stretchPending = edited.hasStretch();
  clampFades(edited);
  const quint64 trackId = edited.trackId;
  const qint64 editedStart = edited.timelineStartFrame;
  const qint64 newEnd = edited.timelineEndFrame();
  adjustClipsAfterResize(after.clips, trackId, clipId, editedStart, oldEnd,
                         newEnd);
  sortClipsByStart(after.clips);
  pushSnapshot({m_tracks, m_clips}, after,
               QStringLiteral("Adjust pitch / tempo curve"));
  return true;
}

bool TimelineDocument::stretchRange(qint64 startFrame, qint64 endFrame,
                                    double tempoRatio, double pitchSemitones,
                                    quint64 trackId, quint64 *outPrimaryClipId,
                                    qint64 *outNewStartFrame,
                                    qint64 *outNewEndFrame) {
  const qint64 s = std::max<qint64>(0, std::min(startFrame, endFrame));
  const qint64 e = std::max<qint64>(s, std::max(startFrame, endFrame));
  if (e <= s || m_clips.isEmpty()) {
    return false;
  }

  const double clampedTempo = std::clamp(tempoRatio, kMinTempo, kMaxTempo);
  const double clampedPitch =
      std::clamp(pitchSemitones, kMinPitchSt, kMaxPitchSt);

  bool anyOverlap = false;
  for (const AudioClip &c : m_clips) {
    if (trackId != 0 && c.trackId != trackId) {
      continue;
    }
    if (c.timelineStartFrame < e && c.timelineEndFrame() > s) {
      anyOverlap = true;
      break;
    }
  }
  if (!anyOverlap) {
    return false;
  }

  QList<AudioClip> ordered = m_clips;
  sortClipsByStart(ordered);

  Snapshot after{m_tracks, {}};
  QList<quint64> targetMidIds;
  bool anyChanged = false;

  for (const AudioClip &clip : ordered) {
    if (trackId != 0 && clip.trackId != trackId) {
      after.clips.append(clip);
      continue;
    }

    const qint64 cStart = clip.timelineStartFrame;
    const qint64 cLen = clip.timelineFrameCount();
    const qint64 cEnd = cStart + cLen;

    if (cEnd <= s || cStart >= e || cLen <= 0 || clip.sourceFrameCount <= 0) {
      after.clips.append(clip);
      continue;
    }

    const qint64 ovStart = std::max(s, cStart);
    const qint64 ovEnd = std::min(e, cEnd);

    if (ovStart == cStart && ovEnd == cEnd &&
        std::abs(clip.tempoRatio - clampedTempo) < 1e-4 &&
        std::abs(clip.pitchSemitones - clampedPitch) < 1e-4) {
      after.clips.append(clip);
      targetMidIds.append(clip.id);
      continue;
    }

    const bool splitLeft =
        (ovStart > cStart && cLen >= 2 && clip.sourceFrameCount >= 2);
    const bool splitRight =
        (ovEnd < cEnd && cLen >= 2 && clip.sourceFrameCount >= 2);

    const double leftFrac = splitLeft ? static_cast<double>(ovStart - cStart) /
                                            static_cast<double>(cLen)
                                      : 0.0;
    const double rightFrac = splitRight ? static_cast<double>(ovEnd - cStart) /
                                              static_cast<double>(cLen)
                                        : 1.0;
    const qreal leftSrcFrac =
        splitLeft ? sourceFractionForOutput(clip, leftFrac) : 0.0;
    const qreal rightSrcFrac =
        splitRight ? sourceFractionForOutput(clip, rightFrac) : 1.0;

    const qint64 leftSrcCount =
        splitLeft
            ? std::clamp<qint64>(qRound64(leftSrcFrac * clip.sourceFrameCount),
                                 1, clip.sourceFrameCount - 1)
            : 0;
    qint64 endSrcOffset =
        splitRight
            ? std::clamp<qint64>(qRound64(rightSrcFrac * clip.sourceFrameCount),
                                 leftSrcCount + 1, clip.sourceFrameCount - 1)
            : clip.sourceFrameCount;
    const bool hasRightPart =
        splitRight && endSrcOffset < clip.sourceFrameCount;
    if (!hasRightPart) {
      endSrcOffset = clip.sourceFrameCount;
    }

    if (splitLeft) {
      AudioClip left = clip;
      left.sourceFrameCount = leftSrcCount;
      left.fadeOutFrames = 0;
      left.remapStretchCurve(0.0, leftSrcFrac);
      AudioClip dummyRight = clip;
      splitCustomFades(clip, ovStart - cStart, left, dummyRight);
      left.remapGainRegions(0.0, leftFrac);
      left.remapRepairRegions(0.0, leftFrac);
      left.repairedSamples.reset();
      left.repairedPeaks.reset();
      if (clip.hasStretch() && clip.stretchedSamples &&
          clip.stretchedSamples->size() >= 4) {
        const qint64 totalS =
            static_cast<qint64>(clip.stretchedSamples->size() / 2);
        const qint64 keepS =
            std::clamp<qint64>(qRound64(leftFrac * totalS), 1, totalS);
        auto lSamp = std::make_shared<std::vector<float>>(
            clip.stretchedSamples->begin(),
            clip.stretchedSamples->begin() + keepS * 2);
        auto lPeaks = std::make_shared<PeakPyramid>();
        lPeaks->build(lSamp->data(), keepS);
        left.stretchedSamples = std::move(lSamp);
        left.stretchedPeaks = std::move(lPeaks);
      }
      clampFades(left);
      after.clips.append(left);
    }

    AudioClip mid = clip;
    if (splitLeft) {
      mid.id = m_nextClipId++;
      mid.fadeInFrames = 0;
    }
    if (hasRightPart) {
      mid.fadeOutFrames = 0;
    }
    mid.timelineStartFrame = ovStart;
    mid.sourceStartFrame = clip.sourceStartFrame + leftSrcCount;
    mid.sourceFrameCount = std::max<qint64>(1, endSrcOffset - leftSrcCount);
    mid.customFades.clear();
    mid.remapGainRegions(splitLeft ? leftFrac : 0.0,
                         hasRightPart ? rightFrac : 1.0);
    mid.remapRepairRegions(splitLeft ? leftFrac : 0.0,
                           hasRightPart ? rightFrac : 1.0);
    mid.repairedSamples.reset();
    mid.repairedPeaks.reset();
    const qint64 localOvStart = ovStart - cStart;
    const qint64 localOvEnd = ovEnd - cStart;
    for (const ClipFadeRegion &reg : clip.customFades) {
      const qint64 fStart = std::max(reg.startFrame, localOvStart);
      const qint64 fEnd = std::min(reg.endFrame, localOvEnd);
      if (fEnd > fStart) {
        mid.customFades.append({fStart - localOvStart, fEnd - localOvStart,
                                reg.fadeIn, reg.curve, reg.intensity});
      }
    }
    if (clip.hasStretch() && clip.stretchedSamples &&
        clip.stretchedSamples->size() >= 4) {
      const qint64 totalS =
          static_cast<qint64>(clip.stretchedSamples->size() / 2);
      const qint64 sFrom =
          std::clamp<qint64>(qRound64(leftFrac * totalS), 0, totalS - 1);
      const qint64 sTo =
          std::clamp<qint64>(qRound64(rightFrac * totalS), sFrom + 1, totalS);
      auto mSamp = std::make_shared<std::vector<float>>(
          clip.stretchedSamples->begin() + sFrom * 2,
          clip.stretchedSamples->begin() + sTo * 2);
      auto mPeaks = std::make_shared<PeakPyramid>();
      mPeaks->build(mSamp->data(), static_cast<qint64>(mSamp->size() / 2));
      mid.stretchedSamples = std::move(mSamp);
      mid.stretchedPeaks = std::move(mPeaks);
    }
    clampFades(mid);
    after.clips.append(mid);
    targetMidIds.append(mid.id);
    anyChanged = true;

    if (hasRightPart) {
      AudioClip right = clip;
      right.id = m_nextClipId++;
      right.timelineStartFrame = ovEnd;
      right.sourceStartFrame = clip.sourceStartFrame + endSrcOffset;
      right.sourceFrameCount = clip.sourceFrameCount - endSrcOffset;
      right.fadeInFrames = 0;
      right.remapStretchCurve(rightSrcFrac, 1.0);
      AudioClip dummyLeft = clip;
      splitCustomFades(clip, ovEnd - cStart, dummyLeft, right);
      right.remapGainRegions(rightFrac, 1.0);
      right.remapRepairRegions(rightFrac, 1.0);
      right.repairedSamples.reset();
      right.repairedPeaks.reset();
      if (clip.hasStretch() && clip.stretchedSamples &&
          clip.stretchedSamples->size() >= 4) {
        const qint64 totalS =
            static_cast<qint64>(clip.stretchedSamples->size() / 2);
        const qint64 keepFrom =
            std::clamp<qint64>(qRound64(rightFrac * totalS), 0, totalS - 1);
        auto rSamp = std::make_shared<std::vector<float>>(
            clip.stretchedSamples->begin() + keepFrom * 2,
            clip.stretchedSamples->end());
        auto rPeaks = std::make_shared<PeakPyramid>();
        rPeaks->build(rSamp->data(), static_cast<qint64>(rSamp->size() / 2));
        right.stretchedSamples = std::move(rSamp);
        right.stretchedPeaks = std::move(rPeaks);
      }
      clampFades(right);
      after.clips.append(right);
    }
  }

  if (!anyChanged) {
    return false;
  }

  quint64 primaryId = 0;
  qint64 primaryStart = 0;
  qint64 primaryEnd = 0;
  for (quint64 midId : targetMidIds) {
    const qint64 midIdx = findClipIndex(after.clips, midId);
    if (midIdx < 0) {
      continue;
    }
    AudioClip &mid = after.clips[midIdx];
    const qint64 oldEnd = mid.timelineEndFrame();
    applyTargetStretchToClip(mid, clampedTempo, clampedPitch);
    clampFades(mid);
    const quint64 tId = mid.trackId;
    const qint64 midStart = mid.timelineStartFrame;
    const qint64 newEnd = mid.timelineEndFrame();
    if (primaryId == 0) {
      primaryId = midId;
      primaryStart = midStart;
      primaryEnd = newEnd;
    }
    adjustClipsAfterResize(after.clips, tId, midId, midStart, oldEnd, newEnd);
  }

  sortClipsByStart(after.clips);
  pushSnapshot({m_tracks, m_clips}, after,
               QStringLiteral("Change pitch / tempo"));
  if (outPrimaryClipId) {
    *outPrimaryClipId = primaryId;
  }
  if (outNewStartFrame) {
    *outNewStartFrame = primaryStart;
  }
  if (outNewEndFrame) {
    *outNewEndFrame = primaryEnd;
  }
  return true;
}

bool TimelineDocument::resetClipEffects(quint64 clipId) {
  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx < 0) {
    return false;
  }
  Snapshot after{m_tracks, m_clips};
  AudioClip &edited = after.clips[idx];
  edited.gainDb = 0.0;
  edited.muted = false;
  edited.fadeInFrames = 0;
  edited.fadeOutFrames = 0;
  edited.fadeInIntensity = 1.0;
  edited.fadeOutIntensity = 1.0;
  edited.customFades.clear();
  edited.gainRegions.clear();
  edited.repairRegions.clear();
  edited.repairedSamples.reset();
  edited.repairedPeaks.reset();
  const qint64 oldEnd = edited.timelineEndFrame();
  edited.tempoRatio = 1.0;
  edited.pitchSemitones = 0.0;
  edited.activeCurve = CurveMode::None;
  edited.stretchCurve.clear();
  edited.stretchedSamples.reset();
  edited.stretchedPeaks.reset();
  edited.previewMap.reset();
  edited.stretchPending = false;
  const quint64 trackId = edited.trackId;
  const qint64 startFrame = edited.timelineStartFrame;
  const qint64 newEnd = edited.timelineEndFrame();
  adjustClipsAfterResize(after.clips, trackId, clipId, startFrame, oldEnd,
                         newEnd);
  sortClipsByStart(after.clips);
  pushSnapshot({m_tracks, m_clips}, after,
               QStringLiteral("Reset clip effects"));
  return true;
}

bool TimelineDocument::crossjoinClips(quint64 leftClipId, quint64 rightClipId,
                                      qint64 overlapFrames) {
  if (leftClipId == rightClipId) {
    return false;
  }
  const qint64 leftIdx = findClipIndex(m_clips, leftClipId);
  const qint64 rightIdx = findClipIndex(m_clips, rightClipId);
  if (leftIdx < 0 || rightIdx < 0) {
    return false;
  }

  Snapshot after{m_tracks, m_clips};
  AudioClip &left = after.clips[leftIdx];
  AudioClip &right = after.clips[rightIdx];

  const qint64 maxOverlap =
      std::min(left.timelineFrameCount(), right.timelineFrameCount());
  const qint64 overlap =
      std::clamp<qint64>(overlapFrames, 1, std::max<qint64>(1, maxOverlap));

  const qint64 previousRightStart = right.timelineStartFrame;
  const qint64 newRightStart =
      std::max<qint64>(0, left.timelineEndFrame() - overlap);
  const qint64 delta = newRightStart - previousRightStart;

  right.timelineStartFrame = newRightStart;
  left.fadeOutFrames = overlap;
  left.fadeOutCurve = FadeCurve::EqualPower;
  right.fadeInFrames = overlap;
  right.fadeInCurve = FadeCurve::EqualPower;

  for (AudioClip &other : after.clips) {
    if (other.id != leftClipId && other.id != rightClipId &&
        other.trackId == right.trackId &&
        other.timelineStartFrame >= previousRightStart) {
      other.timelineStartFrame =
          std::max<qint64>(0, other.timelineStartFrame + delta);
    }
  }

  sortClipsByStart(after.clips);
  pushSnapshot({m_tracks, m_clips}, after, QStringLiteral("Crossjoin clips"));
  return true;
}

bool TimelineDocument::crossjoinWithNeighbor(quint64 clipId,
                                             qint64 overlapFrames) {
  const AudioClip *target = clipById(clipId);
  if (!target || m_clips.size() < 2) {
    return false;
  }

  QList<const AudioClip *> sameTrack;
  for (const AudioClip &c : m_clips) {
    if (c.trackId == target->trackId) {
      sameTrack.append(&c);
    }
  }
  if (sameTrack.size() >= 2) {
    for (int i = 0; i < sameTrack.size(); ++i) {
      if (sameTrack.at(i)->id == clipId) {
        if (i > 0) {
          return crossjoinClips(sameTrack.at(i - 1)->id, clipId, overlapFrames);
        }
        return crossjoinClips(clipId, sameTrack.at(1)->id, overlapFrames);
      }
    }
  }

  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx > 0) {
    return crossjoinClips(m_clips[idx - 1].id, m_clips[idx].id, overlapFrames);
  }
  return crossjoinClips(m_clips[0].id, m_clips[1].id, overlapFrames);
}

TimelineDocument::Snapshot TimelineDocument::mixSnapshot() const {
  QMutexLocker locker(&m_mixMutex);
  return m_mixSnapshot;
}

void TimelineDocument::mixBlock(qint64 startFrame, qint64 frameCount,
                                float *outInterleavedStereo,
                                bool *clipped) const {
  const int sr = m_sampleRate;
  mixBlockWithTrackProcessor(
      startFrame, frameCount,
      [sr](const AudioTrack &track, float *trackStereo, qint64 frames) {
        if (!track.effects.equalizerIsFlat()) {
          TrackEqFilter filter;
          filter.configure(track.effects, sr);
          filter.processBlock(trackStereo, frames);
        }
      },
      outInterleavedStereo, clipped);
}

void TimelineDocument::mixBlockWithTrackProcessor(
    qint64 startFrame, qint64 frameCount,
    const std::function<void(const AudioTrack &track, float *trackStereo,
                             qint64 frames)> &trackProcessor,
    float *outInterleavedStereo, bool *clipped) const {
  if (!outInterleavedStereo || frameCount <= 0) {
    return;
  }
  const size_t sampleCount =
      static_cast<size_t>(frameCount) * AudioSource::kChannels;
  std::memset(outInterleavedStereo, 0, sampleCount * sizeof(float));

  const Snapshot snapshot = mixSnapshot();
  if (snapshot.tracks.isEmpty()) {
    return;
  }
  const quint64 orphanTrackId = snapshot.tracks.first().id;
  std::vector<float> trackBuf(sampleCount, 0.0f);

  for (const AudioTrack &track : snapshot.tracks) {
    if (track.muted) {
      continue;
    }
    bool trackHasAudio = false;
    std::memset(trackBuf.data(), 0, sampleCount * sizeof(float));
    for (const AudioClip &clip : snapshot.clips) {
      const bool matchesTrack =
          clip.trackId == track.id ||
          (clip.trackId == 0 && track.id == orphanTrackId);
      if (!matchesTrack || clip.muted || !clip.source) {
        continue;
      }
      const qint64 clipLen = clip.timelineFrameCount();
      const qint64 clipEnd = clip.timelineStartFrame + clipLen;
      if (clipLen <= 0 || clipEnd <= startFrame ||
          clip.timelineStartFrame >= startFrame + frameCount) {
        continue;
      }
      mixSingleClip(clip, startFrame, frameCount, trackBuf.data());
      trackHasAudio = true;
    }
    if (!trackHasAudio) {
      continue;
    }
    if (trackProcessor) {
      trackProcessor(track, trackBuf.data(), frameCount);
    }
    for (size_t i = 0; i < sampleCount; ++i) {
      outInterleavedStereo[i] += trackBuf[i];
    }
  }

  if (clipped) {
    bool hitClip = false;
    for (size_t i = 0; i < sampleCount; ++i) {
      if (std::abs(outInterleavedStereo[i]) > 1.0f) {
        hitClip = true;
        break;
      }
    }
    *clipped = hitClip;
  }
}

void TimelineDocument::pushSnapshot(const Snapshot &before,
                                    const Snapshot &after,
                                    const QString &text) {
  const QPointer<TimelineDocument> guard(this);
  m_undoStack.push(new TimelineCommand(
      before, after,
      [guard](const TimelineState &state) {
        if (guard) {
          guard->applySnapshot(state);
        }
      },
      [guard, text](TimelineHistoryEventKind kind) {
        if (guard) {
          emit guard->historyEvent(kind, text);
        }
      },
      text));
  qCDebug(lcAudioEditor) << "command" << text << "undo index"
                         << m_undoStack.index();
}

void TimelineDocument::applySnapshot(const Snapshot &snapshot) {
  m_tracks = snapshot.tracks;
  ensureDefaultTrack();
  m_clips = snapshot.clips;
  QSet<quint64> liveClipIds;
  QList<quint64> clipsToStretch;
  QList<quint64> clipsToRepair;
  for (AudioClip &clip : m_clips) {
    liveClipIds.insert(clip.id);
    if (clip.trackId == 0 || !trackById(clip.trackId)) {
      clip.trackId = m_tracks.first().id;
    }
    if (clip.activeCurve != CurveMode::None && clip.stretchCurve.size() < 2) {
      clip.ensurePredefinedNodes();
    }
    if (clip.hasStretch() && !clip.stretchedSamples) {
      clip.stretchPending = true;
      clip.ensurePreviewMap();
      clipsToStretch.append(clip.id);
    } else {
      clip.stretchPending = false;
      if (auto oldCancel = m_stretchCancels.take(clip.id)) {
        oldCancel->store(true);
      }
    }
    if (!clip.repairRegions.isEmpty() && !clip.repairedSamples &&
        !clip.stretchPending && clip.source) {
      clip.repairPending = true;
      clipsToRepair.append(clip.id);
    } else {
      clip.repairPending = false;
      if (clip.repairRegions.isEmpty()) {
        clip.repairedSamples.reset();
        clip.repairedPeaks.reset();
      }
      if (auto oldCancel = m_repairCancels.take(clip.id)) {
        oldCancel->store(true);
      }
    }
  }
  for (auto it = m_stretchCancels.begin(); it != m_stretchCancels.end();) {
    if (!liveClipIds.contains(it.key())) {
      if (it.value()) {
        it.value()->store(true);
      }
      m_stretchGenerations.remove(it.key());
      it = m_stretchCancels.erase(it);
    } else {
      ++it;
    }
  }
  for (auto it = m_repairCancels.begin(); it != m_repairCancels.end();) {
    if (!liveClipIds.contains(it.key())) {
      if (it.value()) {
        it.value()->store(true);
      }
      m_repairGenerations.remove(it.key());
      it = m_repairCancels.erase(it);
    } else {
      ++it;
    }
  }
  syncMixSnapshot();
  emit timelineChanged();
  for (quint64 id : clipsToStretch) {
    scheduleStretchForClip(id);
  }
  for (quint64 id : clipsToRepair) {
    scheduleRepairForClip(id);
  }
}

void TimelineDocument::syncMixSnapshot() {
  QMutexLocker locker(&m_mixMutex);
  m_mixSnapshot = Snapshot{m_tracks, m_clips};
}

void TimelineDocument::scheduleStretchForClip(quint64 clipId) {
  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx < 0) {
    return;
  }
  const AudioClip &clip = m_clips[idx];
  if (!clip.source || !clip.hasStretch()) {
    return;
  }

  if (auto oldCancel = m_stretchCancels.take(clipId)) {
    oldCancel->store(true);
  }
  auto cancel = std::make_shared<std::atomic_bool>(false);
  m_stretchCancels.insert(clipId, cancel);
  const quint64 gen = ++m_nextStretchGen;
  m_stretchGenerations.insert(clipId, gen);

  const std::shared_ptr<const AudioSource> source = clip.source;
  const qint64 maxFrames = source->totalFrames();
  const qint64 srcStart =
      std::clamp<qint64>(clip.sourceStartFrame, 0, maxFrames);
  const qint64 srcCount =
      std::clamp<qint64>(clip.sourceFrameCount, 0, maxFrames - srcStart);
  if (srcCount <= 0) {
    return;
  }
  const int sampleRate = source->sampleRate;
  const double tempo = clip.tempoRatio;
  const double pitch = clip.pitchSemitones;
  const QList<StretchCurveNode> curve = clip.stretchCurve;

  if (m_activeStretchJobs == 0) {
    emit stretchActivityChanged(true);
  }
  ++m_activeStretchJobs;

  auto *watcher = new QFutureWatcher<StretchResult>(this);
  QPointer<TimelineDocument> self(this);
  connect(watcher, &QFutureWatcher<StretchResult>::finished, this,
          [self, watcher, clipId, gen, tempo, pitch, curve]() {
            const StretchResult result = watcher->result();
            watcher->deleteLater();
            if (!self) {
              return;
            }
            self->m_activeStretchJobs =
                std::max(0, self->m_activeStretchJobs - 1);
            if (self->m_activeStretchJobs == 0) {
              emit self->stretchActivityChanged(false);
            }
            if (self->m_stretchGenerations.value(clipId) != gen ||
                result.cancelled) {
              return;
            }
            self->m_stretchCancels.remove(clipId);
            const qint64 currentIdx = findClipIndex(self->m_clips, clipId);
            if (currentIdx < 0) {
              return;
            }
            AudioClip &target = self->m_clips[currentIdx];
            if (std::abs(target.tempoRatio - tempo) > 1e-4 ||
                std::abs(target.pitchSemitones - pitch) > 1e-4 ||
                target.stretchCurve != curve) {
              return;
            }
            const qint64 prevEnd = target.timelineEndFrame();
            target.stretchedSamples = result.samples;
            target.stretchedPeaks = result.peaks;
            target.stretchPending = false;
            const bool needsRepair = !target.repairRegions.isEmpty();
            if (needsRepair) {
              target.repairedSamples.reset();
              target.repairedPeaks.reset();
              target.repairPending = true;
            }
            clampFades(target);
            const quint64 trackId = target.trackId;
            const qint64 startFrame = target.timelineStartFrame;
            const qint64 actualEnd = target.timelineEndFrame();
            adjustClipsAfterResize(self->m_clips, trackId, clipId, startFrame,
                                   prevEnd, actualEnd);
            sortClipsByStart(self->m_clips);
            self->syncMixSnapshot();
            emit self->clipStretchFinished(clipId);
            emit self->timelineChanged();
            if (needsRepair) {
              self->scheduleRepairForClip(clipId);
            }
          });

  watcher->setFuture(QtConcurrent::run([source, srcStart, srcCount, sampleRate,
                                        tempo, pitch, curve, cancel]() {
    if (curve.size() >= 2) {
      return AudioStretcher::stretchCurve(source->samples.data(), srcStart,
                                          srcCount, sampleRate, curve,
                                          cancel.get());
    }
    return AudioStretcher::stretch(source->samples.data(), srcStart, srcCount,
                                   sampleRate, tempo, pitch, cancel.get());
  }));
}

void TimelineDocument::cancelAllStretches() {
  for (const auto &cancel : std::as_const(m_stretchCancels)) {
    if (cancel) {
      cancel->store(true);
    }
  }
  m_stretchCancels.clear();
  m_stretchGenerations.clear();
}

void TimelineDocument::scheduleRepairForClip(quint64 clipId) {
  const qint64 idx = findClipIndex(m_clips, clipId);
  if (idx < 0) {
    return;
  }
  const AudioClip &clip = m_clips[idx];
  if (!clip.source || clip.repairRegions.isEmpty()) {
    return;
  }

  if (auto oldCancel = m_repairCancels.take(clipId)) {
    oldCancel->store(true);
  }
  auto cancel = std::make_shared<std::atomic_bool>(false);
  m_repairCancels.insert(clipId, cancel);
  const quint64 gen = ++m_nextRepairGen;
  m_repairGenerations.insert(clipId, gen);

  AudioClip snapshotClip = clip;
  snapshotClip.repairedSamples.reset();
  snapshotClip.repairedPeaks.reset();

  if (m_activeRepairJobs == 0) {
    emit repairActivityChanged(true);
  }
  ++m_activeRepairJobs;

  struct RepairOutput {
    bool ok = false;
    std::shared_ptr<const std::vector<float>> samples;
    std::shared_ptr<const PeakPyramid> peaks;
  };

  auto *watcher = new QFutureWatcher<RepairOutput>(this);
  QPointer<TimelineDocument> self(this);
  connect(watcher, &QFutureWatcher<RepairOutput>::finished, this,
          [self, watcher, clipId, gen, snapshotClip]() {
            const RepairOutput out = watcher->result();
            watcher->deleteLater();
            if (!self) {
              return;
            }
            self->m_activeRepairJobs =
                std::max(0, self->m_activeRepairJobs - 1);
            if (self->m_activeRepairJobs == 0) {
              emit self->repairActivityChanged(false);
            }
            if (self->m_repairGenerations.value(clipId) != gen || !out.ok) {
              if (const qint64 currentIdx = findClipIndex(self->m_clips, clipId);
                  currentIdx >= 0 && self->m_repairGenerations.value(clipId) == gen) {
                self->m_clips[currentIdx].repairPending = false;
                self->syncMixSnapshot();
                emit self->timelineChanged();
              }
              return;
            }
            self->m_repairCancels.remove(clipId);
            const qint64 currentIdx = findClipIndex(self->m_clips, clipId);
            if (currentIdx < 0) {
              return;
            }
            AudioClip &target = self->m_clips[currentIdx];
            if (target.repairRegions != snapshotClip.repairRegions ||
                !qFuzzyCompare(target.gainDb + 100.0, snapshotClip.gainDb + 100.0) ||
                target.gainRegions != snapshotClip.gainRegions) {
              return;
            }
            target.repairedSamples = out.samples;
            target.repairedPeaks = out.peaks;
            target.repairPending = false;
            self->syncMixSnapshot();
            emit self->clipRepairFinished(clipId);
            emit self->timelineChanged();
          });

  watcher->setFuture(QtConcurrent::run([snapshotClip, cancel]() mutable {
    RepairOutput out;
    out.ok = AudioRepair::rebuildClipBuffer(snapshotClip, cancel.get());
    if (out.ok) {
      out.samples = std::move(snapshotClip.repairedSamples);
      out.peaks = std::move(snapshotClip.repairedPeaks);
    }
    return out;
  }));
}

void TimelineDocument::cancelAllRepairs() {
  for (const auto &cancel : std::as_const(m_repairCancels)) {
    if (cancel) {
      cancel->store(true);
    }
  }
  m_repairCancels.clear();
  m_repairGenerations.clear();
}

qint64 TimelineDocument::findClipIndex(const QList<AudioClip> &clips,
                                       quint64 clipId) {
  for (qint64 i = 0; i < clips.size(); ++i) {
    if (clips[i].id == clipId) {
      return i;
    }
  }
  return -1;
}

qint64 TimelineDocument::findTrackIndex(const QList<AudioTrack> &tracks,
                                        quint64 trackId) {
  for (qint64 i = 0; i < tracks.size(); ++i) {
    if (tracks[i].id == trackId) {
      return i;
    }
  }
  return -1;
}

void TimelineDocument::sortClipsByStart(QList<AudioClip> &clips) {
  std::stable_sort(clips.begin(), clips.end(),
                   [](const AudioClip &a, const AudioClip &b) {
                     if (a.timelineStartFrame != b.timelineStartFrame) {
                       return a.timelineStartFrame < b.timelineStartFrame;
                     }
                     return a.id < b.id;
                   });
}
