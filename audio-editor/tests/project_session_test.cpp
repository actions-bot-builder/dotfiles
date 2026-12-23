#include "../src/audio/clip_timeline.h"
#include <common-qt/ini_document.h>
#include "../src/project/project_archive.h"
#include "../src/project/project_file.h"
#include "../src/project/session_store.h"

#include <common-qt/session_journal.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include <zip.h>

#include <algorithm>
#include <vector>

namespace {

std::shared_ptr<AudioSource> sourceFor(const QString &path, int sampleRate = 1000,
                                       qint64 frames = 100) {
  std::vector<float> pcm(static_cast<size_t>(frames) * 2, 0.25f);
  return AudioSource::fromInterleaved(path, QFileInfo(path).fileName(), sampleRate,
                                      std::move(pcm));
}

ProjectData sampleProject() {
  ProjectData data;
  data.sampleRate = 8000;
  data.nextTrackId = 4;
  data.nextClipId = 7;
  data.primarySourcePath = QStringLiteral("/music/b.flac");
  data.metadataSnapshot.setTitle(QStringLiteral("Saved project title"));
  data.metadataSnapshot.setValues(QStringLiteral("CUSTOM_TAG"),
                                  {QStringLiteral("one"), QStringLiteral("two")});
  data.hasMetadataSnapshot = true;
  data.hasExportSettings = true;
  data.clippingPolicy = 1;
  data.exportBitDepth = 24;

  AudioTrack voice;
  voice.id = 1;
  voice.name = QStringLiteral("Voice = main");
  voice.muted = true;
  voice.effects = CommonUi::AudioEffects::flat();
  voice.effects.preampDb = -3.5;
  voice.effects.tempoPercent = 90;
  voice.effects.pitchPercent = -2;
  voice.effects.gains[0] = 4.5;
  voice.effects.gains[3] = -1.25;

  AudioTrack music;
  music.id = 2;
  music.name = QStringLiteral("Music\nbed");
  data.state.tracks.append(voice);
  data.state.tracks.append(music);

  AudioClip intro;
  intro.id = 1;
  intro.trackId = 1;
  intro.source = sourceFor(QStringLiteral("/music/a.wav"));
  intro.name = QStringLiteral("Intro");
  intro.timelineStartFrame = 500;
  intro.stackOrder = 7;
  intro.sourceStartFrame = 25;
  intro.sourceFrameCount = 75;
  intro.gainDb = -6.0;
  intro.muted = true;
  intro.fadeInFrames = 10;
  intro.fadeOutFrames = 20;
  intro.fadeInCurve = FadeCurve::EqualPower;
  intro.fadeOutCurve = FadeCurve::Linear;
  intro.fadeInIntensity = 0.5;
  intro.fadeOutIntensity = 0.75;
  intro.customFades.append(ClipFadeRegion{5, 15, false, FadeCurve::EqualPower, 0.25});
  intro.gainRegions.append(ClipGainRegion{0.1, 0.4, 6.0});
  intro.tempoRatio = 1.5;
  intro.pitchSemitones = 3.0;
  intro.stretchCurve = {
      StretchCurveNode{0.0, 1.0, 0.0},
      StretchCurveNode{0.5, 1.25, 1.5},
      StretchCurveNode{1.0, 1.5, 3.0},
  };
  intro.activeCurve = CurveMode::Tempo;

  AudioClip outro;
  outro.id = 5;
  outro.trackId = 2;
  outro.source = sourceFor(QStringLiteral("/music/b.flac"));
  outro.name = QStringLiteral("Outro");
  outro.timelineStartFrame = 0;
  outro.stackOrder = 3;
  outro.sourceFrameCount = 100;

  data.state.clips.append(intro);
  data.state.clips.append(outro);
  return data;
}

void compareProject(const ProjectData &actual, const ProjectData &expected) {
  QCOMPARE(actual.sampleRate, expected.sampleRate);
  QCOMPARE(actual.nextTrackId, expected.nextTrackId);
  QCOMPARE(actual.nextClipId, expected.nextClipId);
  QCOMPARE(actual.primarySourcePath, expected.primarySourcePath);
  QCOMPARE(actual.metadataSnapshot.properties, expected.metadataSnapshot.properties);
  QCOMPARE(actual.hasMetadataSnapshot, expected.hasMetadataSnapshot);
  QCOMPARE(actual.hasExportSettings, expected.hasExportSettings);
  QCOMPARE(actual.clippingPolicy, expected.clippingPolicy);
  QCOMPARE(actual.exportBitDepth, expected.exportBitDepth);
  QCOMPARE(actual.state.tracks.size(), expected.state.tracks.size());
  for (int i = 0; i < actual.state.tracks.size(); ++i) {
    const AudioTrack &a = actual.state.tracks.at(i);
    const AudioTrack &e = expected.state.tracks.at(i);
    QCOMPARE(a.id, e.id);
    QCOMPARE(a.name, e.name);
    QCOMPARE(a.muted, e.muted);
    QCOMPARE(a.effects.preampDb, e.effects.preampDb);
    QCOMPARE(a.effects.tempoPercent, e.effects.tempoPercent);
    QCOMPARE(a.effects.pitchPercent, e.effects.pitchPercent);
    QCOMPARE(a.effects.gains, e.effects.gains);
  }
  QCOMPARE(actual.state.clips.size(), expected.state.clips.size());
  for (int i = 0; i < actual.state.clips.size(); ++i) {
    const AudioClip &a = actual.state.clips.at(i);
    const AudioClip &e = expected.state.clips.at(i);
    QCOMPARE(a.id, e.id);
    QCOMPARE(a.trackId, e.trackId);
    QCOMPARE(a.name, e.name);
    QCOMPARE(a.source ? a.source->filePath : QString(),
             e.source ? e.source->filePath : QString());
    QCOMPARE(a.timelineStartFrame, e.timelineStartFrame);
    QCOMPARE(a.sourceStartFrame, e.sourceStartFrame);
    QCOMPARE(a.sourceFrameCount, e.sourceFrameCount);
    QCOMPARE(a.stackOrder, e.stackOrder);
    QCOMPARE(a.gainDb, e.gainDb);
    QCOMPARE(a.muted, e.muted);
    QCOMPARE(a.fadeInFrames, e.fadeInFrames);
    QCOMPARE(a.fadeOutFrames, e.fadeOutFrames);
    QCOMPARE(static_cast<int>(a.fadeInCurve), static_cast<int>(e.fadeInCurve));
    QCOMPARE(static_cast<int>(a.fadeOutCurve), static_cast<int>(e.fadeOutCurve));
    QCOMPARE(a.fadeInIntensity, e.fadeInIntensity);
    QCOMPARE(a.fadeOutIntensity, e.fadeOutIntensity);
    QCOMPARE(a.customFades.size(), e.customFades.size());
    for (int f = 0; f < a.customFades.size(); ++f) {
      QCOMPARE(a.customFades.at(f).startFrame, e.customFades.at(f).startFrame);
      QCOMPARE(a.customFades.at(f).endFrame, e.customFades.at(f).endFrame);
      QCOMPARE(a.customFades.at(f).fadeIn, e.customFades.at(f).fadeIn);
      QCOMPARE(static_cast<int>(a.customFades.at(f).curve),
               static_cast<int>(e.customFades.at(f).curve));
      QCOMPARE(a.customFades.at(f).intensity, e.customFades.at(f).intensity);
    }
    QCOMPARE(a.gainRegions.size(), e.gainRegions.size());
    for (int g = 0; g < a.gainRegions.size(); ++g) {
      QCOMPARE(a.gainRegions.at(g).start, e.gainRegions.at(g).start);
      QCOMPARE(a.gainRegions.at(g).end, e.gainRegions.at(g).end);
      QCOMPARE(a.gainRegions.at(g).gainDb, e.gainRegions.at(g).gainDb);
    }
    QCOMPARE(a.tempoRatio, e.tempoRatio);
    QCOMPARE(a.pitchSemitones, e.pitchSemitones);
    QCOMPARE(static_cast<int>(a.activeCurve), static_cast<int>(e.activeCurve));
    QCOMPARE(a.stretchCurve.size(), e.stretchCurve.size());
    for (int n = 0; n < a.stretchCurve.size(); ++n) {
      QCOMPARE(a.stretchCurve.at(n).position, e.stretchCurve.at(n).position);
      QCOMPARE(a.stretchCurve.at(n).tempoRatio, e.stretchCurve.at(n).tempoRatio);
      QCOMPARE(a.stretchCurve.at(n).pitchSemitones, e.stretchCurve.at(n).pitchSemitones);
    }
  }
}

QString makeRecoverableSession(const QString &rootDirectory, qint64 startedAtNs, qint64 pid,
                               int trackCount, int clipCount) {
  const QString directory = QDir(rootDirectory).filePath(QString::number(startedAtNs));
  QDir().mkpath(directory);
  ProjectData data;
  data.sampleRate = 1000;
  for (int i = 1; i <= trackCount; ++i) {
    AudioTrack track;
    track.id = static_cast<quint64>(i);
    track.name = QStringLiteral("Track %1").arg(i);
    data.state.tracks.append(track);
  }
  for (int i = 1; i <= clipCount; ++i) {
    AudioClip clip;
    clip.id = static_cast<quint64>(i);
    clip.trackId = 1;
    clip.source = sourceFor(QStringLiteral("/crash/clip%1.wav").arg(i));
    clip.sourceFrameCount = 100;
    data.state.clips.append(clip);
  }
  ProjectFile::write(SessionStore::projectFilePathIn(directory), data);
  CommonUi::IniDocument meta;
  meta.setValue(QStringLiteral("session"), QStringLiteral("started_ns"),
                QString::number(startedAtNs));
  meta.setValue(QStringLiteral("session"), QStringLiteral("pid"), QString::number(pid));
  meta.setValue(QStringLiteral("session"), QStringLiteral("app"),
                QStringLiteral("audioeditor"));
  meta.writeFile(directory + QStringLiteral("/session.meta"));
  return directory;
}

QStringList logLines(const QString &sessionDirectory) {
  QFile log(QDir(sessionDirectory).filePath(QStringLiteral("history.log")));
  if (!log.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return {};
  }
  return QString::fromUtf8(log.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
}

bool writeTestFile(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  return file.open(QIODevice::WriteOnly) &&
         file.write(bytes) == bytes.size();
}

QStringList archiveEntryNames(const QString &path) {
  int errorCode = 0;
  zip_t *archive = zip_open(QFile::encodeName(path).constData(), ZIP_RDONLY, &errorCode);
  if (!archive) {
    return {};
  }
  QStringList names;
  const zip_int64_t count = zip_get_num_entries(archive, 0);
  for (zip_uint64_t i = 0; i < static_cast<zip_uint64_t>(count); ++i) {
    const char *name = zip_get_name(archive, i, ZIP_FL_ENC_UTF_8);
    if (name) {
      names.append(QString::fromUtf8(name));
    }
  }
  zip_discard(archive);
  return names;
}

QByteArray archiveEntryData(const QString &path, const QString &name) {
  int errorCode = 0;
  zip_t *archive = zip_open(QFile::encodeName(path).constData(), ZIP_RDONLY, &errorCode);
  if (!archive) {
    return {};
  }
  const zip_int64_t index = zip_name_locate(archive, name.toUtf8().constData(), 0);
  if (index < 0) {
    zip_discard(archive);
    return {};
  }
  zip_file_t *file = zip_fopen_index(archive, index, 0);
  if (!file) {
    zip_discard(archive);
    return {};
  }
  QByteArray data;
  char buffer[16 * 1024];
  for (;;) {
    const zip_int64_t count = zip_fread(file, buffer, sizeof(buffer));
    if (count <= 0) {
      break;
    }
    data.append(buffer, static_cast<int>(count));
  }
  zip_fclose(file);
  zip_discard(archive);
  return data;
}

bool writeRawArchive(const QString &path,
                     const QList<QPair<QString, QByteArray>> &entries) {
  int errorCode = 0;
  zip_t *archive =
      zip_open(QFile::encodeName(path).constData(), ZIP_CREATE | ZIP_TRUNCATE, &errorCode);
  if (!archive) {
    return false;
  }
  for (const auto &entry : entries) {
    zip_source_t *source = zip_source_buffer(archive, entry.second.constData(),
                                             static_cast<zip_uint64_t>(entry.second.size()), 0);
    if (!source) {
      zip_discard(archive);
      return false;
    }
    if (zip_file_add(archive, entry.first.toUtf8().constData(), source, ZIP_FL_ENC_UTF_8) < 0) {
      zip_source_free(source);
      zip_discard(archive);
      return false;
    }
  }
  return zip_close(archive) == 0;
}

QByteArray archiveManifest(const QString &source, bool embeddedAudio = true) {
  return QStringLiteral(
             "[project]\napp=audioeditor\nformat_version=1\nembed_audio=%1\n"
             "sample_rate=48000\nnext_track_id=2\nnext_clip_id=2\n"
             "[track.1]\nname=Track\n"
             "[clip.1]\ntrack=1\nname=Clip\nsource=%2\n")
      .arg(embeddedAudio ? QStringLiteral("1") : QStringLiteral("0"), source)
      .toUtf8();
}

ProjectData archiveProject(const QString &firstPath, const QString &secondPath = {}) {
  ProjectData data;
  data.sampleRate = 1000;
  data.nextTrackId = 3;
  data.nextClipId = 3;
  data.primarySourcePath = firstPath;

  AudioTrack firstTrack;
  firstTrack.id = 1;
  firstTrack.name = QStringLiteral("One");
  data.state.tracks.append(firstTrack);
  AudioClip first;
  first.id = 1;
  first.trackId = 1;
  first.name = QStringLiteral("A");
  first.source = sourceFor(firstPath);
  first.sourceFrameCount = 100;
  data.state.clips.append(first);

  if (!secondPath.isEmpty()) {
    AudioTrack secondTrack;
    secondTrack.id = 2;
    secondTrack.name = QStringLiteral("Two");
    data.state.tracks.append(secondTrack);
    AudioClip second;
    second.id = 2;
    second.trackId = 2;
    second.name = QStringLiteral("B");
    second.source = sourceFor(secondPath);
    second.sourceFrameCount = 100;
    data.state.clips.append(second);
  }
  return data;
}

} // namespace

class ProjectSessionTest : public QObject {
  Q_OBJECT

private slots:
  void iniDocumentRoundTripsSectionsAndEscapes();
  void iniDocumentRejectsMalformedText_data();
  void iniDocumentRejectsMalformedText();
  void projectTextRoundTripsEveryField();
  void projectTextDefaultsMissingClipStackOrder();
  void projectFileRoundTripsOnDisk();
  void projectTextRejectsBadInput_data();
  void projectTextRejectsBadInput();
  void archiveRoundTripsEmbeddedAudio();
  void archiveWritePrunesUnreferencedSources();
  void archiveWriteFailsWithoutTouchingTheExistingArchive();
  void archiveReadRejectsUnsafeOrMissingEntries_data();
  void archiveReadRejectsUnsafeOrMissingEntries();
  void archiveReadRejectsManifestWithoutEmbeddedAudio();
  void bindSourcesSwapsPlaceholderAudio();
  void bindSourcesClampsSlicesToAShorterFile();
  void epochClockLooksLikeNanoseconds();
  void sessionJournalTracksCommandsUndoAndRedo();
  void sessionEndRemovesJournal();
  void listRecoverableSkipsLiveAndMalformedSessions();
  void listRecoverableSortsNewestFirst();
};

void ProjectSessionTest::iniDocumentRoundTripsSectionsAndEscapes() {
  CommonUi::IniDocument doc;
  doc.setValue(QStringLiteral("project"), QStringLiteral("app"), QStringLiteral("audioeditor"));
  doc.setValue(QStringLiteral("track.1"), QStringLiteral("name"),
               QStringLiteral("A = B\nC\\D"));
  doc.setValue(QStringLiteral("track.1"), QStringLiteral("muted"), QStringLiteral("0"));

  const QString text = doc.serialize();
  QVERIFY(text.startsWith(QStringLiteral("[project]\n")));
  QVERIFY(text.contains(QStringLiteral("[track.1]\n")));

  QString error;
  const CommonUi::IniDocument parsed = CommonUi::IniDocument::parse(text, &error);
  QVERIFY2(error.isEmpty(), qPrintable(error));
  QCOMPARE(parsed.sectionNames(),
           QStringList({QStringLiteral("project"), QStringLiteral("track.1")}));
  QCOMPARE(parsed.value(QStringLiteral("project"), QStringLiteral("app")),
           QStringLiteral("audioeditor"));
  QCOMPARE(parsed.value(QStringLiteral("track.1"), QStringLiteral("name")),
           QStringLiteral("A = B\nC\\D"));
  QCOMPARE(parsed.value(QStringLiteral("track.1"), QStringLiteral("missing"),
                        QStringLiteral("fallback")),
           QStringLiteral("fallback"));
}

void ProjectSessionTest::iniDocumentRejectsMalformedText_data() {
  QTest::addColumn<QString>("text");
  QTest::addColumn<QString>("errorContains");

  QTest::newRow("key before section") << QStringLiteral("app=audioeditor\n")
                                      << QStringLiteral("before any [section]");
  QTest::newRow("empty section") << QStringLiteral("[]\napp=audioeditor\n")
                                 << QStringLiteral("empty section name");
  QTest::newRow("not a pair") << QStringLiteral("[project]\njust text\n")
                              << QStringLiteral("neither a [section] nor key=value");
  QTest::newRow("no equals") << QStringLiteral("[project]\nfoo\n")
                             << QStringLiteral("neither a [section] nor key=value");
}

void ProjectSessionTest::iniDocumentRejectsMalformedText() {
  QFETCH(QString, text);
  QFETCH(QString, errorContains);

  QString error;
  CommonUi::IniDocument::parse(text, &error);
  QVERIFY2(error.contains(errorContains), qPrintable(error));
}

void ProjectSessionTest::projectTextRoundTripsEveryField() {
  const ProjectData expected = sampleProject();
  const QString text = ProjectFile::serialize(expected);

  QVERIFY2(text.contains(QStringLiteral("[project]\n")), qPrintable(text));
  QVERIFY2(text.contains(QStringLiteral("[track.1]\n")), qPrintable(text));
  QVERIFY2(text.contains(QStringLiteral("[track.2]\n")), qPrintable(text));
  QVERIFY2(text.contains(QStringLiteral("[clip.1]\n")), qPrintable(text));
  QVERIFY2(text.contains(QStringLiteral("[clip.5]\n")), qPrintable(text));

  ProjectData actual;
  QString error;
  QVERIFY2(ProjectFile::readText(text, &actual, &error), qPrintable(error));
  compareProject(actual, expected);
}

void ProjectSessionTest::projectTextDefaultsMissingClipStackOrder() {
  QStringList legacyLines = ProjectFile::serialize(sampleProject()).split(QLatin1Char('\n'));
  legacyLines.erase(std::remove_if(legacyLines.begin(), legacyLines.end(),
                                  [](const QString &line) {
                                    return line.startsWith(
                                        QStringLiteral("stack_order="));
                                  }),
                    legacyLines.end());
  const QString legacyText = legacyLines.join(QLatin1Char('\n'));
  QVERIFY(!legacyText.contains(QStringLiteral("stack_order=")));

  ProjectData loaded;
  QString error;
  QVERIFY2(ProjectFile::readText(legacyText, &loaded, &error),
           qPrintable(error));
  QCOMPARE(loaded.state.clips.size(), 2);
  for (const AudioClip &clip : loaded.state.clips) {
    QCOMPARE(clip.stackOrder, qint64(0));
  }
}

void ProjectSessionTest::projectFileRoundTripsOnDisk() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("song project.conf"));

  const ProjectData expected = sampleProject();
  QString error;
  QVERIFY2(ProjectFile::write(path, expected, &error), qPrintable(error));
  QVERIFY(QFileInfo::exists(path));

  ProjectData actual;
  QVERIFY2(ProjectFile::read(path, &actual, &error), qPrintable(error));
  compareProject(actual, expected);
}

