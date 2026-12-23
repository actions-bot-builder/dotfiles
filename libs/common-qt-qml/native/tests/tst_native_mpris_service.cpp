// Verifies the MPRIS D-Bus contract, host requests, and QML-facing properties.
#include "../NativeMprisService.h"

#include <QDBusConnection>
#include <QDBusConnectionInterface>
#include <QDBusArgument>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QDBusReply>
#include <QDBusVariant>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QScopedPointer>
#include <QSignalSpy>
#include <QtTest>
#include <qqml.h>

namespace {

constexpr auto kObjectPath = "/org/mpris/MediaPlayer2";
constexpr auto kRootInterface = "org.mpris.MediaPlayer2";
constexpr auto kPlayerInterface = "org.mpris.MediaPlayer2.Player";

QString testAppId() {
    return QStringLiteral("commonui-test-%1").arg(QCoreApplication::applicationPid());
}

QVariant readProperty(QDBusInterface &properties, const QString &interface,
                      const QString &property) {
    const QDBusReply<QDBusVariant> reply = properties.call(
        QDBus::BlockWithGui, QStringLiteral("Get"), interface, property);
    return reply.isValid() ? reply.value().variant() : QVariant();
}

QDBusMessage callNoReply(QDBusInterface &interface, const QString &method,
                         const QVariantList &arguments = {}) {
    return interface.callWithArgumentList(QDBus::BlockWithGui, method, arguments);
}

} // namespace

class NativeMprisServiceTest final : public QObject {
    Q_OBJECT

private slots:
    void registrationExportsRootAndPlayerInterfaces();
    void hostStateSettersClampAndPublishMetadata();
    void playerCommandsForwardRequestsAndSeekedPositions();
    void dbusPropertyWritesEmitHostRequestsWithoutMutatingState();
    void qmlPropertiesAndMethodsAreInvokable();

    void onSeeked(qlonglong positionUs) {
        emit seekedObserved(positionUs);
    }

signals:
    void seekedObserved(qlonglong positionUs);
};

void NativeMprisServiceTest::registrationExportsRootAndPlayerInterfaces() {
    NativeMprisService service;
    const QString appId = testAppId();
    QVERIFY2(service.registerService(appId, QStringLiteral("CommonUi Test Player")),
             qPrintable(service.lastError()));
    QVERIFY(service.isRegistered());
    QCOMPARE(service.appId(), appId);
    QCOMPARE(service.serviceName(), QStringLiteral("org.mpris.MediaPlayer2.") + appId);

    QDBusConnection bus = QDBusConnection::sessionBus();
    QDBusInterface properties(service.serviceName(), kObjectPath,
                              QStringLiteral("org.freedesktop.DBus.Properties"), bus);
    QVERIFY2(properties.isValid(), qPrintable(properties.lastError().message()));
    QCOMPARE(readProperty(properties, QString::fromLatin1(kRootInterface),
                          QStringLiteral("Identity")).toString(),
             QStringLiteral("CommonUi Test Player"));
    QCOMPARE(readProperty(properties, QString::fromLatin1(kRootInterface),
                          QStringLiteral("DesktopEntry")).toString(), appId);
    QCOMPARE(readProperty(properties, QString::fromLatin1(kPlayerInterface),
                          QStringLiteral("PlaybackStatus")).toString(),
             QStringLiteral("Stopped"));
    QCOMPARE(readProperty(properties, QString::fromLatin1(kPlayerInterface),
                          QStringLiteral("LoopStatus")).toString(),
             QStringLiteral("None"));

    QSignalSpy raiseRequested(&service, &NativeMprisService::raiseRequested);
    QDBusInterface root(service.serviceName(), kObjectPath,
                        QString::fromLatin1(kRootInterface), bus);
    QVERIFY(root.isValid());
    const QDBusMessage raiseReply = callNoReply(root, QStringLiteral("Raise"));
    QCOMPARE(raiseReply.type(), QDBusMessage::ReplyMessage);
    QCOMPARE(raiseRequested.count(), 1);

    service.unregisterService();
    QVERIFY(!service.isRegistered());
    QVERIFY(!QDBusConnection::sessionBus().interface()->isServiceRegistered(
        service.serviceName()).value());
}

