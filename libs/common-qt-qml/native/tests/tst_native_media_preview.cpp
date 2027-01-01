#include "../NativeMediaHub.h"
#include "../NativeMediaPreview.h"

#include <QBuffer>
#include <QDateTime>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPainter>
#include <QTemporaryDir>
#include <QtTest>

namespace {

class EnvironmentGuard final {
public:
    explicit EnvironmentGuard(const char *name)
        : m_name(name), m_wasSet(qEnvironmentVariableIsSet(name)), m_previous(qgetenv(name)) {}
    ~EnvironmentGuard() {
        if (m_wasSet) {
            qputenv(m_name.constData(), m_previous);
        } else {
            qunsetenv(m_name.constData());
        }
    }

private:
    QByteArray m_name;
    bool m_wasSet = false;
    QByteArray m_previous;
};

QString frameDataUrl(const QColor &color) {
    QImage image(32, 18, QImage::Format_RGB32);
    image.fill(color);
    QByteArray png;
    QBuffer buffer(&png);
    if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG")) {
        return {};
    }
    return QStringLiteral("data:image/png;base64,") +
           QString::fromLatin1(png.toBase64());
}

QJsonObject browserPlayer(const QString &id, const QString &frameDataUrl) {
    return {{QStringLiteral("id"), id},
            {QStringLiteral("tab_id"), 42},
            {QStringLiteral("site"), QStringLiteral("youtube")},
            {QStringLiteral("title"), QStringLiteral("Test video")},
            {QStringLiteral("playing"), true},
            {QStringLiteral("paused"), false},
            {QStringLiteral("width"), 1280},
            {QStringLiteral("height"), 720},
            {QStringLiteral("frame_data_url"), frameDataUrl},
            {QStringLiteral("last_played_at_ms"), QDateTime::currentMSecsSinceEpoch()}};
}

void sendState(QLocalSocket *socket, const QJsonArray &players, bool bridgeConnected = true) {
    const QJsonObject state{{QStringLiteral("type"), QStringLiteral("state")},
                            {QStringLiteral("bridge_connected"), bridgeConnected},
                            {QStringLiteral("players"), players}};
    socket->write(QJsonDocument(state).toJson(QJsonDocument::Compact) + '\n');
    socket->flush();
}

QColor paintedCenterColor(NativeMediaPreview &preview) {
    QImage target(preview.width(), preview.height(), QImage::Format_ARGB32_Premultiplied);
    target.fill(Qt::black);
    QPainter painter(&target);
    preview.paint(&painter);
    painter.end();
    return target.pixelColor(target.width() / 2, target.height() / 2);
}

bool isBright(const QColor &color) {
    return color.red() > 150 || color.green() > 150 || color.blue() > 150;
}

} // namespace

class NativeMediaPreviewTest final : public QObject {
    Q_OBJECT

private slots:
    void paintsRapidlyUpdatedFramesWithoutBlankIntervals();
    void staticPreviewKeepsFirstCapturedFrame();
    void frozenHubDefersItemsAndFramesUntilResumed();
    void frozenHubReportsConnectionLossUntilResumed();
    void squareArtworkUsesBlurredBackdropWithoutCropping();
};

