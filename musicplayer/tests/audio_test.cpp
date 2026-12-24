#include <common-qt/audio_engine.h>
using CommonUi::AudioEffects;
using CommonUi::AudioEngine;
using CommonUi::PlaybackState;
using CommonUi::RepeatMode;
using CommonUi::StartMode;
using CommonUi::mpvAudioFilter;

#include "audio/audio_edit_manager.h"
#include <common-qt/audio_format_info.h>
#include <common-qt/audio_metadata_io.h>
#include <common-qt/process_runner.h>
#include <QBuffer>
#include <QImage>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

class AudioTest : public QObject {
  Q_OBJECT

private slots:
  void testInitialState();
  void testRepeatModes();
  void testShuffleMode();
  void testLoopPointsMath();
  void testToggleLoopAtAdvancesThroughABAndClear();
  void testSimulatedPositionTriggersLoop();
  void testEofRepeatsOne();
  void testPausedLoadDoesNotStartPlayback();
  void pauseDuringLoadRemainsPausedAfterFileLoaded();
  void stoppedAndOverlappingPausedLoadsNeverStartPlayback();
  void failedAudioSaveKeepsOriginalAndUnsavedEdit();
  void stagedEditsStayFloatAndPreserveMetadataAndPictures();
  void testAudioEffectsAreStoredAndAnnounced();
  void testMpvEffectGraphGroupsEqualizerAndPitchOptions();
  void testTrackChangedSignal();
};

void AudioTest::testInitialState() {
  AudioEngine engine;
  QCOMPARE(engine.state(), PlaybackState::Stopped);
  QCOMPARE(engine.positionMs(), 0);
  QCOMPARE(engine.durationMs(), 0);
  QCOMPARE(engine.repeatMode(), RepeatMode::Off);
  QVERIFY(!engine.hasLoopA());
  QVERIFY(!engine.hasLoopB());
}

void AudioTest::testRepeatModes() {
  AudioEngine engine;
  QSignalSpy spy(&engine, &AudioEngine::repeatModeChanged);

  const struct {
    RepeatMode mode;
    int expectedSpyCount;
  } cases[] = {{RepeatMode::One, 1}, {RepeatMode::All, 2}, {RepeatMode::Off, 3}};
  for (const auto &c : cases) {
    engine.setRepeatMode(c.mode);
    QCOMPARE(engine.repeatMode(), c.mode);
    QCOMPARE(spy.count(), c.expectedSpyCount);
  }
}

void AudioTest::testShuffleMode() {
  AudioEngine engine;
  QSignalSpy spy(&engine, &AudioEngine::shuffleEnabledChanged);

  const struct {
    bool enabled;
    int expectedSpyCount;
  } cases[] = {{true, 1}, {true, 1}, {false, 2}};
  for (const auto &c : cases) {
    engine.setShuffleEnabled(c.enabled);
    QCOMPARE(engine.shuffleEnabled(), c.enabled);
    QCOMPARE(spy.count(), c.expectedSpyCount);
  }
}

void AudioTest::testLoopPointsMath() {
  AudioEngine engine;
  QSignalSpy spy(&engine, &AudioEngine::loopPointsChanged);

  engine.setLoopA(1000);
  QVERIFY(engine.hasLoopA());
  QCOMPARE(engine.loopAMs(), 1000);
  QVERIFY(!engine.hasLoopB());
  QCOMPARE(spy.count(), 1);

  engine.setLoopB(500);
  QVERIFY(!engine.hasLoopB());

  engine.setLoopB(3000);
  QVERIFY(engine.hasLoopB());
  QCOMPARE(engine.loopBMs(), 3000);
  QCOMPARE(spy.count(), 2);

  engine.clearLoop();
  QVERIFY(!engine.hasLoopA());
  QVERIFY(!engine.hasLoopB());
  QCOMPARE(spy.count(), 3);
}

void AudioTest::testToggleLoopAtAdvancesThroughABAndClear() {
  AudioEngine engine;

  const struct {
    qint64 pos;
    qint64 expectA;
    qint64 expectB;
  } steps[] = {{1000, 1000, -1}, {500, 500, -1}, {3000, 500, 3000}, {4000, -1, -1}};
  for (const auto &s : steps) {
    engine.toggleLoopAt(s.pos);
    QCOMPARE(engine.loopAMs(), s.expectA);
    QCOMPARE(engine.loopBMs(), s.expectB);
  }
}

