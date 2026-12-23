#include "../NativeMediaUtilities.h"

#include <common-qt/audio_effects.h>
#include <common-qt/audio_format_info.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

namespace {

bool writeFile(const QString &path) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate);
}

bool writeFile(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           file.write(contents) == contents.size();
}

QString shellQuote(QString value) {
    value.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return QLatin1Char('\'') + value + QLatin1Char('\'');
}

bool writeExecutable(const QString &path, const QByteArray &contents) {
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) ||
        file.write(contents) != contents.size()) {
        return false;
    }
    file.close();
    return file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                               QFileDevice::ExeOwner | QFileDevice::ReadGroup |
                               QFileDevice::ExeGroup | QFileDevice::ReadOther |
                               QFileDevice::ExeOther);
}

class PathOverride {
public:
    explicit PathOverride(const QString &prefix)
        : m_wasSet(qEnvironmentVariableIsSet("PATH")), m_original(qgetenv("PATH")) {
        qputenv("PATH", prefix.toUtf8() + ':' + m_original);
    }

    ~PathOverride() {
        if (m_wasSet) {
            qputenv("PATH", m_original);
        } else {
            qunsetenv("PATH");
        }
    }

private:
    bool m_wasSet;
    QByteArray m_original;
};

} // namespace

class NativeMediaUtilitiesTest : public QObject {
    Q_OBJECT

private slots:
    void parsesFilenameDataForQml();
    void resolvesSeasonFromParentAndFindsNextCandidate();
    void resolvesIncompleteDownloadOnlyWhenCompleteFileExists();
    void parsesChaptersAndUsesChapterPredicates();
    void createsAudioRangeFilterArguments();
    void parsesAudioFormatAndBuildsCodecArguments();
    void asyncProbesAndResamplingReturnMappedResults();
    void asyncAudioEditAndThumbnailComplete();
    void asyncAudioRenderMatchesCppArgumentsAndReplacesOutputAtomically();
    void asyncAudioRenderFallsBackWhenProbeFails();
    void asyncAudioRenderPreservesOutputOnFailureAndCancellation();
    void asyncOperationsReportFailureTimeoutAndCancellation();
};

void NativeMediaUtilitiesTest::parsesFilenameDataForQml() {
    NativeMediaUtilities utilities;

    const QVariantMap parsed =
        utilities.parseSeasonEpisode(QStringLiteral("Show.Name.S01E02.1080p.mkv"));
    QVERIFY(parsed.value(QStringLiteral("isValid")).toBool());
    QCOMPARE(parsed.value(QStringLiteral("season")).toInt(), 1);
    QCOMPARE(parsed.value(QStringLiteral("episode")).toInt(), 2);
    QCOMPARE(parsed.value(QStringLiteral("code")).toString(), QStringLiteral("S01E02"));
    QCOMPARE(utilities.cleanTitle(QStringLiteral("Show.Name.(2024).[1080p]")),
             QStringLiteral("Show Name"));
    QCOMPARE(utilities.showTitle(QStringLiteral("Show.Name.S01E02.1080p.mkv")),
             QStringLiteral("Show Name"));
    QVERIFY(utilities.isMediaFile(QStringLiteral("song.MP3.!qB")));
    QVERIFY(!utilities.isMediaFile(QStringLiteral("song.txt")));

    const QVariantMap release = utilities.releaseEpisodeNumber(
        QStringLiteral("[DB] Show_-_01_(Dual Audio_10bit).mkv"));
    QVERIFY(release.value(QStringLiteral("found")).toBool());
    QCOMPARE(release.value(QStringLiteral("episode")).toInt(), 1);
    QVERIFY(!utilities.releaseEpisodeNumber(QStringLiteral("Blade Runner 2049.mkv"))
                 .value(QStringLiteral("found")).toBool());
}

