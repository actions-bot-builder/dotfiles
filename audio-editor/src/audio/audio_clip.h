#pragma once

#include "audio_source.h"

#include <common-qt/audio_effects.h>

#include <QList>
#include <QString>
#include <QtGlobal>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <vector>

// Audio clip ranges, fades, gain edits and repair spans.

enum class FadeCurve {
  Linear = 0,
  EqualPower = 1,
};

struct ClipFadeRegion {
  qint64 startFrame = 0; // local frame [0, timelineFrameCount)
  qint64 endFrame = 0;   // local frame (startFrame, timelineFrameCount]
  bool fadeIn = true;    // true: (1 - intensity) -> 1, false: 1 -> (1 - intensity)
  FadeCurve curve = FadeCurve::Linear;
  double intensity = 1.0; // [0.0, 1.0]

  bool operator==(const ClipFadeRegion &other) const = default;
};

/// A constant gain over a normalized span of the clip's rendered length.
/// Amplifying part of a clip records one of these instead of splitting the
/// clip into fragments, so the audio stays one clip and undo restores it in a
/// single step. Bounds are fractions in [0.0, 1.0]; a region applies to local
/// frames whose localFrame / timelineFrameCount() falls inside it.
struct ClipGainRegion {
  double start = 0.0;
  double end = 0.0;
  double gainDb = 0.0;

  bool operator==(const ClipGainRegion &other) const = default;
};

struct ClipRepairOptions {
  double ceilingDb = -1.0;
  bool declipFlatTops = true;
  double declipSensitivity = 0.5;
  bool removeClicks = true;
  double declickSensitivity = 0.5;
  double distortionSmoothing = 0.35;

  bool operator==(const ClipRepairOptions &other) const = default;
};

struct ClipRepairRegion {
  double start = 0.0;
  double end = 0.0;
  ClipRepairOptions options;

  bool operator==(const ClipRepairRegion &other) const = default;
};

enum class CurveMode {
  None = 0,
  Pitch = 1,
  Tempo = 2,
};

struct StretchCurveNode {
  double position = 0.0;       // normalized [0.0, 1.0] along the clip
  double tempoRatio = 1.0;     // [0.25, 4.0]
  double pitchSemitones = 0.0; // [-24.0, 24.0]

  bool operator==(const StretchCurveNode &other) const = default;
};

struct AudioTrack {
  quint64 id = 0;
  QString name;
  bool muted = false;
  CommonUi::AudioEffects effects = CommonUi::AudioEffects::flat();
};

struct AudioClip {
  quint64 id = 0;
  quint64 trackId = 0;
  std::shared_ptr<const AudioSource> source;
  QString name;

  /// Position on the editor timeline (in project sample frames).
  qint64 timelineStartFrame = 0;

  /// Draw and hit-test order among clips in the same track section.
  qint64 stackOrder = 0;

  /// Slice inside `source` (in unstretched source sample frames).
  qint64 sourceStartFrame = 0;
  qint64 sourceFrameCount = 0;

  double gainDb = 0.0;
  bool muted = false;

  qint64 fadeInFrames = 0;
  qint64 fadeOutFrames = 0;
  FadeCurve fadeInCurve = FadeCurve::Linear;
  FadeCurve fadeOutCurve = FadeCurve::Linear;
  double fadeInIntensity = 1.0;
  double fadeOutIntensity = 1.0;
  QList<ClipFadeRegion> customFades;
  QList<ClipGainRegion> gainRegions;
  QList<ClipRepairRegion> repairRegions;

  /// Time stretch and pitch shift parameters (`1.0` = original tempo, `0.0` = original pitch).
  double tempoRatio = 1.0;
  double pitchSemitones = 0.0;
  QList<StretchCurveNode> stretchCurve;
  CurveMode activeCurve = CurveMode::None;

  /// Rendered output from Rubber Band when `hasStretch()` is true.
  std::shared_ptr<const std::vector<float>> stretchedSamples;
  std::shared_ptr<const PeakPyramid> stretchedPeaks;
  std::shared_ptr<const std::vector<float>> repairedSamples;
  std::shared_ptr<const PeakPyramid> repairedPeaks;
  bool stretchPending = false;
  bool repairPending = false;

