#include "../src/audio/audio_decoder.h"
#include "../src/audio/audio_exporter.h"
#include "../src/audio/clip_playback_engine.h"
#include "../src/audio/clip_timeline.h"
#include "../src/audio/tag_metadata.h"

#include <common-qt/process_runner.h>

#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

#include <cmath>
#include <optional>
#include <vector>

class AudioIoTest : public QObject {
  Q_OBJECT

private slots:
  void roundTripsWavAndMp3ThroughDecoderAndExporter();
  void exportRespectsMultiTrackMuteAndEqualizer();
  void exportAppliesAmplifyGainRegions();
  void sourceRecordsPeaksAboveFullScale();
  void masterVolumeDecidesWhetherTheMixIsReportedAsClipping();
  void isolatedOvershootIsNotReportedAsClipping();
  void flacCutPreservesDecodedPcmExactly();
  void clippingPoliciesAreExplicitAndCheckedBeforeCommit();
};

void AudioIoTest::roundTripsWavAndMp3ThroughDecoderAndExporter() {
  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
    QSKIP("ffmpeg is required for audio I/O round-trip test");
  }

  QTemporaryDir dir;
  QVERIFY(dir.isValid());

  constexpr int kRate = 48000;
  constexpr qint64 kFrames = 24000;
  std::vector<float> pcm(static_cast<size_t>(kFrames) * 2);
  for (qint64 i = 0; i < kFrames; ++i) {
    const float v = 0.4f * static_cast<float>(std::sin(2.0 * M_PI * 440.0 * i / kRate));
    pcm[static_cast<size_t>(i * 2)] = v;
    pcm[static_cast<size_t>(i * 2 + 1)] = v;
  }
  auto source = AudioSource::fromInterleaved(QStringLiteral("seed.wav"),
                                             QStringLiteral("Seed"), kRate, std::move(pcm));

  TimelineDocument doc;
  doc.setSampleRate(kRate);
  doc.appendSource(source);

  const QString wavPath = dir.filePath(QStringLiteral("out.wav"));
  ExportOptions wavOpts;
  wavOpts.outputPath = wavPath;
  const ExportResult wavExport = AudioExporter::exportClipsSync(doc.clips(), kRate, wavOpts);
  QVERIFY2(wavExport.ok, qPrintable(wavExport.error));
  QVERIFY(QFileInfo::exists(wavPath));

  const DecodeResult wavDecoded = AudioDecoder::decodeFileSync(wavPath, kRate);
  QVERIFY2(wavDecoded.ok, qPrintable(wavDecoded.error));
  QCOMPARE(wavDecoded.source->totalFrames(), kFrames);
  QVERIFY(wavDecoded.source->originalFormat.isValid());
  QCOMPARE(wavDecoded.source->originalFormat.sampleRate, kRate);
  QCOMPARE(wavDecoded.source->originalFormat.channels, 2);

  const QString mono441Path = dir.filePath(QStringLiteral("mono-44100.wav"));
  const CommonUi::ProcessResult mono441 = CommonUi::ProcessRunner::runSync(
      QStandardPaths::findExecutable(QStringLiteral("ffmpeg")),
      {QStringLiteral("-y"), QStringLiteral("-f"), QStringLiteral("lavfi"),
       QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=44100"),
       QStringLiteral("-t"), QStringLiteral("0.1"), QStringLiteral("-ac"), QStringLiteral("1"),
       QStringLiteral("-c:a"), QStringLiteral("pcm_s16le"), mono441Path},
      10000);
  QVERIFY2(mono441.succeeded(), qPrintable(mono441.standardError));
  const DecodeResult autoRate = AudioDecoder::decodeFileSync(mono441Path, 0);
  QVERIFY2(autoRate.ok, qPrintable(autoRate.error));
  QCOMPARE(autoRate.source->sampleRate, 44100);
  QCOMPARE(autoRate.source->originalFormat.sampleRate, 44100);
  QCOMPARE(autoRate.source->originalFormat.channels, 1);
  QCOMPARE(autoRate.source->originalFormat.bitsPerSample, 16);

  const QString mp3Path = dir.filePath(QStringLiteral("tagged.mp3"));
  ExportOptions mp3Opts;
  mp3Opts.outputPath = mp3Path;
  mp3Opts.metadata.setTitle(QStringLiteral("Test Song"));
  mp3Opts.metadata.setArtist(QStringLiteral("Test Artist"));
  const ExportResult mp3Export = AudioExporter::exportClipsSync(doc.clips(), kRate, mp3Opts);
  QVERIFY2(mp3Export.ok, qPrintable(mp3Export.error));

  const DecodeResult mp3Decoded = AudioDecoder::decodeFileSync(mp3Path, kRate);
  QVERIFY2(mp3Decoded.ok, qPrintable(mp3Decoded.error));
  QCOMPARE(mp3Decoded.source->metadata.title(), QStringLiteral("Test Song"));
  QCOMPARE(mp3Decoded.source->metadata.artist(), QStringLiteral("Test Artist"));
}