void ProjectSessionTest::projectTextRejectsBadInput_data() {
  QTest::addColumn<QString>("text");
  QTest::addColumn<QString>("errorContains");

  QTest::newRow("missing project") << QStringLiteral("[track.1]\nname=x\n")
                                   << QStringLiteral("missing [project]");
  QTest::newRow("wrong app")
      << QStringLiteral("[project]\napp=musicplayer\n") << QStringLiteral("not an audio editor");
  QTest::newRow("wrong format") << QStringLiteral("[project]\napp=audioeditor\nformat_version=99\n")
                                << QStringLiteral("unsupported project format version");
  QTest::newRow("bad number")
      << QStringLiteral("[project]\napp=audioeditor\nsample_rate=lots\n")
      << QStringLiteral("cannot parse");
  QTest::newRow("bad track section") << QStringLiteral("[project]\napp=audioeditor\n[track.x]\n")
                                     << QStringLiteral("invalid track section");
  QTest::newRow("bad clip section") << QStringLiteral("[project]\napp=audioeditor\n[clip.x]\n")
                                    << QStringLiteral("invalid clip section");
  QTest::newRow("clip without source")
      << QStringLiteral("[project]\napp=audioeditor\n[clip.1]\ntrack=1\n")
      << QStringLiteral("no source audio file");
  QTest::newRow("broken curve")
      << QStringLiteral("[project]\napp=audioeditor\n[clip.1]\ntrack=1\nsource=/a.wav\n"
                        "stretch_curve=0:1\n")
      << QStringLiteral("cannot parse");
  QTest::newRow("broken gain region")
      << QStringLiteral("[project]\napp=audioeditor\n[clip.1]\ntrack=1\nsource=/a.wav\n"
                        "gain_regions=0:0.5\n")
      << QStringLiteral("cannot parse");
}

