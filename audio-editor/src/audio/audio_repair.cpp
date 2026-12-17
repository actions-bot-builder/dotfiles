#include "audio_repair.h"

#include "track_eq_filter.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace AudioRepair {

namespace {

void buildFrameGainTable(const AudioClip &clip, qint64 clipLen,
                         std::vector<float> *outGain) {
  outGain->clear();
  if (clipLen <= 0 || clip.gainRegions.isEmpty()) {
    return;
  }
  std::vector<double> regionDb(static_cast<size_t>(clipLen), 0.0);
  std::vector<uint8_t> hasRegion(static_cast<size_t>(clipLen), 0);
  for (const ClipGainRegion &reg : clip.gainRegions) {
    qint64 s = std::clamp<qint64>(
        static_cast<qint64>(std::floor(reg.start * static_cast<double>(clipLen))), 0,
        clipLen);
    while (s < clipLen && static_cast<double>(s) / static_cast<double>(clipLen) < reg.start) {
      ++s;
    }
    qint64 e = std::clamp<qint64>(
        static_cast<qint64>(std::ceil(reg.end * static_cast<double>(clipLen))), s,
        clipLen);
    while (e > s && static_cast<double>(e - 1) / static_cast<double>(clipLen) >= reg.end) {
      --e;
    }
    for (qint64 f = s; f < e; ++f) {
      const size_t idx = static_cast<size_t>(f);
      regionDb[idx] += reg.gainDb;
      hasRegion[idx] = 1;
    }
  }

  const double baseGain = clip.linearGain();
  const float baseFloat = static_cast<float>(baseGain);
  outGain->resize(static_cast<size_t>(clipLen), baseFloat);
  double lastDb = 0.0;
  float lastFactor = baseFloat;
  bool hasLast = false;
  for (qint64 f = 0; f < clipLen; ++f) {
    const size_t idx = static_cast<size_t>(f);
    if (!hasRegion[idx]) {
      continue;
    }
    const double clampedDb =
        std::clamp(regionDb[idx], AudioClip::kMinGainDb, AudioClip::kMaxGainDb);
    if (!hasLast || !qFuzzyCompare(clampedDb + 100.0, lastDb + 100.0)) {
      lastDb = clampedDb;
      lastFactor = static_cast<float>(baseGain * std::pow(10.0, clampedDb / 20.0));
      hasLast = true;
    }
    (*outGain)[idx] = lastFactor;
  }
}

bool buildPreRepairBuffer(const AudioClip &clip, std::vector<float> *outPcm,
                          qint64 *outClipLen, const std::atomic_bool *cancel = nullptr) {
  const qint64 clipLen = clip.timelineFrameCount();
  if (outClipLen) {
    *outClipLen = clipLen;
  }
  if (!outPcm || clipLen <= 0 || !clip.source || (cancel && cancel->load())) {
    if (outPcm) {
      outPcm->clear();
    }
    return false;
  }

  const float *basePcm = nullptr;
  qint64 pcmOffset = 0;
  qint64 pcmTotal = 0;
  if (clip.stretchedSamples && !clip.stretchedSamples->empty()) {
    basePcm = clip.stretchedSamples->data();
    pcmOffset = 0;
    pcmTotal = static_cast<qint64>(clip.stretchedSamples->size() / 2);
  } else {
    basePcm = clip.source->samples.data();
    pcmOffset = clip.sourceStartFrame;
    pcmTotal = clip.source->totalFrames();
  }
  if (!basePcm || pcmTotal <= 0) {
    outPcm->clear();
    return false;
  }

  std::vector<float> frameGain;
  buildFrameGainTable(clip, clipLen, &frameGain);
  const float baseFloat = static_cast<float>(clip.linearGain());

  outPcm->resize(static_cast<size_t>(clipLen) * AudioSource::kChannels);
  for (qint64 f = 0; f < clipLen; ++f) {
    if ((f & 16383) == 0 && cancel && cancel->load()) {
      outPcm->clear();
      return false;
    }
    const qint64 srcFrame = pcmOffset + f;
    if (srcFrame < 0 || srcFrame >= pcmTotal) {
      (*outPcm)[static_cast<size_t>(f * 2)] = 0.0f;
      (*outPcm)[static_cast<size_t>(f * 2 + 1)] = 0.0f;
      continue;
    }
    const float g = frameGain.empty() ? baseFloat : frameGain[static_cast<size_t>(f)];
    (*outPcm)[static_cast<size_t>(f * 2)] =
        basePcm[static_cast<size_t>(srcFrame * 2)] * g;
    (*outPcm)[static_cast<size_t>(f * 2 + 1)] =
        basePcm[static_cast<size_t>(srcFrame * 2 + 1)] * g;
  }
  return true;
}

struct FlatRun {
  qint64 start = 0;
  qint64 end = 0; // inclusive
};

QList<FlatRun> findFlatTopRuns(const float *channelData, qint64 totalFrames,
                               qint64 rStart, qint64 rEnd,
                               double sensitivity, int sampleRate) {
  QList<FlatRun> runs;
  if (!channelData || rEnd - rStart < 5 || totalFrames < 5) {
    return runs;
  }
  const double s = std::clamp(sensitivity, 0.0, 1.0);
  const float flatEps = 2e-6f + 2e-5f * static_cast<float>(s);
  const int minRun = (s >= 0.85) ? 2 : 3;
  const float minAmp = 0.55f * (1.0f - 0.6f * static_cast<float>(s));
  const qint64 maxRun = std::max<qint64>(8, sampleRate / 80);
  const float slopeMin = 0.004f * (1.1f - 0.7f * static_cast<float>(s));

  const qint64 scanStart = std::max<qint64>(2, rStart);
  const qint64 scanEnd = std::min<qint64>(totalFrames - 2, rEnd);
  qint64 i = scanStart;
  while (i < scanEnd) {
    const float anchor = channelData[i];
    if (std::abs(anchor) < minAmp) {
      ++i;
      continue;
    }
    qint64 j = i + 1;
    while (j < scanEnd &&
           std::abs(channelData[j] - anchor) <= flatEps &&
           (j - i + 1) <= maxRun) {
      ++j;
    }
    const qint64 runEnd = j - 1;
    const qint64 runLen = runEnd - i + 1;
    if (runLen >= minRun && i >= 2 && runEnd + 2 < totalFrames) {
      const float y0 = channelData[i - 1];
      const float y1 = channelData[runEnd + 1];
      const float m0 = y0 - channelData[i - 2];
      const float m1 = channelData[runEnd + 2] - y1;
      const bool positivePeak = (anchor > 0.0f && m0 > slopeMin && m1 < -slopeMin);
      const bool negativePeak = (anchor < 0.0f && m0 < -slopeMin && m1 > slopeMin);
      if (positivePeak || negativePeak) {
        runs.append({i, runEnd});
        i = runEnd + 1;
        continue;
      }
    }
    i = std::max(i + 1, j);
  }
  return runs;
}

void declipChannelRange(float *channelData, qint64 totalFrames, qint64 rStart,
                        qint64 rEnd, double sensitivity, int sampleRate) {
  const QList<FlatRun> runs =
      findFlatTopRuns(channelData, totalFrames, rStart, rEnd, sensitivity,
                      sampleRate);
  for (const FlatRun &run : runs) {
    const qint64 i0 = run.start - 1;
    const qint64 i1 = run.end + 1;
    const double y0 = static_cast<double>(channelData[i0]);
    const double y1 = static_cast<double>(channelData[i1]);
    const double m0 = y0 - static_cast<double>(channelData[i0 - 1]);
    const double m1 = static_cast<double>(channelData[i1 + 1]) - y1;
    const double span = static_cast<double>(i1 - i0);
    const double maxAbs = 2.5 * std::max(std::abs(y0), std::abs(y1));
    for (qint64 n = run.start; n <= run.end; ++n) {
      const double t = static_cast<double>(n - i0) / span;
      const double t2 = t * t;
      const double t3 = t2 * t;
      const double h00 = 2.0 * t3 - 3.0 * t2 + 1.0;
      const double h10 = t3 - 2.0 * t2 + t;
      const double h01 = -2.0 * t3 + 3.0 * t2;
      const double h11 = t3 - t2;
      const double val = h00 * y0 + h10 * (m0 * span) + h01 * y1 + h11 * (m1 * span);
      channelData[n] = static_cast<float>(std::clamp(val, -maxAbs, maxAbs));
    }
  }
}

QList<FlatRun> findClickRuns(const float *channelData, qint64 totalFrames,
                             qint64 rStart, qint64 rEnd, double sensitivity) {
  QList<FlatRun> glitches;
  if (!channelData || rEnd - rStart < 8 || totalFrames < 8) {
    return glitches;
  }
  const double s = std::clamp(sensitivity, 0.0, 1.0);
  const float thresholdFactor = 12.0f - 7.0f * static_cast<float>(s);
  constexpr qint64 kBlock = 256;
  constexpr qint64 kMaxGlitchLen = 8;

  const qint64 scanStart = std::max<qint64>(2, rStart);
  const qint64 scanEnd = std::min<qint64>(totalFrames - 2, rEnd);
  if (scanEnd <= scanStart) {
    return glitches;
  }

  const qint64 spanLen = scanEnd - scanStart;
  std::vector<float> residual(static_cast<size_t>(spanLen));
  for (qint64 n = scanStart; n < scanEnd; ++n) {
    const float pred = 0.5f * (channelData[n - 1] + channelData[n + 1]);
    residual[static_cast<size_t>(n - scanStart)] = std::abs(channelData[n] - pred);
  }

  std::vector<float> scratch;
  scratch.resize(kBlock);
  std::vector<uint8_t> flagged(static_cast<size_t>(spanLen), 0);

  for (qint64 off = 0; off < spanLen; off += kBlock) {
    const qint64 count = std::min<qint64>(kBlock, spanLen - off);
    std::copy_n(residual.begin() + off, count, scratch.begin());
    const size_t mid = static_cast<size_t>(count / 2);
    std::nth_element(scratch.begin(), scratch.begin() + mid,
                     scratch.begin() + static_cast<ptrdiff_t>(count));
    const float median = scratch[mid];
    const float limit = std::max(median * thresholdFactor,
                                 0.05f * (1.2f - 0.7f * static_cast<float>(s)));
    for (qint64 k = 0; k < count; ++k) {
      if (residual[static_cast<size_t>(off + k)] > limit) {
        flagged[static_cast<size_t>(off + k)] = 1;
      }
    }
  }

  qint64 i = 0;
  const qint64 total = scanEnd - scanStart;
  while (i < total) {
    if (!flagged[static_cast<size_t>(i)]) {
      ++i;
      continue;
    }
    qint64 j = i + 1;
    while (j < total && (flagged[static_cast<size_t>(j)] ||
                         (j + 1 < total && flagged[static_cast<size_t>(j + 1)] && (j - i) < 4))) {
      ++j;
    }
    const qint64 len = j - i;
    if (len <= kMaxGlitchLen) {
      glitches.append({scanStart + i, scanStart + j - 1});
    }
    i = j;
  }
  return glitches;
}

void declickChannelRange(float *channelData, qint64 totalFrames, qint64 rStart,
                         qint64 rEnd, double sensitivity) {
  const QList<FlatRun> glitches =
      findClickRuns(channelData, totalFrames, rStart, rEnd, sensitivity);
  for (const FlatRun &g : glitches) {
    if (g.start < 2 || g.end + 2 >= totalFrames) {
      continue;
    }
    const qint64 i0 = g.start - 1;
    const qint64 i1 = g.end + 1;
    const double y0 = static_cast<double>(channelData[i0]);
    const double y1 = static_cast<double>(channelData[i1]);
    const double m0 = y0 - static_cast<double>(channelData[i0 - 1]);
    const double m1 = static_cast<double>(channelData[i1 + 1]) - y1;
    const double span = static_cast<double>(i1 - i0);
    const double bound = std::max(std::abs(y0), std::abs(y1)) * 1.5 + 0.05;
    for (qint64 n = g.start; n <= g.end; ++n) {
      const double t = static_cast<double>(n - i0) / span;
      const double t2 = t * t;
      const double t3 = t2 * t;
      const double h00 = 2.0 * t3 - 3.0 * t2 + 1.0;
      const double h10 = t3 - 2.0 * t2 + t;
      const double h01 = -2.0 * t3 + 3.0 * t2;
      const double h11 = t3 - t2;
      const double val = h00 * y0 + h10 * (m0 * span) + h01 * y1 + h11 * (m1 * span);
      channelData[n] = static_cast<float>(std::clamp(val, -bound, bound));
    }
  }
}

int countHarshBlocks(const float *channelData, qint64 rStart, qint64 rEnd,
                     double strength) {
  if (!channelData || strength <= 0.01 || rEnd - rStart < 16) {
    return 0;
  }
  const double alpha = std::clamp(strength, 0.0, 1.0);
  const double thresholdRatio = 0.95 - 0.45 * alpha;
  constexpr qint64 kBlock = 128;
  int harshCount = 0;
  for (qint64 bStart = rStart; bStart < rEnd; bStart += kBlock) {
    const qint64 bEnd = std::min(rEnd, bStart + kBlock);
    if (bEnd - bStart < 4) {
      continue;
    }
    double ampSum = 0.0;
    double diffSum = 0.0;
    for (qint64 n = bStart + 1; n < bEnd; ++n) {
      ampSum += std::abs(static_cast<double>(channelData[n]));
      diffSum += std::abs(static_cast<double>(channelData[n] - channelData[n - 1]));
    }
    const double avgAmp = ampSum / static_cast<double>(bEnd - bStart - 1);
    if (avgAmp < 1e-4) {
      continue;
    }
    const double ratio = (diffSum / static_cast<double>(bEnd - bStart - 1)) / avgAmp;
    if (ratio > thresholdRatio) {
      ++harshCount;
    }
  }
  return harshCount;
}

void smoothHarshDistortionRange(float *channelData, qint64 totalFrames,
                                qint64 rStart, qint64 rEnd, double strength) {
  const double alpha = std::clamp(strength, 0.0, 1.0);
  if (alpha <= 0.01 || rEnd - rStart < 8) {
    return;
  }
  const double thresholdRatio = 0.65 - 0.35 * alpha;
  constexpr qint64 kBlock = 128;
  const int passes = alpha >= 0.65 ? 3 : (alpha >= 0.3 ? 2 : 1);
  std::vector<float> tmp(static_cast<size_t>(rEnd - rStart));

  for (qint64 bStart = rStart; bStart < rEnd; bStart += kBlock) {
    const qint64 bEnd = std::min(rEnd, bStart + kBlock);
    if (bEnd - bStart < 4) {
      continue;
    }
    double ampSum = 0.0;
    double diffSum = 0.0;
    for (qint64 n = bStart + 1; n < bEnd; ++n) {
      ampSum += std::abs(static_cast<double>(channelData[n]));
      diffSum += std::abs(static_cast<double>(channelData[n] - channelData[n - 1]));
    }
    const double avgAmp = ampSum / static_cast<double>(bEnd - bStart - 1);
    if (avgAmp < 1e-4) {
      continue;
    }
    const double ratio = (diffSum / static_cast<double>(bEnd - bStart - 1)) / avgAmp;
    if (ratio <= thresholdRatio) {
      continue;
    }
    const float wet = static_cast<float>(std::clamp(
        alpha * ((ratio - thresholdRatio) / std::max(0.15, 1.2 - thresholdRatio)),
        0.0, 0.9));
    for (int p = 0; p < passes; ++p) {
      for (qint64 n = bStart; n < bEnd; ++n) {
        const qint64 nPrev = std::max<qint64>(0, n - 1);
        const qint64 nNext = std::min<qint64>(totalFrames - 1, n + 1);
        const float smoothed = 0.25f * channelData[nPrev] + 0.5f * channelData[n] +
                               0.25f * channelData[nNext];
        tmp[static_cast<size_t>(n - rStart)] =
            channelData[n] * (1.0f - wet) + smoothed * wet;
      }
      for (qint64 n = bStart; n < bEnd; ++n) {
        channelData[n] = tmp[static_cast<size_t>(n - rStart)];
      }
    }
  }
}

void applyLookaheadCeilingLimiter(std::vector<float> &interleavedStereo,
                                  qint64 rStart, qint64 rEnd, double ceilingDb,
                                  int sampleRate) {
  const qint64 len = rEnd - rStart;
  if (len <= 0) {
    return;
  }
  const double ceilingLinear =
      std::pow(10.0, std::clamp(ceilingDb, -24.0, 0.0) / 20.0);
  bool needsLimiting = false;
  for (qint64 f = rStart; f < rEnd; ++f) {
    const double peak = std::max(
        std::abs(static_cast<double>(interleavedStereo[static_cast<size_t>(f * 2)])),
        std::abs(static_cast<double>(interleavedStereo[static_cast<size_t>(f * 2 + 1)])));
    if (peak > ceilingLinear) {
      needsLimiting = true;
      break;
    }
  }
  if (!needsLimiting) {
    return;
  }

  std::vector<double> gain(static_cast<size_t>(len), 1.0);
  for (qint64 i = 0; i < len; ++i) {
    const qint64 f = rStart + i;
    const double peak = std::max(
        std::abs(static_cast<double>(interleavedStereo[static_cast<size_t>(f * 2)])),
        std::abs(static_cast<double>(interleavedStereo[static_cast<size_t>(f * 2 + 1)])));
    if (peak > ceilingLinear) {
      gain[static_cast<size_t>(i)] = ceilingLinear / peak;
    }
  }

  const qint64 releaseFrames = std::clamp<qint64>(sampleRate / 20, 32, 2400);
  const double releaseStep = 1.0 / static_cast<double>(releaseFrames);
  for (qint64 i = 1; i < len; ++i) {
    const double prev = gain[static_cast<size_t>(i - 1)];
    const double cur = gain[static_cast<size_t>(i)];
    if (cur > prev) {
      gain[static_cast<size_t>(i)] = std::min(cur, prev + (1.0 - prev) * releaseStep);
    }
  }

  const qint64 lookaheadFrames = std::clamp<qint64>(sampleRate / 500, 8, 96);
  const double attackStep = 1.0 / static_cast<double>(lookaheadFrames);
  for (qint64 i = len - 2; i >= 0; --i) {
    const double next = gain[static_cast<size_t>(i + 1)];
    const double cur = gain[static_cast<size_t>(i)];
    if (cur > next) {
      gain[static_cast<size_t>(i)] = std::min(cur, next + (1.0 - next) * attackStep);
    }
  }

  for (qint64 i = 0; i < len; ++i) {
    const qint64 f = rStart + i;
    const float g = static_cast<float>(gain[static_cast<size_t>(i)]);
    interleavedStereo[static_cast<size_t>(f * 2)] *= g;
    interleavedStereo[static_cast<size_t>(f * 2 + 1)] *= g;
  }
}

} // namespace