void AudioIoTest::exportRespectsMultiTrackMuteAndEqualizer() {
  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
    QSKIP("ffmpeg is required for multi-track export test");
  }

  QTemporaryDir dir;
  QVERIFY(dir.isValid());

  constexpr int kRate = 48000;
  constexpr qint64 kFrames = 12000;
  std::vector<float> loudPcm(static_cast<size_t>(kFrames) * 2, 0.4f);
  std::vector<float> quietPcm(static_cast<size_t>(kFrames) * 2);
  for (qint64 i = 0; i < kFrames; ++i) {
    const float v = 0.2f * static_cast<float>(std::sin(2.0 * M_PI * 1000.0 * i / kRate));
    quietPcm[static_cast<size_t>(i * 2)] = v;
    quietPcm[static_cast<size_t>(i * 2 + 1)] = v;
  }

  auto track1Src = AudioSource::fromInterleaved(QStringLiteral("t1.wav"), QStringLiteral("T1"),
                                                kRate, std::move(loudPcm));
  auto track2Src = AudioSource::fromInterleaved(QStringLiteral("t2.wav"), QStringLiteral("T2"),
                                                kRate, std::move(quietPcm));

  TimelineDocument doc;
  doc.setSampleRate(kRate);
  const quint64 t1 = doc.defaultTrackId();
  doc.appendSource(track1Src, t1);
  doc.setTrackMuted(t1, true);

  const quint64 c2 = doc.appendSourceToNewTrack(track2Src);
  const quint64 t2 = doc.clipById(c2)->trackId;
  CommonUi::AudioEffects fx = CommonUi::AudioEffects::flat();
  fx.preampDb = 6.0;
  doc.setTrackEffects(t2, fx);

  const QString outPath = dir.filePath(QStringLiteral("multi.wav"));
  ExportOptions opts;
  opts.outputPath = outPath;
  const ExportResult exported =
      AudioExporter::exportSnapshotSync(doc.tracks(), doc.clips(), kRate, opts);
  QVERIFY2(exported.ok, qPrintable(exported.error));

  const DecodeResult decoded = AudioDecoder::decodeFileSync(outPath, kRate);
  QVERIFY2(decoded.ok, qPrintable(decoded.error));
  float peak = 0.0f;
  for (float s : decoded.source->samples) {
    peak = std::max(peak, std::abs(s));
  }
  // Track 1 (DC 0.4) is muted; Track 2 (0.2 sine + 6 dB preamp) peaks near 0.4.
  QVERIFY(peak > 0.32f && peak < 0.48f);
}

