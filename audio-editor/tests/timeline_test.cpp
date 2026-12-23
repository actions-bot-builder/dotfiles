#include "../src/audio/audio_source.h"
#include "../src/audio/audio_stretcher.h"
#include "../src/audio/clip_timeline.h"
#include "../src/debuglog.h"
#include "../src/project/project_file.h"

#include <QElapsedTimer>
#include <QThread>
#include <QtConcurrent>
#include <QtTest>

#include <atomic>
#include <cmath>
#include <functional>
#include <vector>

namespace {

std::shared_ptr<AudioSource> constantSource(const QString &name, int sampleRate,
                                            qint64 frames, float leftVal,
                                            float rightVal) {
  std::vector<float> pcm(static_cast<size_t>(frames) * 2);
  for (qint64 i = 0; i < frames; ++i) {
    pcm[static_cast<size_t>(i * 2)] = leftVal;
    pcm[static_cast<size_t>(i * 2 + 1)] = rightVal;
  }
  return AudioSource::fromInterleaved(name, name, sampleRate, std::move(pcm));
}

/// Sample value encodes its own position (value == frame / frames), so a mix
/// reveals which part of the source is being read.
std::shared_ptr<AudioSource> rampSource(const QString &name, int sampleRate,
                                        qint64 frames) {
  std::vector<float> pcm(static_cast<size_t>(frames) * 2);
  for (qint64 i = 0; i < frames; ++i) {
    const float v = static_cast<float>(static_cast<double>(i) /
                                       static_cast<double>(frames));
    pcm[static_cast<size_t>(i * 2)] = v;
    pcm[static_cast<size_t>(i * 2 + 1)] = v;
  }
  return AudioSource::fromInterleaved(name, name, sampleRate, std::move(pcm));
}

/// Sources with a quiet first half and a loud second half: a mix or waveform
/// read that stops early stays quiet, one that spans the slice does not.
std::shared_ptr<AudioSource> steppedSource(const QString &name, int sampleRate,
                                           qint64 frames) {
  std::vector<float> pcm(static_cast<size_t>(frames) * 2);
  for (qint64 i = 0; i < frames; ++i) {
    const float v = i < frames / 2 ? 0.05f : 0.9f;
    pcm[static_cast<size_t>(i * 2)] = v;
    pcm[static_cast<size_t>(i * 2 + 1)] = v;
  }
  return AudioSource::fromInterleaved(name, name, sampleRate, std::move(pcm));
}

std::shared_ptr<AudioSource> sineSource(const QString &name, int sampleRate,
                                        qint64 frames, double freqHz,
                                        float amp = 0.5f) {
  std::vector<float> pcm(static_cast<size_t>(frames) * 2);
  for (qint64 i = 0; i < frames; ++i) {
    const float v = amp * static_cast<float>(
                              std::sin(2.0 * M_PI * freqHz * i / sampleRate));
    pcm[static_cast<size_t>(i * 2)] = v;
    pcm[static_cast<size_t>(i * 2 + 1)] = v;
  }
  return AudioSource::fromInterleaved(name, name, sampleRate, std::move(pcm));
}

struct Segment {
  qint64 frames = 0;
  float value = 0.0f;
};

std::shared_ptr<AudioSource> segmentedSource(const QString &name,
                                             int sampleRate,
                                             const QList<Segment> &segments) {
  qint64 total = 0;
  for (const Segment &seg : segments) {
    total += seg.frames;
  }
  std::vector<float> pcm(static_cast<size_t>(total) * 2);
  qint64 cursor = 0;
  for (const Segment &seg : segments) {
    for (qint64 i = 0; i < seg.frames; ++i) {
      pcm[static_cast<size_t>((cursor + i) * 2)] = seg.value;
      pcm[static_cast<size_t>((cursor + i) * 2 + 1)] = seg.value;
    }
    cursor += seg.frames;
  }
  return AudioSource::fromInterleaved(name, name, sampleRate, std::move(pcm));
}

/// Everything a command snapshot must restore, without the PCM buffers.
/// Id counters are deliberately left out: they only grow, so undo keeps them.
QString serializedState(const TimelineDocument &doc) {
  ProjectData data;
  data.sampleRate = doc.sampleRate();
  data.nextTrackId = 1;
  data.nextClipId = 1;
  data.state = doc.state();
  return ProjectFile::serialize(data);
}

} // namespace

class TimelineTest : public QObject {
  Q_OBJECT

private slots:
  void splitMuteAmplifyAndUndoRedo();
  void splitAtSelectionSplitsTwice();
  void midClipFadeInAndOutAttenuateExactRange();
  void multiTrackStackMuteEqAndCopyPaste();
  void snapFrameAlignsAcrossTracks();
  void crossjoinUsesEqualPowerOverlap();
  void deleteRangeSupportsNonRippleAndRipple();
  void moveRangeMovesFragmentsAcrossTracksAsOneCommand();
  void rangeMoveSnapsToNearbyClipEdges();
  void normalizeReachesTargetPeak();
  void rubberBandStretchesTempoAndPitch();
  void stretchRangeSplitsFragmentAndShiftsNeighbors();
  void slidingStretchCurveInterpolatesAndRendersWithRubberBand();
  void fadeIntensityScalesEnvelope();
  void rapidReconvertWhileMixingHasNoRaces();
  void stretchAutoadjustsTouchingAndNewlyOverlappedClipsOnly();
  void commandPatternUndoesAndRedoesEveryOperation();
  void clipStackOrderMovesGroupsAndUndoes();
  void noOpMutationsAddNoHistory();
  void restoreStateResetsHistoryAndKeepsIdsUnique();
  void debugLoggingSwitchEnablesTheCategory();
  void pendingStretchPreviewReadsTheWholeSliceAtTheAppliedTempo();
  void pendingStretchPreviewFollowsTheTempoCurve();
  void pendingStretchWaveformSpansTheWholeSlice();
  void mixingAPendingStretchStaysCheap();
  void independentStretchesRenderConcurrentlyAndMatchSerialOutput();
  void randomizedEditsKeepModelInvariantsAndUndoExactly();
  void copyRangePreservesPartialFadeIntensity();
  void amplifyRangeAppliesToEveryClipInsideTheRange();
  void amplifyRangeEditsClipInPlace();
  void amplifyRegionRemapsAcrossEdits();
  void gainRegionFollowsTempoCurveThroughTrim();
  void splittingATempoCurveClipCutsWhereTheAudioPlays();
  void curveEditsCutAndKeepTheContour();
  void removeSilenceTrimsOtherTracksLeftAndPreservesLength();
  void removeSilenceWrapsNegativeStartToPreserveLengthAndAppliesOffset();
  void removeSilenceMultiTrackSelectionPaddingRmsAndScope();
  void amplifySilenceBoostsOnlyQuietPartsInsideSelectionUpToBaseline();
  void removeClippingLimitsPeaksReconstructsFlatTopsAndHealsClicks();
};

void TimelineTest::splitMuteAmplifyAndUndoRedo() {
  TimelineDocument doc;
  doc.setSampleRate(48000);
  auto src =
      constantSource(QStringLiteral("tone.wav"), 48000, 48000, 0.25f, -0.25f);
  const quint64 firstId = doc.appendSource(src);
  QCOMPARE(doc.clips().size(), 1);
  QCOMPARE(doc.totalFrames(), qint64(48000));

  QVERIFY(doc.splitClipAt(firstId, 24000));
  QCOMPARE(doc.clips().size(), 2);
  const quint64 leftId = doc.clips().at(0).id;
  const quint64 rightId = doc.clips().at(1).id;
  QCOMPARE(doc.clips().at(0).timelineFrameCount(), qint64(24000));
  QCOMPARE(doc.clips().at(1).timelineStartFrame, qint64(24000));

  QVERIFY(doc.setClipMuted(leftId, true));
  QVERIFY(doc.setClipGainDb(rightId, 6.0206));

  std::vector<float> buf(200 * 2);
  doc.mixBlock(1000, 200, buf.data());
  QCOMPARE(buf[0], 0.0f);

  doc.mixBlock(25000, 200, buf.data());
  QVERIFY(std::abs(buf[0] - 0.5f) < 0.01f);
  QVERIFY(std::abs(buf[1] + 0.5f) < 0.01f);

  doc.undoStack()->undo();
  doc.undoStack()->undo();
  doc.mixBlock(1000, 200, buf.data());
  QVERIFY(std::abs(buf[0] - 0.25f) < 1e-4f);

  doc.undoStack()->undo();
  QCOMPARE(doc.clips().size(), 1);
}

void TimelineTest::splitAtSelectionSplitsTwice() {
  TimelineDocument doc;
  doc.setSampleRate(1000);
  auto src = constantSource(QStringLiteral("tone.wav"), 1000, 1000, 0.5f, 0.5f);
  doc.appendSource(src);

  QVERIFY(doc.splitAtSelection(250, 750));
  QCOMPARE(doc.clips().size(), 3);
  QCOMPARE(doc.clips().at(0).timelineStartFrame, qint64(0));
  QCOMPARE(doc.clips().at(0).timelineEndFrame(), qint64(250));
  QCOMPARE(doc.clips().at(1).timelineStartFrame, qint64(250));
  QCOMPARE(doc.clips().at(1).timelineEndFrame(), qint64(750));
  QCOMPARE(doc.clips().at(2).timelineStartFrame, qint64(750));
  QCOMPARE(doc.clips().at(2).timelineEndFrame(), qint64(1000));

  doc.undoStack()->undo();
  QCOMPARE(doc.clips().size(), 1);
}

void TimelineTest::midClipFadeInAndOutAttenuateExactRange() {
  TimelineDocument doc;
  doc.setSampleRate(1000);
  auto src = constantSource(QStringLiteral("tone.wav"), 1000, 1000, 1.0f, 1.0f);
  const quint64 id = doc.appendSource(src);

  QVERIFY(doc.applyFadeToRange(300, 500, false, FadeCurve::Linear));
  std::vector<float> buf(2);

  doc.mixBlock(100, 1, buf.data());
  QCOMPARE(buf[0], 1.0f);
  doc.mixBlock(400, 1, buf.data());
  QVERIFY(std::abs(buf[0] - 0.5f) < 0.02f);
  doc.mixBlock(700, 1, buf.data());
  QCOMPARE(buf[0], 1.0f);

  QVERIFY(doc.applyFadeToRange(600, 800, true, FadeCurve::Linear));
  doc.mixBlock(600, 1, buf.data());
  QVERIFY(std::abs(buf[0]) < 0.02f);
  doc.mixBlock(700, 1, buf.data());
  QVERIFY(std::abs(buf[0] - 0.5f) < 0.02f);
  doc.mixBlock(900, 1, buf.data());
  QCOMPARE(buf[0], 1.0f);

  QVERIFY(doc.splitClipAt(id, 400));
  QCOMPARE(doc.clips().size(), 2);
  QVERIFY(!doc.clips().at(0).customFades.isEmpty());
  QVERIFY(!doc.clips().at(1).customFades.isEmpty());
}