  /// Maps a position inside this clip's already-stretched timeline back to a
  /// position inside its source slice. With a tempo curve the source runs at a
  /// varying rate, so output time accumulates as the integral of 1/tempo; this
  /// is that integral, normalized and inverted.
  /// It is what the clip draws and mixes while the Rubber Band render is still
  /// outstanding (see `previewMap`), so the preview covers the whole slice at
  /// the clip's real length instead of racing through it at 1:1.
  struct PreviewMap {
    static constexpr int kSteps = 64;
    /// `outputAt[i]` is the fraction of the clip consumed after `i/kSteps` of
    /// the source; strictly increasing, `outputAt[0] == 0`, `outputAt[last] == 1`.
    std::array<double, kSteps + 1> outputAt{};

    /// Where the source fraction `sourceNorm` lands in the clip's output.
    /// Inverse of `sourcePosition`; both are the identity without a curve.
    double outputPosition(double sourceNorm) const {
      const double s = std::clamp(sourceNorm, 0.0, 1.0) * kSteps;
      if (s >= kSteps) {
        return 1.0;
      }
      const int lo = static_cast<int>(s);
      const double before = outputAt[static_cast<size_t>(lo)];
      const double after = outputAt[static_cast<size_t>(lo + 1)];
      return before + (s - lo) * (after - before);
    }

    double sourcePosition(double normPos) const {
      const double u = std::clamp(normPos, 0.0, 1.0);
      int lo = 0;
      int hi = kSteps;
      while (hi - lo > 1) {
        const int mid = (lo + hi) / 2;
        if (outputAt[static_cast<size_t>(mid)] <= u) {
          lo = mid;
        } else {
          hi = mid;
        }
      }
      const double before = outputAt[static_cast<size_t>(lo)];
      const double span = outputAt[static_cast<size_t>(hi)] - before;
      const double frac = span > 1e-12 ? (u - before) / span : 0.0;
      return (static_cast<double>(lo) + std::clamp(frac, 0.0, 1.0)) /
             static_cast<double>(kSteps);
    }
  };

  /// Built once per pending render (shared with the mix snapshot) so the mixer
  /// and the painter never walk the curve per block or per pixel.
  std::shared_ptr<const PreviewMap> previewMap;

  static PreviewMap buildPreviewMap(const AudioClip &clip) {
    PreviewMap map;
    constexpr int kSteps = PreviewMap::kSteps;
    auto outputRate = [&clip](double sourcePos) {
      return 1.0 / std::max(0.25, clip.effectiveTempoAt(sourcePos));
    };
    double cumulative = 0.0;
    double previous = outputRate(0.0);
    map.outputAt[0] = 0.0;
    for (int i = 1; i <= kSteps; ++i) {
      const double rate = outputRate(static_cast<double>(i) / kSteps);
      cumulative += 0.5 * (previous + rate) / kSteps;
      previous = rate;
      map.outputAt[static_cast<size_t>(i)] = cumulative;
    }
    if (cumulative > 1e-12) {
      for (double &value : map.outputAt) {
        value /= cumulative;
      }
    } else {
      for (int i = 0; i <= kSteps; ++i) {
        map.outputAt[static_cast<size_t>(i)] = static_cast<double>(i) / kSteps;
      }
    }
    return map;
  }

  void ensurePreviewMap() {
    if (!previewMap) {
      previewMap = std::make_shared<const PreviewMap>(buildPreviewMap(*this));
    }
  }

  /// True while the clip is stretched but the render has not landed: audio and
  /// waveform come from the preview mapping.
  bool usesStretchPreview() const {
    return hasStretch() && (!stretchedSamples || stretchedSamples->empty());
  }

  double sourceDurationSeconds() const {
    return (source && source->sampleRate > 0)
               ? static_cast<double>(sourceFrameCount) / source->sampleRate
               : 0.0;
  }

  static QList<double> predefinedNodePositions(double durationSec) {
    if (durationSec <= 0.0) {
      return {0.0, 1.0};
    }
    QList<double> positions;
    positions.append(0.0);
    for (double t = 1.0; t < durationSec - 0.05; t += 1.0) {
      positions.append(t / durationSec);
    }
    if (positions.size() == 1 || positions.last() < 1.0 - 1e-4) {
      positions.append(1.0);
    }
    return positions;
  }