void NativeMediaUtilitiesTest::resolvesSeasonFromParentAndFindsNextCandidate() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString seasonDirectory = directory.filePath(QStringLiteral("Show/Season 2"));
    QVERIFY(QDir().mkpath(seasonDirectory));

    NativeMediaUtilities utilities;
    const QVariantMap parsed = utilities.parseSeasonEpisode(
        seasonDirectory + QStringLiteral("/Show E03.mkv"));
    QVERIFY(parsed.value(QStringLiteral("isValid")).toBool());
    QCOMPARE(parsed.value(QStringLiteral("season")).toInt(), 2);
    QCOMPARE(parsed.value(QStringLiteral("episode")).toInt(), 3);

    const QString current = seasonDirectory + QStringLiteral("/Show - 02.mkv");
    const QString next = seasonDirectory + QStringLiteral("/Show - 03.mkv");
    QCOMPARE(utilities.findNextEpisodeFile(
                 current, {current, seasonDirectory + QStringLiteral("/Show - 03.en.srt"), next}),
             next);
    QVERIFY(utilities.findNextEpisodeFile(QString(), {next}).isEmpty());
}

void NativeMediaUtilitiesTest::resolvesIncompleteDownloadOnlyWhenCompleteFileExists() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    NativeMediaUtilities utilities;

    const QString completed = directory.filePath(QStringLiteral("episode.mkv"));
    const QString placeholder = completed + QStringLiteral(".!qB");
    QVERIFY(writeFile(completed));

    const QVariantMap resolved = utilities.resolveIncompleteDownload(placeholder);
    QVERIFY(resolved.value(QStringLiteral("changed")).toBool());
    QCOMPARE(resolved.value(QStringLiteral("path")).toString(), completed);

    QVERIFY(writeFile(placeholder));
    const QVariantMap waiting = utilities.resolveIncompleteDownload(placeholder);
    QVERIFY(!waiting.value(QStringLiteral("changed")).toBool());
    QCOMPARE(waiting.value(QStringLiteral("path")).toString(), placeholder);
}

void NativeMediaUtilitiesTest::parsesChaptersAndUsesChapterPredicates() {
    NativeMediaUtilities utilities;
    const QString json = QStringLiteral(R"json({
      "chapters": [
        {"start_time": "0.0", "end_time": "10.5", "tags": {"title": "Opening"}},
        {"start_time": 10.5, "end_time": 20, "tags": {"title": "End Credits"}},
        {"start_time": 20, "end_time": 25, "tags": {"title": "Preview"}}
      ]
    })json");

    const QVariantList chapters = utilities.parseChaptersJson(json);
    QCOMPARE(chapters.size(), 3);
    const QVariantMap credits = chapters.at(1).toMap();
    QCOMPARE(credits.value(QStringLiteral("startSeconds")).toDouble(), 10.5);
    QCOMPARE(credits.value(QStringLiteral("title")).toString(), QStringLiteral("End Credits"));
    QVERIFY(utilities.isCreditsChapterTitle(QStringLiteral("credits_start")));
    QVERIFY(utilities.isInsideCreditsChapter(chapters, 15.0));
    QVERIFY(utilities.isInsideCreditsChapter(chapters, 22.0));
    QVERIFY(!utilities.isInsideCreditsChapter(chapters, 5.0));

    const QVariantList shortTail = {
        QVariantMap{{QStringLiteral("startSeconds"), 0.0},
                    {QStringLiteral("endSeconds"), 60.0},
                    {QStringLiteral("title"), QStringLiteral("Episode")}},
        QVariantMap{{QStringLiteral("startSeconds"), 60.0},
                    {QStringLiteral("endSeconds"), 72.0},
                    {QStringLiteral("title"), QStringLiteral("Anything")}},
    };
    QVERIFY(utilities.isInsideShortFinalChapter(shortTail, 66.0));
    QVERIFY(!utilities.isInsideShortFinalChapter(shortTail, 30.0));
    QVERIFY(utilities.parseChaptersJson(QStringLiteral("not json")).isEmpty());
}