void ProjectSessionTest::projectTextRejectsBadInput() {
  QFETCH(QString, text);
  QFETCH(QString, errorContains);

  ProjectData data;
  QString error;
  QVERIFY(!ProjectFile::readText(text, &data, &error));
  QVERIFY2(error.contains(errorContains), qPrintable(error));
}

void ProjectSessionTest::archiveRoundTripsEmbeddedAudio() {
  QTemporaryDir dir;
  QTemporaryDir extraction;
  QVERIFY(dir.isValid());
  QVERIFY(extraction.isValid());

  const QString audioPath = dir.filePath(QStringLiteral("first take.wav"));
  const QByteArray audioBytes("embedded audio payload");
  QVERIFY(writeTestFile(audioPath, audioBytes));

  ProjectData data = archiveProject(audioPath);
  AudioClip duplicate = data.state.clips.first();
  duplicate.id = 2;
  data.state.clips.append(duplicate);
  data.nextClipId = 3;

  const QString archivePath = dir.filePath(QStringLiteral("song.mue"));
  QHash<QString, QString> written;
  QString error;
  QVERIFY2(ProjectArchive::write(archivePath, data, {}, &written, &error), qPrintable(error));
  QCOMPARE(written.size(), 1);

  const QStringList entries = archiveEntryNames(archivePath);
  QVERIFY(entries.contains(QStringLiteral("project.conf")));
  QCOMPARE(entries.size(), 2);
  const QString audioEntry = written.constBegin().value();
  QVERIFY(audioEntry.startsWith(QStringLiteral("audio/")));
  QVERIFY(entries.contains(audioEntry));

  const QByteArray manifest =
      archiveEntryData(archivePath, QStringLiteral("project.conf"));
  QVERIFY2(manifest.contains("embed_audio=1"), qPrintable(manifest));
  QVERIFY2(manifest.contains("source=" + audioEntry.toUtf8()), qPrintable(manifest));
  QVERIFY2(!manifest.contains(audioPath.toUtf8()), qPrintable(manifest));
  QVERIFY2(!manifest.contains(dir.path().toUtf8()), qPrintable(manifest));

  ProjectData loaded;
  QHash<QString, QString> sourceEntries;
  QVERIFY2(ProjectArchive::read(archivePath, extraction.path(), &loaded, &sourceEntries, &error),
           qPrintable(error));
  QCOMPARE(loaded.state.clips.size(), 2);
  const QString extracted = loaded.state.clips.first().source->filePath;
  QVERIFY(extracted.startsWith(extraction.path()));
  QVERIFY(QFileInfo::exists(extracted));
  QCOMPARE(sourceEntries.value(extracted), audioEntry);
  QCOMPARE(loaded.primarySourcePath, extracted);

  QFile extractedFile(extracted);
  QVERIFY(extractedFile.open(QIODevice::ReadOnly));
  QCOMPARE(extractedFile.readAll(), audioBytes);
}