  void ensurePredefinedNodes() {
    const double durSec = sourceDurationSeconds();
    const QList<double> positions = predefinedNodePositions(durSec);
    if (stretchCurve.isEmpty()) {
      stretchCurve.reserve(positions.size());
      for (double pos : positions) {
        stretchCurve.append(StretchCurveNode{pos, tempoRatio, pitchSemitones});
      }
      return;
    }
    bool matches = (stretchCurve.size() == positions.size());
    if (matches) {
      for (int i = 0; i < positions.size(); ++i) {
        if (std::abs(stretchCurve[i].position - positions[i]) > 1e-4) {
          matches = false;
          break;
        }
      }
    }
    if (!matches) {
      QList<StretchCurveNode> newCurve;
      newCurve.reserve(positions.size());
      for (double pos : positions) {
        const double t = evaluateCurveValue(stretchCurve, pos, false);
        const double p = evaluateCurveValue(stretchCurve, pos, true);
        newCurve.append(StretchCurveNode{pos, t, p});
      }
      stretchCurve = std::move(newCurve);
    }
  }

  /// Narrows this clip's curve to `[fromNorm, toNorm)` of its current source
  /// slice, resampled at the node positions the narrowed clip will use.
  ///
  /// The curve is parameterized by the source slice, so an edit that changes
  /// the slice has to remap it: without this, splitting a tempo-curved clip in
  /// half made both halves replay the whole curve at twice the rate, which
  /// re-times (and re-pitches) audio the user did not touch.
  void remapStretchCurve(double fromNorm, double toNorm) {
    if (stretchCurve.size() < 2 || toNorm - fromNorm <= 1e-9) {
      return;
    }
    const QList<StretchCurveNode> source = stretchCurve;
    const double lo = std::clamp(fromNorm, 0.0, 1.0);
    const double hi = std::clamp(toNorm, lo, 1.0);
    const QList<double> positions = predefinedNodePositions(sourceDurationSeconds());
    QList<StretchCurveNode> mapped;
    mapped.reserve(positions.size());
    for (double pos : positions) {
      const double at = std::clamp(lo + pos * (hi - lo), 0.0, 1.0);
      mapped.append(StretchCurveNode{pos, evaluateCurveValue(source, at, false),
                                     evaluateCurveValue(source, at, true)});
    }
    stretchCurve = std::move(mapped);
  }

  bool hasStretchCurve() const {
    if (stretchCurve.size() < 2) {
      return false;
    }
    for (const StretchCurveNode &node : stretchCurve) {
      if (std::abs(node.tempoRatio - 1.0) > 1e-4 || std::abs(node.pitchSemitones) > 1e-4) {
        return true;
      }
    }
    return false;
  }

  bool hasStretch() const {
    if (std::abs(tempoRatio - 1.0) > 1e-4 || std::abs(pitchSemitones) > 1e-4) {
      return true;
    }
    for (const StretchCurveNode &node : stretchCurve) {
      if (std::abs(node.tempoRatio - 1.0) > 1e-4 || std::abs(node.pitchSemitones) > 1e-4) {
        return true;
      }
    }
    return false;
  }

  static double evaluateCurveValue(const QList<StretchCurveNode> &nodes, double normPos,
                                   bool isPitch) {
    if (nodes.isEmpty()) {
      return isPitch ? 0.0 : 1.0;
    }
    auto valOf = [isPitch](const StretchCurveNode &n) {
      return isPitch ? n.pitchSemitones : n.tempoRatio;
    };
    if (nodes.size() == 1 || normPos <= nodes.first().position) {
      return valOf(nodes.first());
    }
    if (normPos >= nodes.last().position) {
      return valOf(nodes.last());
    }

    const int n = nodes.size();
    QList<double> h(n - 1, 1.0);
    QList<double> d(n - 1, 0.0);
    for (int i = 0; i < n - 1; ++i) {
      h[i] = std::max(1e-6, nodes[i + 1].position - nodes[i].position);
      d[i] = (valOf(nodes[i + 1]) - valOf(nodes[i])) / h[i];
    }
    QList<double> m(n, 0.0);
    m[0] = d[0];
    m[n - 1] = d[n - 2];
    for (int i = 1; i < n - 1; ++i) {
      if (d[i - 1] * d[i] > 0.0) {
        const double w1 = 2.0 * h[i] + h[i - 1];
        const double w2 = h[i] + 2.0 * h[i - 1];
        m[i] = (w1 + w2) / (w1 / d[i - 1] + w2 / d[i]);
      }
    }

    int seg = 0;
    for (int i = 0; i < n - 1; ++i) {
      if (normPos <= nodes[i + 1].position) {
        seg = i;
        break;
      }
    }
    const double t = std::clamp((normPos - nodes[seg].position) / h[seg], 0.0, 1.0);
    const double t2 = t * t;
    const double t3 = t2 * t;
    const double h00 = 2.0 * t3 - 3.0 * t2 + 1.0;
    const double h10 = t3 - 2.0 * t2 + t;
    const double h01 = -2.0 * t3 + 3.0 * t2;
    const double h11 = t3 - t2;
    const double result = h00 * valOf(nodes[seg]) + h10 * h[seg] * m[seg] +
                          h01 * valOf(nodes[seg + 1]) + h11 * h[seg] * m[seg + 1];
    return isPitch ? std::clamp(result, -24.0, 24.0) : std::clamp(result, 0.25, 4.0);
  }

