#pragma once

#include "audio_clip.h"

#include <QList>
#include <QtGlobal>

#include <atomic>

// Declipping analysis and repaired-buffer rebuild helpers.

namespace AudioRepair {

struct ScanSummary {
  int clippedSamples = 0;
  int flatTopRuns = 0;
  int clickGlitches = 0;
  int harshBlocks = 0;

  int totalIssues() const {
    return clippedSamples + flatTopRuns + clickGlitches + harshBlocks;
  }
};

/// Reconstructs `clip.repairedSamples` and `clip.repairedPeaks` from `clip`
/// (post-stretch, post-gainDb, post-gainRegions) by applying its
/// `repairRegions`. Leaves `repairedSamples` empty if no repair region exists.
bool rebuildClipBuffer(AudioClip &clip, const std::atomic_bool *cancel = nullptr);

/// Scans `clips` on `trackIds` over `[rangeStartFrame, rangeEndFrame)` using
/// the current gain/stretch state without modifying the document.
ScanSummary analyzeRange(const QList<AudioTrack> &tracks, const QList<AudioClip> &clips,
                         const QList<quint64> &trackIds, qint64 rangeStartFrame,
                         qint64 rangeEndFrame, const ClipRepairOptions &options,
                         int sampleRate, const std::atomic_bool *cancel = nullptr);

} // namespace AudioRepair