void TimelineTest::multiTrackStackMuteEqAndCopyPaste() {
  TimelineDocument doc;
  doc.setSampleRate(48000);
  auto a = constantSource(QStringLiteral("a.wav"), 48000, 1000, 0.2f, 0.2f);
  auto b = constantSource(QStringLiteral("b.wav"), 48000, 1000, 0.3f, 0.3f);

  const quint64 track1 = doc.defaultTrackId();
  doc.appendSource(a, track1);
  const quint64 clipB = doc.appendSourceToNewTrack(b);
  const quint64 track2 = doc.clipById(clipB)->trackId;
  QCOMPARE(doc.tracks().size(), 2);
  QVERIFY(track1 != track2);

  std::vector<float> buf(2);
  doc.mixBlock(100, 1, buf.data());
  QVERIFY(std::abs(buf[0] - 0.5f) < 1e-4f);

  QVERIFY(doc.setTrackMuted(track1, true));
  doc.mixBlock(100, 1, buf.data());
  QVERIFY(std::abs(buf[0] - 0.3f) < 1e-4f);
  QVERIFY(doc.setTrackMuted(track1, false));

  CommonUi::AudioEffects fx = CommonUi::AudioEffects::flat();
  fx.preampDb = 6.0206;
  QVERIFY(doc.setTrackEffects(track2, fx));
  doc.mixBlock(100, 1, buf.data());
  QVERIFY(std::abs(buf[0] - 0.8f) < 0.02f);

  const quint64 track3 = doc.addTrack();
  const QList<AudioClip> copied = doc.copyRange(100, 500, track1);
  QCOMPARE(copied.size(), 1);
  QCOMPARE(copied.first().timelineFrameCount(), qint64(400));
  QVERIFY(doc.pasteClips(copied, 200, track3));
  QCOMPARE(doc.clipsOnTrack(track3).size(), 1);
  QCOMPARE(doc.clipsOnTrack(track3).first().timelineStartFrame, qint64(200));
  QCOMPARE(doc.clipsOnTrack(track3).first().timelineEndFrame(), qint64(600));
}

void TimelineTest::snapFrameAlignsAcrossTracks() {
  TimelineDocument doc;
  doc.setSampleRate(1000);
  auto a = constantSource(QStringLiteral("a.wav"), 1000, 1000, 0.2f, 0.2f);
  auto b = constantSource(QStringLiteral("b.wav"), 1000, 500, 0.2f, 0.2f);

  const quint64 clipA = doc.appendSource(a);
  const quint64 clipB = doc.appendSourceToNewTrack(b);
  QVERIFY(doc.clipById(clipA)->trackId != doc.clipById(clipB)->trackId);

  qint64 snapEdge = -1;
  QCOMPARE(doc.snapFrameForMove(clipB, 990, 20, &snapEdge), qint64(1000));
  QCOMPARE(snapEdge, qint64(1000));

  QCOMPARE(doc.snapFrameForMove(clipB, 492, 20, &snapEdge), qint64(500));
  QCOMPARE(snapEdge, qint64(1000));

  QCOMPARE(doc.snapFrameForMove(clipB, 950, 20, &snapEdge), qint64(950));
  QCOMPARE(snapEdge, qint64(-1));
}

void TimelineTest::crossjoinUsesEqualPowerOverlap() {
  TimelineDocument doc;
  doc.setSampleRate(1000);
  auto a = constantSource(QStringLiteral("a.wav"), 1000, 1000, 1.0f, 1.0f);
  auto b = constantSource(QStringLiteral("b.wav"), 1000, 1000, 1.0f, 1.0f);
  const quint64 idA = doc.appendSource(a);
  const quint64 idB = doc.appendSource(b);

  QVERIFY(doc.crossjoinClips(idA, idB, 400));
  QCOMPARE(doc.totalFrames(), qint64(1600));
  QCOMPARE(doc.clipById(idB)->timelineStartFrame, qint64(600));
  QCOMPARE(doc.clipById(idA)->fadeOutCurve, FadeCurve::EqualPower);
  QCOMPARE(doc.clipById(idB)->fadeInCurve, FadeCurve::EqualPower);

  std::vector<float> mid(2);
  doc.mixBlock(800, 1, mid.data());
  QVERIFY(mid[0] > 1.3f && mid[0] < 1.5f);
}

void TimelineTest::deleteRangeSupportsNonRippleAndRipple() {
  TimelineDocument doc;
  doc.setSampleRate(1000);
  auto src =
      constantSource(QStringLiteral("track.wav"), 1000, 1000, 0.5f, 0.5f);
  doc.appendSource(src);

  QVERIFY(doc.deleteRange(200, 500, false));
  QCOMPARE(doc.clips().size(), 2);
  QCOMPARE(doc.clips().at(0).timelineEndFrame(), qint64(200));
  QCOMPARE(doc.clips().at(1).timelineStartFrame, qint64(500));
  QCOMPARE(doc.totalFrames(), qint64(1000));

  doc.undoStack()->undo();
  QCOMPARE(doc.clips().size(), 1);

  QVERIFY(doc.deleteRange(200, 500, true));
  QCOMPARE(doc.clips().size(), 2);
  QCOMPARE(doc.clips().at(1).timelineStartFrame, qint64(200));
  QCOMPARE(doc.totalFrames(), qint64(700));
}

void TimelineTest::moveRangeMovesFragmentsAcrossTracksAsOneCommand() {
  TimelineDocument doc;
  doc.setSampleRate(100);
  const auto source =
      constantSource(QStringLiteral("range.wav"), 100, 100, 0.5f, 0.5f);
  const quint64 firstTrack = doc.defaultTrackId();
  const quint64 firstClip = doc.insertSourceAt(source, 0, firstTrack);
  const quint64 secondTrack = doc.addTrack();
  const quint64 secondClip = doc.insertSourceAt(source, 40, secondTrack);
  const quint64 thirdTrack = doc.addTrack();
  const quint64 thirdClip = doc.insertSourceAt(source, 200, thirdTrack);
  const QString before = serializedState(doc);
  const int undoCount = doc.undoStack()->count();

  QVERIFY(doc.moveRangeBy(20, 80, {firstTrack, secondTrack}, 100));
  QCOMPARE(doc.undoStack()->count(), undoCount + 1);
  QCOMPARE(doc.clips().size(), 6);
  QCOMPARE(doc.clipById(firstClip)->timelineStartFrame, qint64(0));
  QCOMPARE(doc.clipById(firstClip)->timelineEndFrame(), qint64(20));
  QCOMPARE(doc.clipById(secondClip)->timelineStartFrame, qint64(80));
  QCOMPARE(doc.clipById(secondClip)->timelineEndFrame(), qint64(140));
  QCOMPARE(doc.clipById(thirdClip)->timelineStartFrame, qint64(200));

  int movedFirstTrack = 0;
  int movedSecondTrack = 0;
  for (const AudioClip &clip : doc.clips()) {
    if (clip.trackId == firstTrack && clip.timelineStartFrame == 120) {
      QCOMPARE(clip.timelineEndFrame(), qint64(180));
      movedFirstTrack++;
    }
    if (clip.trackId == secondTrack && clip.timelineStartFrame == 140) {
      QCOMPARE(clip.timelineEndFrame(), qint64(180));
      movedSecondTrack++;
    }
  }
  QCOMPARE(movedFirstTrack, 1);
  QCOMPARE(movedSecondTrack, 1);

  const QString after = serializedState(doc);
  doc.undoStack()->undo();
  QCOMPARE(serializedState(doc), before);
  doc.undoStack()->redo();
  QCOMPARE(serializedState(doc), after);
}

void TimelineTest::rangeMoveSnapsToNearbyClipEdges() {
  TimelineDocument doc;
  doc.setSampleRate(100);
  const auto source =
      constantSource(QStringLiteral("snap-range.wav"), 100, 100, 0.2f, 0.2f);
  const quint64 trackId = doc.defaultTrackId();
  doc.insertSourceAt(source, 0, trackId);
  doc.insertSourceAt(source, 200, trackId);

  qint64 snapEdge = -1;
  QCOMPARE(doc.snapDeltaForRangeMove(200, 250, {trackId}, -95, 10, &snapEdge),
           qint64(-100));
  QCOMPARE(snapEdge, qint64(100));
  QCOMPARE(doc.snapDeltaForRangeMove(200, 250, {trackId}, -80, 10, &snapEdge),
           qint64(-80));
  QCOMPARE(snapEdge, qint64(-1));
}

void TimelineTest::normalizeReachesTargetPeak() {
  TimelineDocument doc;
  doc.setSampleRate(1000);
  auto src =
      constantSource(QStringLiteral("quiet.wav"), 1000, 500, 0.25f, -0.25f);
  const quint64 id = doc.appendSource(src);
  QVERIFY(doc.normalizeClip(id, -6.0206));
  QVERIFY(std::abs(doc.clipById(id)->gainDb - 6.0206) < 0.05);
}

void TimelineTest::rubberBandStretchesTempoAndPitch() {
  auto src = sineSource(QStringLiteral("sine.wav"), 48000, 48000, 440.0, 0.5f);
  const StretchResult stretched = AudioStretcher::stretch(
      src->samples.data(), 0, src->totalFrames(), 48000, 2.0, 3.0);
  QVERIFY(!stretched.cancelled);
  QVERIFY(stretched.samples && !stretched.samples->empty());
  const qint64 outFrames = static_cast<qint64>(stretched.samples->size() / 2);
  QVERIFY(std::abs(outFrames - 24000) < 2500);
}

void TimelineTest::stretchRangeSplitsFragmentAndShiftsNeighbors() {
  TimelineDocument doc;
  doc.setSampleRate(1000);
  auto src = constantSource(QStringLiteral("song.wav"), 1000, 1000, 0.5f, 0.5f);
  doc.appendSource(src);

  quint64 midId = 0;
  qint64 newStart = 0;
  qint64 newEnd = 0;
  QVERIFY(doc.stretchRange(250, 750, 2.0, 0.0, doc.defaultTrackId(), &midId,
                           &newStart, &newEnd));
  QCOMPARE(doc.clips().size(), 3);
  QCOMPARE(doc.clips().at(0).timelineStartFrame, qint64(0));
  QCOMPARE(doc.clips().at(0).timelineEndFrame(), qint64(250));
  QVERIFY(!doc.clips().at(0).hasStretch());

  const AudioClip *mid = doc.clipById(midId);
  QVERIFY(mid != nullptr);
  QCOMPARE(mid->timelineStartFrame, qint64(250));
  QVERIFY(mid->hasStretchCurve());
  QCOMPARE(mid->stretchCurve.size(), 2);
  QCOMPARE(mid->stretchCurve.first().tempoRatio, 1.0);
  QCOMPARE(mid->stretchCurve.last().tempoRatio, 2.0);
  QVERIFY(!doc.clips().at(2).hasStretch());
  QCOMPARE(doc.clips().at(2).timelineStartFrame, mid->timelineEndFrame());

  doc.undoStack()->undo();
  QCOMPARE(doc.clips().size(), 1);
  QVERIFY(!doc.clips().first().hasStretch());
}

void TimelineTest::slidingStretchCurveInterpolatesAndRendersWithRubberBand() {
  const QList<StretchCurveNode> linear = {
      {0.0, 1.0, 0.0},
      {1.0, 2.0, 6.0},
  };
  QVERIFY(std::abs(AudioClip::evaluateCurveValue(linear, 0.5, false) - 1.5) <
          1e-4);
  QVERIFY(std::abs(AudioClip::evaluateCurveValue(linear, 0.5, true) - 3.0) <
          1e-4);

  const QList<StretchCurveNode> bezier = {
      {0.0, 1.0, 0.0},
      {0.5, 2.0, 6.0},
      {1.0, 1.0, 0.0},
  };
  QVERIFY(std::abs(AudioClip::evaluateCurveValue(bezier, 0.5, false) - 2.0) <
          1e-4);
  const double q1 = AudioClip::evaluateCurveValue(bezier, 0.25, false);
  QVERIFY(q1 > 1.0 && q1 < 2.0);

  auto src = sineSource(QStringLiteral("slide.wav"), 48000, 48000, 440.0, 0.5f);
  const StretchResult result = AudioStretcher::stretchCurve(
      src->samples.data(), 0, src->totalFrames(), 48000, linear);
  QVERIFY(!result.cancelled);
  QVERIFY(result.samples && !result.samples->empty());
  const qint64 outFrames = static_cast<qint64>(result.samples->size() / 2);
  QVERIFY(outFrames > 26000 && outFrames < 42000);
}