  double effectiveTempoAt(double normPos) const {
    return hasStretchCurve() ? evaluateCurveValue(stretchCurve, normPos, false) : tempoRatio;
  }

  double effectivePitchAt(double normPos) const {
    return hasStretchCurve() ? evaluateCurveValue(stretchCurve, normPos, true) : pitchSemitones;
  }

  qint64 estimatedStretchedFrames() const {
    if (sourceFrameCount <= 0) {
      return 0;
    }
    if (hasStretchCurve()) {
      constexpr int kSteps = 64;
      double sumTimeRatio = 0.0;
      for (int i = 0; i <= kSteps; ++i) {
        const double t = static_cast<double>(i) / kSteps;
        const double inv = 1.0 / std::max(0.25, effectiveTempoAt(t));
        const double weight = (i == 0 || i == kSteps) ? 0.5 : 1.0;
        sumTimeRatio += weight * inv;
      }
      const double avgTimeRatio = sumTimeRatio / kSteps;
      return std::max<qint64>(1, qRound64(static_cast<double>(sourceFrameCount) * avgTimeRatio));
    }
    if (tempoRatio > 0.0) {
      return std::max<qint64>(1, qRound64(static_cast<double>(sourceFrameCount) / tempoRatio));
    }
    return std::max<qint64>(0, sourceFrameCount);
  }

  qint64 timelineFrameCount() const {
    if (stretchedSamples && !stretchedSamples->empty()) {
      return static_cast<qint64>(stretchedSamples->size() / AudioSource::kChannels);
    }
    if (hasStretch()) {
      return estimatedStretchedFrames();
    }
    return std::max<qint64>(0, sourceFrameCount);
  }

  qint64 timelineEndFrame() const {
    return timelineStartFrame + timelineFrameCount();
  }

  /// Shared limits for whole-clip gain and amplify regions, in dB.
  static constexpr double kMinGainDb = -36.0;
  static constexpr double kMaxGainDb = 36.0;

  double linearGain() const {
    return std::pow(10.0, gainDb / 20.0);
  }

  /// Extra gain contributed by amplify regions at a local rendered frame.
  /// Returns 1.0 for the common case of a clip without regions.
  double rangeGainFactorAt(qint64 localFrame, qint64 frameCount) const {
    if (gainRegions.isEmpty() || frameCount <= 0) {
      return 1.0;
    }
    const double pos = static_cast<double>(localFrame) / static_cast<double>(frameCount);
    double totalDb = 0.0;
    bool inside = false;
    for (const ClipGainRegion &reg : gainRegions) {
      if (pos >= reg.start && pos < reg.end) {
        totalDb += reg.gainDb;
        inside = true;
      }
    }
    return inside ? std::pow(10.0, std::clamp(totalDb, kMinGainDb, kMaxGainDb) / 20.0)
                  : 1.0;
  }