void AudioTest::testSimulatedPositionTriggersLoop() {
  AudioEngine engine;
  engine.setLoopA(1000);
  engine.setLoopB(4000);

  engine.simulatePosition(2000);
  QCOMPARE(engine.positionMs(), 2000);

  // Simulating position past Loop B should trigger loop back to Loop A
  engine.simulatePosition(4050);
  QCOMPARE(engine.positionMs(), 1000);
}

void AudioTest::testEofRepeatsOne() {
  AudioEngine engine;
  QSignalSpy finishedSpy(&engine, &AudioEngine::trackFinished);

  engine.setRepeatMode(RepeatMode::Off);
  engine.simulateEof();
  QCOMPARE(finishedSpy.count(), 1);

  engine.setRepeatMode(RepeatMode::One);
  engine.simulatePosition(5000);
  engine.simulateEof();
  // In Repeat One mode, trackFinished is not emitted, track loops to 0
  QCOMPARE(finishedSpy.count(), 1);
  QCOMPARE(engine.positionMs(), 0);
}

void AudioTest::testPausedLoadDoesNotStartPlayback() {
  // mpv queues loadfile, so the path never has to decode: what is under test is
  // which pause flag the engine asks for. Restoring the session used to un-pause
  // itself once the file loaded, and the previous song started on its own.
  AudioEngine engine;

  QVERIFY(engine.loadFile(QStringLiteral("/nonexistent/silent.mp3"), StartMode::Paused));
  QCOMPARE(engine.state(), PlaybackState::Paused);

  QVERIFY(engine.loadFile(QStringLiteral("/nonexistent/silent.mp3")));
  QCOMPARE(engine.state(), PlaybackState::Playing);
}

void AudioTest::pauseDuringLoadRemainsPausedAfterFileLoaded() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString wavPath = temp.filePath(QStringLiteral("silent.wav"));

  // A valid one-second PCM file lets mpv reach FILE_LOADED without relying on
  // a user's music collection or audio device.
  QByteArray wav;
  QDataStream stream(&wav, QIODevice::WriteOnly);
  stream.setByteOrder(QDataStream::LittleEndian);
  stream.writeRawData("RIFF", 4);
  stream << quint32(36 + 16000);
  stream.writeRawData("WAVEfmt ", 8);
  stream << quint32(16) << quint16(1) << quint16(1) << quint32(8000) << quint32(16000)
         << quint16(2) << quint16(16);
  stream.writeRawData("data", 4);
  stream << quint32(16000);
  wav.append(QByteArray(16000, '\0'));
  QFile file(wavPath);
  QVERIFY(file.open(QIODevice::WriteOnly));
  QCOMPARE(file.write(wav), qint64(wav.size()));
  file.close();

  const QByteArray oldSandbox = qgetenv("DOTFILES_TEST_SANDBOX_ACTIVE");
  qputenv("DOTFILES_TEST_SANDBOX_ACTIVE", "1");
  {
    AudioEngine engine;
    QSignalSpy stateSpy(&engine, &AudioEngine::stateChanged);
    QVERIFY(engine.loadFile(wavPath));
    engine.pause();
    QCOMPARE(engine.state(), PlaybackState::Paused);

    // First two notifications are load=playing and the immediate pause;
    // the third is mpv's FILE_LOADED acknowledgement.
    QTRY_VERIFY_WITH_TIMEOUT(stateSpy.count() >= 3, 5000);
    QCOMPARE(engine.state(), PlaybackState::Paused);
  }
  if (oldSandbox.isNull()) {
    qunsetenv("DOTFILES_TEST_SANDBOX_ACTIVE");
  } else {
    qputenv("DOTFILES_TEST_SANDBOX_ACTIVE", oldSandbox);
  }
}