void NativeMprisServiceTest::hostStateSettersClampAndPublishMetadata() {
    NativeMprisService service;
    QVERIFY2(service.registerService(testAppId(), QStringLiteral("State Test")),
             qPrintable(service.lastError()));
    QSignalSpy statusChanged(&service, &NativeMprisService::playbackStatusChanged);
    QSignalSpy loopChanged(&service, &NativeMprisService::loopStatusChanged);
    QSignalSpy volumeChanged(&service, &NativeMprisService::volumeChanged);
    QSignalSpy positionChanged(&service, &NativeMprisService::positionChanged);
    QSignalSpy metadataChanged(&service, &NativeMprisService::metadataChanged);

    service.setPlaybackStatus(QStringLiteral("Playing"));
    service.setPlaybackStatus(QStringLiteral("Playing"));
    QCOMPARE(statusChanged.count(), 1);
    QCOMPARE(service.playbackStatus(), QStringLiteral("Playing"));

    service.setLoopStatus(QStringLiteral("Track"));
    QCOMPARE(loopChanged.count(), 1);
    QCOMPARE(service.loopStatus(), QStringLiteral("Track"));

    service.setVolume(2.0);
    QCOMPARE(service.volume(), 1.0);
    service.setVolume(-4.0);
    QCOMPARE(service.volume(), 0.0);
    service.setVolume(0.5);
    QCOMPARE(volumeChanged.count(), 2);

    service.setPositionUs(-10);
    QCOMPARE(service.positionUs(), 0);
    service.setPositionUs(123456);
    QCOMPARE(service.positionUs(), qlonglong(123456));
    QCOMPARE(positionChanged.count(), 1);

    const QString audioPath = QStringLiteral("/tmp/example track.ogg");
    const QString coverPath = QStringLiteral("/tmp/example cover.png");
    const QVariantMap track{
        {QStringLiteral("title"), QStringLiteral("Track title")},
        {QStringLiteral("artist"), QStringLiteral("Artist")},
        {QStringLiteral("album"), QStringLiteral("Album")},
        {QStringLiteral("genre"), QStringLiteral("Jazz")},
        {QStringLiteral("trackNumber"), 7},
        {QStringLiteral("durationUs"), qlonglong(987654321)},
        {QStringLiteral("localFilePath"), audioPath},
        {QStringLiteral("coverArtPath"), coverPath},
    };
    service.setTrackMetadata(track);
    QCOMPARE(metadataChanged.count(), 1);
    const QVariantMap metadata = service.metadata();
    QCOMPARE(metadata.value(QStringLiteral("mpris:trackid")).value<QDBusObjectPath>().path(),
             QStringLiteral("/org/mpris/MediaPlayer2/Track/1"));
    QCOMPARE(metadata.value(QStringLiteral("mpris:length")).toLongLong(), qlonglong(987654321));
    QCOMPARE(metadata.value(QStringLiteral("xesam:title")).toString(), QStringLiteral("Track title"));
    QCOMPARE(metadata.value(QStringLiteral("xesam:artist")).toStringList(),
             QStringList{QStringLiteral("Artist")});
    QCOMPARE(metadata.value(QStringLiteral("xesam:album")).toString(), QStringLiteral("Album"));
    QCOMPARE(metadata.value(QStringLiteral("xesam:genre")).toStringList(),
             QStringList{QStringLiteral("Jazz")});
    QCOMPARE(metadata.value(QStringLiteral("xesam:trackNumber")).toInt(), 7);
    QCOMPARE(metadata.value(QStringLiteral("xesam:url")).toString(),
             QUrl::fromLocalFile(audioPath).toString());
    QCOMPARE(metadata.value(QStringLiteral("mpris:artUrl")).toString(),
             QUrl::fromLocalFile(coverPath).toString());

    QDBusInterface properties(service.serviceName(), kObjectPath,
                              QStringLiteral("org.freedesktop.DBus.Properties"),
                              QDBusConnection::sessionBus());
    const QDBusReply<QDBusVariant> metadataReply = properties.call(
        QDBus::BlockWithGui, QStringLiteral("Get"), QString::fromLatin1(kPlayerInterface),
        QStringLiteral("Metadata"));
    QVERIFY2(metadataReply.isValid(), qPrintable(metadataReply.error().message()));
    const QVariant metadataValue = metadataReply.value().variant();
    QVERIFY(metadataValue.canConvert<QDBusArgument>());
    const QVariantMap publishedMetadata = qdbus_cast<QVariantMap>(
        metadataValue.value<QDBusArgument>());
    QCOMPARE(publishedMetadata.value(QStringLiteral("xesam:title")).toString(),
             QStringLiteral("Track title"));
    QCOMPARE(publishedMetadata.value(QStringLiteral("mpris:length")).toLongLong(),
             qlonglong(987654321));

    // The C++ service sends Metadata properties on each engine update, even
    // when the same track map is supplied again.
    service.setTrackMetadata(track);
    QCOMPARE(metadataChanged.count(), 2);

    service.setTrackMetadata({{QStringLiteral("title"), QStringLiteral("Title only")}});
    QCOMPARE(metadataChanged.count(), 3);
    QVERIFY(!service.metadata().contains(QStringLiteral("xesam:artist")));
    QVERIFY(!service.metadata().contains(QStringLiteral("xesam:trackNumber")));
}