void TimelineTest::fadeIntensityScalesEnvelope() {
  TimelineDocument doc;
  doc.setSampleRate(1000);
  auto src = constantSource(QStringLiteral("fade.wav"), 1000, 1000, 1.0f, 1.0f);
  const quint64 id = doc.appendSource(src);
  QVERIFY(doc.setClipFades(id, 400, 400, FadeCurve::Linear, FadeCurve::Linear,
                           0.5, 0.25));

  std::vector<float> buf(2);
  doc.mixBlock(0, 1, buf.data());
  QVERIFY(std::abs(buf[0] - 0.5f) < 0.02f);
  doc.mixBlock(200, 1, buf.data());
  QVERIFY(std::abs(buf[0] - 0.75f) < 0.02f);
  doc.mixBlock(999, 1, buf.data());
  QVERIFY(std::abs(buf[0] - 0.75f) < 0.02f);
}

void TimelineTest::rapidReconvertWhileMixingHasNoRaces() {
  TimelineDocument doc;
  doc.setSampleRate(48000);
  auto src = sineSource(QStringLiteral("race.wav"), 48000, 48000, 440.0, 0.5f);
  const quint64 id = doc.appendSource(src);

  QVERIFY(doc.setClipStretch(id, 1.5, 2.0));
  QTRY_VERIFY_WITH_TIMEOUT(doc.activeStretchJobs() == 0, 15000);
  QVERIFY(doc.clipById(id)->stretchedSamples != nullptr);

  std::atomic_bool stopMixing{false};
  QThread *mixerThread = QThread::create([&doc, &stopMixing]() {
    std::vector<float> buf(512 * 2);
    qint64 frame = 0;
    while (!stopMixing.load()) {
      doc.mixBlock(frame, 512, buf.data());
      frame = (frame + 512) % 48000;
    }
  });
  mixerThread->start();

  for (int i = 0; i < 6; ++i) {
    const double endTempo = 0.7 + i * 0.2;
    const double endPitch = -4.0 + i * 1.5;
    const QList<StretchCurveNode> curve = {
        {0.0, 1.0, 0.0},
        {0.5, 1.0 + i * 0.1, endPitch * 0.5},
        {1.0, endTempo, endPitch},
    };
    doc.setClipStretchCurve(id, curve);
    QCoreApplication::processEvents();
    QThread::msleep(10);
  }

  QTRY_VERIFY_WITH_TIMEOUT(doc.activeStretchJobs() == 0, 20000);
  stopMixing.store(true);
  mixerThread->wait();
  delete mixerThread;

  const AudioClip *finalClip = doc.clipById(id);
  QVERIFY(finalClip != nullptr);
  QVERIFY(!finalClip->stretchPending);
  QVERIFY(finalClip->stretchedSamples && !finalClip->stretchedSamples->empty());
  for (float s : *finalClip->stretchedSamples) {
    QVERIFY(std::isfinite(s));
  }
}

void TimelineTest::stretchAutoadjustsTouchingAndNewlyOverlappedClipsOnly() {
  {
    TimelineDocument doc;
    doc.setSampleRate(1000);
    auto srcA = constantSource(QStringLiteral("a.wav"), 1000, 1000, 0.2f, 0.2f);
    auto srcB = constantSource(QStringLiteral("b.wav"), 1000, 1000, 0.3f, 0.3f);
    auto srcC = constantSource(QStringLiteral("c.wav"), 1000, 500, 0.4f, 0.4f);
    const quint64 idA = doc.insertSourceAt(srcA, 0);
    const quint64 idB = doc.insertSourceAt(srcB, 1000);
    const quint64 idC = doc.insertSourceAt(srcC, 3500);

    QVERIFY(doc.setClipStretch(idA, 2.0, 0.0));
    QCOMPARE(doc.clipById(idB)->timelineStartFrame,
             doc.clipById(idA)->timelineEndFrame());
    QCOMPARE(doc.clipById(idC)->timelineStartFrame, qint64(3500));
    QTRY_VERIFY_WITH_TIMEOUT(doc.activeStretchJobs() == 0, 10000);
    QCOMPARE(doc.clipById(idB)->timelineStartFrame,
             doc.clipById(idA)->timelineEndFrame());
    doc.undoStack()->undo();

    QVERIFY(doc.setClipStretch(idA, 0.5, 0.0));
    QCOMPARE(doc.clipById(idB)->timelineStartFrame,
             doc.clipById(idA)->timelineEndFrame());
    QCOMPARE(doc.clipById(idC)->timelineStartFrame, qint64(3500));
    QTRY_VERIFY_WITH_TIMEOUT(doc.activeStretchJobs() == 0, 10000);
    QCOMPARE(doc.clipById(idB)->timelineStartFrame,
             doc.clipById(idA)->timelineEndFrame());
  }

  {
    TimelineDocument doc;
    doc.setSampleRate(1000);
    auto srcA = constantSource(QStringLiteral("a.wav"), 1000, 1000, 0.2f, 0.2f);
    auto srcOverlap =
        constantSource(QStringLiteral("ov.wav"), 1000, 500, 0.3f, 0.3f);
    auto srcNear =
        constantSource(QStringLiteral("near.wav"), 1000, 500, 0.4f, 0.4f);
    const quint64 idA = doc.insertSourceAt(srcA, 0);
    const quint64 idOverlap = doc.insertSourceAt(srcOverlap, 700);
    const quint64 idNear = doc.insertSourceAt(srcNear, 1150);

    QVERIFY(doc.setClipStretch(idA, 0.5, 0.0));
    QCOMPARE(doc.clipById(idOverlap)->timelineStartFrame, qint64(700));
    QCOMPARE(doc.clipById(idNear)->timelineStartFrame,
             doc.clipById(idA)->timelineEndFrame());
    QTRY_VERIFY_WITH_TIMEOUT(doc.activeStretchJobs() == 0, 10000);
    QCOMPARE(doc.clipById(idNear)->timelineStartFrame,
             doc.clipById(idA)->timelineEndFrame());
  }
}

void TimelineTest::commandPatternUndoesAndRedoesEveryOperation() {
  TimelineDocument doc;
  doc.setSampleRate(48000);
  auto src =
      constantSource(QStringLiteral("ops.wav"), 48000, 48000, 0.5f, -0.5f);
  const quint64 clipId = doc.appendSource(src);

  QList<TimelineHistoryEventKind> kinds;
  QStringList eventTexts;
  QObject::connect(&doc, &TimelineDocument::historyEvent, &doc,
                   [&kinds, &eventTexts](TimelineHistoryEventKind kind,
                                         const QString &text) {
                     kinds.append(kind);
                     eventTexts.append(text);
                   });

  struct Operation {
    const char *label;
    QString undoText;
    std::function<bool(TimelineDocument &)> apply;
  };
  const QList<Operation> operations = {
      {"move", QStringLiteral("Move clip"),
       [clipId](TimelineDocument &doc) { return doc.moveClip(clipId, 12000); }},
      {"gain", QStringLiteral("Amplify clip"),
       [clipId](TimelineDocument &doc) {
         return doc.setClipGainDb(clipId, -6.0);
       }},
      {"mute", QStringLiteral("Mute clip"),
       [clipId](TimelineDocument &doc) {
         return doc.setClipMuted(clipId, true);
       }},
      {"fades", QStringLiteral("Adjust clip fades"),
       [clipId](TimelineDocument &doc) {
         return doc.setClipFades(clipId, 1000, 2000, FadeCurve::Linear,
                                 FadeCurve::EqualPower);
       }},
      {"curve", QStringLiteral("Show pitch curve"),
       [clipId](TimelineDocument &doc) {
         return doc.setClipCurveMode(clipId, CurveMode::Pitch);
       }},
      {"split", QStringLiteral("Split clip"),
       [clipId](TimelineDocument &doc) {
         return doc.splitClipAt(clipId, 24000);
       }},
      {"mid fade", QStringLiteral("Fade out selection"),
       [](TimelineDocument &doc) {
         return doc.applyFadeToRange(13000, 16000, false, FadeCurve::Linear);
       }},
      {"ripple cut", QStringLiteral("Cut selection"),
       [](TimelineDocument &doc) {
         return doc.deleteRange(30000, 34000, true);
       }},
  };

  const QString initial = serializedState(doc);
  QList<QString> stateAfterCommand;
  stateAfterCommand.append(initial);
  const int initialCommands = doc.undoStack()->count();

  for (const Operation &operation : operations) {
    const int before = doc.undoStack()->count();
    QVERIFY2(operation.apply(doc), operation.label);
    QCOMPARE(doc.undoStack()->count(), before + 1);
    QCOMPARE(doc.undoStack()->text(doc.undoStack()->count() - 1),
             operation.undoText);
    stateAfterCommand.append(serializedState(doc));
  }
  QCOMPARE(doc.undoStack()->count(), initialCommands + operations.size());
  QCOMPARE(kinds.size(), operations.size());
  for (int i = 0; i < kinds.size(); ++i) {
    QCOMPARE(kinds.at(i), TimelineHistoryEventKind::Applied);
    QCOMPARE(eventTexts.at(i), operations.at(i).undoText);
  }

  for (int i = operations.size() - 1; i >= 0; --i) {
    doc.undoStack()->undo();
    QCOMPARE(serializedState(doc), stateAfterCommand.at(i));
    QCOMPARE(doc.undoStack()->count(), initialCommands + operations.size());
    QCOMPARE(kinds.last(), TimelineHistoryEventKind::Undone);
    QCOMPARE(eventTexts.last(), operations.at(i).undoText);
  }
  QCOMPARE(serializedState(doc), initial);

  for (int i = 0; i < operations.size(); ++i) {
    doc.undoStack()->redo();
    QCOMPARE(serializedState(doc), stateAfterCommand.at(i + 1));
    QCOMPARE(doc.undoStack()->count(), initialCommands + operations.size());
    QCOMPARE(kinds.last(), TimelineHistoryEventKind::Redone);
    QCOMPARE(eventTexts.last(), operations.at(i).undoText);
  }
  QCOMPARE(kinds.size(), operations.size() * 3);
}

void TimelineTest::clipStackOrderMovesGroupsAndUndoes() {
  TimelineDocument doc;
  doc.setSampleRate(48000);
  const quint64 trackId = doc.defaultTrackId();
  const auto source =
      constantSource(QStringLiteral("layers.wav"), 48000, 48000 * 3, 0.4f, 0.4f);
  const quint64 lowerId = doc.insertSourceAt(source, 0, trackId);
  const quint64 middleId = doc.insertSourceAt(source, 48000, trackId);
  const quint64 upperId = doc.insertSourceAt(source, 96000, trackId);

  QCOMPARE(doc.clipAtFrame(96000, trackId)->id, upperId);
  QVERIFY(doc.moveClipsInStack({lowerId, middleId}, true));
  QCOMPARE(doc.undoStack()->text(doc.undoStack()->count() - 1),
           QStringLiteral("Bring clips forward"));
  QCOMPARE(doc.clipAtFrame(96000, trackId)->id, middleId);
  QCOMPARE(doc.clipById(upperId)->stackOrder, qint64(0));
  QCOMPARE(doc.clipById(lowerId)->stackOrder, qint64(1));
  QCOMPARE(doc.clipById(middleId)->stackOrder, qint64(2));

  doc.undoStack()->undo();
  QCOMPARE(doc.clipAtFrame(96000, trackId)->id, upperId);
  doc.undoStack()->redo();
  QCOMPARE(doc.clipAtFrame(96000, trackId)->id, middleId);

  QVERIFY(doc.moveClipsInStack({lowerId, middleId}, false));
  QCOMPARE(doc.undoStack()->text(doc.undoStack()->count() - 1),
           QStringLiteral("Send clips backward"));
  QCOMPARE(doc.clipAtFrame(96000, trackId)->id, upperId);
  QVERIFY(!doc.moveClipsInStack({upperId}, true));
}