void ProjectSessionTest::archiveWritePrunesUnreferencedSources() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString firstPath = dir.filePath(QStringLiteral("keep.wav"));
  const QString secondPath = dir.filePath(QStringLiteral("drop.wav"));
  QVERIFY(writeTestFile(firstPath, "keep"));
  QVERIFY(writeTestFile(secondPath, "drop"));

  ProjectData data = archiveProject(firstPath, secondPath);
  const QString archivePath = dir.filePath(QStringLiteral("song.mue"));
  QHash<QString, QString> written;
  QString error;
  QVERIFY2(ProjectArchive::write(archivePath, data, {}, &written, &error), qPrintable(error));
  QCOMPARE(written.size(), 2);
  QCOMPARE(archiveEntryNames(archivePath).size(), 3);

  const QString keptEntry = written.value(QFileInfo(firstPath).canonicalFilePath());
  QVERIFY(!keptEntry.isEmpty());

  ProjectData pruned = data;
  pruned.state.clips.removeLast();
  pruned.state.tracks.removeLast();
  pruned.nextTrackId = 2;
  pruned.nextClipId = 2;
  QHash<QString, QString> rewritten;
  QVERIFY2(ProjectArchive::write(archivePath, pruned, written, &rewritten, &error),
           qPrintable(error));

  const QStringList entries = archiveEntryNames(archivePath);
  QCOMPARE(entries.size(), 2);
  QVERIFY(entries.contains(QStringLiteral("project.conf")));
  QVERIFY(entries.contains(keptEntry));
  QCOMPARE(rewritten.size(), 1);

  const QByteArray manifest =
      archiveEntryData(archivePath, QStringLiteral("project.conf"));
  QVERIFY2(manifest.contains("source=" + keptEntry.toUtf8()), qPrintable(manifest));
  QVERIFY2(!manifest.contains("drop.wav"), qPrintable(manifest));
}