  /// Re-anchors the gain regions after an edit changes the clip's span.
  /// `[oldFrom, oldTo)` is the part of the current rendered length that
  /// survives, and `[newFrom, newTo)` is where it lands in the edited clip.
  /// Regions outside the kept span are dropped.
  void remapGainRegions(double oldFrom, double oldTo, double newFrom, double newTo) {
    const double from = std::clamp(oldFrom, 0.0, 1.0);
    const double to = std::clamp(oldTo, from, 1.0);
    const double destFrom = std::clamp(newFrom, 0.0, 1.0);
    const double destTo = std::clamp(newTo, destFrom, 1.0);
    if (gainRegions.isEmpty()) {
      return;
    }
    if (to - from <= 1e-9 || destTo - destFrom <= 1e-9) {
      gainRegions.clear();
      return;
    }
    QList<ClipGainRegion> mapped;
    mapped.reserve(gainRegions.size());
    for (const ClipGainRegion &reg : gainRegions) {
      const double start = std::max(reg.start, from);
      const double end = std::min(reg.end, to);
      if (end <= start) {
        continue;
      }
      const double startNorm =
          std::clamp(destFrom + (start - from) / (to - from) * (destTo - destFrom), 0.0, 1.0);
      const double endNorm =
          std::clamp(destFrom + (end - from) / (to - from) * (destTo - destFrom), 0.0, 1.0);
      if (endNorm > startNorm) {
        mapped.append({startNorm, endNorm, reg.gainDb});
      }
    }
    gainRegions = std::move(mapped);
  }

  /// Slice form used by edits that cut the clip down to `[fromNorm, toNorm)`
  /// and rescale it to the whole clip.
  void remapGainRegions(double fromNorm, double toNorm) {
    remapGainRegions(fromNorm, toNorm, 0.0, 1.0);
  }

  void remapRepairRegions(double oldFrom, double oldTo, double newFrom, double newTo) {
    const double from = std::clamp(oldFrom, 0.0, 1.0);
    const double to = std::clamp(oldTo, from, 1.0);
    const double destFrom = std::clamp(newFrom, 0.0, 1.0);
    const double destTo = std::clamp(newTo, destFrom, 1.0);
    if (repairRegions.isEmpty()) {
      return;
    }
    if (to - from <= 1e-9 || destTo - destFrom <= 1e-9) {
      repairRegions.clear();
      return;
    }
    QList<ClipRepairRegion> mapped;
    mapped.reserve(repairRegions.size());
    for (const ClipRepairRegion &reg : repairRegions) {
      const double start = std::max(reg.start, from);
      const double end = std::min(reg.end, to);
      if (end <= start) {
        continue;
      }
      const double startNorm =
          std::clamp(destFrom + (start - from) / (to - from) * (destTo - destFrom), 0.0, 1.0);
      const double endNorm =
          std::clamp(destFrom + (end - from) / (to - from) * (destTo - destFrom), 0.0, 1.0);
      if (endNorm > startNorm) {
        mapped.append({startNorm, endNorm, reg.options});
      }
    }
    repairRegions = std::move(mapped);
  }

  void remapRepairRegions(double fromNorm, double toNorm) {
    remapRepairRegions(fromNorm, toNorm, 0.0, 1.0);
  }

  /// Fade envelope at `localFrame` for a clip whose rendered length is
  /// `frameCount`. Mixing passes the length it already measured: deriving it
  /// here would re-walk the stretch curve once per sample while a Rubber Band
  /// render is still outstanding, which starves the audio callback.
  float envelopeAt(qint64 localFrame, qint64 frameCount) const {
    const qint64 count = frameCount;
    if (count <= 0 || localFrame < 0 || localFrame >= count) {
      return 0.0f;
    }
    double factor = 1.0;
    if (fadeInFrames > 0 && localFrame < fadeInFrames) {
      const double t = std::clamp(
          static_cast<double>(localFrame) / static_cast<double>(fadeInFrames), 0.0, 1.0);
      const double depth = std::clamp(fadeInIntensity, 0.0, 1.0);
      const double ramp = (fadeInCurve == FadeCurve::EqualPower)
                              ? std::sin(t * 1.5707963267948966)
                              : t;
      factor *= (1.0 - depth) + depth * ramp;
    }
    const qint64 distFromEnd = count - 1 - localFrame;
    if (fadeOutFrames > 0 && distFromEnd < fadeOutFrames) {
      const double t = std::clamp(
          static_cast<double>(fadeOutFrames - distFromEnd) / static_cast<double>(fadeOutFrames),
          0.0, 1.0);
      const double depth = std::clamp(fadeOutIntensity, 0.0, 1.0);
      const double ramp = (fadeOutCurve == FadeCurve::EqualPower)
                              ? std::cos(t * 1.5707963267948966)
                              : (1.0 - t);
      factor *= (1.0 - depth) + depth * ramp;
    }
    for (const ClipFadeRegion &reg : customFades) {
      if (localFrame >= reg.startFrame && localFrame < reg.endFrame &&
          reg.endFrame > reg.startFrame) {
        const double t = std::clamp(
            static_cast<double>(localFrame - reg.startFrame) /
                static_cast<double>(reg.endFrame - reg.startFrame),
            0.0, 1.0);
        const double depth = std::clamp(reg.intensity, 0.0, 1.0);
        const double ramp =
            reg.fadeIn ? ((reg.curve == FadeCurve::EqualPower)
                              ? std::sin(t * 1.5707963267948966)
                              : t)
                       : ((reg.curve == FadeCurve::EqualPower)
                              ? std::cos(t * 1.5707963267948966)
                              : (1.0 - t));
        factor *= (1.0 - depth) + depth * ramp;
      }
    }
    return static_cast<float>(factor);
  }

