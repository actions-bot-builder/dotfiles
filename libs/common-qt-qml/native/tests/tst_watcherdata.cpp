#include "../WatcherData.h"

#include <QFile>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QSaveFile>
#include <QTemporaryDir>
#include <QtTest>

namespace {
QByteArray envelope(const QJsonObject &data, const QString &status = QStringLiteral("ok"),
                    const QString &error = QString()) {
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    QJsonObject object{
        {QStringLiteral("schema_version"), 1},
        {QStringLiteral("generation"), 4},
        {QStringLiteral("updated_at_ms"), now},
        {QStringLiteral("last_success_at_ms"), now},
        {QStringLiteral("status"), status},
        {QStringLiteral("error"), error.isEmpty() ? QJsonValue(QJsonValue::Null) : QJsonValue(error)},
        {QStringLiteral("data"), data},
    };
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

bool writeAtomically(const QString &path, const QByteArray &bytes) {
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size()
        && file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) && file.commit();
}
} // namespace

class WatcherDataTest final : public QObject {
    Q_OBJECT

private slots:
    void ignoresUnsolicitedRequestCompletions() {
        WatcherData source;
        int completions = 0;
        connect(&source, &WatcherData::requestCompleted, this,
                [&completions](const QString &, bool, const QString &) { ++completions; });

        for (int i = 0; i < 1000; ++i) {
            QVERIFY(QMetaObject::invokeMethod(
                &source, "onRequestCompleted", Qt::DirectConnection,
                Q_ARG(QString, QStringLiteral("unsolicited-%1").arg(i)),
                Q_ARG(bool, true), Q_ARG(QString, QString())));
        }

        QCOMPARE(completions, 0);
    }

    void loadsValidExport() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QVERIFY(writeAtomically(directory.filePath(QStringLiteral("status.json")),
                                envelope(QJsonObject{{QStringLiteral("pid"), 1}})));
        QVERIFY(writeAtomically(directory.filePath(QStringLiteral("diskusage.json")),
                                envelope(QJsonObject{{QStringLiteral("disks"), QJsonArray{}}})));

        WatcherData source;
        source.setRuntimeDirectory(directory.path());
        source.setSource(QStringLiteral("diskusage"));