void ProjectSessionTest::archiveWriteFailsWithoutTouchingTheExistingArchive() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString audioPath = dir.filePath(QStringLiteral("keep.wav"));
  QVERIFY(writeTestFile(audioPath, "keep"));
  const QString archivePath = dir.filePath(QStringLiteral("song.mue"));

  ProjectData data = archiveProject(audioPath);
  QHash<QString, QString> written;
  QString error;
  QVERIFY2(ProjectArchive::write(archivePath, data, {}, &written, &error), qPrintable(error));

  ProjectData broken = data;
  broken.state.clips.first().source =
      sourceFor(dir.filePath(QStringLiteral("missing.wav")));
  QHash<QString, QString> ignored;
  QVERIFY(!ProjectArchive::write(archivePath, broken, written, &ignored, &error));
  QVERIFY2(error.contains(QStringLiteral("missing audio")), qPrintable(error));

  QTemporaryDir extraction;
  QVERIFY(extraction.isValid());
  ProjectData loaded;
  QVERIFY2(ProjectArchive::read(archivePath, extraction.path(), &loaded, nullptr, &error),
           qPrintable(error));
  QCOMPARE(loaded.state.clips.size(), 1);
}

void ProjectSessionTest::archiveReadRejectsUnsafeOrMissingEntries_data() {
  QTest::addColumn<QString>("source");
  QTest::addColumn<QString>("errorContains");

  QTest::newRow("parent traversal")
      << QStringLiteral("audio/../evil.wav") << QStringLiteral("not a safe archive-relative");
  QTest::newRow("absolute path")
      << QStringLiteral("/tmp/evil.wav") << QStringLiteral("not a safe archive-relative");
  QTest::newRow("missing entry")
      << QStringLiteral("audio/0001-missing.wav") << QStringLiteral("archive is missing");
}