void NativeMediaPreviewTest::paintsRapidlyUpdatedFramesWithoutBlankIntervals() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    EnvironmentGuard socketGuard("WATCHERS_MEDIA_SOCK");
    EnvironmentGuard dbusGuard("DBUS_SESSION_BUS_ADDRESS");
    qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/tmp/commonui-preview-test-no-dbus");

    QLocalServer server;
    QVERIFY(server.listen(directory.filePath(QStringLiteral("media.sock"))));
    qputenv("WATCHERS_MEDIA_SOCK", server.fullServerName().toUtf8());

    NativeMediaHub hub;
    QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 3000);
    QLocalSocket *socket = server.nextPendingConnection();
    QVERIFY(socket);

    NativeMediaPreview preview;
    preview.setWidth(64);
    preview.setHeight(36);
    preview.setHub(&hub);
    preview.setPlayerId(QStringLiteral("video"));

    const QList<QColor> colors = {QColor(Qt::red), QColor(Qt::green),
                                   QColor(Qt::blue), QColor(Qt::yellow),
                                   QColor(Qt::cyan), QColor(Qt::magenta)};
    QList<QColor> observed;
    connect(&hub, &NativeMediaHub::previewChanged, this, [&](const QString &playerId) {
        if (playerId == QStringLiteral("video")) {
            observed.append(paintedCenterColor(preview));
        }
    });

    sendState(socket, {browserPlayer(QStringLiteral("video"), frameDataUrl(colors.at(0)))});
    QTRY_VERIFY_WITH_TIMEOUT(preview.hasImage(), 3000);
    QCOMPARE(hub.playerAt(0).value(QStringLiteral("mediaWidth")).toInt(), 1280);
    QCOMPARE(hub.playerAt(0).value(QStringLiteral("mediaHeight")).toInt(), 720);
    QVERIFY(isBright(paintedCenterColor(preview)));

    // Send every frame ahead of the next event-loop turn, mirroring the ~30fps
    // browser stream, and verify each update still paints a real frame.
    for (int i = 1; i < colors.size(); ++i) {
        sendState(socket, {browserPlayer(QStringLiteral("video"), frameDataUrl(colors.at(i)))});
    }
    QTRY_COMPARE_WITH_TIMEOUT(observed.size(), colors.size(), 3000);
    for (const QColor &color : observed) {
        QVERIFY2(isBright(color), qPrintable(color.name()));
    }
    const QColor last = paintedCenterColor(preview);
    QVERIFY(last.blue() > 150);
    QVERIFY(last.red() > 150);
    QVERIFY(last.green() < 100);

    sendState(socket, {});
    QTRY_VERIFY_WITH_TIMEOUT(!preview.hasImage(), 3000);
    QVERIFY(!isBright(paintedCenterColor(preview)));
}

void NativeMediaPreviewTest::staticPreviewKeepsFirstCapturedFrame() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    EnvironmentGuard socketGuard("WATCHERS_MEDIA_SOCK");
    EnvironmentGuard dbusGuard("DBUS_SESSION_BUS_ADDRESS");
    qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/tmp/commonui-preview-test-no-dbus");

    QLocalServer server;
    QVERIFY(server.listen(directory.filePath(QStringLiteral("static.sock"))));
    qputenv("WATCHERS_MEDIA_SOCK", server.fullServerName().toUtf8());

    NativeMediaHub hub;
    QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 3000);
    QLocalSocket *socket = server.nextPendingConnection();
    QVERIFY(socket);

    NativeMediaPreview preview;
    preview.setWidth(64);
    preview.setHeight(36);
    preview.setLivePreview(false);
    preview.setHub(&hub);
    preview.setPlayerId(QStringLiteral("video"));

    sendState(socket, {browserPlayer(QStringLiteral("video"), frameDataUrl(QColor(Qt::red)))});
    QTRY_VERIFY_WITH_TIMEOUT(preview.hasImage(), 3000);
    QVERIFY(paintedCenterColor(preview).red() > 150);

    QSignalSpy previewSpy(&hub, &NativeMediaHub::previewChanged);
    sendState(socket, {browserPlayer(QStringLiteral("video"), frameDataUrl(QColor(Qt::green)))});
    QTRY_COMPARE_WITH_TIMEOUT(previewSpy.count(), 1, 3000);
    QTest::qWait(100);
    const QColor still = paintedCenterColor(preview);
    QVERIFY(still.red() > 150);
    QVERIFY(still.green() < 100);

    preview.setLivePreview(true);
    QTRY_VERIFY_WITH_TIMEOUT(paintedCenterColor(preview).green() > 150, 3000);
    QVERIFY(paintedCenterColor(preview).red() < 100);
}