        QVERIFY(source.loaded());
        QVERIFY(source.available());
        QVERIFY(!source.stale());
        QCOMPARE(source.generation(), qulonglong(4));
        QVERIFY(source.data().value(QStringLiteral("disks")).toList().isEmpty());
        QVERIFY(source.error().isEmpty());
    }

    void malformedReplacementRetainsLastValidPayload() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QVERIFY(writeAtomically(directory.filePath(QStringLiteral("status.json")), envelope({})));
        const QString path = directory.filePath(QStringLiteral("psssnapshot.json"));
        QVERIFY(writeAtomically(path, envelope(QJsonObject{{QStringLiteral("rows"), QJsonArray{}}})));

        WatcherData source;
        source.setRuntimeDirectory(directory.path());
        source.setSource(QStringLiteral("psssnapshot"));
        QVERIFY(source.loaded());
        const QVariantMap before = source.data();

        QVERIFY(writeAtomically(path, QByteArray("{ malformed")));
        QVERIFY(QMetaObject::invokeMethod(&source, "reload", Qt::DirectConnection));
        QCOMPARE(source.data(), before);
        QVERIFY(source.error().contains(QStringLiteral("Invalid watcher JSON")));
    }

    void rejectsUnsupportedSchemaWithoutReplacingData() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QVERIFY(writeAtomically(directory.filePath(QStringLiteral("status.json")), envelope({})));
        const QString path = directory.filePath(QStringLiteral("devices-alerts.json"));
        QVERIFY(writeAtomically(path, envelope(QJsonObject{{QStringLiteral("alerts"), QJsonArray{}}})));

        WatcherData source;
        source.setRuntimeDirectory(directory.path());
        source.setSource(QStringLiteral("devices-alerts"));
        const QVariantMap before = source.data();

        QJsonObject unsupported{
            {QStringLiteral("schema_version"), 9},
            {QStringLiteral("generation"), 5},
            {QStringLiteral("updated_at_ms"), QDateTime::currentMSecsSinceEpoch()},
            {QStringLiteral("data"), QJsonObject{{QStringLiteral("alerts"), QJsonArray{}}}},
        };
        QVERIFY(writeAtomically(path, QJsonDocument(unsupported).toJson(QJsonDocument::Compact)));
        QVERIFY(QMetaObject::invokeMethod(&source, "reload", Qt::DirectConnection));
        QCOMPARE(source.data(), before);
        QVERIFY(source.error().contains(QStringLiteral("Unsupported watcher data schema")));
    }

    void rejectsWorldReadableExports() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QVERIFY(writeAtomically(directory.filePath(QStringLiteral("status.json")), envelope({})));
        const QString path = directory.filePath(QStringLiteral("devices-alerts.json"));
        QVERIFY(writeAtomically(path, envelope(QJsonObject{{QStringLiteral("alerts"), QJsonArray{}}})));
        QVERIFY(QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ReadOther));

        WatcherData source;
        source.setRuntimeDirectory(directory.path());
        source.setSource(QStringLiteral("devices-alerts"));

        QVERIFY(!source.loaded());
        QVERIFY(source.error().contains(QStringLiteral("invalid permissions")));
    }

    void rejectsWorldReadableExportDirectories() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QVERIFY(QFile::setPermissions(directory.path(), QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                                                  | QFileDevice::ExeOwner | QFileDevice::ReadOther));
        QVERIFY(writeAtomically(directory.filePath(QStringLiteral("status.json")), envelope({})));
        QVERIFY(writeAtomically(directory.filePath(QStringLiteral("psssnapshot.json")), envelope({})));

        WatcherData source;
        source.setRuntimeDirectory(directory.path());
        source.setSource(QStringLiteral("psssnapshot"));

        QVERIFY(!source.loaded());
        QVERIFY(source.error().contains(QStringLiteral("invalid permissions")));
    }

    void rejectsUnknownEnvelopeStatuses() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QVERIFY(writeAtomically(directory.filePath(QStringLiteral("status.json")), envelope({})));
        QVERIFY(writeAtomically(directory.filePath(QStringLiteral("psssnapshot.json")),
                                envelope(QJsonObject{{QStringLiteral("rows"), QJsonArray{}}},
                                         QStringLiteral("stopped"))));

        WatcherData source;
        source.setRuntimeDirectory(directory.path());
        source.setSource(QStringLiteral("psssnapshot"));

        QVERIFY(!source.loaded());
        QVERIFY(source.error().contains(QStringLiteral("unsupported status")));
    }

    void initializingExportDoesNotCountAsLoadedData() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QVERIFY(writeAtomically(directory.filePath(QStringLiteral("status.json")), envelope({})));
        const QString path = directory.filePath(QStringLiteral("psssnapshot.json"));
        QVERIFY(writeAtomically(path, envelope(QJsonObject{{QStringLiteral("rows"), QJsonArray{}}},
                                               QStringLiteral("initializing"))));

        WatcherData source;
        source.setRuntimeDirectory(directory.path());
        source.setSource(QStringLiteral("psssnapshot"));
        QVERIFY(!source.loaded());

        QVERIFY(writeAtomically(path, envelope(QJsonObject{
            {QStringLiteral("rows"), QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("kitty")}}}},
        })));
        QVERIFY(QMetaObject::invokeMethod(&source, "reload", Qt::DirectConnection));
        QVERIFY(source.loaded());
        QCOMPARE(source.data().value(QStringLiteral("rows")).toList().size(), 1);
    }

    void resetsFreshnessWhenStatusHeartbeatDisappears() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QVERIFY(writeAtomically(directory.filePath(QStringLiteral("status.json")), envelope({})));
        QVERIFY(writeAtomically(directory.filePath(QStringLiteral("diskusage.json")),
                                envelope(QJsonObject{{QStringLiteral("disks"), QJsonArray{}}})));

        WatcherData source;
        source.setRuntimeDirectory(directory.path());
        source.setSource(QStringLiteral("diskusage"));
        QVERIFY(source.available());
        QVERIFY(!source.stale());

        QVERIFY(QFile::remove(directory.filePath(QStringLiteral("status.json"))));
        QVERIFY(QMetaObject::invokeMethod(&source, "reload", Qt::DirectConnection));
        QVERIFY(!source.available());
        QVERIFY(source.stale());
        QVERIFY(!source.error().isEmpty());
    }

    void standaloneCacheExportLoadsFromSharedCacheDirectory() {
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QVERIFY(QFile::setPermissions(directory.path(), QFileDevice::ReadOwner | QFileDevice::WriteOwner
                                                                    | QFileDevice::ExeOwner | QFileDevice::ReadGroup
                                                                    | QFileDevice::ExeGroup | QFileDevice::ReadOther
                                                                    | QFileDevice::ExeOther));
        QVERIFY(writeAtomically(directory.filePath(QStringLiteral("disk-churn.json")),
                                envelope(QJsonObject{{QStringLiteral("entries"), QJsonArray{}}})));

        WatcherData source;
        source.setRequiresHeartbeat(false);
        source.setAllowSharedDirectory(true);
        source.setRuntimeDirectory(directory.path());
        source.setSource(QStringLiteral("disk-churn"));

        QVERIFY(source.loaded());
        QVERIFY(source.available());
        QVERIFY(!source.stale());
        QVERIFY(source.error().isEmpty());
        QVERIFY(source.data().value(QStringLiteral("entries")).toList().isEmpty());
    }

    void runtimeDirectoryChangeDropsPreviousSnapshot() {
        QTemporaryDir first;
        QTemporaryDir second;
        QVERIFY(first.isValid());
        QVERIFY(second.isValid());
        QVERIFY(writeAtomically(first.filePath(QStringLiteral("status.json")), envelope({})));
        const QJsonObject firstData{
            {QStringLiteral("disks"), QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("first")}}}},
        };
        QVERIFY(writeAtomically(first.filePath(QStringLiteral("diskusage.json")), envelope(firstData)));
        QVERIFY(writeAtomically(second.filePath(QStringLiteral("status.json")), envelope({})));
        const QJsonObject secondData{
            {QStringLiteral("disks"), QJsonArray{QJsonObject{{QStringLiteral("id"), QStringLiteral("second")}}}},
        };
        QVERIFY(writeAtomically(second.filePath(QStringLiteral("diskusage.json")), envelope(secondData)));

        WatcherData source;
        source.setRuntimeDirectory(first.path());
        source.setSource(QStringLiteral("diskusage"));
        QVERIFY(source.loaded());
        QCOMPARE(source.data().value(QStringLiteral("disks")).toList().first().toMap()
                     .value(QStringLiteral("id")).toString(), QStringLiteral("first"));

        source.setRuntimeDirectory(second.path());
        QVERIFY(source.loaded());
        QCOMPARE(source.data().value(QStringLiteral("disks")).toList().first().toMap()
                     .value(QStringLiteral("id")).toString(), QStringLiteral("second"));

        source.setRuntimeDirectory(second.filePath(QStringLiteral("missing")));
        QVERIFY(!source.loaded());
        QVERIFY(source.data().isEmpty());
        QVERIFY(!source.error().isEmpty());
    }

    void qmlConsumerReceivesJsonArraysForEveryPlasmoidExport() {
        struct Fixture {
            QString source;
            QJsonObject data;
            QStringList arrayFields;
        };

        const QList<Fixture> fixtures{
            {QStringLiteral("diskusage"),
             QJsonObject{{QStringLiteral("disks"), QJsonArray{}},
                         {QStringLiteral("issues"), QJsonArray{}}},
             {QStringLiteral("disks"), QStringLiteral("issues")}},
            {QStringLiteral("psssnapshot"),
             QJsonObject{{QStringLiteral("rows"), QJsonArray{QJsonObject{
                              {QStringLiteral("name"), QStringLiteral("test")},
                              {QStringLiteral("path"), QStringLiteral("/usr/bin/test")},
                              {QStringLiteral("pss"), 128},
                              {QStringLiteral("uss"), 64},
                          }}},
                         {QStringLiteral("skipped"), 0}},
             {QStringLiteral("rows")}},
            {QStringLiteral("mytoolbox"),
             QJsonObject{{QStringLiteral("remote_errors"), QJsonArray{}},
                         {QStringLiteral("blocked"), QJsonArray{}},
                         {QStringLiteral("l4d2"), QJsonArray{}},
                         {QStringLiteral("failed_services"), QJsonArray{}}},
             {QStringLiteral("remote_errors"), QStringLiteral("blocked"),
              QStringLiteral("l4d2"), QStringLiteral("failed_services")}},
            {QStringLiteral("devices-alerts"),
             QJsonObject{{QStringLiteral("alerts"), QJsonArray{}},
                         {QStringLiteral("batteries"), QJsonArray{}}},
             {QStringLiteral("alerts"), QStringLiteral("batteries")}},
        };

        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        QVERIFY(writeAtomically(directory.filePath(QStringLiteral("status.json")), envelope({})));

        QQmlEngine engine;
        engine.addImportPath(QStringLiteral(COMMON_UI_QML_IMPORT_PATH));
        engine.addImportPath(QStringLiteral(WATCHERS_NATIVE_QML_IMPORT_PATH));

        for (const Fixture &fixture : fixtures) {
            QVERIFY(writeAtomically(directory.filePath(fixture.source + QStringLiteral(".json")),
                                    envelope(fixture.data)));
            QStringList checks;
            for (const QString &field : fixture.arrayFields) {
                checks.append(QStringLiteral("Array.isArray(data.%1)").arg(field));
            }
            const QString qml = QStringLiteral(
                "import CommonUi\n"
                "WatcherDataSource {\n"
                "    runtimeDirectory: \"%1\"\n"
                "    readonly property bool arraysAreJavaScriptArrays: %2\n"
                "}\n")
                                    .arg(directory.path(), checks.join(QStringLiteral(" && ")));

            QQmlComponent component(&engine);
            component.setData(qml.toUtf8(), QUrl::fromLocalFile(directory.filePath(QStringLiteral("test.qml"))));
            QObject *consumer = component.create();
            QVERIFY2(consumer, qPrintable(component.errorString()));
            consumer->setProperty("source", fixture.source);
            QVERIFY2(consumer->property("loaded").toBool(), qPrintable(fixture.source));
            QVERIFY2(consumer->property("arraysAreJavaScriptArrays").toBool(), qPrintable(fixture.source));
            delete consumer;
        }
    }
};

QTEST_MAIN(WatcherDataTest)
#include "tst_watcherdata.moc"