void TimelineTest::noOpMutationsAddNoHistory() {
  TimelineDocument doc;
  doc.setSampleRate(1000);
  auto src = constantSource(QStringLiteral("noop.wav"), 1000, 1000, 0.5f, 0.5f);
  const quint64 clipId = doc.appendSource(src);

  int events = 0;
  QObject::connect(
      &doc, &TimelineDocument::historyEvent, &doc,
      [&events](TimelineHistoryEventKind, const QString &) { ++events; });
  const int commands = doc.undoStack()->count();

  QVERIFY(!doc.setClipMuted(clipId, false));
  QVERIFY(!doc.setClipGainDb(clipId, 0.0));
  QVERIFY(!doc.moveClip(clipId, doc.clipById(clipId)->timelineStartFrame));
  QVERIFY(!doc.setClipCurveMode(clipId, CurveMode::None));
  QCOMPARE(doc.undoStack()->count(), commands);
  QCOMPARE(events, 0);
}

void TimelineTest::restoreStateResetsHistoryAndKeepsIdsUnique() {
  TimelineDocument source;
  source.setSampleRate(44100);
  auto src =
      constantSource(QStringLiteral("restore.wav"), 44100, 4410, 0.4f, 0.4f);
  source.appendSource(src);
  source.splitClipAt(source.clips().first().id, 1000);
  const TimelineState restoredState = source.state();

  TimelineDocument target;
  int resets = 0;
  QObject::connect(&target, &TimelineDocument::historyEvent, &target,
                   [&resets](TimelineHistoryEventKind kind, const QString &) {
                     if (kind == TimelineHistoryEventKind::Reset) {
                       ++resets;
                     }
                   });

  target.restoreState(restoredState, 96000, 1, 1);
  QCOMPARE(target.sampleRate(), 96000);
  QCOMPARE(target.clips().size(), 2);
  QCOMPARE(target.tracks().size(), 1);
  QCOMPARE(target.undoStack()->count(), 0);
  QVERIFY(!target.hasUnsavedChanges());
  QCOMPARE(resets, 1);
  QVERIFY(target.nextClipId() > target.clips().last().id);
  QVERIFY(target.nextTrackId() > target.tracks().last().id);

  const quint64 added = target.appendSource(src);
  QVERIFY(added != 0);
  QVERIFY(target.clipById(added) != nullptr);
  QCOMPARE(target.undoStack()->count(), 1);
}

void TimelineTest::debugLoggingSwitchEnablesTheCategory() {
  QLoggingCategory::setFilterRules(QStringLiteral("audioeditor.debug=false"));
  QVERIFY(!lcAudioEditor().isDebugEnabled());

  enableDebugLogging();
  QVERIFY(lcAudioEditor().isDebugEnabled());

  QLoggingCategory::setFilterRules(QStringLiteral("audioeditor.debug=false"));
  QVERIFY(!lcAudioEditor().isDebugEnabled());
}

void TimelineTest::pendingStretchPreviewReadsTheWholeSliceAtTheAppliedTempo() {
  TimelineDocument doc;
  doc.setSampleRate(1000);
  constexpr qint64 kFrames = 1000;
  const quint64 id =
      doc.appendSource(rampSource(QStringLiteral("ramp.wav"), 1000, kFrames));

  QVERIFY(doc.setClipStretchCurve(id, {{0.0, 2.0, 0.0}, {1.0, 2.0, 0.0}}));
  const AudioClip *clip = doc.clipById(id);
  QVERIFY(clip != nullptr);
  QVERIFY2(clip->usesStretchPreview(),
           "the Rubber Band render must still be outstanding");
  QCOMPARE(clip->timelineFrameCount(), kFrames / 2);

  std::vector<float> buf(2);
  doc.mixBlock(clip->timelineStartFrame, 1, buf.data());
  QVERIFY2(std::abs(buf[0]) < 0.01f, "preview must start at the slice start");

  doc.mixBlock(clip->timelineStartFrame + kFrames / 4, 1, buf.data());
  QVERIFY2(std::abs(buf[0] - 0.5f) < 0.02f,
           qPrintable(QStringLiteral("midpoint read %1").arg(buf[0])));

  doc.mixBlock(clip->timelineStartFrame + clip->timelineFrameCount() - 1, 1,
               buf.data());
  QVERIFY2(buf[0] > 0.99f, "preview must reach the end of the slice");
}

void TimelineTest::pendingStretchPreviewFollowsTheTempoCurve() {
  TimelineDocument doc;
  doc.setSampleRate(1000);
  constexpr qint64 kFrames = 1000;
  const quint64 id =
      doc.appendSource(rampSource(QStringLiteral("curve.wav"), 1000, kFrames));

  QVERIFY(doc.setClipStretchCurve(id, {{0.0, 1.0, 0.0}, {1.0, 3.0, 0.0}}));
  const AudioClip *clip = doc.clipById(id);
  QVERIFY(clip != nullptr);
  QVERIFY(clip->hasStretchCurve());
  QVERIFY2(clip->usesStretchPreview(),
           "the Rubber Band render must still be outstanding");

  std::vector<float> buf(2);
  const qint64 start = clip->timelineStartFrame;
  const qint64 len = clip->timelineFrameCount();
  doc.mixBlock(start, 1, buf.data());
  const float first = buf[0];
  doc.mixBlock(start + len / 4, 1, buf.data());
  const float quarter = buf[0];
  doc.mixBlock(start + len / 2, 1, buf.data());
  const float middle = buf[0];
  doc.mixBlock(start + len - 1, 1, buf.data());
  const float last = buf[0];

  QVERIFY2(first < 0.01f, "preview must start at the slice start");
  QVERIFY2(last > 0.99f, "preview must reach the end of the slice");
  QVERIFY(quarter < middle && middle < last);
  QVERIFY2(middle < 0.5f,
           qPrintable(QStringLiteral("midpoint read %1").arg(middle)));
  QVERIFY2(last - middle > middle - first,
           "the faster half must consume more source");
}

void TimelineTest::pendingStretchWaveformSpansTheWholeSlice() {
  TimelineDocument doc;
  doc.setSampleRate(1000);
  constexpr qint64 kFrames = 1000;
  const quint64 id = doc.appendSource(
      steppedSource(QStringLiteral("steps.wav"), 1000, kFrames));
  QVERIFY(doc.setClipStretchCurve(id, {{0.0, 2.0, 0.0}, {1.0, 2.0, 0.0}}));
  const AudioClip *clip = doc.clipById(id);
  QVERIFY(clip != nullptr);
  QVERIFY(clip->usesStretchPreview());
  const qint64 len = clip->timelineFrameCount();

  const PeakSample early = clip->peakForTimelineRange(
      clip->timelineStartFrame, clip->timelineStartFrame + len / 4);
  const PeakSample late = clip->peakForTimelineRange(
      clip->timelineStartFrame + (len * 3) / 4, clip->timelineStartFrame + len);
  QVERIFY2(early.maxL < 0.2f,
           qPrintable(QStringLiteral("early peak %1").arg(early.maxL)));
  QVERIFY2(late.maxL > 0.8f,
           qPrintable(QStringLiteral("late peak %1").arg(late.maxL)));
}

void TimelineTest::mixingAPendingStretchStaysCheap() {
  TimelineDocument doc;
  doc.setSampleRate(8000);
  const qint64 frames = 8000 * 180;
  const quint64 id = doc.appendSource(
      sineSource(QStringLiteral("long.wav"), 8000, frames, 220.0));
  QVERIFY(doc.setClipStretch(id, 1.4, 0.0));
  const AudioClip *clip = doc.clipById(id);
  QVERIFY(clip != nullptr);
  QVERIFY(clip->usesStretchPreview());
  QCOMPARE(clip->stretchCurve.size(), 181);

  std::vector<float> buf(8192 * 2);
  doc.mixBlock(0, 512, buf.data());
  QElapsedTimer timer;
  timer.start();
  doc.mixBlock(0, 8192, buf.data());
  const qint64 elapsedMs = timer.elapsed();
  QVERIFY2(elapsedMs < 50,
           qPrintable(
               QStringLiteral("mixing 8192 frames took %1 ms").arg(elapsedMs)));
}

void TimelineTest::
    independentStretchesRenderConcurrentlyAndMatchSerialOutput() {
  if (QThread::idealThreadCount() < 2) {
    QSKIP("needs at least two threads to render in parallel");
  }
  auto source =
      sineSource(QStringLiteral("parallel.wav"), 48000, 48000 * 2, 440.0);
  const qint64 frames = source->totalFrames();
  auto render = [&source, frames](double tempo, double pitch) {
    return AudioStretcher::stretch(source->samples.data(), 0, frames,
                                   source->sampleRate, tempo, pitch, nullptr);
  };

  const StretchResult serialA = render(1.5, 2.0);
  const StretchResult serialB = render(0.75, -3.0);
  QVERIFY(serialA.samples && serialB.samples);

  AudioStretcher::resetConcurrencyPeak();
  auto futureA = QtConcurrent::run(render, 1.5, 2.0);
  auto futureB = QtConcurrent::run(render, 0.75, -3.0);
  const StretchResult concurrentA = futureA.result();
  const StretchResult concurrentB = futureB.result();

  QVERIFY(concurrentA.samples && concurrentB.samples);
  QCOMPARE(concurrentA.samples->size(), serialA.samples->size());
  QCOMPARE(concurrentB.samples->size(), serialB.samples->size());
  QVERIFY(*concurrentA.samples == *serialA.samples);
  QVERIFY(*concurrentB.samples == *serialB.samples);
  QVERIFY2(AudioStretcher::concurrencyPeak() >= 2,
           qPrintable(QStringLiteral("peak concurrent renders: %1")
                          .arg(AudioStretcher::concurrencyPeak())));
  QVERIFY2(AudioStretcher::concurrencyPeak() <=
               AudioStretcher::maxConcurrentRenders(),
           "parallel renders stay inside the memory bound");
}

void TimelineTest::copyRangePreservesPartialFadeIntensity() {
  TimelineDocument doc;
  doc.setSampleRate(1000);
  auto src = constantSource(QStringLiteral("fade.wav"), 1000, 1000, 1.0f, 1.0f);
  const quint64 id = doc.appendSource(src);
  QVERIFY(doc.applyFadeToRange(200, 600, true, FadeCurve::Linear, 0));
  QCOMPARE(doc.clipById(id)->customFades.size(), 1);
  QVERIFY(doc.setCustomFade(id, 0, 200, 600, 0.35));
  const float originalMid = doc.clipById(id)->envelopeAt(400);
  QVERIFY(doc.pasteClips(doc.copyRange(0, 1000), 2000, doc.defaultTrackId()));
  const AudioClip *pasted = doc.clipAtFrame(2400, doc.defaultTrackId());
  QVERIFY(pasted != nullptr);
  QCOMPARE(pasted->customFades.size(), 1);
  QVERIFY2(std::abs(pasted->customFades.first().intensity - 0.35) < 1e-6,
           qPrintable(QStringLiteral("pasted intensity %1 (original %2)")
                          .arg(pasted->customFades.first().intensity)
                          .arg(0.35)));
  QVERIFY2(
      std::abs(pasted->envelopeAt(2400 - pasted->timelineStartFrame) -
               originalMid) < 1e-4,
      qPrintable(QStringLiteral("envelope changed: %1 vs %2")
                     .arg(pasted->envelopeAt(2400 - pasted->timelineStartFrame))
                     .arg(originalMid)));
}