void NativeMediaUtilitiesTest::createsAudioRangeFilterArguments() {
    NativeMediaUtilities utilities;

    QCOMPARE(utilities.audioRangeFilter(QStringLiteral("Trim"), 5000, 10000),
             QStringLiteral("aselect='not(between(t,5.000,10.000))',asetpts=N/SR/TB"));
    QCOMPARE(utilities.audioRangeFilter(QStringLiteral("Fade In"), 5000, 10000),
             QStringLiteral("afade=t=in:st=5.000:d=5.000:enable='between(t,5.000,10.000)'"));
    QVERIFY(utilities.audioRangeFilter(QStringLiteral("Unknown"), 0, 1000).isEmpty());
}

void NativeMediaUtilitiesTest::parsesAudioFormatAndBuildsCodecArguments() {
    NativeMediaUtilities utilities;
    const QString json = QStringLiteral(R"json({
      "streams": [{
        "codec_type": "audio", "codec_name": "flac", "sample_fmt": "s32",
        "sample_rate": "96000", "channels": 6, "channel_layout": "5.1",
        "bits_per_sample": 0, "bits_per_raw_sample": "24",
        "duration_ts": 288000, "time_base": "1/96000"
      }]
    })json");

    const QVariantMap info = utilities.parseAudioFormatJson(json);
    QVERIFY(info.value(QStringLiteral("isValid")).toBool());
    QVERIFY(info.value(QStringLiteral("isLossless")).toBool());
    QVERIFY(!info.value(QStringLiteral("isFloat")).toBool());
    QCOMPARE(info.value(QStringLiteral("codec")).toString(), QStringLiteral("flac"));
    QCOMPARE(info.value(QStringLiteral("sampleRate")).toInt(), 96000);
    QCOMPARE(info.value(QStringLiteral("channels")).toInt(), 6);
    QCOMPARE(info.value(QStringLiteral("bitsPerSample")).toInt(), 24);
    QCOMPARE(info.value(QStringLiteral("totalSamples")).toLongLong(), qint64(288000));
    QCOMPARE(info.value(QStringLiteral("summaryText")).toString(),
             QStringLiteral("FLAC · 96000 Hz · 24-bit · 5.1"));

    const QVariantList codecArgs = utilities.ffmpegCodecArgs(
        QStringLiteral("/tmp/out.flac"),
        {{QStringLiteral("bitsPerSample"), 24},
         {QStringLiteral("flacCompressionLevel"), 8}});
    QVERIFY(codecArgs.contains(QStringLiteral("-c:a")));
    QVERIFY(codecArgs.contains(QStringLiteral("flac")));
    QVERIFY(codecArgs.contains(QStringLiteral("s32")));
    QVERIFY(codecArgs.contains(QStringLiteral("24")));
    QVERIFY(codecArgs.contains(QStringLiteral("8")));

    const QVariantList wavArgs = utilities.ffmpegCodecArgs(
        QStringLiteral("/tmp/out.wav"), {{QStringLiteral("floatOutput"), true}});
    QVERIFY(wavArgs.contains(QStringLiteral("pcm_f32le")));
    QVERIFY(!utilities.parseAudioFormatJson(QStringLiteral("invalid"))
                 .value(QStringLiteral("isValid")).toBool());
}