void NativeMediaPreviewTest::squareArtworkUsesBlurredBackdropWithoutCropping() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    EnvironmentGuard socketGuard("WATCHERS_MEDIA_SOCK");
    EnvironmentGuard dbusGuard("DBUS_SESSION_BUS_ADDRESS");
    qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/tmp/commonui-preview-test-no-dbus");

    QLocalServer server;
    QVERIFY(server.listen(directory.filePath(QStringLiteral("backdrop.sock"))));
    qputenv("WATCHERS_MEDIA_SOCK", server.fullServerName().toUtf8());

    QImage art(32, 32, QImage::Format_RGB32);
    art.fill(QColor(Qt::blue));
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 32; ++x) {
            art.setPixelColor(x, y, QColor(Qt::green));
            art.setPixelColor(x, 31 - y, QColor(Qt::green));
        }
    }
    QByteArray png;
    QBuffer buffer(&png);
    QVERIFY(buffer.open(QIODevice::WriteOnly));
    QVERIFY(art.save(&buffer, "PNG"));
    const QString dataUrl = QStringLiteral("data:image/png;base64,") +
                            QString::fromLatin1(png.toBase64());

    NativeMediaHub hub;
    QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 3000);
    QLocalSocket *socket = server.nextPendingConnection();
    QVERIFY(socket);

    NativeMediaPreview preview;
    preview.setWidth(144);
    preview.setHeight(81);
    preview.setHub(&hub);
    preview.setPlayerId(QStringLiteral("album"));

    sendState(socket, {browserPlayer(QStringLiteral("album"), dataUrl)});
    QTRY_VERIFY_WITH_TIMEOUT(preview.hasImage(), 3000);

    const auto render = [&preview]() {
        QImage target(preview.width(), preview.height(), QImage::Format_ARGB32_Premultiplied);
        target.fill(Qt::black);
        QPainter painter(&target);
        preview.paint(&painter);
        painter.end();
        return target;
    };

    const QImage withBackdrop = render();
    const QColor topCenter = withBackdrop.pixelColor(withBackdrop.width() / 2, 2);
    const QColor center = withBackdrop.pixelColor(withBackdrop.width() / 2, withBackdrop.height() / 2);
    const QColor sideWing = withBackdrop.pixelColor(4, withBackdrop.height() / 2);
    QVERIFY(topCenter.green() > 150);
    QVERIFY(center.blue() > 150);
    QVERIFY(sideWing.blue() > 80);
}

void NativeMediaPreviewTest::frozenHubDefersItemsAndFramesUntilResumed() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    EnvironmentGuard socketGuard("WATCHERS_MEDIA_SOCK");
    EnvironmentGuard dbusGuard("DBUS_SESSION_BUS_ADDRESS");
    qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/tmp/commonui-preview-test-no-dbus");

    QLocalServer server;
    QVERIFY(server.listen(directory.filePath(QStringLiteral("frozen.sock"))));
    qputenv("WATCHERS_MEDIA_SOCK", server.fullServerName().toUtf8());

    NativeMediaHub hub;
    QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 3000);
    QLocalSocket *socket = server.nextPendingConnection();
    QVERIFY(socket);

    QTRY_VERIFY_WITH_TIMEOUT(hub.daemonConnected(), 3000);

    NativeMediaPreview preview;
    preview.setWidth(64);
    preview.setHeight(36);
    preview.setHub(&hub);
    preview.setPlayerId(QStringLiteral("video"));

    QSignalSpy countSpy(&hub, &NativeMediaHub::countChanged);
    QSignalSpy previewSpy(&hub, &NativeMediaHub::previewChanged);
    QSignalSpy connectionSpy(&hub, &NativeMediaHub::connectionChanged);
    QSignalSpy playbackSpy(&hub, &NativeMediaHub::playbackSummaryChanged);

    hub.setUpdatesEnabled(false);
    preview.setLivePreview(false);

    sendState(socket, {browserPlayer(QStringLiteral("video"), frameDataUrl(QColor(Qt::red)))});
    QTRY_COMPARE_WITH_TIMEOUT(connectionSpy.count(), 1, 3000);
    QVERIFY(hub.daemonConnected());
    QVERIFY(hub.bridgeConnected());
    QTest::qWait(150);
    QCOMPARE(hub.rowCount(), 0);
    QVERIFY(!preview.hasImage());
    QCOMPARE(countSpy.count(), 0);
    QCOMPARE(previewSpy.count(), 0);
    QCOMPARE(connectionSpy.count(), 1);
    QCOMPARE(playbackSpy.count(), 0);

    hub.setUpdatesEnabled(true);
    preview.setLivePreview(true);
    QTRY_COMPARE_WITH_TIMEOUT(hub.rowCount(), 1, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(preview.hasImage(), 3000);
    QVERIFY(paintedCenterColor(preview).red() > 150);

    hub.setUpdatesEnabled(false);
    preview.setLivePreview(false);
    previewSpy.clear();
    countSpy.clear();

    QJsonObject renamed = browserPlayer(QStringLiteral("video"), frameDataUrl(QColor(Qt::green)));
    renamed.insert(QStringLiteral("title"), QStringLiteral("Updated title"));
    sendState(socket, {renamed, browserPlayer(QStringLiteral("second"), frameDataUrl(QColor(Qt::blue)))});
    QTest::qWait(150);
    QCOMPARE(hub.rowCount(), 1);
    QCOMPARE(hub.playerAt(0).value(QStringLiteral("title")).toString(),
             QStringLiteral("Test video"));
    QCOMPARE(countSpy.count(), 0);
    QCOMPARE(previewSpy.count(), 0);
    QVERIFY(paintedCenterColor(preview).red() > 150);
    QVERIFY(paintedCenterColor(preview).green() < 100);

    // Removing players while frozen must not make the visible card disappear.
    sendState(socket, {});
    QTest::qWait(150);
    QCOMPARE(hub.rowCount(), 1);
    QCOMPARE(countSpy.count(), 0);

    // Re-enabling updates applies the latest snapshot and frame immediately.
    sendState(socket, {renamed, browserPlayer(QStringLiteral("second"), frameDataUrl(QColor(Qt::blue)))});
    QTest::qWait(100);
    QCOMPARE(hub.rowCount(), 1);

    hub.setUpdatesEnabled(true);
    preview.setLivePreview(true);
    QTRY_COMPARE_WITH_TIMEOUT(hub.rowCount(), 2, 3000);
    QCOMPARE(hub.playerAt(0).value(QStringLiteral("title")).toString(),
             QStringLiteral("Updated title"));
    QTRY_VERIFY_WITH_TIMEOUT(paintedCenterColor(preview).green() > 150, 3000);
    QVERIFY(paintedCenterColor(preview).red() < 100);
}