void TimelineTest::amplifyRangeAppliesToEveryClipInsideTheRange() {
  TimelineDocument doc;
  doc.setSampleRate(1000);
  auto src = constantSource(QStringLiteral("amp.wav"), 1000, 1000, 0.5f, 0.5f);
  const quint64 first = doc.appendSource(src);
  const quint64 second = doc.appendSource(src);
  const quint64 outside = doc.insertSourceAt(src, 3000);

  QVERIFY(doc.amplifyRange(0, 2000, 6.0, doc.defaultTrackId()));
  QCOMPARE(doc.clips().size(), 3);
  QVERIFY(std::abs(doc.clipById(first)->gainDb - 6.0) < 1e-6);
  QVERIFY(std::abs(doc.clipById(second)->gainDb - 6.0) < 1e-6);
  QCOMPARE(doc.clipById(outside)->gainDb, 0.0);

  doc.undoStack()->undo();
  QCOMPARE(doc.clips().size(), 3);
  QCOMPARE(doc.clipById(first)->gainDb, 0.0);
  QCOMPARE(doc.clipById(second)->gainDb, 0.0);
}

void TimelineTest::amplifyRangeEditsClipInPlace() {
  TimelineDocument doc;
  doc.setSampleRate(1000);
  auto src = constantSource(QStringLiteral("amp-in-place.wav"), 1000, 1000,
                            0.25f, -0.25f);
  const quint64 id = doc.appendSource(src);
  const quint64 trackId = doc.clipById(id)->trackId;
  QCOMPARE(doc.clips().size(), 1);

  std::vector<float> buf(2);
  QVERIFY(doc.amplifyRange(250, 750, 6.0206, trackId));
  QCOMPARE(doc.clips().size(), 1);
  const AudioClip *clip = doc.clipById(id);
  QVERIFY(clip);
  QCOMPARE(clip->gainDb, 0.0);
  QCOMPARE(clip->gainRegions.size(), 1);
  QVERIFY(std::abs(clip->gainRegions.first().start - 0.25) < 1e-9);
  QVERIFY(std::abs(clip->gainRegions.first().end - 0.75) < 1e-9);

  doc.mixBlock(100, 1, buf.data());
  QVERIFY(std::abs(buf[0] - 0.25f) < 1e-4f);
  doc.mixBlock(500, 1, buf.data());
  QVERIFY(std::abs(buf[0] - 0.5f) < 0.01f);
  doc.mixBlock(800, 1, buf.data());
  QVERIFY(std::abs(buf[0] - 0.25f) < 1e-4f);

  doc.undoStack()->undo();
  QCOMPARE(doc.clipById(id)->gainRegions.size(), 0);
  doc.mixBlock(500, 1, buf.data());
  QVERIFY(std::abs(buf[0] - 0.25f) < 1e-4f);
  doc.undoStack()->redo();
  QCOMPARE(doc.clipById(id)->gainRegions.size(), 1);

  QVERIFY(doc.amplifyRange(250, 750, 6.0206, trackId));
  QCOMPARE(doc.clipById(id)->gainRegions.size(), 1);
  QVERIFY(std::abs(doc.clipById(id)->gainRegions.first().gainDb - 12.0412) <
          1e-3);
  doc.undoStack()->undo();
  QCOMPARE(doc.clipById(id)->gainRegions.size(), 1);
  QVERIFY(std::abs(doc.clipById(id)->gainRegions.first().gainDb - 6.0206) <
          1e-3);
}

void TimelineTest::amplifyRegionRemapsAcrossEdits() {
  TimelineDocument doc;
  doc.setSampleRate(1000);
  auto src =
      constantSource(QStringLiteral("amp-edits.wav"), 1000, 1000, 0.25f, 0.25f);
  const quint64 id = doc.appendSource(src);
  const quint64 trackId = doc.clipById(id)->trackId;
  QVERIFY(doc.amplifyRange(250, 750, 6.0, trackId));

  QVERIFY(doc.splitClipAt(id, 500));
  QCOMPARE(doc.clips().size(), 2);
  const AudioClip *left = doc.clipById(id);
  const AudioClip *right = doc.clipById(doc.clips().at(1).id);
  QVERIFY(left && right);
  QCOMPARE(left->gainRegions.size(), 1);
  QCOMPARE(right->gainRegions.size(), 1);
  QVERIFY(std::abs(left->gainRegions.first().start - 0.5) < 1e-9);
  QVERIFY(std::abs(left->gainRegions.first().end - 1.0) < 1e-9);
  QVERIFY(std::abs(right->gainRegions.first().start) < 1e-9);
  QVERIFY(std::abs(right->gainRegions.first().end - 0.5) < 1e-9);

  doc.undoStack()->undo();
  QCOMPARE(doc.clips().size(), 1);

  QVERIFY(doc.trimClip(id, 0, 250, 500));
  const AudioClip *trimmed = doc.clipById(id);
  QVERIFY(trimmed);
  QCOMPARE(trimmed->gainRegions.size(), 1);
  QVERIFY(std::abs(trimmed->gainRegions.first().start) < 1e-9);
  QVERIFY(std::abs(trimmed->gainRegions.first().end - 1.0) < 1e-9);

  QVERIFY(doc.trimClip(id, 0, 0, 1000));
  const AudioClip *extended = doc.clipById(id);
  QVERIFY(extended);
  QCOMPARE(extended->gainRegions.size(), 1);
  QVERIFY(std::abs(extended->gainRegions.first().start - 0.25) < 1e-9);
  QVERIFY(std::abs(extended->gainRegions.first().end - 0.75) < 1e-9);

  doc.undoStack()->undo();
  doc.undoStack()->undo();
  const QList<AudioClip> copied = doc.copyRange(250, 750);
  QCOMPARE(copied.size(), 1);
  QCOMPARE(copied.first().gainRegions.size(), 1);
  QVERIFY(std::abs(copied.first().gainRegions.first().start) < 1e-9);
  QVERIFY(std::abs(copied.first().gainRegions.first().end - 1.0) < 1e-9);
}

void TimelineTest::gainRegionFollowsTempoCurveThroughTrim() {
  const QList<StretchCurveNode> ramp = {{0.0, 1.0, 0.0}, {1.0, 2.0, 0.0}};
  TimelineDocument doc;
  doc.setSampleRate(48000);
  auto src = sineSource(QStringLiteral("gain-curve.wav"), 48000, 48000, 440.0);
  const quint64 id = doc.appendSource(src);
  doc.setClipStretchCurve(id, ramp);
  doc.setClipCurveMode(id, CurveMode::Tempo);
  const quint64 trackId = doc.clipById(id)->trackId;

  const qint64 length = doc.clipById(id)->timelineFrameCount();
  const double fromOut = std::log(1.25) / std::log(2.0);
  const double toOut = std::log(1.75) / std::log(2.0);
  QVERIFY(doc.amplifyRange(qRound64(fromOut * length), qRound64(toOut * length),
                           6.0, trackId));
  QCOMPARE(doc.clipById(id)->gainRegions.size(), 1);

  QVERIFY(doc.trimClip(id, 0, 12000, 24000));
  const AudioClip *trimmed = doc.clipById(id);
  QVERIFY(trimmed);
  QCOMPARE(trimmed->gainRegions.size(), 1);
  const ClipGainRegion &region = trimmed->gainRegions.first();
  QVERIFY2(std::abs(region.start) < 0.02,
           qPrintable(QStringLiteral("region starts at %1").arg(region.start)));
  QVERIFY2(std::abs(region.end - 1.0) < 0.02,
           qPrintable(QStringLiteral("region ends at %1").arg(region.end)));
}

void TimelineTest::splittingATempoCurveClipCutsWhereTheAudioPlays() {
  TimelineDocument doc;
  doc.setSampleRate(48000);
  auto src = sineSource(QStringLiteral("curve-split.wav"), 48000, 48000, 440.0);
  const quint64 id = doc.appendSource(src);
  QVERIFY(doc.setClipStretchCurve(id, {{0.0, 1.0, 0.0}, {1.0, 2.0, 0.0}}));
  QVERIFY(doc.setClipCurveMode(id, CurveMode::Tempo));
  const qint64 outLen = doc.clipById(id)->timelineFrameCount();
  QVERIFY2(
      outLen > 32000 && outLen < 34500,
      qPrintable(QStringLiteral("estimated output %1 frames").arg(outLen)));

  QVERIFY(
      doc.splitClipAt(id, doc.clipById(id)->timelineStartFrame + outLen / 2));
  QCOMPARE(doc.clips().size(), 2);
  const AudioClip *left = doc.clipById(id);
  const AudioClip *right = doc.clipById(doc.clips().at(1).id);
  QVERIFY(left != nullptr);
  QVERIFY(right != nullptr);

  const qint64 expectedCut = qRound64((std::sqrt(2.0) - 1.0) * 48000.0);
  QVERIFY2(std::abs(left->sourceFrameCount - expectedCut) <= 60,
           qPrintable(QStringLiteral("cut at source frame %1, expected ~%2")
                          .arg(left->sourceFrameCount)
                          .arg(expectedCut)));
  QCOMPARE(left->sourceFrameCount + right->sourceFrameCount, qint64(48000));

  QVERIFY2(std::abs(left->effectiveTempoAt(1.0) - std::sqrt(2.0)) < 0.05,
           qPrintable(QString::number(left->effectiveTempoAt(1.0))));
  QVERIFY2(std::abs(right->effectiveTempoAt(0.0) - std::sqrt(2.0)) < 0.05,
           qPrintable(QString::number(right->effectiveTempoAt(0.0))));
  QVERIFY2(std::abs(right->effectiveTempoAt(1.0) - 2.0) < 0.05,
           qPrintable(QString::number(right->effectiveTempoAt(1.0))));
  QVERIFY(std::abs(left->effectiveTempoAt(0.0) - 1.0) < 0.05);
}

