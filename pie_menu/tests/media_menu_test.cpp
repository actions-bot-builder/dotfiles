#include "mediamenuwindow.h"

#include <common-qt/confirm_button.h>
#include <common-qt/mpris_service.h>
#include <common-qt/theme.h>

#include <QBuffer>
#include <QDateTime>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QProcess>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QtTest>

namespace {

QJsonObject browserPlayer(const QString &id, bool playing, const QString &frame = {},
                          const QString &site = {}, qint64 tabId = 42) {
    return {{QStringLiteral("id"), id},
            {QStringLiteral("tab_id"), tabId},
            {QStringLiteral("site"), site},
            {QStringLiteral("title"), id},
            {QStringLiteral("playing"), playing},
            {QStringLiteral("paused"), !playing},
            {QStringLiteral("frame_data_url"), frame},
            {QStringLiteral("last_played_at_ms"), QDateTime::currentMSecsSinceEpoch()}};
}

void sendState(QLocalSocket *socket, const QJsonArray &players) {
    const QJsonObject state{{QStringLiteral("type"), QStringLiteral("state")},
                            {QStringLiteral("bridge_connected"), true},
                            {QStringLiteral("players"), players}};
    socket->write(QJsonDocument(state).toJson(QJsonDocument::Compact) + '\n');
    socket->flush();
}

QStringList playerIds(const MediaHubClient &client) {
    QStringList ids;
    for (const auto &player : client.players()) {
        ids.append(player.id);
    }
    return ids;
}

QPoint findColor(const QImage &image, const QColor &color) {
    for (int y = 0; y < image.height(); ++y) {
        for (int x = 0; x < image.width(); ++x) {
            if (image.pixelColor(x, y) == color) {
                return QPoint(x, y);
            }
        }
    }
    return QPoint(-1, -1);
}

CommonUi::ConfirmButton *closeButtonFor(QWidget *parent, const QString &playerId) {
    const auto buttons = parent->findChildren<CommonUi::ConfirmButton *>(
        QStringLiteral("mediaCloseButton"));
    for (CommonUi::ConfirmButton *button : buttons) {
        if (button->context() == playerId) {
            return button;
        }
    }
    return nullptr;
}

QJsonObject takeCommand(QLocalSocket *socket, const QString &action) {
    while (socket->canReadLine()) {
        const QJsonObject command = QJsonDocument::fromJson(socket->readLine()).object();
        if (command.value(QStringLiteral("type")).toString() == QLatin1String("command") &&
            command.value(QStringLiteral("action")).toString() == action) {
            return command;
        }
    }
    return {};
}

bool waitForCommand(QLocalSocket *socket, const QString &action, QJsonObject *result) {
    if (!result->isEmpty()) {
        return true;
    }
    *result = takeCommand(socket, action);
    return !result->isEmpty();
}

} // namespace

class MediaMenuTest : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();
    void cleanupTestCase();
    void startsPlayingFirstAndKeepsTheOrderAsPlaybackChanges();
    void mpvPreviewUsesTheReportedFileAndPosition();
    void pausedCardTintsItsVideoFrame();
    void kdeConnectCardUsesThemeVioletAndConfirmedStop();
    void closeButtonClosesBrowserTabsAndMiddleClickFocusesTab();

private:
    QTemporaryDir m_dir;
    QProcess m_bus;
};

void MediaMenuTest::initTestCase() {
    QVERIFY(m_dir.isValid());
    const QString address = QStringLiteral("unix:path=") + m_dir.filePath(QStringLiteral("bus"));
    // The media client always polls D-Bus. Point it away from the desktop
    // session even when dbus-daemon is unavailable for the mpv test.
    qputenv("DBUS_SESSION_BUS_ADDRESS", address.toUtf8());
    const QString daemon = QStandardPaths::findExecutable(QStringLiteral("dbus-daemon"));
    if (!daemon.isEmpty()) {
        m_bus.start(daemon, {QStringLiteral("--session"), QStringLiteral("--nofork"),
                             QStringLiteral("--print-address=1"),
                             QStringLiteral("--address=") + address});
        QVERIFY(m_bus.waitForReadyRead(3000));
        QVERIFY(!m_bus.readLine().trimmed().isEmpty());
    }
}