void ProjectSessionTest::archiveReadRejectsUnsafeOrMissingEntries() {
  QFETCH(QString, source);
  QFETCH(QString, errorContains);

  QTemporaryDir dir;
  QTemporaryDir extraction;
  QVERIFY(dir.isValid());
  QVERIFY(extraction.isValid());
  const QString archivePath = dir.filePath(QStringLiteral("bad.mue"));
  QVERIFY(writeRawArchive(
      archivePath,
      {{QStringLiteral("project.conf"), archiveManifest(source)}}));

  ProjectData loaded;
  QString error;
  QVERIFY(!ProjectArchive::read(archivePath, extraction.path(), &loaded, nullptr, &error));
  QVERIFY2(error.contains(errorContains), qPrintable(error));
}

void ProjectSessionTest::archiveReadRejectsManifestWithoutEmbeddedAudio() {
  QTemporaryDir dir;
  QTemporaryDir extraction;
  QVERIFY(dir.isValid());
  QVERIFY(extraction.isValid());
  const QString archivePath = dir.filePath(QStringLiteral("plain.mue"));
  QVERIFY(writeRawArchive(
      archivePath,
      {{QStringLiteral("project.conf"),
        archiveManifest(QStringLiteral("audio/0001-a.wav"), /*embeddedAudio=*/false)}}));

  ProjectData loaded;
  QString error;
  // Non-embedded manifests are now supported, but the referenced file doesn't exist.
  QVERIFY(!ProjectArchive::read(archivePath, extraction.path(), &loaded, nullptr, &error));
  QVERIFY2(error.contains(QStringLiteral("referenced audio file not found")), qPrintable(error));
}

