#include "media_command.h"

#include <QtTest>

class TestMediaCommand : public QObject
{
    Q_OBJECT

private slots:
    void parsesMinutesAndSeconds();
    void parsesHours();
    void rejectsGarbageTimestamps();
    void computesProgressFromTimeText();
    void parsesSongMessages();
    void parsesSeekMessages();
    void parsesArtworkUrls();
    void prefersExplicitProgress();
    void ignoresUnknownMessages();
};

void TestMediaCommand::parsesMinutesAndSeconds()
{
    QCOMPARE(parseTimeToSeconds(QStringLiteral("0:00")), 0);
    QCOMPARE(parseTimeToSeconds(QStringLiteral("1:05")), 65);
    QCOMPARE(parseTimeToSeconds(QStringLiteral("10:00")), 600);
    QCOMPARE(parseTimeToSeconds(QStringLiteral(" 2:03 ")), 123);
}

void TestMediaCommand::parsesHours()
{
    QCOMPARE(parseTimeToSeconds(QStringLiteral("1:02:03")), 3723);
}

void TestMediaCommand::rejectsGarbageTimestamps()
{
    QCOMPARE(parseTimeToSeconds(QString()), -1);
    QCOMPARE(parseTimeToSeconds(QStringLiteral("nowhere")), -1);
    QCOMPARE(parseTimeToSeconds(QStringLiteral("1:234")), -1);
}

void TestMediaCommand::computesProgressFromTimeText()
{
    QVERIFY(qAbs(progressFromTimeString(QStringLiteral("1:23 / 4:56")) - (83.0 / 296.0)) < 0.0001);
    QCOMPARE(progressFromTimeString(QStringLiteral("1:23")), -1.0);
    QCOMPARE(progressFromTimeString(QStringLiteral("1:23 / 0:00")), -1.0);
}

void TestMediaCommand::parsesSongMessages()
{
    const MediaCommand command = parseMediaCommand(QStringLiteral("SONG|Mock Track|Mock Artist"));
    QCOMPARE(command.type, MediaCommand::Type::Song);
    QCOMPARE(command.title, QStringLiteral("Mock Track"));
    QCOMPARE(command.artist, QStringLiteral("Mock Artist"));
    QVERIFY(!command.hasProgress);
}

void TestMediaCommand::parsesSeekMessages()
{
    const MediaCommand command =
        parseMediaCommand(QStringLiteral("SEEK|1:23 / 4:56|Mock Track|Mock Artist"));
    QCOMPARE(command.type, MediaCommand::Type::Seek);
    QCOMPARE(command.timeText, QStringLiteral("1:23 / 4:56"));
    QCOMPARE(command.title, QStringLiteral("Mock Track"));
    QVERIFY(command.hasProgress);
    QVERIFY(qAbs(command.progress - (83.0 / 296.0)) < 0.0001);
}

void TestMediaCommand::parsesArtworkUrls()
{
    const MediaCommand song = parseMediaCommand(
        QStringLiteral("SONG|Mock Track|Mock Artist|file:///tmp/cover.jpg"));
    QCOMPARE(song.artUrl, QStringLiteral("file:///tmp/cover.jpg"));

    const MediaCommand withoutArt =
        parseMediaCommand(QStringLiteral("SONG|Mock Track|Mock Artist"));
    QVERIFY(withoutArt.artUrl.isEmpty());

    // The SEEK shape carries the artwork past the empty position/duration slots,
    // so progress still derives from the timestamp text.
    const MediaCommand seek = parseMediaCommand(QStringLiteral(
        "SEEK|0:10 / 1:00|Mock Track|Mock Artist|||https://example.test/art.png"));
    QCOMPARE(seek.artUrl, QStringLiteral("https://example.test/art.png"));
    QVERIFY(seek.hasProgress);
    QVERIFY(qAbs(seek.progress - (10.0 / 60.0)) < 0.0001);
}

void TestMediaCommand::prefersExplicitProgress()
{
    const MediaCommand command = parseMediaCommand(
        QStringLiteral("SEEK|0:10|Title|Artist|60|240"));
    QVERIFY(command.hasProgress);
    QVERIFY(qAbs(command.progress - 0.25) < 0.0001);

    const MediaCommand clamped =
        parseMediaCommand(QStringLiteral("SEEK|0:10|Title|Artist|999|240"));
    QVERIFY(qAbs(clamped.progress - 1.0) < 0.0001);
}

void TestMediaCommand::ignoresUnknownMessages()
{
    QCOMPARE(parseMediaCommand(QStringLiteral("MUTED")).type, MediaCommand::Type::None);
    QCOMPARE(parseMediaCommand(QStringLiteral("SEEK")).type, MediaCommand::Type::None);
    QCOMPARE(parseMediaCommand(QStringLiteral("SONG|only-title")).type, MediaCommand::Type::None);
}

QTEST_APPLESS_MAIN(TestMediaCommand)

#include "test_media_command.moc"