void AudioTest::stoppedAndOverlappingPausedLoadsNeverStartPlayback() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString wavPath = temp.filePath(QStringLiteral("silent.wav"));

  QByteArray wav;
  QDataStream stream(&wav, QIODevice::WriteOnly);
  stream.setByteOrder(QDataStream::LittleEndian);
  stream.writeRawData("RIFF", 4);
  stream << quint32(36 + 16000);
  stream.writeRawData("WAVEfmt ", 8);
  stream << quint32(16) << quint16(1) << quint16(1) << quint32(8000) << quint32(16000)
         << quint16(2) << quint16(16);
  stream.writeRawData("data", 4);
  stream << quint32(16000);
  wav.append(QByteArray(16000, '\0'));
  QFile file(wavPath);
  QVERIFY(file.open(QIODevice::WriteOnly));
  QCOMPARE(file.write(wav), qint64(wav.size()));
  file.close();

  const QByteArray oldSandbox = qgetenv("DOTFILES_TEST_SANDBOX_ACTIVE");
  qputenv("DOTFILES_TEST_SANDBOX_ACTIVE", "1");
  {
    AudioEngine engine;
    QSignalSpy stateSpy(&engine, &AudioEngine::stateChanged);
    QSignalSpy finishedSpy(&engine, &AudioEngine::trackFinished);

    // Idle mpv must not flip a stopped engine to Playing via initial pause=0.
    QTest::qWait(100);
    QCOMPARE(engine.state(), PlaybackState::Stopped);
    QCOMPARE(stateSpy.count(), 0);

    // stop() issued before FILE_LOADED arrives must keep the engine stopped.
    QVERIFY(engine.loadFile(wavPath, StartMode::Play));
    engine.stop();
    QCOMPARE(engine.state(), PlaybackState::Stopped);
    QTest::qWait(200);
    QCOMPARE(engine.state(), PlaybackState::Stopped);
    QCOMPARE(stateSpy.count(), 2);

    // Overlapping play -> paused loads and swaps must stay paused across FILE_LOADED.
    stateSpy.clear();
    QVERIFY(engine.loadFile(wavPath, StartMode::Play));
    QVERIFY(engine.loadFile(wavPath, StartMode::Paused));
    QTRY_VERIFY_WITH_TIMEOUT(stateSpy.count() >= 3, 5000);
    for (int i = 1; i < stateSpy.count(); ++i) {
      QCOMPARE(stateSpy.at(i).at(0).value<PlaybackState>(), PlaybackState::Paused);
    }
    QVERIFY(engine.swapActiveFile(wavPath, wavPath, AudioEffects::flat()));
    QTest::qWait(200);
    QCOMPARE(engine.state(), PlaybackState::Paused);

    // Seeking to EOF while paused must not emit trackFinished() and auto-advance.
    engine.seek(1000);
    QTest::qWait(200);
    QCOMPARE(finishedSpy.count(), 0);
    QCOMPARE(engine.state(), PlaybackState::Paused);
  }
  if (oldSandbox.isNull()) {
    qunsetenv("DOTFILES_TEST_SANDBOX_ACTIVE");
  } else {
    qputenv("DOTFILES_TEST_SANDBOX_ACTIVE", oldSandbox);
  }
}