void NativeMediaUtilitiesTest::asyncProbesAndResamplingReturnMappedResults() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString chaptersJsonPath = directory.filePath(QStringLiteral("chapters.json"));
    const QString audioJsonPath = directory.filePath(QStringLiteral("audio.json"));
    const QByteArray chaptersJson = QByteArrayLiteral(
        R"json({"chapters":[{"start_time":"1.0","end_time":"3.0","tags":{"title":"Part 1"}}]})json");
    const QByteArray audioJson = QByteArrayLiteral(
        R"json({"streams":[{"codec_type":"audio","codec_name":"flac","sample_fmt":"s32","sample_rate":"48000","channels":2,"bits_per_raw_sample":"24"}]})json");
    QVERIFY(writeFile(chaptersJsonPath, chaptersJson));
    QVERIFY(writeFile(audioJsonPath, audioJson));
    const QString ffprobe = directory.filePath(QStringLiteral("ffprobe"));
    const QString cat = QStandardPaths::findExecutable(QStringLiteral("cat"));
    QVERIFY(!cat.isEmpty());
    const QByteArray probeScript = QStringLiteral(
        "#!/bin/sh\ncase \" $* \" in *\" -show_chapters \"*) exec %1 %2;; "
        "*) exec %1 %3;; esac\n")
                                      .arg(shellQuote(cat), shellQuote(chaptersJsonPath),
                                           shellQuote(audioJsonPath))
                                      .toUtf8();
    QVERIFY(writeExecutable(ffprobe, probeScript));
    QVERIFY(writeExecutable(directory.filePath(QStringLiteral("ffmpeg")),
                            QByteArrayLiteral("#!/bin/sh\nprintf '%s\\n' 'aresample soxr'\n")));
    const QString inputPath = directory.filePath(QStringLiteral("input.mkv"));
    QVERIFY(writeFile(inputPath));

    PathOverride path(directory.path());
    NativeMediaUtilities utilities;
    QSignalSpy finished(&utilities, &NativeMediaUtilities::operationFinished);
    QVERIFY(finished.isValid());

    const int chaptersRequest = utilities.probeChaptersAsync(inputPath);
    QVERIFY(chaptersRequest > 0);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);
    QList<QVariant> result = finished.takeFirst();
    QCOMPARE(result.at(0).toInt(), chaptersRequest);
    QCOMPARE(result.at(1).toString(), QStringLiteral("probeChapters"));
    const QVariantList chapters = result.at(2).toList();
    QCOMPARE(chapters.size(), 1);
    QCOMPARE(chapters.first().toMap().value(QStringLiteral("title")).toString(),
             QStringLiteral("Part 1"));
    QVERIFY(result.at(3).toString().isEmpty());
    QVERIFY(!result.at(4).toBool());

    const int audioRequest = utilities.probeFileAsync(inputPath);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);
    result = finished.takeFirst();
    QCOMPARE(result.at(0).toInt(), audioRequest);
    QVERIFY(result.at(2).toMap().value(QStringLiteral("isValid")).toBool());
    QCOMPARE(result.at(2).toMap().value(QStringLiteral("bitsPerSample")).toInt(), 24);

    const int soxrRequest = utilities.ffmpegSupportsSoxrAsync();
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);
    result = finished.takeFirst();
    QCOMPARE(result.at(0).toInt(), soxrRequest);
    QVERIFY(result.at(2).toBool());

    const int filterRequest = utilities.ffmpegResampleFilterAsync(48000);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);
    result = finished.takeFirst();
    QCOMPARE(result.at(0).toInt(), filterRequest);
    QCOMPARE(result.at(2).toMap().value(QStringLiteral("filter")).toString(),
             QStringLiteral("aresample=48000:resampler=soxr:precision=28"));
    QCOMPARE(utilities.pendingRequestCount(), 0);
}