void TimelineTest::curveEditsCutAndKeepTheContour() {
  const QList<StretchCurveNode> ramp = {{0.0, 1.0, 0.0}, {1.0, 2.0, 0.0}};
  auto makeCurvedClip = [&ramp](TimelineDocument &doc) {
    auto src = sineSource(QStringLiteral("contour.wav"), 48000, 48000, 440.0);
    const quint64 id = doc.appendSource(src);
    doc.setClipStretchCurve(id, ramp);
    doc.setClipCurveMode(id, CurveMode::Tempo);
    return id;
  };

  {
    TimelineDocument doc;
    doc.setSampleRate(48000);
    const quint64 id = makeCurvedClip(doc);
    const qint64 keepFrom = 12000;
    QVERIFY(doc.trimClip(id, 0, keepFrom, 48000 - keepFrom));
    const AudioClip *trimmed = doc.clipById(id);
    QVERIFY(trimmed != nullptr);
    QCOMPARE(trimmed->sourceStartFrame, keepFrom);
    QCOMPARE(trimmed->sourceFrameCount, qint64(48000 - keepFrom));
    QVERIFY2(std::abs(trimmed->effectiveTempoAt(0.0) - 1.25) < 0.05,
             qPrintable(QString::number(trimmed->effectiveTempoAt(0.0))));
    QVERIFY2(std::abs(trimmed->effectiveTempoAt(1.0) - 2.0) < 0.05,
             qPrintable(QString::number(trimmed->effectiveTempoAt(1.0))));
    const qint64 expected =
        qRound64(48000.0 * (std::log(2.0) - std::log(1.25)));
    QVERIFY2(std::abs(trimmed->timelineFrameCount() - expected) < expected / 20,
             qPrintable(QStringLiteral("%1 frames, expected ~%2")
                            .arg(trimmed->timelineFrameCount())
                            .arg(expected)));
  }

  {
    TimelineDocument doc;
    doc.setSampleRate(48000);
    const quint64 id = makeCurvedClip(doc);
    const AudioClip original = *doc.clipById(id);
    const AudioClip::PreviewMap map = AudioClip::buildPreviewMap(original);
    const qint64 start = original.timelineStartFrame;
    const qint64 len = original.timelineFrameCount();
    const double cutAFrac =
        static_cast<double>(qRound64(0.2 * len)) / static_cast<double>(len);
    const double cutBFrac =
        static_cast<double>(qRound64(0.4 * len)) / static_cast<double>(len);
    QVERIFY(doc.deleteRange(start + qRound64(0.2 * len),
                            start + qRound64(0.4 * len), false,
                            original.trackId));
    QCOMPARE(doc.clips().size(), 2);
    const AudioClip *left = doc.clipById(id);
    const AudioClip *right = doc.clipById(doc.clips().at(1).id);
    QVERIFY(left != nullptr);
    QVERIFY(right != nullptr);
    const double leftTempo = 1.0 + map.sourcePosition(cutAFrac);
    const double rightTempo = 1.0 + map.sourcePosition(cutBFrac);
    QVERIFY2(std::abs(left->effectiveTempoAt(1.0) - leftTempo) < 0.05,
             qPrintable(QStringLiteral("%1 vs %2")
                            .arg(left->effectiveTempoAt(1.0))
                            .arg(leftTempo)));
    QVERIFY2(std::abs(right->effectiveTempoAt(0.0) - rightTempo) < 0.05,
             qPrintable(QStringLiteral("%1 vs %2")
                            .arg(right->effectiveTempoAt(0.0))
                            .arg(rightTempo)));
    const qint64 removedFrom =
        qRound64(map.sourcePosition(cutAFrac) * original.sourceFrameCount);
    const qint64 removedTo =
        qRound64(map.sourcePosition(cutBFrac) * original.sourceFrameCount);
    QCOMPARE(left->sourceStartFrame, qint64(0));
    QCOMPARE(left->sourceFrameCount, removedFrom);
    QCOMPARE(right->sourceStartFrame, removedTo);
    QCOMPARE(right->sourceStartFrame + right->sourceFrameCount,
             original.sourceFrameCount);
    QCOMPARE(right->timelineStartFrame,
             original.timelineStartFrame + qRound64(0.4 * len));
  }

  {
    TimelineDocument doc;
    doc.setSampleRate(48000);
    const quint64 id = makeCurvedClip(doc);
    const AudioClip original = *doc.clipById(id);
    const AudioClip::PreviewMap map = AudioClip::buildPreviewMap(original);
    const qint64 len = original.timelineFrameCount();
    const QList<AudioClip> copied = doc.copyRange(
        original.timelineStartFrame + qRound64(0.3 * len),
        original.timelineStartFrame + qRound64(0.6 * len), original.trackId);
    QCOMPARE(copied.size(), 1);
    QVERIFY(doc.pasteClips(copied, 2 * len, original.trackId));
    const AudioClip *pasted = doc.clipAtFrame(2 * len + 100, original.trackId);
    QVERIFY(pasted != nullptr);
    const double startTempo = 1.0 + map.sourcePosition(0.3);
    const double endTempo = 1.0 + map.sourcePosition(0.6);
    QVERIFY2(std::abs(pasted->effectiveTempoAt(0.0) - startTempo) < 0.05,
             qPrintable(QStringLiteral("%1 vs %2")
                            .arg(pasted->effectiveTempoAt(0.0))
                            .arg(startTempo)));
    QVERIFY2(std::abs(pasted->effectiveTempoAt(1.0) - endTempo) < 0.05,
             qPrintable(QStringLiteral("%1 vs %2")
                            .arg(pasted->effectiveTempoAt(1.0))
                            .arg(endTempo)));
  }

  {
    TimelineDocument doc;
    doc.setSampleRate(48000);
    const quint64 id = makeCurvedClip(doc);
    const AudioClip original = *doc.clipById(id);
    const AudioClip::PreviewMap map = AudioClip::buildPreviewMap(original);
    const double len = static_cast<double>(original.timelineFrameCount());
    const qint64 selStart = original.timelineStartFrame + 8000;
    const qint64 selEnd = original.timelineStartFrame + 16000;
    quint64 midId = 0;
    qint64 newStart = 0;
    qint64 newEnd = 0;
    QVERIFY(doc.stretchRange(selStart, selEnd, 1.5, 0.0, original.trackId,
                             &midId, &newStart, &newEnd));
    QCOMPARE(doc.clips().size(), 3);
    const AudioClip *left = &doc.clips().at(0);
    const AudioClip *right = &doc.clips().at(2);
    QVERIFY(std::abs(left->timelineEndFrame() - selStart) <= 2);
    QCOMPARE(right->timelineStartFrame,
             doc.clipById(midId)->timelineEndFrame());
    const double leftEndTempo = 1.0 + map.sourcePosition(8000.0 / len);
    const double rightStartTempo = 1.0 + map.sourcePosition(16000.0 / len);
    QVERIFY(std::abs(left->effectiveTempoAt(0.0) - 1.0) < 0.02);
    QVERIFY2(std::abs(left->effectiveTempoAt(1.0) - leftEndTempo) < 0.02,
             qPrintable(QStringLiteral("%1 vs %2")
                            .arg(left->effectiveTempoAt(1.0))
                            .arg(leftEndTempo)));
    QVERIFY2(std::abs(right->effectiveTempoAt(0.0) - rightStartTempo) < 0.02,
             qPrintable(QStringLiteral("%1 vs %2")
                            .arg(right->effectiveTempoAt(0.0))
                            .arg(rightStartTempo)));
    QVERIFY(std::abs(right->effectiveTempoAt(1.0) - 2.0) < 0.02);
    QCOMPARE(right->sourceStartFrame + right->sourceFrameCount,
             original.sourceFrameCount);
  }

  {
    const auto prepare = [&ramp](TimelineDocument &doc) {
      auto src =
          sineSource(QStringLiteral("contour-partial.wav"), 1000, 1000, 440.0);
      const quint64 id = doc.appendSource(src);
      doc.setClipStretchCurve(id, ramp);
      doc.setClipCurveMode(id, CurveMode::Tempo);
      return id;
    };

    {
      TimelineDocument doc;
      doc.setSampleRate(1000);
      const quint64 id = prepare(doc);
      const AudioClip original = *doc.clipById(id);
      const AudioClip::PreviewMap map = AudioClip::buildPreviewMap(original);
      const qint64 len = original.timelineFrameCount();
      const double cutFrac = 200.0 / static_cast<double>(len);
      QVERIFY(doc.deleteRange(original.timelineStartFrame + 200,
                              original.timelineStartFrame + len, false,
                              original.trackId));
      QCOMPARE(doc.clips().size(), 1);
      const AudioClip *kept = doc.clipById(doc.clips().at(0).id);
      QVERIFY(kept != nullptr);
      QCOMPARE(kept->sourceStartFrame, qint64(0));
      QCOMPARE(kept->sourceFrameCount,
               qRound64(map.sourcePosition(cutFrac) * 1000.0));
      QVERIFY(std::abs(kept->effectiveTempoAt(0.0) - 1.0) < 0.02);
      const double endTempo = 1.0 + map.sourcePosition(cutFrac);
      QVERIFY2(std::abs(kept->effectiveTempoAt(1.0) - endTempo) < 0.02,
               qPrintable(QStringLiteral("%1 vs %2")
                              .arg(kept->effectiveTempoAt(1.0))
                              .arg(endTempo)));
    }

    {
      TimelineDocument doc;
      doc.setSampleRate(1000);
      const quint64 id = prepare(doc);
      const AudioClip original = *doc.clipById(id);
      const AudioClip::PreviewMap map = AudioClip::buildPreviewMap(original);
      const qint64 len = original.timelineFrameCount();
      const double cutFrac = 400.0 / static_cast<double>(len);
      QVERIFY(doc.deleteRange(original.timelineStartFrame,
                              original.timelineStartFrame + 400, false,
                              original.trackId));
      QCOMPARE(doc.clips().size(), 1);
      const AudioClip *kept = doc.clipById(doc.clips().at(0).id);
      QVERIFY(kept != nullptr);
      QCOMPARE(kept->sourceStartFrame,
               qRound64(map.sourcePosition(cutFrac) * 1000.0));
      QCOMPARE(kept->sourceStartFrame + kept->sourceFrameCount, qint64(1000));
      const double startTempo = 1.0 + map.sourcePosition(cutFrac);
      QVERIFY2(std::abs(kept->effectiveTempoAt(0.0) - startTempo) < 0.02,
               qPrintable(QStringLiteral("%1 vs %2")
                              .arg(kept->effectiveTempoAt(0.0))
                              .arg(startTempo)));
      QVERIFY(std::abs(kept->effectiveTempoAt(1.0) - 2.0) < 0.02);
    }
  }
}