void NativeMprisServiceTest::playerCommandsForwardRequestsAndSeekedPositions() {
    NativeMprisService service;
    QVERIFY2(service.registerService(testAppId(), QStringLiteral("Commands Test")),
             qPrintable(service.lastError()));
    service.setPositionUs(40);
    QSignalSpy play(&service, &NativeMprisService::playRequested);
    QSignalSpy pause(&service, &NativeMprisService::pauseRequested);
    QSignalSpy playPause(&service, &NativeMprisService::playPauseRequested);
    QSignalSpy stop(&service, &NativeMprisService::stopRequested);
    QSignalSpy next(&service, &NativeMprisService::nextRequested);
    QSignalSpy previous(&service, &NativeMprisService::previousRequested);
    QSignalSpy seek(&service, &NativeMprisService::seekRequested);
    QSignalSpy setPosition(&service, &NativeMprisService::setPositionRequested);
    QSignalSpy seeked(this, &NativeMprisServiceTest::seekedObserved);

    QDBusConnection bus = QDBusConnection::sessionBus();
    QDBusInterface player(service.serviceName(), kObjectPath,
                          QString::fromLatin1(kPlayerInterface), bus);
    QVERIFY2(player.isValid(), qPrintable(player.lastError().message()));
    const QDBusReply<QString> serviceOwner = bus.interface()->serviceOwner(service.serviceName());
    QVERIFY2(serviceOwner.isValid(), qPrintable(serviceOwner.error().message()));
    QVERIFY(bus.connect(serviceOwner.value(), kObjectPath,
                        QString::fromLatin1(kPlayerInterface), QStringLiteral("Seeked"),
                        this, SLOT(onSeeked(qlonglong))));

    QCOMPARE(callNoReply(player, QStringLiteral("Play")).type(), QDBusMessage::ReplyMessage);
    QCOMPARE(callNoReply(player, QStringLiteral("Pause")).type(), QDBusMessage::ReplyMessage);
    QCOMPARE(callNoReply(player, QStringLiteral("PlayPause")).type(), QDBusMessage::ReplyMessage);
    QCOMPARE(callNoReply(player, QStringLiteral("Stop")).type(), QDBusMessage::ReplyMessage);
    QCOMPARE(callNoReply(player, QStringLiteral("Next")).type(), QDBusMessage::ReplyMessage);
    QCOMPARE(callNoReply(player, QStringLiteral("Previous")).type(), QDBusMessage::ReplyMessage);
    QCOMPARE(play.count(), 1);
    QCOMPARE(pause.count(), 1);
    QCOMPARE(playPause.count(), 1);
    QCOMPARE(stop.count(), 1);
    QCOMPARE(next.count(), 1);
    QCOMPARE(previous.count(), 1);

    QCOMPARE(callNoReply(player, QStringLiteral("Seek"), {qlonglong(-100)}).type(),
             QDBusMessage::ReplyMessage);
    QCOMPARE(seek.count(), 1);
    QCOMPARE(seek.at(0).at(0).toLongLong(), qlonglong(-100));
    QTRY_COMPARE_WITH_TIMEOUT(seeked.count(), 1, 1000);
    QCOMPARE(seeked.at(0).at(0).toLongLong(), qlonglong(0));

    const QDBusObjectPath trackPath(QStringLiteral("/org/mpris/MediaPlayer2/Track/1"));
    QCOMPARE(callNoReply(player, QStringLiteral("SetPosition"),
                         {QVariant::fromValue(trackPath), qlonglong(456)}).type(),
             QDBusMessage::ReplyMessage);
    QCOMPARE(setPosition.count(), 1);
    QCOMPARE(setPosition.at(0).at(0).toLongLong(), qlonglong(456));
    QTRY_COMPARE_WITH_TIMEOUT(seeked.count(), 2, 1000);
    QCOMPARE(seeked.at(1).at(0).toLongLong(), qlonglong(456));
}