void AudioTest::failedAudioSaveKeepsOriginalAndUnsavedEdit() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString originalPath = temp.filePath(QStringLiteral("original.wav"));
  const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
  if (ffmpeg.isEmpty()) {
    QSKIP("ffmpeg required to verify staged edits are encoded on save");
  }
  const CommonUi::ProcessResult createdOriginal = CommonUi::ProcessRunner::runSync(
      ffmpeg,
      {QStringLiteral("-y"), QStringLiteral("-f"), QStringLiteral("lavfi"),
       QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=44100"),
       QStringLiteral("-t"), QStringLiteral("0.1"), QStringLiteral("-ac"), QStringLiteral("2"),
       QStringLiteral("-c:a"), QStringLiteral("pcm_s16le"), originalPath},
      10000);
  QVERIFY2(createdOriginal.succeeded(), qPrintable(createdOriginal.standardError));
  QFile original(originalPath);
  QVERIFY(original.open(QIODevice::ReadOnly));
  const QByteArray originalBytes = original.readAll();
  original.close();
  const QString preexistingBackupPath = originalPath + QStringLiteral(".bak");
  QFile preexistingBackup(preexistingBackupPath);
  QVERIFY(preexistingBackup.open(QIODevice::WriteOnly));
  QCOMPARE(preexistingBackup.write("keep this backup"), qint64(16));
  preexistingBackup.close();

  AudioEditManager *manager = AudioEditManager::instance();
  manager->undoStack()->clear();
  const QString missingEdit = temp.filePath(QStringLiteral("missing-edit.wav"));
  manager->setActiveState(originalPath, missingEdit, {QStringLiteral("Trim")});

  // A missing staged render must not replace the original or clear the dirty
  // state, so the user can retry or discard it.
  QVERIFY(!manager->saveChanges(originalPath));
  QFile restored(originalPath);
  QVERIFY(restored.open(QIODevice::ReadOnly));
  QCOMPARE(restored.readAll(), originalBytes);
  QVERIFY(manager->hasUnsavedChanges(originalPath));
  QCOMPARE(manager->getActiveFilePath(originalPath), missingEdit);
  QFile preservedBackup(preexistingBackupPath);
  QVERIFY(preservedBackup.open(QIODevice::ReadOnly));
  QCOMPARE(preservedBackup.readAll(), QByteArray("keep this backup"));

  const QString validEdit = temp.filePath(QStringLiteral("edited.wav"));
  const CommonUi::ProcessResult createdEdit = CommonUi::ProcessRunner::runSync(
      ffmpeg,
      {QStringLiteral("-y"), QStringLiteral("-f"), QStringLiteral("lavfi"),
       QStringLiteral("-i"), QStringLiteral("sine=frequency=880:sample_rate=44100"),
       QStringLiteral("-t"), QStringLiteral("0.1"), QStringLiteral("-ac"), QStringLiteral("2"),
       QStringLiteral("-c:a"), QStringLiteral("pcm_f32le"), validEdit},
      10000);
  QVERIFY2(createdEdit.succeeded(), qPrintable(createdEdit.standardError));
  manager->setActiveState(originalPath, validEdit, {QStringLiteral("Trim")});
  QVERIFY(manager->saveChanges(originalPath));
  QVERIFY(!manager->hasUnsavedChanges(originalPath));
  QFile saved(originalPath);
  QVERIFY(saved.open(QIODevice::ReadOnly));
  QVERIFY(saved.size() > 44);
  const CommonUi::AudioFormatInfo savedFormat = CommonUi::AudioFormat::probeFile(originalPath);
  QVERIFY(savedFormat.isValid());
  QCOMPARE(savedFormat.sampleRate, 44100);
  QCOMPARE(savedFormat.channels, 2);
  QVERIFY(!QFile::exists(validEdit));
  QVERIFY(QFile::exists(preexistingBackupPath));

  manager->setActiveState(originalPath, originalPath, {});
}

