#include "NativeVideoFrameExtractor.h"

#include <QColor>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

namespace {

/// A stand-in for ffmpeg that answers from a plan file keyed by the `-ss`
/// value: `ok` emits the prepared PNG, `slow` emits it after a delay so a
/// superseding request can kill it, `noisy` fails with a large stderr, and
/// anything unlisted exits cleanly with no frame. Built line by line because a
/// raw string literal derails moc's parser.
QByteArray fakeFfmpegScript(const QString &directory) {
    const QStringList lines = {
        QStringLiteral("#!/bin/sh"),
        QStringLiteral("dir=\"%1\"").arg(directory),
        QStringLiteral("printf '%s\\n' \"$@\" > \"$dir/args\""),
        QStringLiteral("ss=\"\""),
        QStringLiteral("prev=\"\""),
        QStringLiteral("for a in \"$@\"; do"),
        QStringLiteral("    if [ \"$prev\" = \"-ss\" ]; then ss=\"$a\"; fi"),
        QStringLiteral("    prev=\"$a\""),
        QStringLiteral("done"),
        QStringLiteral("mode=$(sed -n \"s/^${ss}=//p\" \"$dir/plan\" 2>/dev/null)"),
        QStringLiteral("case \"$mode\" in"),
        QStringLiteral("    ok) cat \"$dir/frame.png\" ;;"),
        QStringLiteral("    slow) sleep 0.5; cat \"$dir/frame.png\" ;;"),
        QStringLiteral("    noisy) head -c 400000 /dev/zero | tr '\\0' 'x' >&2; exit 1 ;;"),
        QStringLiteral("    *) exit 0 ;;"),
        QStringLiteral("esac"),
    };
    return lines.join(QLatin1Char('\n')).toUtf8() + '\n';
}

} // namespace

class NativeVideoFrameExtractorTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();

    void successCarriesSourcePositionAndWidth();
    void seekFallbackRetriesEarlierPositions();
    void newRequestSupersedesThePendingOne();
    void cancelDropsThePendingFrame();
    void failedExtractionReportsABoundedError();

private:
    void setPlan(const QString &plan);
    QString recordedArguments() const;

    QTemporaryDir m_toolDir;
    QByteArray m_originalPath;
};

void NativeVideoFrameExtractorTest::initTestCase() {
    QVERIFY(m_toolDir.isValid());

    const QString scriptPath = m_toolDir.filePath(QStringLiteral("ffmpeg"));
    QFile script(scriptPath);
    QVERIFY(script.open(QIODevice::WriteOnly | QIODevice::Truncate));
    script.write(fakeFfmpegScript(m_toolDir.path()));
    script.close();
    QVERIFY(QFile::setPermissions(
        scriptPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner
                        | QFileDevice::ReadGroup | QFileDevice::ExeGroup
                        | QFileDevice::ReadOther | QFileDevice::ExeOther));

    QImage frame(640, 360, QImage::Format_RGB32);
    frame.fill(QColor(20, 120, 200));
    QVERIFY(frame.save(m_toolDir.filePath(QStringLiteral("frame.png")), "PNG"));

    m_originalPath = qgetenv("PATH");
    qputenv("PATH", m_toolDir.path().toUtf8() + ':' + m_originalPath);
}

void NativeVideoFrameExtractorTest::cleanupTestCase() {
    qputenv("PATH", m_originalPath);
}

void NativeVideoFrameExtractorTest::setPlan(const QString &plan) {
    QFile file(m_toolDir.filePath(QStringLiteral("plan")));
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(plan.toUtf8());
    file.close();
}

QString NativeVideoFrameExtractorTest::recordedArguments() const {
    QFile file(m_toolDir.filePath(QStringLiteral("args")));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QString::fromUtf8(file.readAll());
}