void AudioIoTest::exportAppliesAmplifyGainRegions() {
  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
    QSKIP("ffmpeg is required for the gain-region export test");
  }

  QTemporaryDir dir;
  QVERIFY(dir.isValid());

  constexpr int kRate = 48000;
  constexpr qint64 kFrames = 4800;
  std::vector<float> pcm(static_cast<size_t>(kFrames) * 2, 0.2f);
  auto source = AudioSource::fromInterleaved(QStringLiteral("gain-region.wav"),
                                             QStringLiteral("Gain region"), kRate,
                                             std::move(pcm));

  TimelineDocument doc;
  doc.setSampleRate(kRate);
  const quint64 id = doc.appendSource(source);
  const quint64 trackId = doc.clipById(id)->trackId;
  QVERIFY(doc.amplifyRange(kFrames / 4, kFrames * 3 / 4, 6.0206, trackId));

  const QString outPath = dir.filePath(QStringLiteral("gain-region-out.wav"));
  ExportOptions opts;
  opts.outputPath = outPath;
  const ExportResult exported = AudioExporter::exportClipsSync(doc.clips(), kRate, opts);
  QVERIFY2(exported.ok, qPrintable(exported.error));

  const DecodeResult decoded = AudioDecoder::decodeFileSync(outPath, kRate);
  QVERIFY2(decoded.ok, qPrintable(decoded.error));
  QCOMPARE(decoded.source->totalFrames(), kFrames);

  auto peakBetween = [&decoded](qint64 from, qint64 to) {
    float peak = 0.0f;
    for (qint64 f = from; f < to; ++f) {
      peak = std::max(peak, std::abs(decoded.source->samples[static_cast<size_t>(f * 2)]));
    }
    return peak;
  };
  QVERIFY(std::abs(peakBetween(0, kFrames / 4) - 0.2f) < 0.02f);
  QVERIFY(std::abs(peakBetween(kFrames / 4, kFrames * 3 / 4) - 0.4f) < 0.02f);
  QVERIFY(std::abs(peakBetween(kFrames * 3 / 4, kFrames) - 0.2f) < 0.02f);
}

void AudioIoTest::sourceRecordsPeaksAboveFullScale() {
  // Float sources (Audacity 32-bit exports, limited masters) keep samples above
  // 0 dBFS verbatim; the import warning needs that peak, which the bucket
  // extrema in the peak pyramid do not expose.
  std::vector<float> hotPcm = {1.4f, -0.5f, 0.5f, -1.2f, 0.1f, 0.1f};
  const auto hot = AudioSource::fromInterleaved(QStringLiteral("hot.wav"), QStringLiteral("Hot"),
                                               48000, std::move(hotPcm));
  QCOMPARE(hot->peakAmplitude, 1.4f);
  QVERIFY(hot->exceedsFullScale());
  QVERIFY(hot->peakDbfs() > 2.9 && hot->peakDbfs() < 3.0);

  const auto quiet = AudioSource::fromInterleaved(QStringLiteral("quiet.wav"),
                                                  QStringLiteral("Quiet"), 48000,
                                                  std::vector<float>(8, 0.25f));
  QCOMPARE(quiet->peakAmplitude, 0.25f);
  QVERIFY(!quiet->exceedsFullScale());
  QVERIFY(quiet->peakDbfs() < -12.0 && quiet->peakDbfs() > -12.1);
}

void AudioIoTest::masterVolumeDecidesWhetherTheMixIsReportedAsClipping() {
  // A mix peaking at +3 dBFS: still over full scale at 100 %, but the same mix
  // fits at 70 %, which is what makes the Vol slider a remedy instead of a
  // volume knob on an already hard-limited signal.
  constexpr qint64 kFrames = 1000;
  std::vector<float> hotMix(static_cast<size_t>(kFrames) * 2, 0.0f);
  for (size_t i = 0; i < hotMix.size(); i += 8) {
    hotMix[i] = 1.4f;
    hotMix[i + 1] = -1.4f;
  }

  std::vector<float> atFull = hotMix;
  const ClipPlaybackEngine::GainReport full =
      ClipPlaybackEngine::applyMasterGain(atFull.data(), kFrames, 100);
  QVERIFY(full.peak > 1.39f && full.peak < 1.41f);
  QCOMPARE(full.overFullScale, kFrames / 2);

  std::vector<float> atSeventy = hotMix;
  const ClipPlaybackEngine::GainReport reduced =
      ClipPlaybackEngine::applyMasterGain(atSeventy.data(), kFrames, 70);
  QCOMPARE(reduced.overFullScale, qint64(0));
  QVERIFY(reduced.peak < 1.0f);
  QVERIFY(atSeventy[0] < 1.0f);
  // Gain is applied in place, before the sink encoder clamps.
  QVERIFY(std::abs(atSeventy[0] - 0.98f) < 0.01f);
}