void ProjectSessionTest::bindSourcesSwapsPlaceholderAudio() {
  const QString text = ProjectFile::serialize(sampleProject());
  ProjectData data;
  QString error;
  QVERIFY2(ProjectFile::readText(text, &data, &error), qPrintable(error));
  QCOMPARE(data.state.clips.size(), 2);
  QVERIFY(data.state.clips.first().source);
  QVERIFY(data.state.clips.first().source->samples.empty());

  auto intro = sourceFor(QStringLiteral("/music/a.wav"), 48000, 500);
  auto outro = sourceFor(QStringLiteral("/music/b.flac"), 48000, 600);
  QHash<QString, std::shared_ptr<const AudioSource>> decoded;
  decoded.insert(QStringLiteral("/music/a.wav"), intro);
  decoded.insert(QStringLiteral("/music/b.flac"), outro);
  QVERIFY2(ProjectFile::bindSources(&data.state, decoded, &error), qPrintable(error));
  QCOMPARE(data.state.clips.at(0).source.get(), intro.get());
  QCOMPARE(data.state.clips.at(0).source->totalFrames(), qint64(500));
  QCOMPARE(data.state.clips.at(1).source.get(), outro.get());
  QVERIFY(data.state.clips.at(0).stretchPending || data.state.clips.at(0).stretchedSamples);

  QHash<QString, std::shared_ptr<const AudioSource>> incomplete;
  incomplete.insert(QStringLiteral("/music/a.wav"), intro);
  QString bindError;
  QVERIFY(!ProjectFile::bindSources(&data.state, incomplete, &bindError));
  QVERIFY2(bindError.contains(QStringLiteral("/music/b.flac")), qPrintable(bindError));
}

void ProjectSessionTest::bindSourcesClampsSlicesToAShorterFile() {
  // A project keeps the slice it was saved with; the audio file behind it can
  // be replaced by a shorter one afterwards. Binding must clamp to what was
  // actually decoded, or mixing, export and the stretcher read past the PCM.
  ProjectData data;
  data.sampleRate = 1000;
  AudioTrack track;
  track.id = 1;
  data.state.tracks.append(track);
  AudioClip clip;
  clip.id = 1;
  clip.trackId = 1;
  clip.name = QStringLiteral("Long");
  clip.source = sourceFor(QStringLiteral("/music/long.wav"));
  clip.sourceStartFrame = 900;
  clip.sourceFrameCount = 1000;
  data.state.clips.append(clip);

  ProjectData reloaded;
  QString error;
  QVERIFY2(ProjectFile::readText(ProjectFile::serialize(data), &reloaded, &error),
           qPrintable(error));

  auto shortened = sourceFor(QStringLiteral("/music/long.wav"), 1000, 400);
  QHash<QString, std::shared_ptr<const AudioSource>> decoded;
  decoded.insert(QStringLiteral("/music/long.wav"), shortened);
  QVERIFY2(ProjectFile::bindSources(&reloaded.state, decoded, &error), qPrintable(error));

  const AudioClip &bound = reloaded.state.clips.first();
  QCOMPARE(bound.sourceStartFrame, qint64(399));
  QCOMPARE(bound.sourceFrameCount, qint64(1));
  QVERIFY(bound.sourceStartFrame + bound.sourceFrameCount <= shortened->totalFrames());

  // A slice that still fits keeps its full length.
  ProjectData fitting;
  fitting.sampleRate = 1000;
  fitting.state.tracks.append(track);
  AudioClip partial = clip;
  partial.id = 2;
  partial.sourceStartFrame = 100;
  partial.sourceFrameCount = 250;
  fitting.state.clips.append(partial);
  ProjectData refit;
  QVERIFY2(ProjectFile::readText(ProjectFile::serialize(fitting), &refit, &error),
           qPrintable(error));
  QVERIFY2(ProjectFile::bindSources(&refit.state, decoded, &error), qPrintable(error));
  QCOMPARE(refit.state.clips.first().sourceStartFrame, qint64(100));
  QCOMPARE(refit.state.clips.first().sourceFrameCount, qint64(250));
}

void ProjectSessionTest::epochClockLooksLikeNanoseconds() {
  const qint64 first = CommonUi::SessionJournal::currentEpochNanoseconds();
  const qint64 second = CommonUi::SessionJournal::currentEpochNanoseconds();
  QVERIFY(first >= second - 1000000LL);
  // 2026 in nanoseconds is ~1.79e18; milliseconds would be ~1.79e12.
  QVERIFY(first > 1500000000000000000LL);
  QVERIFY(first < 5000000000000000000LL);
}