void NativeMprisServiceTest::dbusPropertyWritesEmitHostRequestsWithoutMutatingState() {
    NativeMprisService service;
    QVERIFY2(service.registerService(testAppId(), QStringLiteral("Property Test")),
             qPrintable(service.lastError()));
    QSignalSpy volumeRequest(&service, &NativeMprisService::volumeChangeRequested);
    QSignalSpy loopRequest(&service, &NativeMprisService::loopStatusChangeRequested);

    const QDBusConnection bus = QDBusConnection::sessionBus();
    QDBusInterface properties(service.serviceName(), kObjectPath,
                              QStringLiteral("org.freedesktop.DBus.Properties"), bus);
    QVERIFY(properties.isValid());

    QDBusVariant volumeVariant(QVariant(3.0));
    const QDBusMessage volumeReply = properties.call(
        QDBus::BlockWithGui, QStringLiteral("Set"), QString::fromLatin1(kPlayerInterface),
        QStringLiteral("Volume"), QVariant::fromValue(volumeVariant));
    QCOMPARE(volumeReply.type(), QDBusMessage::ReplyMessage);
    QCOMPARE(volumeRequest.count(), 1);
    QCOMPARE(volumeRequest.at(0).at(0).toDouble(), 1.0);
    QCOMPARE(service.volume(), 1.0); // External writes are requests; the host owns state.

    QDBusVariant loopVariant(QVariant(QStringLiteral("Playlist")));
    const QDBusMessage loopReply = properties.call(
        QDBus::BlockWithGui, QStringLiteral("Set"), QString::fromLatin1(kPlayerInterface),
        QStringLiteral("LoopStatus"), QVariant::fromValue(loopVariant));
    QCOMPARE(loopReply.type(), QDBusMessage::ReplyMessage);
    QCOMPARE(loopRequest.count(), 1);
    QCOMPARE(loopRequest.at(0).at(0).toString(), QStringLiteral("Playlist"));
    QCOMPARE(service.loopStatus(), QStringLiteral("None"));
}

void NativeMprisServiceTest::qmlPropertiesAndMethodsAreInvokable() {
    qmlRegisterType<NativeMprisService>("CommonUi.NativeTest", 1, 0, "MprisService");
    QQmlEngine engine;
    QQmlComponent component(&engine);
    component.setData(QByteArrayLiteral(
        "import QtQml\n"
        "import CommonUi.NativeTest 1.0\n"
        "QtObject { property MprisService service: MprisService { } }"),
        QUrl(QStringLiteral("qrc:/mpris-service.qml")));
    QVERIFY2(component.isReady(), qPrintable(component.errorString()));
    QObject *object = component.create();
    QVERIFY2(object, qPrintable(component.errorString()));
    const QScopedPointer<QObject> guard(object);
    auto *service = qobject_cast<NativeMprisService *>(object->property("service").value<QObject *>());
    QVERIFY(service);
    service->setPlaybackStatus(QStringLiteral("Paused"));
    QCOMPARE(service->property("playbackStatus").toString(), QStringLiteral("Paused"));
    QVERIFY(service->metaObject()->indexOfMethod("registerService(QString,QString)") >= 0);
    QVERIFY(service->metaObject()->indexOfMethod("setTrackMetadata(QVariantMap)") >= 0);
    QObject window;
    service->setProperty("window", QVariant::fromValue(static_cast<QObject *>(&window)));
    QCOMPARE(service->property("window").value<QObject *>(), &window);
}

QTEST_MAIN(NativeMprisServiceTest)
#include "tst_native_mpris_service.moc"