void AudioIoTest::isolatedOvershootIsNotReportedAsClipping() {
  constexpr qint64 kFrames = 1000;
  // A single over-full-scale sample is resampler/codec overshoot, not limiting.
  std::vector<float> stray(static_cast<size_t>(kFrames) * 2, 0.5f);
  stray[20] = 1.2f;
  const ClipPlaybackEngine::GainReport strayReport =
      ClipPlaybackEngine::applyMasterGain(stray.data(), kFrames, 100);
  QCOMPARE(strayReport.overFullScale, qint64(1));
  QVERIFY(!ClipPlaybackEngine::clippingPeakDb(strayReport).has_value());

  // A run of over-full-scale samples is the real thing, reported in dBFS.
  std::vector<float> sustained(static_cast<size_t>(kFrames) * 2, 0.5f);
  for (int i = 0; i < 8; ++i) {
    sustained[static_cast<size_t>(i)] = 1.2f;
  }
  const ClipPlaybackEngine::GainReport sustainedReport =
      ClipPlaybackEngine::applyMasterGain(sustained.data(), kFrames, 100);
  QCOMPARE(sustainedReport.overFullScale, qint64(8));
  const std::optional<double> peakDb = ClipPlaybackEngine::clippingPeakDb(sustainedReport);
  QVERIFY(peakDb.has_value());
  QVERIFY2(*peakDb > 1.5 && *peakDb < 1.6, qPrintable(QString::number(*peakDb)));
}

void AudioIoTest::flacCutPreservesDecodedPcmExactly() {
  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
    QSKIP("ffmpeg required for FLAC fidelity test");
  }
  QTemporaryDir dir;
  QVERIFY(dir.isValid());

  constexpr int kRate = 44100;
  constexpr qint64 kFrames = 4096;
  std::vector<qint16> sourceSamples(static_cast<size_t>(kFrames) * 2);
  QByteArray raw(static_cast<qsizetype>(sourceSamples.size() * sizeof(qint16)), Qt::Uninitialized);
  auto *rawSamples = reinterpret_cast<qint16 *>(raw.data());
  for (qint64 frame = 0; frame < kFrames; ++frame) {
    const qint16 left = static_cast<qint16>((frame * 1543) % 65536 - 32768);
    const qint16 right = static_cast<qint16>(-left);
    sourceSamples[static_cast<size_t>(frame) * 2] = left;
    sourceSamples[static_cast<size_t>(frame) * 2 + 1] = right;
    rawSamples[static_cast<size_t>(frame) * 2] = left;
    rawSamples[static_cast<size_t>(frame) * 2 + 1] = right;
  }
  const QString rawPath = dir.filePath(QStringLiteral("fixture.s16le"));
  QFile rawFile(rawPath);
  QVERIFY(rawFile.open(QIODevice::WriteOnly));
  QCOMPARE(rawFile.write(raw), qint64(raw.size()));
  rawFile.close();

  const QString input = dir.filePath(QStringLiteral("source.flac"));
  const CommonUi::ProcessResult encoded = CommonUi::ProcessRunner::runSync(
      QStandardPaths::findExecutable(QStringLiteral("ffmpeg")),
      {QStringLiteral("-y"), QStringLiteral("-f"), QStringLiteral("s16le"),
       QStringLiteral("-ar"), QString::number(kRate), QStringLiteral("-ac"), QStringLiteral("2"),
       QStringLiteral("-i"), rawPath, QStringLiteral("-c:a"), QStringLiteral("flac"),
       QStringLiteral("-sample_fmt"), QStringLiteral("s16"), QStringLiteral("-bits_per_raw_sample"),
       QStringLiteral("16"), input},
      10000);
  QVERIFY2(encoded.succeeded(), qPrintable(encoded.standardError));

  const DecodeResult decoded = AudioDecoder::decodeFileSync(input, 0);
  QVERIFY2(decoded.ok, qPrintable(decoded.error));
  QCOMPARE(decoded.source->originalFormat.sampleRate, kRate);
  QCOMPARE(decoded.source->originalFormat.bitsPerSample, 16);

  AudioClip cut = AudioClip{};
  cut.id = 1;
  cut.trackId = 1;
  cut.source = decoded.source;
  cut.sourceStartFrame = 137;
  cut.sourceFrameCount = kFrames - 137 - 251;
  cut.timelineStartFrame = 0;
  const QString output = dir.filePath(QStringLiteral("cut.flac"));
  ExportOptions options;
  options.outputPath = output;
  const ExportResult exported = AudioExporter::exportClipsSync({cut}, kRate, options);
  QVERIFY2(exported.ok, qPrintable(exported.error));

  const DecodeResult cutDecoded = AudioDecoder::decodeFileSync(output, 0);
  QVERIFY2(cutDecoded.ok, qPrintable(cutDecoded.error));
  QCOMPARE(cutDecoded.source->samples.size(),
           static_cast<size_t>(cut.sourceFrameCount * AudioSource::kChannels));
  for (qint64 frame = 0; frame < cut.sourceFrameCount; ++frame) {
    const size_t actual = static_cast<size_t>(frame) * 2;
    const size_t expected = static_cast<size_t>(frame + cut.sourceStartFrame) * 2;
    QCOMPARE(cutDecoded.source->samples[actual], decoded.source->samples[expected]);
    QCOMPARE(cutDecoded.source->samples[actual + 1], decoded.source->samples[expected + 1]);
  }
  QCOMPARE(cutDecoded.source->originalFormat.bitsPerSample, 16);
}