void ProjectSessionTest::sessionJournalTracksCommandsUndoAndRedo() {
  QTemporaryDir root;
  QVERIFY(root.isValid());

  TimelineDocument doc;
  doc.setSampleRate(1000);
  const quint64 clipId =
      doc.appendSource(sourceFor(QStringLiteral("/music/take.wav"), 1000, 1000));

  SessionStore store(root.path());
  constexpr qint64 kStartedAtNs = 1700000000123456789LL;
  QVERIFY(store.begin(&doc, kStartedAtNs));
  QCOMPARE(store.directoryPath(), QDir(root.path()).filePath(QString::number(kStartedAtNs)));
  QVERIFY(QFileInfo::exists(store.projectFilePath()));
  QVERIFY(QFileInfo::exists(QDir(store.directoryPath()).filePath(QStringLiteral("session.meta"))));

  ProjectData journaled;
  QString error;
  QVERIFY2(ProjectFile::read(store.projectFilePath(), &journaled, &error), qPrintable(error));
  QCOMPARE(journaled.state.clips.size(), 1);
  QCOMPARE(logLines(store.directoryPath()).size(), 1);
  QVERIFY(logLines(store.directoryPath()).first().contains(QStringLiteral("\treset\t")));

  QVERIFY(doc.setClipGainDb(clipId, 6.0));
  QVERIFY(ProjectFile::read(store.projectFilePath(), &journaled, &error));
  QCOMPARE(journaled.state.clips.first().gainDb, 6.0);
  QStringList lines = logLines(store.directoryPath());
  QCOMPARE(lines.size(), 2);
  QVERIFY2(lines.at(1).contains(QStringLiteral("\tapply\tAmplify clip")), qPrintable(lines.at(1)));
  // The undo walk moves the state machine; it never records new commands.
  const int commandCount = doc.undoStack()->count();

  doc.undoStack()->undo();
  QVERIFY(ProjectFile::read(store.projectFilePath(), &journaled, &error));
  QCOMPARE(journaled.state.clips.first().gainDb, 0.0);
  lines = logLines(store.directoryPath());
  QCOMPARE(lines.size(), 3);
  QVERIFY2(lines.at(2).contains(QStringLiteral("\tundo\tAmplify clip")), qPrintable(lines.at(2)));
  QCOMPARE(doc.undoStack()->count(), commandCount);

  doc.undoStack()->redo();
  QVERIFY(ProjectFile::read(store.projectFilePath(), &journaled, &error));
  QCOMPARE(journaled.state.clips.first().gainDb, 6.0);
  lines = logLines(store.directoryPath());
  QCOMPARE(lines.size(), 4);
  QVERIFY2(lines.at(3).contains(QStringLiteral("\tredo\tAmplify clip")), qPrintable(lines.at(3)));
  QCOMPARE(doc.undoStack()->count(), commandCount);
}

void ProjectSessionTest::sessionEndRemovesJournal() {
  QTemporaryDir root;
  QVERIFY(root.isValid());
  TimelineDocument doc;
  SessionStore store(root.path());
  QVERIFY(store.begin(&doc, 1700000000999999999LL));
  const QString directory = store.directoryPath();
  QVERIFY(QFileInfo::exists(directory));

  store.end();
  QVERIFY(!QFileInfo::exists(directory));
  QVERIFY(!store.isActive());
  QVERIFY(store.directoryPath().isEmpty());
}

void ProjectSessionTest::listRecoverableSkipsLiveAndMalformedSessions() {
  QTemporaryDir root;
  QVERIFY(root.isValid());

  constexpr qint64 kCrashedNs = 1700000012000000000LL;
  const QString crashed = makeRecoverableSession(root.path(), kCrashedNs, 0, 2, 3);
  makeRecoverableSession(root.path(), 1700000013000000000LL, QCoreApplication::applicationPid(),
                         1, 1);
  makeRecoverableSession(root.path(), 1700000014000000000LL, 0, 1, 1);
  // Sessions need a project to be recoverable: a bare numeric directory is not
  // one, and a non-numeric directory is never a session.
  QDir().mkpath(QDir(root.path()).filePath(QStringLiteral("1700000015000000000")));
  QDir().mkpath(QDir(root.path()).filePath(QStringLiteral("not-a-session")));

  const QList<SessionStore::RecoverableSession> sessions =
      SessionStore::listRecoverable(root.path());
  QCOMPARE(sessions.size(), 2);
  for (const SessionStore::RecoverableSession &session : sessions) {
    QVERIFY(session.directoryPath != crashed || session.clipCount == 3);
  }

  const auto found = std::find_if(
      sessions.begin(), sessions.end(),
      [&crashed](const SessionStore::RecoverableSession &session) {
        return session.directoryPath == crashed;
      });
  QVERIFY(found != sessions.end());
  QCOMPARE(found->projectFilePath, SessionStore::projectFilePathIn(crashed));
  QCOMPARE(found->trackCount, 2);
  QCOMPARE(found->clipCount, 3);
  QCOMPARE(found->startedAtLabel,
           QDateTime::fromMSecsSinceEpoch(kCrashedNs / 1000000).toString(
               QStringLiteral("HH:mm:ss")));
  QCOMPARE(found->startedAtLabel.size(), 8);
}

void ProjectSessionTest::listRecoverableSortsNewestFirst() {
  QTemporaryDir root;
  QVERIFY(root.isValid());
  const qint64 newerNs = 1700000020000000000LL;
  const qint64 olderNs = 1700000010000000000LL;
  makeRecoverableSession(root.path(), olderNs, 0, 1, 1);
  makeRecoverableSession(root.path(), newerNs, 0, 1, 1);

  const QList<SessionStore::RecoverableSession> sessions =
      SessionStore::listRecoverable(root.path());
  QCOMPARE(sessions.size(), 2);
  QCOMPARE(sessions.at(0).startedAtNs, newerNs);
  QCOMPARE(sessions.at(1).startedAtNs, olderNs);
}

QTEST_GUILESS_MAIN(ProjectSessionTest)
#include "project_session_test.moc"