  float envelopeAt(qint64 localFrame) const {
    return envelopeAt(localFrame, timelineFrameCount());
  }

  PeakSample peakForTimelineRange(qint64 rangeStartFrame, qint64 rangeEndFrame) const {
    const qint64 count = timelineFrameCount();
    if (!source || count <= 0) {
      return {};
    }
    const qint64 localStart = std::clamp<qint64>(rangeStartFrame - timelineStartFrame, 0, count);
    const qint64 localEnd = std::clamp<qint64>(rangeEndFrame - timelineStartFrame, localStart, count);
    if (localEnd <= localStart) {
      return {};
    }

    PeakSample raw;
    bool gainAlreadyApplied = false;
    if (repairedSamples && repairedPeaks && !repairedSamples->empty()) {
      raw = repairedPeaks->queryRange(repairedSamples->data(), count, localStart, localEnd);
      gainAlreadyApplied = true;
    } else if (stretchedSamples && stretchedPeaks && !stretchedSamples->empty()) {
      raw = stretchedPeaks->queryRange(stretchedSamples->data(), count, localStart, localEnd);
    } else if (usesStretchPreview()) {
      // The waveform covers the whole source slice at the clip's stretched
      // width, so it lines up with what the preview is playing (and with the
      // playhead crossing it).
      PreviewMap fallback;
      const PreviewMap *map = previewMap.get();
      if (!map) {
        fallback = buildPreviewMap(*this);
        map = &fallback;
      }
      const double lastPos = static_cast<double>(std::max<qint64>(1, count - 1));
      const double startNorm = map->sourcePosition(static_cast<double>(localStart) / lastPos);
      const double endNorm = map->sourcePosition(static_cast<double>(localEnd - 1) / lastPos);
      const double sliceFrames = static_cast<double>(std::max<qint64>(1, sourceFrameCount - 1));
      const qint64 lastSourceFrame = std::max<qint64>(0, sourceFrameCount - 1);
      const qint64 srcStart =
          sourceStartFrame + std::clamp<qint64>(qRound64(startNorm * sliceFrames), 0, lastSourceFrame);
      const qint64 srcEnd = std::clamp<qint64>(
          sourceStartFrame + qRound64(endNorm * sliceFrames) + 1, srcStart + 1,
          sourceStartFrame + sourceFrameCount);
      raw = source->peaks.queryRange(source->samples.data(), source->totalFrames(), srcStart,
                                     srcEnd);
    } else {
      const qint64 srcStart = sourceStartFrame + localStart;
      const qint64 srcEnd = sourceStartFrame + localEnd;
      raw = source->peaks.queryRange(source->samples.data(), source->totalFrames(),
                                     srcStart, srcEnd);
    }

    const qint64 midFrame = (localStart + localEnd) / 2;
    const float env = envelopeAt(midFrame);
    const float scale =
        gainAlreadyApplied
            ? env
            : (static_cast<float>(linearGain()) * env *
               static_cast<float>(rangeGainFactorAt(midFrame, count)));
    return {raw.minL * scale, raw.maxL * scale, raw.minR * scale, raw.maxR * scale};
  }
};