void NativeMediaUtilitiesTest::asyncAudioEditAndThumbnailComplete() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString inputPath = directory.filePath(QStringLiteral("input.wav"));
    QVERIFY(writeFile(inputPath));
    const QString ffmpegPath = directory.filePath(QStringLiteral("ffmpeg"));
    QVERIFY(writeExecutable(
        ffmpegPath,
        QByteArrayLiteral("#!/bin/sh\nfor arg do output=$arg; done\nprintf rendered > \"$output\"\n")));

    PathOverride path(directory.path());
    NativeMediaUtilities utilities;
    QSignalSpy finished(&utilities, &NativeMediaUtilities::operationFinished);
    QVERIFY(finished.isValid());

    const QString outputPath = directory.filePath(QStringLiteral("output.wav"));
    const int editRequest = utilities.applyAudioEditAsync(
        inputPath, outputPath, QStringLiteral("Trim"), 0, 1000, 5000);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);
    QList<QVariant> result = finished.takeFirst();
    QCOMPARE(result.at(0).toInt(), editRequest);
    QVERIFY(result.at(2).toBool());
    QVERIFY(result.at(3).toString().isEmpty());
    QVERIFY(QFileInfo::exists(outputPath));

    QImage fixture(4, 3, QImage::Format_ARGB32_Premultiplied);
    fixture.fill(Qt::cyan);
    const QString fixturePath = directory.filePath(QStringLiteral("fixture.png"));
    QVERIFY(fixture.save(fixturePath, "PNG"));
    const QString cat = QStandardPaths::findExecutable(QStringLiteral("cat"));
    QVERIFY(!cat.isEmpty());
    QVERIFY(writeExecutable(directory.filePath(QStringLiteral("ffmpegthumbnailer")),
                            QByteArrayLiteral("#!/bin/sh\nexit 1\n")));
    QVERIFY(writeExecutable(ffmpegPath,
                            QStringLiteral("#!/bin/sh\nexec %1 %2\n")
                                .arg(shellQuote(cat), shellQuote(fixturePath)).toUtf8()));

    const int thumbnailRequest = utilities.extractVideoThumbnailAsync(inputPath, 5, 96, 54);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
    result = finished.takeFirst();
    QCOMPARE(result.at(0).toInt(), thumbnailRequest);
    const QVariantMap thumbnail = result.at(2).toMap();
    QVERIFY(thumbnail.value(QStringLiteral("dataUrl")).toString()
                .startsWith(QStringLiteral("data:image/png;base64,")));
    QCOMPARE(thumbnail.value(QStringLiteral("width")).toInt(), 4);
    QCOMPARE(thumbnail.value(QStringLiteral("height")).toInt(), 3);
}

void NativeMediaUtilitiesTest::asyncAudioRenderMatchesCppArgumentsAndReplacesOutputAtomically() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString inputPath = directory.filePath(QStringLiteral("input track.flac"));
    const QString outputPath = directory.filePath(QStringLiteral("rendered track.flac"));
    const QString ffprobePath = directory.filePath(QStringLiteral("ffprobe"));
    const QString ffmpegPath = directory.filePath(QStringLiteral("ffmpeg"));
    const QString argumentLog = directory.filePath(QStringLiteral("ffmpeg-arguments.txt"));
    const QString probeJsonPath = directory.filePath(QStringLiteral("probe.json"));
    const QByteArray probeJson = QByteArrayLiteral(
        R"json({"streams":[{"codec_type":"audio","codec_name":"flac","sample_fmt":"s32","sample_rate":"48000","channels":2,"bits_per_raw_sample":"24"}]})json");
    QVERIFY(writeFile(inputPath));
    QVERIFY(writeFile(outputPath, QByteArrayLiteral("old output")));
    QVERIFY(writeFile(probeJsonPath, probeJson));
    const QString cat = QStandardPaths::findExecutable(QStringLiteral("cat"));
    QVERIFY(!cat.isEmpty());
    QVERIFY(writeExecutable(ffprobePath,
                            QStringLiteral("#!/bin/sh\nexec %1 %2\n")
                                .arg(shellQuote(cat), shellQuote(probeJsonPath)).toUtf8()));
    const QByteArray ffmpegScript =
        QStringLiteral("#!/bin/sh\n: > %1\nfor arg do printf '%s\\n' \"$arg\" "
                       ">> %1; output=$arg; done\n"
                       "printf rendered > \"$output\"\n")
            .arg(shellQuote(argumentLog))
            .toUtf8();
    QVERIFY(writeExecutable(ffmpegPath, ffmpegScript));
    PathOverride path(directory.path());

    CommonUi::AudioEffects effects;
    effects.gains = {6, 0, 0, 0, 0, 0, 0, 0, 0, -3};
    effects.preampDb = -1.5;
    effects.tempoPercent = 92;
    effects.pitchPercent = 12;
    const QStringList expectedArguments =
        CommonUi::renderAudioArgs(effects, inputPath, outputPath);

    NativeMediaUtilities utilities;
    QSignalSpy finished(&utilities, &NativeMediaUtilities::operationFinished);
    QVERIFY(finished.isValid());
    const QVariantMap qmlEffects{
        {QStringLiteral("gains"), QVariantList{6, 0, 0, 0, 0, 0, 0, 0, 0, -3}},
        {QStringLiteral("preampDb"), -1.5},
        {QStringLiteral("tempoPercent"), 92},
        {QStringLiteral("pitchPercent"), 12}};
    const int requestId = utilities.renderAudioAsync(qmlEffects, inputPath, outputPath);
    QVERIFY(requestId > 0);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
    const QList<QVariant> completion = finished.takeFirst();
    QCOMPARE(completion.at(0).toInt(), requestId);
    QCOMPARE(completion.at(1).toString(), QStringLiteral("renderAudio"));
    QVERIFY(completion.at(2).toBool());
    QVERIFY(completion.at(3).toString().isEmpty());
    QVERIFY(!completion.at(4).toBool());

    QFile logFile(argumentLog);
    QVERIFY(logFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QStringList actualArguments = QString::fromUtf8(logFile.readAll()).split(
        QLatin1Char('\n'), Qt::SkipEmptyParts);
    QCOMPARE(actualArguments.size(), expectedArguments.size());
    QCOMPARE(actualArguments.mid(0, actualArguments.size() - 1),
             expectedArguments.mid(0, expectedArguments.size() - 1));
    const QString temporaryOutput = actualArguments.last();
    QVERIFY(temporaryOutput.startsWith(directory.path() +
                                       QStringLiteral("/.commonui-audio-render-")));
    QVERIFY(temporaryOutput.endsWith(QStringLiteral(".flac")));
    QVERIFY(temporaryOutput != outputPath);
    QFile rendered(outputPath);
    QVERIFY(rendered.open(QIODevice::ReadOnly));
    QCOMPARE(rendered.readAll(), QByteArrayLiteral("rendered"));
    QCOMPARE(utilities.pendingRequestCount(), 0);
}