void MediaMenuTest::cleanupTestCase() {
    if (m_bus.state() != QProcess::NotRunning) {
        m_bus.terminate();
        if (!m_bus.waitForFinished(3000)) {
            m_bus.kill();
            m_bus.waitForFinished();
        }
    }
}

void MediaMenuTest::startsPlayingFirstAndKeepsTheOrderAsPlaybackChanges() {
    QLocalServer server;
    QVERIFY(server.listen(m_dir.filePath(QStringLiteral("order.sock"))));
    qputenv("WATCHERS_MEDIA_SOCK", server.fullServerName().toUtf8());
    MediaHubClient client;
    QTRY_VERIFY(server.hasPendingConnections());
    auto *socket = server.nextPendingConnection();
    const QString first = QStringLiteral("first");
    const QString second = QStringLiteral("second");
    const QString late = QStringLiteral("late");

    sendState(socket, {browserPlayer(first, false), browserPlayer(second, true)});
    QTRY_COMPARE(playerIds(client), (QStringList{second, first}));

    sendState(socket, {browserPlayer(first, true), browserPlayer(second, false)});
    QTRY_VERIFY(client.players().at(1).playing);
    QCOMPARE(playerIds(client), (QStringList{second, first}));

    sendState(socket, {browserPlayer(first, true), browserPlayer(second, false),
                       browserPlayer(late, true)});
    QTRY_COMPARE(playerIds(client), (QStringList{second, late, first}));
}

void MediaMenuTest::mpvPreviewUsesTheReportedFileAndPosition() {
    if (m_bus.state() != QProcess::Running) {
        QSKIP("dbus-daemon is required for the mock MPRIS service");
    }
    const QString videoPath = m_dir.filePath(QStringLiteral("video with spaces.mkv"));
    QFile video(videoPath);
    QVERIFY(video.open(QIODevice::WriteOnly));
    video.close();

    const QString framePath = m_dir.filePath(QStringLiteral("preview.png"));
    QImage image(32, 18, QImage::Format_RGB32);
    image.fill(Qt::magenta);
    QVERIFY(image.save(framePath));

    QFile ffmpeg(m_dir.filePath(QStringLiteral("ffmpeg")));
    QVERIFY(ffmpeg.open(QIODevice::WriteOnly));
    ffmpeg.write("#!/bin/sh\n"
                 "[ \"$5\" = 12.500 ] && [ \"$7\" = \"$PIE_TEST_VIDEO\" ] || exit 1\n"
                 "exec cat \"$PIE_TEST_FRAME\"\n");
    ffmpeg.close();
    QVERIFY(ffmpeg.setPermissions(QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));

    const QByteArray originalPath = qgetenv("PATH");
    const auto restorePath = qScopeGuard([&]() { qputenv("PATH", originalPath); });
    qputenv("PATH", m_dir.path().toUtf8() + ':' + originalPath);
    qputenv("PIE_TEST_VIDEO", videoPath.toUtf8());
    qputenv("PIE_TEST_FRAME", framePath.toUtf8());

    QWidget mpvWindow;
    CommonUi::MprisService mpv(QStringLiteral("mpv.instance-test"), QStringLiteral("mpv"), &mpvWindow);
    QVERIFY(mpv.isRegistered());
    CommonUi::MprisMetadata metadata;
    metadata.title = QStringLiteral("Test video");
    metadata.artist = QStringLiteral("Test artist");
    metadata.localFilePath = videoPath;
    metadata.durationUs = 20'000'000;
    mpv.setMetadata(metadata);
    mpv.setPositionUs(12'500'000);
    mpv.setPlaybackStatus(QStringLiteral("Paused"));

    MediaHubClient client;
    QTRY_COMPARE(client.players().size(), 1);
    QCOMPARE(client.players().constFirst().title, QStringLiteral("Test video"));
    QCOMPARE(client.players().constFirst().artist, QStringLiteral("Test artist"));
    QTRY_VERIFY(!client.previewFor(client.players().constFirst()).isNull());
    const QImage result = client.previewFor(client.players().constFirst()).toImage();
    QCOMPARE(result.size(), image.size());
    QCOMPARE(result.pixelColor(0, 0), QColor(Qt::magenta));
}