void AudioIoTest::clippingPoliciesAreExplicitAndCheckedBeforeCommit() {
  if (QStandardPaths::findExecutable(QStringLiteral("ffmpeg")).isEmpty()) {
    QSKIP("ffmpeg required for clipping policy test");
  }
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  auto hot = AudioSource::fromInterleaved(QStringLiteral("hot.wav"), QStringLiteral("Hot"), 48000,
                                          std::vector<float>(4000, 1.25f));
  TimelineDocument timeline;
  timeline.setSampleRate(48000);
  timeline.appendSource(hot);

  ExportOptions options;
  options.outputPath = dir.filePath(QStringLiteral("abort.wav"));
  const ExportResult aborted =
      AudioExporter::exportClipsSync(timeline.clips(), 48000, options);
  QVERIFY(!aborted.ok);
  QVERIFY(aborted.clipped);
  QCOMPARE(aborted.overloadedSamples, qint64(4000));
  QVERIFY(!QFileInfo::exists(options.outputPath));

  options.outputPath = dir.filePath(QStringLiteral("reduced.wav"));
  options.clippingPolicy = ExportClippingPolicy::ReduceGain;
  const ExportResult reduced = AudioExporter::exportClipsSync(timeline.clips(), 48000, options);
  QVERIFY2(reduced.ok, qPrintable(reduced.error));
  QVERIFY(reduced.clipped);
  const DecodeResult reducedPcm = AudioDecoder::decodeFileSync(options.outputPath, 0);
  QVERIFY2(reducedPcm.ok, qPrintable(reducedPcm.error));
  QVERIFY(reducedPcm.source->peakAmplitude <= 1.0f);

  options.outputPath = dir.filePath(QStringLiteral("hard-clip.wav"));
  options.clippingPolicy = ExportClippingPolicy::HardClip;
  const ExportResult hard = AudioExporter::exportClipsSync(timeline.clips(), 48000, options);
  QVERIFY2(hard.ok, qPrintable(hard.error));
  const DecodeResult hardPcm = AudioDecoder::decodeFileSync(options.outputPath, 0);
  QVERIFY2(hardPcm.ok, qPrintable(hardPcm.error));
  QVERIFY(hardPcm.source->peakAmplitude <= 1.0f);
}

QTEST_GUILESS_MAIN(AudioIoTest)
#include "audio_io_test.moc"