bool rebuildClipBuffer(AudioClip &clip, const std::atomic_bool *cancel) {
  if (clip.repairRegions.isEmpty() || !clip.source || (cancel && cancel->load())) {
    clip.repairedSamples.reset();
    clip.repairedPeaks.reset();
    return false;
  }

  std::vector<float> interleaved;
  qint64 clipLen = 0;
  if (!buildPreRepairBuffer(clip, &interleaved, &clipLen, cancel) ||
      interleaved.empty() || clipLen <= 0) {
    clip.repairedSamples.reset();
    clip.repairedPeaks.reset();
    return false;
  }

  const int sr = clip.source->sampleRate > 0 ? clip.source->sampleRate : 48000;
  std::vector<float> left(static_cast<size_t>(clipLen));
  std::vector<float> right(static_cast<size_t>(clipLen));
  for (qint64 f = 0; f < clipLen; ++f) {
    left[static_cast<size_t>(f)] = interleaved[static_cast<size_t>(f * 2)];
    right[static_cast<size_t>(f)] = interleaved[static_cast<size_t>(f * 2 + 1)];
  }

  for (const ClipRepairRegion &reg : clip.repairRegions) {
    if (cancel && cancel->load()) {
      return false;
    }
    const qint64 rStart =
        std::clamp<qint64>(qRound64(reg.start * static_cast<double>(clipLen)), 0, clipLen);
    const qint64 rEnd =
        std::clamp<qint64>(qRound64(reg.end * static_cast<double>(clipLen)), rStart, clipLen);
    if (rEnd <= rStart) {
      continue;
    }

    std::vector<float> preL(left.begin() + rStart, left.begin() + rEnd);
    std::vector<float> preR(right.begin() + rStart, right.begin() + rEnd);

    if (reg.options.declipFlatTops) {
      declipChannelRange(left.data(), clipLen, rStart, rEnd,
                         reg.options.declipSensitivity, sr);
      declipChannelRange(right.data(), clipLen, rStart, rEnd,
                         reg.options.declipSensitivity, sr);
    }
    if (reg.options.removeClicks) {
      declickChannelRange(left.data(), clipLen, rStart, rEnd,
                          reg.options.declickSensitivity);
      declickChannelRange(right.data(), clipLen, rStart, rEnd,
                          reg.options.declickSensitivity);
    }
    if (reg.options.distortionSmoothing > 0.01) {
      smoothHarshDistortionRange(left.data(), clipLen, rStart, rEnd,
                                 reg.options.distortionSmoothing);
      smoothHarshDistortionRange(right.data(), clipLen, rStart, rEnd,
                                 reg.options.distortionSmoothing);
    }

    if (rStart > 0 || rEnd < clipLen) {
      const qint64 blendLen = std::min<qint64>(32, (rEnd - rStart) / 4);
      for (qint64 k = 0; k < blendLen; ++k) {
        const float w = static_cast<float>(k + 1) / static_cast<float>(blendLen + 1);
        const qint64 fL = rStart + k;
        const qint64 fR = rEnd - 1 - k;
        left[static_cast<size_t>(fL)] =
            preL[static_cast<size_t>(k)] * (1.0f - w) + left[static_cast<size_t>(fL)] * w;
        right[static_cast<size_t>(fL)] =
            preR[static_cast<size_t>(k)] * (1.0f - w) + right[static_cast<size_t>(fL)] * w;
        if (fR > fL) {
          const size_t idx = static_cast<size_t>(fR - rStart);
          left[static_cast<size_t>(fR)] =
              preL[idx] * (1.0f - w) + left[static_cast<size_t>(fR)] * w;
          right[static_cast<size_t>(fR)] =
              preR[idx] * (1.0f - w) + right[static_cast<size_t>(fR)] * w;
        }
      }
    }

    for (qint64 f = rStart; f < rEnd; ++f) {
      interleaved[static_cast<size_t>(f * 2)] = left[static_cast<size_t>(f)];
      interleaved[static_cast<size_t>(f * 2 + 1)] = right[static_cast<size_t>(f)];
    }
    applyLookaheadCeilingLimiter(interleaved, rStart, rEnd, reg.options.ceilingDb, sr);
    for (qint64 f = rStart; f < rEnd; ++f) {
      left[static_cast<size_t>(f)] = interleaved[static_cast<size_t>(f * 2)];
      right[static_cast<size_t>(f)] = interleaved[static_cast<size_t>(f * 2 + 1)];
    }
  }

  if (cancel && cancel->load()) {
    return false;
  }
  auto outSamples = std::make_shared<std::vector<float>>(std::move(interleaved));
  auto outPeaks = std::make_shared<PeakPyramid>();
  outPeaks->build(outSamples->data(), clipLen);
  clip.repairedSamples = std::move(outSamples);
  clip.repairedPeaks = std::move(outPeaks);
  return true;
}