void NativeMediaUtilitiesTest::asyncAudioRenderFallsBackWhenProbeFails() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString inputPath = directory.filePath(QStringLiteral("input.mp3"));
    const QString outputPath = directory.filePath(QStringLiteral("rendered.mp3"));
    const QString ffprobePath = directory.filePath(QStringLiteral("ffprobe"));
    const QString ffmpegPath = directory.filePath(QStringLiteral("ffmpeg"));
    const QString argumentLog = directory.filePath(QStringLiteral("ffmpeg-arguments.txt"));
    QVERIFY(writeFile(inputPath));
    QVERIFY(writeExecutable(ffprobePath, QByteArrayLiteral("#!/bin/sh\nexit 7\n")));
    const QByteArray ffmpegScript =
        QStringLiteral("#!/bin/sh\n: > %1\nfor arg do printf '%s\\n' \"$arg\" "
                       ">> %1; output=$arg; done\n"
                       "printf rendered > \"$output\"\n")
            .arg(shellQuote(argumentLog))
            .toUtf8();
    QVERIFY(writeExecutable(ffmpegPath, ffmpegScript));
    PathOverride path(directory.path());

    CommonUi::AudioEffects effects = CommonUi::AudioEffects::flat();
    const QStringList expectedArguments =
        CommonUi::renderAudioArgs(effects, inputPath, outputPath);
    NativeMediaUtilities utilities;
    QSignalSpy finished(&utilities, &NativeMediaUtilities::operationFinished);
    QVERIFY(finished.isValid());
    QVariantList qmlGains;
    for (const double gain : effects.gains) {
        qmlGains.append(gain);
    }
    const int requestId = utilities.renderAudioAsync(
        {{QStringLiteral("gains"), qmlGains}}, inputPath, outputPath);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 5000);
    const QList<QVariant> completion = finished.takeFirst();
    QCOMPARE(completion.at(0).toInt(), requestId);
    QVERIFY(completion.at(2).toBool());
    QVERIFY(completion.at(3).toString().isEmpty());
    QVERIFY(!completion.at(4).toBool());

    QFile logFile(argumentLog);
    QVERIFY(logFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QStringList actualArguments = QString::fromUtf8(logFile.readAll()).split(
        QLatin1Char('\n'), Qt::SkipEmptyParts);
    QCOMPARE(actualArguments.size(), expectedArguments.size());
    QCOMPARE(actualArguments.mid(0, actualArguments.size() - 1),
             expectedArguments.mid(0, expectedArguments.size() - 1));
    QVERIFY(QFileInfo::exists(outputPath));
}

