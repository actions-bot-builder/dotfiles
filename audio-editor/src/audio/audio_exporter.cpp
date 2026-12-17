#include "audio_exporter.h"

#include "audio_repair.h"
#include "audio_stretcher.h"
#include "track_eq_filter.h"

#include <common-qt/audio_format_info.h>
#include <common-qt/audio_metadata_io.h>
#include <common-qt/file_mtime_guard.h>
#include <common-qt/process_runner.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QHash>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QVarLengthArray>
#include <QtConcurrent>

#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

constexpr qint64 kExportChunkFrames = 16384;

bool clipRequiresPrecisionHeadroom(const AudioClip &clip, int projectRate) {
  if (clip.hasStretch() || !qFuzzyIsNull(clip.gainDb) || clip.fadeInFrames > 0 ||
      clip.fadeOutFrames > 0 || !clip.customFades.isEmpty() ||
      !clip.gainRegions.isEmpty() || !clip.repairRegions.isEmpty()) {
    return true;
  }
  return clip.source && clip.source->sampleRate != projectRate;
}

int automaticOutputDepth(const QString &extension, const QList<AudioTrack> &tracks,
                         const QList<AudioClip> &clips, int projectRate) {
  int bits = 16;
  bool processed = false;
  int audibleClips = 0;
  for (const AudioClip &clip : clips) {
    if (!clip.source || clip.muted) {
      continue;
    }
    ++audibleClips;
    const CommonUi::AudioFormatInfo &source = clip.source->originalFormat;
    if (source.bitsPerSample >= 32 && !source.isFloat) {
      bits = 32;
    } else if (source.bitsPerSample >= 24 || source.isFloat) {
      bits = std::max(bits, 24);
    }
    processed = processed || clipRequiresPrecisionHeadroom(clip, projectRate);
  }
  for (const AudioTrack &track : tracks) {
    if (!track.muted && !track.effects.equalizerIsFlat()) {
      processed = true;
      break;
    }
  }
  if (audibleClips > 1) {
    processed = true;
  }
  if (processed && bits < 24) {
    bits = 24;
  }
  if (extension == QLatin1String("wav") && bits == 32) {
    return 32;
  }
  return bits;
}

void mixClipIntoBuffer(const AudioClip &clip, qint64 startFrame, qint64 frameCount,
                       float *outInterleaved) {
  if (clip.muted || !clip.source) {
    return;
  }
  const qint64 clipLen = clip.timelineFrameCount();
  const qint64 clipEnd = clip.timelineStartFrame + clipLen;
  const qint64 blockEnd = startFrame + frameCount;
  if (clipLen <= 0 || clipEnd <= startFrame || clip.timelineStartFrame >= blockEnd) {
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

  for (qint64 f = overlapStart; f < overlapEnd; ++f) {
    const qint64 localFrame = f - clip.timelineStartFrame;
    const qint64 srcFrame = pcmOffset + localFrame;
    if (srcFrame < 0 || srcFrame >= pcmTotal) {
      continue;
    }
    const float weight =
        gainAlreadyApplied
            ? clip.envelopeAt(localFrame)
            : (gain * clip.envelopeAt(localFrame) * blockRangeGain(localFrame));
    const qint64 outIdx = (f - startFrame) * 2;
    const qint64 inIdx = srcFrame * 2;
    outInterleaved[outIdx] += pcm[inIdx] * weight;
    outInterleaved[outIdx + 1] += pcm[inIdx + 1] * weight;
  }
}

void mixSnapshotBlock(const QList<AudioTrack> &tracks, const QList<AudioClip> &clips,
                      QHash<quint64, TrackEqFilter> &filters, qint64 startFrame,
                      qint64 frameCount, float *outInterleaved, std::vector<float> &trackBuf) {
  const size_t sampleCount = static_cast<size_t>(frameCount) * AudioSource::kChannels;
  std::memset(outInterleaved, 0, sampleCount * sizeof(float));
  trackBuf.resize(sampleCount);

  if (tracks.isEmpty()) {
    for (const AudioClip &clip : clips) {
      mixClipIntoBuffer(clip, startFrame, frameCount, outInterleaved);
    }
    return;
  }

  for (const AudioTrack &track : tracks) {
    if (track.muted) {
      continue;
    }
    bool trackActive = false;
    std::memset(trackBuf.data(), 0, sampleCount * sizeof(float));
    for (const AudioClip &clip : clips) {
      const bool matches =
          clip.trackId == track.id || (clip.trackId == 0 && track.id == tracks.first().id);
      if (!matches || clip.muted || !clip.source) {
        continue;
      }
      const qint64 clipLen = clip.timelineFrameCount();
      const qint64 clipEnd = clip.timelineStartFrame + clipLen;
      if (clipLen <= 0 || clipEnd <= startFrame || clip.timelineStartFrame >= startFrame + frameCount) {
        continue;
      }
      mixClipIntoBuffer(clip, startFrame, frameCount, trackBuf.data());
      trackActive = true;
    }
    if (!trackActive) {
      continue;
    }
    if (auto it = filters.find(track.id); it != filters.end()) {
      it->processBlock(trackBuf.data(), frameCount);
    }
    for (size_t i = 0; i < sampleCount; ++i) {
      outInterleaved[i] += trackBuf[i];
    }
  }
}

} // namespace