void NativeVideoFrameExtractorTest::successCarriesSourcePositionAndWidth() {
    setPlan(QStringLiteral("10.000=ok\n"));
    NativeVideoFrameExtractor extractor;
    QSignalSpy spy(&extractor, &NativeVideoFrameExtractor::frameReady);

    extractor.extractFrame(QStringLiteral("/tmp/movie.mkv"), 10.0, 320);
    QVERIFY(spy.wait(5000));
    QCOMPARE(spy.count(), 1);

    const QList<QVariant> emitted = spy.takeFirst();
    QCOMPARE(emitted.at(0).toString(), QStringLiteral("/tmp/movie.mkv"));
    QCOMPARE(emitted.at(1).toDouble(), 10.0);
    const QVariantMap frame = emitted.at(2).toMap();
    QCOMPARE(frame.value(QStringLiteral("ok")).toBool(), true);
    QCOMPARE(frame.value(QStringLiteral("width")).toInt(), 640);
    QCOMPARE(frame.value(QStringLiteral("height")).toInt(), 360);
    QVERIFY(frame.value(QStringLiteral("dataUrl"))
                .toString()
                .startsWith(QStringLiteral("data:image/png;base64,")));

    const QStringList arguments =
        recordedArguments().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    const int seekIndex = arguments.indexOf(QStringLiteral("-ss"));
    QVERIFY(seekIndex >= 0);
    QCOMPARE(arguments.at(seekIndex + 1), QStringLiteral("10.000"));
    const int filterIndex = arguments.indexOf(QStringLiteral("-vf"));
    QVERIFY(filterIndex >= 0);
    QCOMPARE(arguments.at(filterIndex + 1), QStringLiteral("scale='min(320,iw)':-2"));
}

void NativeVideoFrameExtractorTest::seekFallbackRetriesEarlierPositions() {
    setPlan(QStringLiteral("10.000=\n5.000=\n0.000=ok\n"));
    NativeVideoFrameExtractor extractor;
    QSignalSpy spy(&extractor, &NativeVideoFrameExtractor::frameReady);

    extractor.extractFrame(QStringLiteral("/tmp/movie.mkv"), 10.0);
    QVERIFY(spy.wait(5000));
    QCOMPARE(spy.count(), 1);

    const QList<QVariant> emitted = spy.takeFirst();
    // The reported position is the request, not the seek that succeeded.
    QCOMPARE(emitted.at(1).toDouble(), 10.0);
    QCOMPARE(emitted.at(2).toMap().value(QStringLiteral("ok")).toBool(), true);

    const QStringList arguments =
        recordedArguments().split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QCOMPARE(arguments.at(arguments.indexOf(QStringLiteral("-ss")) + 1),
             QStringLiteral("0.000"));
}

void NativeVideoFrameExtractorTest::newRequestSupersedesThePendingOne() {
    setPlan(QStringLiteral("1.000=slow\n2.000=ok\n"));
    NativeVideoFrameExtractor extractor;
    QSignalSpy spy(&extractor, &NativeVideoFrameExtractor::frameReady);

    extractor.extractFrame(QStringLiteral("/tmp/movie.mkv"), 1.0);
    extractor.extractFrame(QStringLiteral("/tmp/movie.mkv"), 2.0);

    QVERIFY(spy.wait(5000));
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.at(0).at(1).toDouble(), 2.0);

    // The killed first request must never report a stale frame.
    QTest::qWait(700);
    QCOMPARE(spy.count(), 1);
}

void NativeVideoFrameExtractorTest::cancelDropsThePendingFrame() {
    setPlan(QStringLiteral("3.000=slow\n"));
    NativeVideoFrameExtractor extractor;
    QSignalSpy spy(&extractor, &NativeVideoFrameExtractor::frameReady);

    extractor.extractFrame(QStringLiteral("/tmp/movie.mkv"), 3.0);
    extractor.cancel();
    QTest::qWait(800);
    QCOMPARE(spy.count(), 0);
}

void NativeVideoFrameExtractorTest::failedExtractionReportsABoundedError() {
    setPlan(QStringLiteral("4.000=noisy\n"));
    NativeVideoFrameExtractor extractor;
    QSignalSpy spy(&extractor, &NativeVideoFrameExtractor::frameReady);

    extractor.extractFrame(QStringLiteral("/tmp/movie.mkv"), 4.0);
    QVERIFY(spy.wait(5000));
    QCOMPARE(spy.count(), 1);

    const QVariantMap frame = spy.at(0).at(2).toMap();
    QCOMPARE(frame.value(QStringLiteral("ok")).toBool(), false);
    QVERIFY(!frame.value(QStringLiteral("error")).toString().isEmpty());
    QVERIFY(frame.value(QStringLiteral("error")).toString().size() < 200);
    QVERIFY(!frame.contains(QStringLiteral("dataUrl")));
}

QTEST_GUILESS_MAIN(NativeVideoFrameExtractorTest)

#include "tst_native_video_frame_extractor.moc"