ScanSummary analyzeRange(const QList<AudioTrack> &tracks, const QList<AudioClip> &clips,
                         const QList<quint64> &trackIds, qint64 rangeStartFrame,
                         qint64 rangeEndFrame, const ClipRepairOptions &options,
                         int sampleRate, const std::atomic_bool *cancel) {
  ScanSummary summary;
  if (trackIds.isEmpty() || clips.isEmpty()) {
    return summary;
  }
  const qint64 selStart = std::max<qint64>(0, rangeStartFrame);
  const double ceilingLinear =
      std::pow(10.0, std::clamp(options.ceilingDb, -24.0, 0.0) / 20.0);
  const quint64 orphanTrackId = tracks.isEmpty() ? 0 : tracks.first().id;
  const int sr = std::max(8000, sampleRate);

  for (const AudioClip &clip : clips) {
    if (cancel && cancel->load()) {
      return summary;
    }
    const quint64 effectiveTrack = clip.trackId == 0 ? orphanTrackId : clip.trackId;
    if (!trackIds.contains(effectiveTrack) || clip.muted || !clip.source) {
      continue;
    }
    const qint64 cStart = clip.timelineStartFrame;
    const qint64 cLen = clip.timelineFrameCount();
    const qint64 cEnd = cStart + cLen;
    const qint64 effectiveEnd = rangeEndFrame >= 0 ? rangeEndFrame : cEnd;
    if (cLen <= 0 || effectiveEnd <= cStart || selStart >= cEnd) {
      continue;
    }
    const qint64 localStart = std::clamp<qint64>(selStart - cStart, 0, cLen);
    const qint64 localEnd = std::clamp<qint64>(effectiveEnd - cStart, localStart, cLen);
    if (localEnd <= localStart) {
      continue;
    }

    std::vector<float> buf;
    qint64 totalLen = 0;
    if (clip.repairedSamples && !clip.repairedSamples->empty()) {
      buf = *clip.repairedSamples;
      totalLen = static_cast<qint64>(buf.size() / AudioSource::kChannels);
    } else if (!buildPreRepairBuffer(clip, &buf, &totalLen, cancel)) {
      if (cancel && cancel->load()) {
        return summary;
      }
    }
    if (buf.empty() || totalLen <= 0) {
      continue;
    }

    const qint64 clampedStart = std::clamp<qint64>(localStart, 0, totalLen);
    const qint64 clampedEnd = std::clamp<qint64>(localEnd, clampedStart, totalLen);
    std::vector<float> left(static_cast<size_t>(totalLen));
    std::vector<float> right(static_cast<size_t>(totalLen));
    for (qint64 f = 0; f < totalLen; ++f) {
      if ((f & 16383) == 0 && cancel && cancel->load()) {
        return summary;
      }
      const float l = buf[static_cast<size_t>(f * 2)];
      const float r = buf[static_cast<size_t>(f * 2 + 1)];
      left[static_cast<size_t>(f)] = l;
      right[static_cast<size_t>(f)] = r;
      if (f >= clampedStart && f < clampedEnd) {
        if (std::max(std::abs(static_cast<double>(l)),
                     std::abs(static_cast<double>(r))) > ceilingLinear) {
          ++summary.clippedSamples;
        }
      }
    }
    if (cancel && cancel->load()) {
      return summary;
    }

    if (options.declipFlatTops) {
      summary.flatTopRuns += static_cast<int>(
          findFlatTopRuns(left.data(), totalLen, clampedStart, clampedEnd,
                          options.declipSensitivity, sr)
              .size() +
          findFlatTopRuns(right.data(), totalLen, clampedStart, clampedEnd,
                          options.declipSensitivity, sr)
              .size());
    }
    if (options.removeClicks) {
      summary.clickGlitches += static_cast<int>(
          findClickRuns(left.data(), totalLen, clampedStart, clampedEnd,
                        options.declickSensitivity)
              .size() +
          findClickRuns(right.data(), totalLen, clampedStart, clampedEnd,
                        options.declickSensitivity)
              .size());
    }
    if (options.distortionSmoothing > 0.01) {
      summary.harshBlocks +=
          countHarshBlocks(left.data(), clampedStart, clampedEnd,
                           options.distortionSmoothing) +
          countHarshBlocks(right.data(), clampedStart, clampedEnd,
                           options.distortionSmoothing);
    }
  }
  return summary;
}

} // namespace AudioRepair