void NativeMediaUtilitiesTest::asyncAudioRenderPreservesOutputOnFailureAndCancellation() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString inputPath = directory.filePath(QStringLiteral("input.wav"));
    const QString outputPath = directory.filePath(QStringLiteral("output.wav"));
    const QString ffprobePath = directory.filePath(QStringLiteral("ffprobe"));
    const QString ffmpegPath = directory.filePath(QStringLiteral("ffmpeg"));
    const QString probeJsonPath = directory.filePath(QStringLiteral("probe.json"));
    const QByteArray probeJson = QByteArrayLiteral(
        R"json({"streams":[{"codec_type":"audio","codec_name":"pcm_s16le","sample_fmt":"s16","sample_rate":"44100","channels":2,"bits_per_sample":16}]})json");
    QVERIFY(writeFile(inputPath));
    QVERIFY(writeFile(outputPath, QByteArrayLiteral("keep existing output")));
    QVERIFY(writeFile(probeJsonPath, probeJson));
    const QString cat = QStandardPaths::findExecutable(QStringLiteral("cat"));
    QVERIFY(!cat.isEmpty());
    QVERIFY(writeExecutable(ffprobePath,
                            QStringLiteral("#!/bin/sh\nexec %1 %2\n")
                                .arg(shellQuote(cat), shellQuote(probeJsonPath)).toUtf8()));
    PathOverride path(directory.path());

    NativeMediaUtilities utilities;
    QSignalSpy finished(&utilities, &NativeMediaUtilities::operationFinished);
    QVERIFY(finished.isValid());
    const QVariantMap effects{{QStringLiteral("gains"), QVariantList{0, 0, 0, 0, 0,
                                                                      0, 0, 0, 0, 0}}};

    const int sameFileRequest = utilities.renderAudioAsync(effects, inputPath, inputPath);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 2000);
    QList<QVariant> completion = finished.takeFirst();
    QCOMPARE(completion.at(0).toInt(), sameFileRequest);
    QVERIFY(!completion.at(2).toBool());
    QVERIFY(!completion.at(3).toString().isEmpty());

    QVERIFY(writeExecutable(ffmpegPath, QByteArrayLiteral(
        "#!/bin/sh\nfor arg do output=$arg; done\nprintf partial > \"$output\"\n"
        "printf 'simulated encoder failure' >&2\nexit 7\n")));
    const int failedRequest = utilities.renderAudioAsync(effects, inputPath, outputPath);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);
    completion = finished.takeFirst();
    QCOMPARE(completion.at(0).toInt(), failedRequest);
    QVERIFY(!completion.at(2).toBool());
    QCOMPARE(completion.at(3).toString(), QStringLiteral("simulated encoder failure"));
    QFile preservedOutput(outputPath);
    QVERIFY(preservedOutput.open(QIODevice::ReadOnly));
    QCOMPARE(preservedOutput.readAll(), QByteArrayLiteral("keep existing output"));
    preservedOutput.close();

    const QString startedPath = directory.filePath(QStringLiteral("ffmpeg-started"));
    const QString sleep = QStandardPaths::findExecutable(QStringLiteral("sleep"));
    QVERIFY(!sleep.isEmpty());
    const QByteArray slowScript = QStringLiteral("#!/bin/sh\n: > %1\nexec %2 5\n")
                                      .arg(shellQuote(startedPath), shellQuote(sleep))
                                      .toUtf8();
    QVERIFY(writeExecutable(ffmpegPath, slowScript));

    const int timeoutRequest = utilities.renderAudioAsync(effects, inputPath, outputPath, 100);
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(startedPath), 3000);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 2000);
    QList<QVariant> timeoutCompletion = finished.takeFirst();
    QCOMPARE(timeoutCompletion.at(0).toInt(), timeoutRequest);
    QVERIFY(!timeoutCompletion.at(2).toBool());
    QVERIFY(!timeoutCompletion.at(3).toString().isEmpty());
    QVERIFY(!timeoutCompletion.at(4).toBool());
    QVERIFY(preservedOutput.open(QIODevice::ReadOnly));
    QCOMPARE(preservedOutput.readAll(), QByteArrayLiteral("keep existing output"));
    preservedOutput.close();

    QFile::remove(startedPath);
    const int cancelledRequest = utilities.renderAudioAsync(effects, inputPath, outputPath);
    QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(startedPath), 3000);
    QVERIFY(utilities.cancelRequest(cancelledRequest));
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 2000);
    completion = finished.takeFirst();
    QCOMPARE(completion.at(0).toInt(), cancelledRequest);
    QVERIFY(!completion.at(2).toBool());
    QVERIFY(completion.at(3).toString().isEmpty());
    QVERIFY(completion.at(4).toBool());
    QVERIFY(preservedOutput.open(QIODevice::ReadOnly));
    QCOMPARE(preservedOutput.readAll(), QByteArrayLiteral("keep existing output"));
    QCOMPARE(utilities.pendingRequestCount(), 0);
}