void NativeMediaPreviewTest::frozenHubReportsConnectionLossUntilResumed() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    EnvironmentGuard socketGuard("WATCHERS_MEDIA_SOCK");
    EnvironmentGuard dbusGuard("DBUS_SESSION_BUS_ADDRESS");
    qputenv("DBUS_SESSION_BUS_ADDRESS", "unix:path=/tmp/commonui-preview-test-no-dbus");

    QLocalServer server;
    QVERIFY(server.listen(directory.filePath(QStringLiteral("frozen-connection.sock"))));
    qputenv("WATCHERS_MEDIA_SOCK", server.fullServerName().toUtf8());

    NativeMediaHub hub;
    QTRY_VERIFY_WITH_TIMEOUT(server.hasPendingConnections(), 3000);
    QLocalSocket *socket = server.nextPendingConnection();
    QVERIFY(socket);
    QTRY_VERIFY_WITH_TIMEOUT(hub.daemonConnected(), 3000);

    sendState(socket, {browserPlayer(QStringLiteral("video"), frameDataUrl(QColor(Qt::red)))});
    QTRY_COMPARE_WITH_TIMEOUT(hub.rowCount(), 1, 3000);
    QVERIFY(hub.bridgeConnected());

    QSignalSpy connectionSpy(&hub, &NativeMediaHub::connectionChanged);
    QSignalSpy countSpy(&hub, &NativeMediaHub::countChanged);
    hub.setUpdatesEnabled(false);

    sendState(socket, {}, false);
    QTRY_VERIFY_WITH_TIMEOUT(!hub.bridgeConnected(), 3000);
    QVERIFY(hub.daemonConnected());
    QCOMPARE(hub.rowCount(), 1);
    QCOMPARE(connectionSpy.count(), 1);
    QCOMPARE(countSpy.count(), 0);

    socket->close();
    QTRY_VERIFY_WITH_TIMEOUT(!hub.daemonConnected(), 3000);
    QVERIFY(!hub.bridgeConnected());
    QCOMPARE(hub.rowCount(), 1);
    QCOMPARE(countSpy.count(), 0);

    hub.setUpdatesEnabled(true);
    QTRY_COMPARE_WITH_TIMEOUT(hub.rowCount(), 0, 3000);
    QCOMPARE(countSpy.count(), 1);
}

QTEST_MAIN(NativeMediaPreviewTest)
#include "tst_native_media_preview.moc"
