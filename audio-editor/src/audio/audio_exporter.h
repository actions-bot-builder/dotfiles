#pragma once

#include "clip_timeline.h"
#include "tag_metadata.h"

#include <QObject>
#include <QString>

#include <functional>

// Mixdown export options, clipping policy and result types.

enum class ExportClippingPolicy {
  WarnAndAbort = 0,
  ReduceGain = 1,
  HardClip = 2,
};

struct ExportOptions {
  QString outputPath;
  ExportClippingPolicy clippingPolicy = ExportClippingPolicy::WarnAndAbort;
  bool preserveMtime = false;
  TrackMetadata metadata;
};

struct ExportResult {
  bool ok = false;
  bool clipped = false;
  qint64 overloadedSamples = 0;
  double peakAmplitude = 0.0;
  QStringList warnings;
  QString error;
};

namespace AudioExporter {

/// Renders a snapshot of `tracks` + `clips` at `sampleRate` and encodes once via ffmpeg.
ExportResult exportSnapshotSync(const QList<AudioTrack> &tracks, const QList<AudioClip> &clips,
                                int sampleRate, const ExportOptions &options);

/// Convenience overload rendering `clips` without track-level mute/EQ.
ExportResult exportClipsSync(const QList<AudioClip> &clips, int sampleRate,
                             const ExportOptions &options);

void exportClipsAsync(QObject *context, const TimelineDocument &timeline,
                      const ExportOptions &options,
                      std::function<void(ExportResult)> done);

} // namespace AudioExporter