void MediaMenuTest::pausedCardTintsItsVideoFrame() {
    QLocalServer server;
    QVERIFY(server.listen(m_dir.filePath(QStringLiteral("paint.sock"))));
    qputenv("WATCHERS_MEDIA_SOCK", server.fullServerName().toUtf8());
    MediaMenuWindow window(nullptr, QPointF(380, 180));
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 2000);
    auto *socket = server.nextPendingConnection();

    QImage image(16, 9, QImage::Format_RGB32);
    image.fill(Qt::red);
    QByteArray png;
    QBuffer buffer(&png);
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QVERIFY(image.save(&buffer, "PNG"));
    const QString frame = QStringLiteral("data:image/png;base64,") + QString::fromLatin1(png.toBase64());
    const QString id = QStringLiteral("video");
    sendState(socket, {browserPlayer(id, true, frame)});

    const auto findFramePixel = [&]() { return findColor(window.grab().toImage(), Qt::red); };
    QTRY_VERIFY(findFramePixel().x() >= 0);
    const QPoint pixel = findFramePixel();
    sendState(socket, {browserPlayer(id, false, frame)});
    const auto readFramePixel = [&]() { return window.grab().toImage().pixelColor(pixel); };
    QTRY_VERIFY(readFramePixel() != QColor(Qt::red));
    const QColor paused = readFramePixel();
    QVERIFY(paused.red() > paused.green());
    QVERIFY(paused.red() < 255);

    sendState(socket, {browserPlayer(id, true, frame)});
    QTRY_COMPARE(readFramePixel(), QColor(Qt::red));
}

void MediaMenuTest::kdeConnectCardUsesThemeVioletAndConfirmedStop() {
    if (m_bus.state() != QProcess::Running) {
        QSKIP("dbus-daemon is required for the mock KDE Connect MPRIS service");
    }

    QLocalServer server;
    QVERIFY(server.listen(m_dir.filePath(QStringLiteral("kdeconnect.sock"))));
    qputenv("WATCHERS_MEDIA_SOCK", server.fullServerName().toUtf8());

    QWidget phoneWindow;
    CommonUi::MprisService phone(QStringLiteral("kdeconnect.phone"), QStringLiteral("Pixel phone"),
                                 &phoneWindow);
    QVERIFY(phone.isRegistered());
    CommonUi::MprisMetadata metadata;
    metadata.title = QStringLiteral("Phone track");
    phone.setMetadata(metadata);
    phone.setPlaybackStatus(QStringLiteral("Playing"));
    QSignalSpy stopSpy(&phone, &CommonUi::MprisService::stopRequested);
    QSignalSpy raiseSpy(&phone, &CommonUi::MprisService::raiseRequested);

    MediaMenuWindow window(nullptr, QPointF(380, 180));
    window.show();
    QTRY_VERIFY(server.hasPendingConnections());
    auto *socket = server.nextPendingConnection();
    sendState(socket, {});

    // The KDE Connect card is a deeper violet than the accent used for links,
    // so the phone still reads as its own surface beside a playing player.
    const QColor violet = CommonUi::themeColor(CommonUi::ColorRole::VioletDeep);
    QTRY_VERIFY_WITH_TIMEOUT(findColor(window.grab().toImage(), violet).x() >= 0, 5000);
    const QPoint backgroundPixel = findColor(window.grab().toImage(), violet);
    const auto readBackgroundPixel = [&]() {
        return window.grab().toImage().pixelColor(backgroundPixel);
    };

    const QString playerId = QStringLiteral("mpris:org.mpris.MediaPlayer2.kdeconnect.phone");
    QTRY_VERIFY_WITH_TIMEOUT(closeButtonFor(&window, playerId) != nullptr, 2000);
    auto *button = closeButtonFor(&window, playerId);
    QCOMPARE(button->text(), QStringLiteral("Close"));
    const auto idleVariant = CommonUi::styleVariant(button);
    QVERIFY(idleVariant.has_value());
    QVERIFY(*idleVariant == CommonUi::StyleVariant::Danger);
    const QPoint closeButtonPixel(button->geometry().left() + 8,
                                  button->geometry().center().y());
    const auto readCloseButtonPixel = [&]() {
        return window.grab().toImage().pixelColor(closeButtonPixel);
    };
    const QColor activeCloseColor = readCloseButtonPixel();
    QTest::mouseClick(button, Qt::LeftButton);
    QVERIFY(button->isConfirming());
    QCOMPARE(stopSpy.count(), 0);
    QTest::mouseClick(button, Qt::LeftButton);
    QTRY_COMPARE_WITH_TIMEOUT(stopSpy.count(), 1, 2000);

    phone.setPlaybackStatus(QStringLiteral("Paused"));
    QTRY_VERIFY_WITH_TIMEOUT(readBackgroundPixel() != violet, 3000);
    const QColor paused = readBackgroundPixel();
    QVERIFY(qAbs(paused.red() - paused.green()) < 30);
    QVERIFY(paused.blue() - paused.green() < 40);
    QTRY_VERIFY_WITH_TIMEOUT(readCloseButtonPixel() != activeCloseColor, 1000);

    phone.setPlaybackStatus(QStringLiteral("Playing"));
    QTRY_COMPARE_WITH_TIMEOUT(readBackgroundPixel(), violet, 3000);
    QTRY_COMPARE_WITH_TIMEOUT(readCloseButtonPixel(), activeCloseColor, 1000);

    const QPoint cardPoint(button->geometry().left() - 90, button->geometry().center().y());
    QTest::mouseClick(&window, Qt::MiddleButton, Qt::NoModifier, cardPoint);
    QTRY_COMPARE_WITH_TIMEOUT(raiseSpy.count(), 1, 2000);
}