void AudioTest::stagedEditsStayFloatAndPreserveMetadataAndPictures() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString ffmpeg = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
  if (ffmpeg.isEmpty()) {
    QSKIP("ffmpeg required to verify non-destructive edit rendering");
  }
  const QString originalPath = temp.filePath(QStringLiteral("source.flac"));
  const CommonUi::ProcessResult created = CommonUi::ProcessRunner::runSync(
      ffmpeg,
      {QStringLiteral("-y"), QStringLiteral("-f"), QStringLiteral("lavfi"),
       QStringLiteral("-i"), QStringLiteral("sine=frequency=440:sample_rate=44100"),
       QStringLiteral("-t"), QStringLiteral("0.2"), QStringLiteral("-ac"), QStringLiteral("2"),
       QStringLiteral("-c:a"), QStringLiteral("flac"), QStringLiteral("-sample_fmt"),
       QStringLiteral("s16"), QStringLiteral("-bits_per_raw_sample"), QStringLiteral("16"),
       originalPath},
      10000);
  QVERIFY2(created.succeeded(), qPrintable(created.standardError));

  CommonUi::AudioMetadata metadata;
  metadata.setTitle(QStringLiteral("Preserved song"));
  metadata.setValues(QStringLiteral("CUSTOM_MOOD"),
                     {QStringLiteral("Quiet"), QStringLiteral("Warm")});
  QImage cover(12, 12, QImage::Format_RGB32);
  cover.fill(Qt::magenta);
  QByteArray coverBytes;
  QBuffer coverBuffer(&coverBytes);
  QVERIFY(coverBuffer.open(QIODevice::WriteOnly));
  QVERIFY(cover.save(&coverBuffer, "PNG"));
  metadata.pictures = {
      CommonUi::EmbeddedPicture::frontCover(coverBytes, QStringLiteral("image/png"),
                                            QStringLiteral("Front")),
      CommonUi::EmbeddedPicture{coverBytes, QStringLiteral("image/png"),
                                QStringLiteral("Back"),
                                CommonUi::EmbeddedPicture::kTypeBackCover, 12, 12, 24, 0},
  };
  const CommonUi::AudioMetadataWriteResult write =
      CommonUi::AudioMetadataIo::write(originalPath, metadata, false, false);
  QVERIFY2(write.ok, qPrintable(write.error));

  const QString firstStage = AudioEditManager::generateTempFile(
      originalPath, originalPath, QStringLiteral("Fade In"), 0, 100);
  QVERIFY(!firstStage.isEmpty());
  const CommonUi::AudioFormatInfo firstFormat = CommonUi::AudioFormat::probeFile(firstStage);
  QVERIFY(firstFormat.isValid());
  QVERIFY(firstFormat.isFloat);

  const QString secondStage = AudioEditManager::generateTempFile(
      originalPath, firstStage, QStringLiteral("Fade Out"), 100, 200);
  QVERIFY(!secondStage.isEmpty());
  const CommonUi::AudioFormatInfo secondFormat = CommonUi::AudioFormat::probeFile(secondStage);
  QVERIFY(secondFormat.isValid());
  QVERIFY(secondFormat.isFloat);

  AudioEditManager *manager = AudioEditManager::instance();
  manager->undoStack()->clear();
  manager->setActiveState(originalPath, secondStage,
                          {QStringLiteral("Fade In"), QStringLiteral("Fade Out")});
  QVERIFY(manager->saveChanges(originalPath));

  const CommonUi::AudioFormatInfo finalFormat = CommonUi::AudioFormat::probeFile(originalPath);
  QVERIFY(finalFormat.isValid());
  QCOMPARE(finalFormat.codec, QStringLiteral("flac"));
  QCOMPARE(finalFormat.sampleRate, 44100);
  QCOMPARE(finalFormat.bitsPerSample, 24);
  bool metadataOk = false;
  const CommonUi::AudioMetadata finalMetadata =
      CommonUi::AudioMetadataIo::read(originalPath, &metadataOk);
  QVERIFY(metadataOk);
  QCOMPARE(finalMetadata.title(), metadata.title());
  QCOMPARE(finalMetadata.values(QStringLiteral("CUSTOM_MOOD")), metadata.values("CUSTOM_MOOD"));
  QCOMPARE(finalMetadata.pictures, metadata.pictures);
  manager->setActiveState(originalPath, originalPath, {});
}

void AudioTest::testAudioEffectsAreStoredAndAnnounced() {
  AudioEngine engine;
  QSignalSpy spy(&engine, &AudioEngine::audioEffectsChanged);

  AudioEffects effects = AudioEffects::flat();
  effects.gains[0] = 6;
  effects.tempoPercent = 110;
  effects.pitchPercent = 3;
  engine.setAudioEffects(effects);

  QCOMPARE(spy.count(), 1);
  QCOMPARE(engine.audioEffects().gains.first(), 6.0);
  QCOMPARE(engine.audioEffects().tempoPercent, 110);
  QCOMPARE(engine.audioEffects().pitchPercent, 3);
}

void AudioTest::testMpvEffectGraphGroupsEqualizerAndPitchOptions() {
  AudioEffects effects = AudioEffects::flat();
  effects.preampDb = 2;
  effects.gains[0] = 4;
  effects.pitchPercent = 5;

  const QString automatic = mpvAudioFilter(effects);
  QVERIFY2(automatic.startsWith(QStringLiteral("lavfi=[volume=2.0dB,equalizer=")),
           qPrintable(automatic));
  QVERIFY2(automatic.contains(QStringLiteral("],rubberband=pitch-scale=1.050")),
           qPrintable(automatic));
  QVERIFY(!automatic.contains(QStringLiteral("engine=faster")));

  const QString lowCpu = mpvAudioFilter(effects, true);
  QVERIFY2(lowCpu.contains(QStringLiteral("rubberband=pitch-scale=1.050:engine=faster")),
           qPrintable(lowCpu));
}

void AudioTest::testTrackChangedSignal() {
  AudioEngine engine;
  QSignalSpy spy(&engine, &AudioEngine::trackChanged);

  QVERIFY(engine.loadFile(QStringLiteral("/music/Artist - Song.mp3"), StartMode::Paused));
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.first().first().toString(), QStringLiteral("/music/Artist - Song.mp3"));
}

QTEST_GUILESS_MAIN(AudioTest)
#include "audio_test.moc"