namespace AudioExporter {

ExportResult exportClipsSync(const QList<AudioClip> &clips, int sampleRate,
                             const ExportOptions &options) {
  AudioTrack singleTrack;
  singleTrack.id = 1;
  return exportSnapshotSync({singleTrack}, clips, sampleRate, options);
}

ExportResult exportSnapshotSync(const QList<AudioTrack> &tracks, const QList<AudioClip> &clips,
                                int sampleRate, const ExportOptions &options) {
  ExportResult result;
  if (options.outputPath.trimmed().isEmpty()) {
    result.error = QStringLiteral("No output path specified.");
    return result;
  }

  QList<AudioClip> prepared = clips;
  qint64 totalFrames = 0;
  for (AudioClip &clip : prepared) {
    if (clip.hasStretch() && !clip.stretchedSamples && clip.source) {
      const StretchResult stretched =
          clip.hasStretchCurve()
              ? AudioStretcher::stretchCurve(clip.source->samples.data(), clip.sourceStartFrame,
                                             clip.sourceFrameCount, clip.source->sampleRate,
                                             clip.stretchCurve)
              : AudioStretcher::stretch(clip.source->samples.data(), clip.sourceStartFrame,
                                        clip.sourceFrameCount, clip.source->sampleRate,
                                        clip.tempoRatio, clip.pitchSemitones);
      clip.stretchedSamples = stretched.samples;
      clip.stretchedPeaks = stretched.peaks;
    }
    if (!clip.repairRegions.isEmpty() && !clip.repairedSamples && clip.source) {
      AudioRepair::rebuildClipBuffer(clip);
    }
    totalFrames = std::max(totalFrames, clip.timelineEndFrame());
  }

  if (totalFrames <= 0) {
    result.error = QStringLiteral("The timeline has no audio to export.");
    return result;
  }

  const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
  if (ffmpeg.isEmpty()) {
    result.error = QStringLiteral("ffmpeg was not found in PATH.");
    return result;
  }

  const QFileInfo outInfo(options.outputPath);
  QDir().mkpath(outInfo.absolutePath());
  QString ext = outInfo.suffix().toLower();
  if (ext.isEmpty()) {
    ext = QStringLiteral("mp3");
  }

  const QString tempOut = outInfo.absolutePath() + QStringLiteral("/.audioeditor-export-") +
                          QString::number(QRandomGenerator::global()->generate64(), 16) +
                          QLatin1Char('.') + ext;

  const int effectiveRate = std::max(8000, sampleRate);
  QHash<quint64, TrackEqFilter> filters;
  for (const AudioTrack &track : tracks) {
    if (!track.muted && !track.effects.equalizerIsFlat()) {
      TrackEqFilter filter;
      filter.configure(track.effects, effectiveRate);
      filters.insert(track.id, filter);
    }
  }

  QTemporaryFile rawPcm(QDir(outInfo.absolutePath()).filePath(
      QStringLiteral(".audioeditor-pcm-XXXXXX.f32le")));
  if (!rawPcm.open()) {
    result.error = QStringLiteral("Could not create temporary render in %1")
                       .arg(outInfo.absolutePath());
    return result;
  }

  std::vector<float> outputChunk;
  std::vector<float> trackBuf;
  double peak = 0.0;

  for (qint64 cursor = 0; cursor < totalFrames; cursor += kExportChunkFrames) {
    const qint64 count = std::min(kExportChunkFrames, totalFrames - cursor);
    const size_t chunkSampleCount = static_cast<size_t>(count) * AudioSource::kChannels;
    outputChunk.resize(chunkSampleCount);
    float *chunk = outputChunk.data();
    mixSnapshotBlock(tracks, prepared, filters, cursor, count, chunk, trackBuf);
    const qint64 sampleCount = static_cast<qint64>(chunkSampleCount);
    for (qint64 i = 0; i < sampleCount; ++i) {
      const double amplitude = std::abs(static_cast<double>(chunk[i]));
      peak = std::max(peak, amplitude);
      if (amplitude > 1.0) {
        result.clipped = true;
        ++result.overloadedSamples;
      }
      if (options.clippingPolicy == ExportClippingPolicy::HardClip) {
        chunk[i] = std::clamp(chunk[i], -1.0f, 1.0f);
      }
    }
    const qint64 byteCount = static_cast<qint64>(sampleCount * sizeof(float));
    if (rawPcm.write(reinterpret_cast<const char *>(chunk), byteCount) != byteCount) {
      result.error = QStringLiteral("Could not write temporary audio render: %1")
                         .arg(rawPcm.errorString());
      return result;
    }
  }
  result.peakAmplitude = peak;
  if (!rawPcm.flush()) {
    result.error = QStringLiteral("Could not flush temporary audio render: %1")
                       .arg(rawPcm.errorString());
    return result;
  }
  const QString rawPcmPath = rawPcm.fileName();
  rawPcm.close();

  if (result.clipped && options.clippingPolicy == ExportClippingPolicy::WarnAndAbort) {
    result.error = QStringLiteral("Export stopped: peak is %1 dBFS across %2 overloaded samples. "
                                  "Choose a clipping policy or reduce the mix level.")
                       .arg(20.0 * std::log10(peak), 0, 'f', 2)
                       .arg(result.overloadedSamples);
    return result;
  }

  QStringList args = {
      QStringLiteral("-y"),
      QStringLiteral("-v"),
      QStringLiteral("error"),
      QStringLiteral("-f"),
      QStringLiteral("f32le"),
      QStringLiteral("-ar"),
      QString::number(effectiveRate),
      QStringLiteral("-ac"),
      QStringLiteral("2"),
      QStringLiteral("-i"),
      rawPcmPath,
  };
  if (result.clipped && options.clippingPolicy == ExportClippingPolicy::ReduceGain) {
    const double gainDb = 20.0 * std::log10(1.0 / peak);
    args << QStringLiteral("-af") << QStringLiteral("volume=%1dB").arg(gainDb, 0, 'f', 6);
  }
  CommonUi::AudioEncodeOptions encodeOptions;
  encodeOptions.sampleRate = effectiveRate;
  encodeOptions.channels = AudioSource::kChannels;
  encodeOptions.bitsPerSample = automaticOutputDepth(ext, tracks, prepared, effectiveRate);
  args << CommonUi::AudioFormat::ffmpegCodecArgs(tempOut, encodeOptions);
  args << tempOut;

  const CommonUi::ProcessResult proc = CommonUi::ProcessRunner::runSync(
      ffmpeg, args, 0);
  QFile::remove(rawPcmPath);
  if (!proc.succeeded() || !QFileInfo::exists(tempOut)) {
    QFile::remove(tempOut);
    result.error = proc.standardError.trimmed().isEmpty()
                       ? (proc.errorString.isEmpty() ? QStringLiteral("ffmpeg export failed")
                                                     : proc.errorString)
                       : proc.standardError.trimmed();
    return result;
  }

  if (!options.metadata.isEmpty()) {
    TrackMetadata metadata = options.metadata;
    metadata.stripInvalidatedAudioTags();
    const CommonUi::AudioMetadataWriteResult writeResult =
        CommonUi::AudioMetadataIo::write(tempOut, metadata, /*atomic=*/false,
                                         /*preserveMtime=*/false);
    if (!writeResult.ok) {
      QFile::remove(tempOut);
      result.error = writeResult.error.isEmpty()
                         ? QStringLiteral("Could not write export metadata")
                         : writeResult.error;
      return result;
    }
    result.warnings = writeResult.unsupportedFields;
    const CommonUi::AudioMetadataVerification verification =
        CommonUi::AudioMetadataIo::verify(tempOut, metadata, writeResult.unsupportedFields);
    if (!verification.ok) {
      QFile::remove(tempOut);
      result.error = QStringLiteral("Export metadata verification failed: %1")
                         .arg(verification.mismatches.join(QStringLiteral("; ")));
      return result;
    }
    result.warnings.append(verification.warnings);
  }

  const CommonUi::AudioFormatInfo writtenFormat = CommonUi::AudioFormat::probeFile(tempOut);
  const int expectedDepth = encodeOptions.bitsPerSample;
  if (!writtenFormat.isValid() || writtenFormat.sampleRate != effectiveRate ||
      writtenFormat.channels != AudioSource::kChannels ||
      (ext == QLatin1String("flac") && expectedDepth > 0 &&
       writtenFormat.bitsPerSample != expectedDepth)) {
    QFile::remove(tempOut);
    result.error = QStringLiteral("Encoded audio settings did not match the requested export "
                                  "format (expected %1 Hz, %2 channels, %3-bit; got %4).")
                       .arg(effectiveRate)
                       .arg(AudioSource::kChannels)
                       .arg(expectedDepth)
                       .arg(writtenFormat.summaryText());
    return result;
  }

  std::unique_ptr<CommonUi::FileMtimeGuard> mtimeGuard;
  if (options.preserveMtime && QFileInfo::exists(options.outputPath)) {
    mtimeGuard = std::make_unique<CommonUi::FileMtimeGuard>(options.outputPath);
  }

  if (QFileInfo::exists(options.outputPath)) {
    const QString backup = outInfo.absolutePath() + QStringLiteral("/.audioeditor-backup-") +
                           QString::number(QRandomGenerator::global()->generate64(), 16);
    if (!QFile::rename(options.outputPath, backup)) {
      if (mtimeGuard) {
        mtimeGuard->dismiss();
      }
      QFile::remove(tempOut);
      result.error = QStringLiteral("Could not replace existing file: %1").arg(options.outputPath);
      return result;
    }
    if (!QFile::rename(tempOut, options.outputPath)) {
      if (mtimeGuard) {
        mtimeGuard->dismiss();
      }
      QFile::remove(tempOut);
      if (!QFile::rename(backup, options.outputPath)) {
        result.error = QStringLiteral("Could not move exported file to %1, and could not restore "
                                      "the previous file. Its backup remains at %2.")
                           .arg(options.outputPath, backup);
      } else {
        result.error = QStringLiteral("Could not move exported file to %1; the previous file was "
                                      "restored.")
                           .arg(options.outputPath);
      }
      return result;
    }
    if (!QFile::remove(backup)) {
      result.warnings.append(QStringLiteral("Could not remove previous-file backup %1").arg(backup));
    }
  } else if (!QFile::rename(tempOut, options.outputPath)) {
    QFile::remove(tempOut);
    result.error = QStringLiteral("Could not write %1").arg(options.outputPath);
    return result;
  }

  result.ok = true;
  return result;
}

void exportClipsAsync(QObject *context, const TimelineDocument &timeline,
                      const ExportOptions &options,
                      std::function<void(ExportResult)> done) {
  if (!context) {
    return;
  }
  const TimelineDocument::Snapshot snapshot = timeline.mixSnapshot();
  const int rate = timeline.sampleRate();

  auto *watcher = new QFutureWatcher<ExportResult>(context);
  QObject::connect(watcher, &QFutureWatcher<ExportResult>::finished, context,
                   [watcher, done = std::move(done)]() {
                     ExportResult res = watcher->result();
                     watcher->deleteLater();
                     if (done) {
                       done(std::move(res));
                     }
                   });
  watcher->setFuture(QtConcurrent::run([tracks = snapshot.tracks, clips = snapshot.clips, rate,
                                        options]() {
    return exportSnapshotSync(tracks, clips, rate, options);
  }));
}

} // namespace AudioExporter