void TimelineTest::randomizedEditsKeepModelInvariantsAndUndoExactly() {
  // Odd frame counts on purpose: a slice computed as round(fracStart * N) plus
  // round((fracEnd - fracStart) * N) can overshoot N by one when both halves
  // land on .5, and only an odd N can produce that.
  const auto ramp = rampSource(QStringLiteral("ramp.wav"), 48000, 48001);
  const auto steps = steppedSource(QStringLiteral("steps.wav"), 48000, 24001);

  auto populate = [&ramp, &steps](TimelineDocument &doc) {
    doc.setSampleRate(48000);
    doc.appendSource(ramp);
    const quint64 secondTrack = doc.addTrack(QStringLiteral("Second"));
    doc.appendSource(steps, secondTrack);
    doc.appendSource(ramp, secondTrack);
    doc.appendSource(steps);
  };

  for (quint32 seed = 1; seed <= 12; ++seed) {
    TimelineDocument doc;
    doc.setSampleRate(48000);
    // Undo walks back to a document with nothing imported (the default track
    // only), so that is what "everything undone" must reproduce.
    const QString emptyState = serializedState(doc);
    populate(doc);

    auto describe = [&doc]() {
      QStringList parts;
      for (const AudioClip &c : doc.clips()) {
        parts.append(QStringLiteral("id=%1 tr=%2 start=%3 src=[%4,+%5) len=%6 fades=[%7,%8]")
                         .arg(c.id)
                         .arg(c.trackId)
                         .arg(c.timelineStartFrame)
                         .arg(c.sourceStartFrame)
                         .arg(c.sourceFrameCount)
                         .arg(c.timelineFrameCount())
                         .arg(c.fadeInFrames)
                         .arg(c.fadeOutFrames));
      }
      return parts.join(QStringLiteral("; "));
    };

    // Every edit must leave a model that can be mixed and exported: slices stay
    // inside their source, lengths and fades stay non-negative and bounded, ids
    // stay unique and every clip keeps a real track.
    auto violations = [&doc, &describe]() {
      QStringList problems;
      QSet<quint64> trackIds;
      for (const AudioTrack &track : doc.tracks()) {
        trackIds.insert(track.id);
      }
      QSet<quint64> clipIds;
      for (const AudioClip &c : doc.clips()) {
        if (clipIds.contains(c.id)) {
          problems.append(QStringLiteral("duplicate clip id %1").arg(c.id));
        }
        clipIds.insert(c.id);
        if (!trackIds.contains(c.trackId)) {
          problems.append(QStringLiteral("clip %1 on unknown track %2").arg(c.id).arg(c.trackId));
        }
        if (c.timelineStartFrame < 0) {
          problems.append(QStringLiteral("clip %1 starts at %2").arg(c.id).arg(c.timelineStartFrame));
        }
        if (!c.source) {
          problems.append(QStringLiteral("clip %1 has no source").arg(c.id));
          continue;
        }
        if (c.sourceStartFrame < 0 || c.sourceFrameCount < 0) {
          problems.append(QStringLiteral("clip %1 has a negative slice [%2,+%3)")
                              .arg(c.id)
                              .arg(c.sourceStartFrame)
                              .arg(c.sourceFrameCount));
        }
        if (c.sourceStartFrame + c.sourceFrameCount > c.source->totalFrames()) {
          problems.append(QStringLiteral("clip %1 slice [%2,+%3) overruns source of %4 frames")
                              .arg(c.id)
                              .arg(c.sourceStartFrame)
                              .arg(c.sourceFrameCount)
                              .arg(c.source->totalFrames()));
        }
        const qint64 len = c.timelineFrameCount();
        if (c.fadeInFrames < 0 || c.fadeInFrames > len) {
          problems.append(QStringLiteral("clip %1 fade-in %2 outside [0,%3]")
                              .arg(c.id)
                              .arg(c.fadeInFrames)
                              .arg(len));
        }
        if (c.fadeOutFrames < 0 || c.fadeOutFrames > len) {
          problems.append(QStringLiteral("clip %1 fade-out %2 outside [0,%3]")
                              .arg(c.id)
                              .arg(c.fadeOutFrames)
                              .arg(len));
        }
        for (const ClipFadeRegion &reg : c.customFades) {
          if (reg.startFrame < 0 || reg.endFrame > len || reg.endFrame <= reg.startFrame) {
            problems.append(QStringLiteral("clip %1 custom fade [%2,%3) outside [0,%4]")
                                .arg(c.id)
                                .arg(reg.startFrame)
                                .arg(reg.endFrame)
                                .arg(len));
          }
          if (reg.intensity < 0.0 || reg.intensity > 1.0) {
            problems.append(QStringLiteral("clip %1 custom fade intensity %2")
                                .arg(c.id)
                                .arg(reg.intensity));
          }
        }
        for (const ClipGainRegion &reg : c.gainRegions) {
          if (reg.start < 0.0 || reg.end > 1.0 || reg.end <= reg.start) {
            problems.append(QStringLiteral("clip %1 gain region [%2,%3) outside [0,1]")
                                .arg(c.id)
                                .arg(reg.start)
                                .arg(reg.end));
          }
          if (!std::isfinite(reg.gainDb)) {
            problems.append(
                QStringLiteral("clip %1 gain region has non-finite gain").arg(c.id));
          }
        }
      }
      return problems.isEmpty()
                 ? QString()
                 : QStringLiteral("%1 | %2").arg(problems.join(QStringLiteral("; ")), describe());
    };

    QRandomGenerator rng(seed * 7919u);
    auto pick = [&rng](qint64 low, qint64 high) {  // inclusive, tolerates inverted bounds
      if (high <= low) {
        return low;
      }
      return low + static_cast<qint64>(rng.bounded(static_cast<quint32>(high - low + 1)));
    };
    auto randomClip = [&doc, &rng]() -> const AudioClip * {
      if (doc.clips().isEmpty()) {
        return nullptr;
      }
      return &doc.clips().at(static_cast<int>(rng.bounded(static_cast<quint32>(doc.clips().size()))));
    };

    for (int step = 0; step < 80; ++step) {
      // Ids, never clip pointers: every edit replaces the document's clip
      // array, so a pointer taken before one is dangling after it.
      const AudioClip *picked = randomClip();
      const quint64 clip = picked ? picked->id : 0;
      const qint64 clipStart = picked ? picked->timelineStartFrame : 0;
      const qint64 clipEnd = picked ? picked->timelineEndFrame() : 0;
      const qint64 clipSourceCount = picked ? picked->sourceFrameCount : 0;
      // A third of the calls pass values outside the valid domain on purpose:
      // the document is expected to clamp them, not to trust its callers.
      const bool abusive = (rng.bounded(3) == 0);
      switch (rng.bounded(13)) {
      case 0:
        if (clip != 0) {
          doc.splitClipAt(clip, pick(clipStart, clipEnd + (abusive ? 4000 : 0)));
        }
        break;
      case 1:
        doc.deleteRange(pick(0, 48000), pick(0, 72000), (step % 2) == 0);
        break;
      case 2:
        if (clip != 0) {
          doc.trimClip(clip, pick(-5000, 96000), pick(-5000, clipSourceCount + 5000),
                       pick(-10, clipSourceCount + 5000));
        }
        break;
      case 3:
        if (clip != 0) {
          doc.moveClip(clip, pick(-5000, 96000));
        }
        break;
      case 4:
        if (clip != 0) {
          doc.setClipFades(clip, pick(-100, 40000), pick(-100, 40000),
                           (step % 2) ? FadeCurve::EqualPower : FadeCurve::Linear,
                           FadeCurve::Linear, 0.4, 0.7);
        }
        break;
      case 5:
        doc.applyFadeToRange(pick(0, 48000), pick(48000, 96000), (step % 3) != 0);
        break;
      case 6:
        if (clip != 0) {
          doc.setClipStretch(clip, (abusive ? 0.01 : 0.5) + 0.4 * (step % 4), (step % 5) - 2.0);
        }
        break;
      case 7:
        if (clip != 0) {
          doc.setClipStretchCurve(clip, {{0.0, 1.0, 0.0}, {0.5, 1.5, 1.0}, {1.0, 0.75, 0.0}});
          doc.setClipCurveMode(clip, CurveMode::Tempo);
        }
        break;
      case 8:
        if (doc.clips().size() >= 2) {
          const AudioClip *a = randomClip();
          const AudioClip *b = randomClip();
          if (a && b && a->id != b->id) {
            doc.crossjoinClips(a->id, b->id, pick(1, 8000));
          }
        }
        break;
      case 9:
        doc.pasteClips(doc.copyRange(pick(0, 48000), pick(48000, 72000)), pick(0, 24000),
                       step % 2 ? doc.defaultTrackId() : 0);
        break;
      case 10:
        if (clip != 0 && doc.clips().size() > 1) {
          doc.removeClip(clip);
        }
        break;
      case 11:
        doc.amplifyRange(pick(0, 48000), pick(48000, 96000), (step % 7) - 3.0);
        break;
      default:
        if (clip != 0) {
          doc.normalizeClip(clip, (step % 2) ? -1.0 : -12.0);
          doc.setClipCurveMode(clip, (step % 3) ? CurveMode::None : CurveMode::Pitch);
        }
        break;
      }
      const QString report = violations();
      QVERIFY2(report.isEmpty(),
               qPrintable(QStringLiteral("seed %1 step %2: invariant broken: %3")
                              .arg(seed)
                              .arg(step)
                              .arg(report)));
    }

    const QString finalState = serializedState(doc);
    while (doc.undoStack()->canUndo()) {
      doc.undoStack()->undo();
    }
    const QString undone = serializedState(doc);
    QVERIFY2(undone == emptyState, qPrintable(QStringLiteral("seed %1: undo-all left %2")
                                                  .arg(seed)
                                                  .arg(undone)));
    while (doc.undoStack()->canRedo()) {
      doc.undoStack()->redo();
    }
    QVERIFY2(serializedState(doc) == finalState,
             qPrintable(QStringLiteral("seed %1: redo-all did not rebuild the state").arg(seed)));
  }
}

void TimelineTest::removeSilenceTrimsOtherTracksLeftAndPreservesLength() {
  constexpr int kRate = 8000;
  constexpr qint64 kMs = kRate / 1000;
  TimelineDocument doc;
  doc.setSampleRate(kRate);

  // Track 1 (selected): silence at [1000ms, 1200ms) (200 ms) and [2000ms, 2300ms) (300 ms).
  auto bass = segmentedSource(
      QStringLiteral("bass.wav"), kRate,
      {{1000 * kMs, 0.5f},
       {200 * kMs, 0.001f},
       {800 * kMs, 0.5f},
       {300 * kMs, 0.001f},
       {700 * kMs, 0.5f}});
  // Track 2 (other): silence sits immediately LEFT of Track 1's silences.
  auto drums = segmentedSource(
      QStringLiteral("drums.wav"), kRate,
      {{800 * kMs, 0.8f},
       {200 * kMs, 0.0f},
       {700 * kMs, 0.8f},
       {300 * kMs, 0.0f},
       {1000 * kMs, 0.8f}});

  const quint64 t1 = doc.defaultTrackId();
  doc.appendSource(bass, t1);
  const quint64 c2 = doc.appendSourceToNewTrack(drums);
  const quint64 t2 = doc.clipById(c2)->trackId;

  RemoveSilenceOptions opts;
  opts.selectedTrackIds = {t1};
  opts.thresholdDb = -40.0;
  opts.minSilenceMs = 50.0;
  opts.analysisWindowMs = 10.0;
  opts.offsetMs = 0.0;

  RemoveSilenceResult res;
  QVERIFY(doc.removeSilence(opts, &res));
  QCOMPARE(res.regions.size(), 2);
  QCOMPARE(res.totalFramesRemoved, qint64(500 * kMs));
  QCOMPARE(doc.trackEndFrame(t1), qint64(2500 * kMs));
  QCOMPARE(doc.trackEndFrame(t2), qint64(2500 * kMs));
  QCOMPARE(doc.totalFrames(), qint64(2500 * kMs));

  std::vector<float> buf(static_cast<size_t>(2500 * kMs) * 2);
  doc.mixBlock(0, 2500 * kMs, buf.data());
  for (qint64 f = 0; f < 2500 * kMs; ++f) {
    QVERIFY2(std::abs(buf[static_cast<size_t>(f * 2)] - 1.3f) < 1e-4f,
             qPrintable(QStringLiteral("frame %1 was %2")
                            .arg(f)
                            .arg(buf[static_cast<size_t>(f * 2)])));
  }

  doc.undoStack()->undo();
  QCOMPARE(doc.trackEndFrame(t1), qint64(3000 * kMs));
  QCOMPARE(doc.trackEndFrame(t2), qint64(3000 * kMs));
  doc.undoStack()->redo();
  QCOMPARE(doc.trackEndFrame(t1), qint64(2500 * kMs));
  QCOMPARE(doc.trackEndFrame(t2), qint64(2500 * kMs));
}

void TimelineTest::
    removeSilenceWrapsNegativeStartToPreserveLengthAndAppliesOffset() {
  constexpr int kRate = 8000;
  constexpr qint64 kMs = kRate / 1000;
  {
    TimelineDocument doc;
    doc.setSampleRate(kRate);
    // Silence starts at 100 ms and is 300 ms long: 100 - 300 = -200 ms < 0.
    auto t1Src = segmentedSource(
        QStringLiteral("s1.wav"), kRate,
        {{100 * kMs, 0.5f}, {300 * kMs, 0.0f}, {600 * kMs, 0.5f}});
    auto t2Src = rampSource(QStringLiteral("s2.wav"), kRate, 1000 * kMs);
    const quint64 t1 = doc.defaultTrackId();
    doc.appendSource(t1Src, t1);
    const quint64 c2 = doc.appendSourceToNewTrack(t2Src);
    const quint64 t2 = doc.clipById(c2)->trackId;

    RemoveSilenceOptions opts;
    opts.selectedTrackIds = {t1};
    opts.thresholdDb = -40.0;
    opts.minSilenceMs = 50.0;
    opts.analysisWindowMs = 10.0;

    QVERIFY(doc.removeSilence(opts));
    QCOMPARE(doc.trackEndFrame(t1), qint64(700 * kMs));
    QCOMPARE(doc.trackEndFrame(t2), qint64(700 * kMs));

    doc.setTrackMuted(t1, true);
    std::vector<float> sample(2);
    doc.mixBlock(0, 1, sample.data());
    QVERIFY(std::abs(sample[0] - 0.3f) < 1e-4f);
  }

  {
    TimelineDocument doc;
    doc.setSampleRate(kRate);
    auto t1Src = segmentedSource(
        QStringLiteral("o1.wav"), kRate,
        {{500 * kMs, 0.5f}, {200 * kMs, 0.0f}, {800 * kMs, 0.5f}});
    auto t2Src = segmentedSource(
        QStringLiteral("o2.wav"), kRate,
        {{600 * kMs, 0.8f}, {200 * kMs, 0.0f}, {700 * kMs, 0.8f}});
    const quint64 t1 = doc.defaultTrackId();
    doc.appendSource(t1Src, t1);
    const quint64 c2 = doc.appendSourceToNewTrack(t2Src);
    const quint64 t2 = doc.clipById(c2)->trackId;

    RemoveSilenceOptions opts;
    opts.selectedTrackIds = {t1};
    opts.thresholdDb = -40.0;
    opts.minSilenceMs = 50.0;
    opts.analysisWindowMs = 10.0;
    opts.offsetMs = 300.0;

    QVERIFY(doc.removeSilence(opts));
    QCOMPARE(doc.trackEndFrame(t1), qint64(1300 * kMs));
    QCOMPARE(doc.trackEndFrame(t2), qint64(1300 * kMs));

    std::vector<float> buf(static_cast<size_t>(1300 * kMs) * 2);
    doc.mixBlock(0, 1300 * kMs, buf.data());
    for (qint64 f = 0; f < 1300 * kMs; ++f) {
      QVERIFY(std::abs(buf[static_cast<size_t>(f * 2)] - 1.3f) < 1e-4f);
    }
  }
}