void NativeMediaUtilitiesTest::asyncOperationsReportFailureTimeoutAndCancellation() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString inputPath = directory.filePath(QStringLiteral("input.mkv"));
    QVERIFY(writeFile(inputPath));
    const QString ffprobePath = directory.filePath(QStringLiteral("ffprobe"));

    PathOverride path(directory.path());
    NativeMediaUtilities utilities;
    QSignalSpy finished(&utilities, &NativeMediaUtilities::operationFinished);
    QVERIFY(finished.isValid());

    QVERIFY(writeExecutable(ffprobePath, QByteArrayLiteral("#!/bin/sh\nexit 7\n")));
    const int failedRequest = utilities.probeChaptersAsync(inputPath, 2000);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);
    QList<QVariant> result = finished.takeFirst();
    QCOMPARE(result.at(0).toInt(), failedRequest);
    QVERIFY(!result.at(3).toString().isEmpty());
    QVERIFY(!result.at(4).toBool());

    const QString sleep = QStandardPaths::findExecutable(QStringLiteral("sleep"));
    QVERIFY(!sleep.isEmpty());
    const QByteArray slowScript = QStringLiteral("#!/bin/sh\nexec %1 5\n")
                                      .arg(shellQuote(sleep))
                                      .toUtf8();
    QVERIFY(writeExecutable(ffprobePath, slowScript));
    const int timeoutRequest = utilities.probeChaptersAsync(inputPath, 100);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 2000);
    result = finished.takeFirst();
    QCOMPARE(result.at(0).toInt(), timeoutRequest);
    QVERIFY(!result.at(3).toString().isEmpty());
    QVERIFY(!result.at(4).toBool());

    const int cancelledRequest = utilities.probeChaptersAsync(inputPath, 5000);
    QVERIFY(utilities.cancelRequest(cancelledRequest));
    QCOMPARE(finished.count(), 1);
    result = finished.takeFirst();
    QCOMPARE(result.at(0).toInt(), cancelledRequest);
    QVERIFY(result.at(4).toBool());
    QVERIFY(!utilities.cancelRequest(cancelledRequest));
    QCOMPARE(utilities.pendingRequestCount(), 0);
}

QTEST_GUILESS_MAIN(NativeMediaUtilitiesTest)
#include "tst_native_media_utilities.moc"