void MediaMenuTest::closeButtonClosesBrowserTabsAndMiddleClickFocusesTab() {
    QLocalServer server;
    QVERIFY(server.listen(m_dir.filePath(QStringLiteral("close.sock"))));
    qputenv("WATCHERS_MEDIA_SOCK", server.fullServerName().toUtf8());

    MediaMenuWindow window(nullptr, QPointF(380, 180));
    window.show();
    QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 2000);
    auto *socket = server.nextPendingConnection();
    sendState(socket, {browserPlayer(QStringLiteral("youtube"), true, {},
                                    QStringLiteral("youtube"), 101),
                       browserPlayer(QStringLiteral("twitch"), true, {},
                                    QStringLiteral("twitch"), 102)});

    QTRY_VERIFY_WITH_TIMEOUT(closeButtonFor(&window, QStringLiteral("twitch")) != nullptr,
                             2000);
    QTRY_VERIFY_WITH_TIMEOUT(closeButtonFor(&window, QStringLiteral("youtube")) != nullptr,
                             2000);
    auto *twitchButton = closeButtonFor(&window, QStringLiteral("twitch"));
    auto *youtubeButton = closeButtonFor(&window, QStringLiteral("youtube"));

    QTest::mouseClick(twitchButton, Qt::LeftButton);
    QVERIFY(twitchButton->isConfirming());
    QTest::mouseClick(twitchButton, Qt::LeftButton);
    QVERIFY(!twitchButton->isConfirming());
    QJsonObject command;
    QTRY_VERIFY_WITH_TIMEOUT(waitForCommand(socket, QStringLiteral("close_tab"), &command), 2000);
    QCOMPARE(command.value(QStringLiteral("id")).toString(), QStringLiteral("twitch"));

    command = {};
    QTest::mouseClick(youtubeButton, Qt::LeftButton);
    QVERIFY(youtubeButton->isConfirming());
    QTest::mouseClick(youtubeButton, Qt::LeftButton);
    QVERIFY(!youtubeButton->isConfirming());
    QTRY_VERIFY_WITH_TIMEOUT(waitForCommand(socket, QStringLiteral("close_tab"), &command), 2000);
    QCOMPARE(command.value(QStringLiteral("id")).toString(), QStringLiteral("youtube"));

    const QPoint cardPoint(twitchButton->geometry().left() - 90,
                           twitchButton->geometry().center().y());
    command = {};
    QTest::mouseClick(&window, Qt::MiddleButton, Qt::NoModifier, cardPoint);
    QTRY_VERIFY_WITH_TIMEOUT(waitForCommand(socket, QStringLiteral("switch_tab"), &command), 2000);
    QCOMPARE(command.value(QStringLiteral("id")).toString(), QStringLiteral("twitch"));
}

QTEST_MAIN(MediaMenuTest)
#include "media_menu_test.moc"