void TimelineTest::removeSilenceMultiTrackSelectionPaddingRmsAndScope() {
  constexpr int kRate = 8000;
  constexpr qint64 kMs = kRate / 1000;
  TimelineDocument doc;
  doc.setSampleRate(kRate);

  auto s1 = segmentedSource(
      QStringLiteral("m1.wav"), kRate,
      {{200 * kMs, 0.5f}, {300 * kMs, 0.0f}, {300 * kMs, 0.0f}, {200 * kMs, 0.5f}});
  auto s2 = segmentedSource(
      QStringLiteral("m2.wav"), kRate,
      {{200 * kMs, 0.5f}, {300 * kMs, 0.5f}, {300 * kMs, 0.0f}, {200 * kMs, 0.5f}});
  auto s3 = constantSource(QStringLiteral("m3.wav"), kRate, 1000 * kMs, 0.25f, 0.25f);

  const quint64 t1 = doc.defaultTrackId();
  doc.appendSource(s1, t1);
  const quint64 t2 = doc.clipById(doc.appendSourceToNewTrack(s2))->trackId;
  const quint64 t3 = doc.clipById(doc.appendSourceToNewTrack(s3))->trackId;

  RemoveSilenceOptions opts;
  opts.selectedTrackIds = {t1, t2};
  opts.thresholdDb = -40.0;
  opts.minSilenceMs = 50.0;
  opts.analysisWindowMs = 10.0;
  opts.paddingMs = 40.0;
  opts.edgeFadeMs = 10.0;
  opts.useRms = true;

  RemoveSilenceResult res;
  QVERIFY(doc.removeSilence(opts, &res));
  QCOMPARE(res.regions.size(), 1);
  QCOMPARE(res.totalFramesRemoved, qint64(260 * kMs));
  QCOMPARE(doc.trackEndFrame(t1), qint64(740 * kMs));
  QCOMPARE(doc.trackEndFrame(t2), qint64(740 * kMs));
  QCOMPARE(doc.trackEndFrame(t3), qint64(740 * kMs));
}

void TimelineTest::
    amplifySilenceBoostsOnlyQuietPartsInsideSelectionUpToBaseline() {
  TimelineDocument doc;
  doc.setSampleRate(1000);

  // [0, 500): loud 0.5 (-6 dB)
  // [500, 1000): quiet 0.02 (~-33.98 dB)
  // [1000, 1500): loud 0.5 (-6 dB)
  // [1500, 2000): quiet 0.02 outside [0, 1500) selection
  // [2000, 2500): true digital zero 0.0 (< noise floor)
  auto src = segmentedSource(
      QStringLiteral("boost.wav"), 1000,
      {{500, 0.5f}, {500, 0.02f}, {500, 0.5f}, {500, 0.02f}, {500, 0.0f}});
  const quint64 t1 = doc.defaultTrackId();
  const quint64 clipId = doc.appendSource(src, t1);

  AmplifySilenceOptions opts;
  opts.selectedTrackIds = {t1};
  opts.rangeStartFrame = 0;
  opts.rangeEndFrame = 1500;
  opts.thresholdDb = -20.0;
  opts.targetBaselineDb = -12.0;
  opts.floorDb = -80.0;
  opts.maxGainDb = 36.0;
  opts.minDurationMs = 30.0;
  opts.analysisWindowMs = 20.0;

  AmplifySilenceResult res;
  QVERIFY(doc.amplifySilence(opts, &res));
  QCOMPARE(res.clipsModified, 1);
  QCOMPARE(doc.clips().size(), 1);
  QVERIFY(!doc.clipById(clipId)->gainRegions.isEmpty());

  std::vector<float> sample(2);
  doc.mixBlock(250, 1, sample.data());
  QVERIFY(std::abs(sample[0] - 0.5f) < 1e-4f);

  // -12 dB ~= 0.2512 amplitude
  doc.mixBlock(750, 1, sample.data());
  QVERIFY2(std::abs(sample[0] - 0.2512f) < 0.01f,
           qPrintable(QStringLiteral("boosted level was %1").arg(sample[0])));

  doc.mixBlock(1250, 1, sample.data());
  QVERIFY(std::abs(sample[0] - 0.5f) < 1e-4f);

  // Outside [0, 1500) selection stays untouched!
  doc.mixBlock(1750, 1, sample.data());
  QVERIFY(std::abs(sample[0] - 0.02f) < 1e-4f);

  // Also check digital zero below floorDb stays 0 even when selected.
  opts.rangeStartFrame = 1900;
  opts.rangeEndFrame = 2500;
  QVERIFY(!doc.amplifySilence(opts));
  doc.mixBlock(2200, 1, sample.data());
  QCOMPARE(sample[0], 0.0f);

  doc.undoStack()->undo();
  doc.mixBlock(750, 1, sample.data());
  QVERIFY(std::abs(sample[0] - 0.02f) < 1e-4f);
}

void TimelineTest::removeClippingLimitsPeaksReconstructsFlatTopsAndHealsClicks() {
  constexpr int kRate = 48000;

  // 1. Over-full-scale clipping brought below ceiling without hard-clipping.
  {
    TimelineDocument doc;
    doc.setSampleRate(kRate);
    auto src = sineSource(QStringLiteral("hot.wav"), kRate, kRate / 4, 220.0, 0.5f);
    const quint64 t1 = doc.defaultTrackId();
    const quint64 id = doc.appendSource(src, t1);
    QVERIFY(doc.setClipGainDb(id, 12.0)); // peak ~2.0

    RemoveClippingOptions opts;
    opts.selectedTrackIds = {t1};
    opts.repair.ceilingDb = -1.0; // ~0.8913
    const AudioRepair::ScanSummary summary = doc.previewRemoveClipping(opts);
    QVERIFY(summary.clippedSamples > 0);
    QVERIFY(doc.removeClipping(opts));
    QTRY_VERIFY_WITH_TIMEOUT(doc.activeRepairJobs() == 0, 10000);

    std::vector<float> buf(static_cast<size_t>(kRate / 4) * 2);
    doc.mixBlock(0, kRate / 4, buf.data());
    float peak = 0.0f;
    for (float s : buf) {
      peak = std::max(peak, std::abs(s));
    }
    QVERIFY2(peak <= 0.893f, qPrintable(QStringLiteral("peak was %1").arg(peak)));
    QVERIFY(peak > 0.80f);

    doc.undoStack()->undo();
    doc.mixBlock(0, kRate / 4, buf.data());
    float undonePeak = 0.0f;
    for (float s : buf) {
      undonePeak = std::max(undonePeak, std::abs(s));
    }
    QVERIFY(undonePeak > 1.8f);
  }

  // 2. Flat-top declipping reconstructs saturated crests.
  {
    constexpr qint64 kFrames = 4800;
    std::vector<float> clippedPcm(static_cast<size_t>(kFrames) * 2);
    for (qint64 i = 0; i < kFrames; ++i) {
      const float raw = 1.35f * static_cast<float>(std::sin(2.0 * M_PI * 180.0 * i / kRate));
      const float hard = std::clamp(raw, -0.75f, 0.75f);
      clippedPcm[static_cast<size_t>(i * 2)] = hard;
      clippedPcm[static_cast<size_t>(i * 2 + 1)] = hard;
    }
    auto src = AudioSource::fromInterleaved(QStringLiteral("flattop.wav"),
                                            QStringLiteral("Flattop"), kRate,
                                            std::move(clippedPcm));
    TimelineDocument doc;
    doc.setSampleRate(kRate);
    const quint64 t1 = doc.defaultTrackId();
    doc.appendSource(src, t1);

    RemoveClippingOptions opts;
    opts.selectedTrackIds = {t1};
    opts.repair.ceilingDb = 0.0;
    opts.repair.declipFlatTops = true;
    opts.repair.declipSensitivity = 0.7;
    opts.repair.removeClicks = false;
    opts.repair.distortionSmoothing = 0.0;
    const AudioRepair::ScanSummary summary = doc.previewRemoveClipping(opts);
    QVERIFY(summary.flatTopRuns > 0);
    QVERIFY(doc.removeClipping(opts));
    QTRY_VERIFY_WITH_TIMEOUT(doc.activeRepairJobs() == 0, 10000);

    std::vector<float> buf(static_cast<size_t>(kFrames) * 2);
    doc.mixBlock(0, kFrames, buf.data());
    float peak = 0.0f;
    for (float s : buf) {
      peak = std::max(peak, std::abs(s));
    }
    QVERIFY2(peak > 0.78f, qPrintable(QStringLiteral("reconstructed peak was %1").arg(peak)));
  }

  // 3. Click/pop spike healing inside a selected sub-range leaves exterior intact.
  {
    constexpr qint64 kFrames = 4800;
    std::vector<float> clickPcm(static_cast<size_t>(kFrames) * 2);
    for (qint64 i = 0; i < kFrames; ++i) {
      const float v = 0.25f * static_cast<float>(std::sin(2.0 * M_PI * 120.0 * i / kRate));
      clickPcm[static_cast<size_t>(i * 2)] = v;
      clickPcm[static_cast<size_t>(i * 2 + 1)] = v;
    }
    clickPcm[2000 * 2] = 0.95f;
    clickPcm[2000 * 2 + 1] = 0.95f;
    clickPcm[4200 * 2] = 0.95f;
    clickPcm[4200 * 2 + 1] = 0.95f;
    auto src = AudioSource::fromInterleaved(QStringLiteral("click.wav"),
                                            QStringLiteral("Click"), kRate,
                                            std::move(clickPcm));
    TimelineDocument doc;
    doc.setSampleRate(kRate);
    const quint64 t1 = doc.defaultTrackId();
    doc.appendSource(src, t1);

    RemoveClippingOptions opts;
    opts.selectedTrackIds = {t1};
    opts.rangeStartFrame = 1000;
    opts.rangeEndFrame = 3000;
    opts.repair.ceilingDb = 0.0;
    opts.repair.declipFlatTops = false;
    opts.repair.removeClicks = true;
    opts.repair.declickSensitivity = 0.6;
    opts.repair.distortionSmoothing = 0.0;
    const AudioRepair::ScanSummary summary = doc.previewRemoveClipping(opts);
    QVERIFY(summary.clickGlitches > 0);
    QVERIFY(doc.removeClipping(opts));
    QTRY_VERIFY_WITH_TIMEOUT(doc.activeRepairJobs() == 0, 10000);

    std::vector<float> sample(2);
    doc.mixBlock(2000, 1, sample.data());
    QVERIFY2(std::abs(sample[0]) < 0.30f,
             qPrintable(QStringLiteral("healed spike was %1").arg(sample[0])));

    // Click outside [1000, 3000) stays untouched.
    doc.mixBlock(4200, 1, sample.data());
    QVERIFY(std::abs(sample[0] - 0.95f) < 1e-4f);
  }
}

QTEST_GUILESS_MAIN(TimelineTest)
#include "timeline_test.moc"
