#include "../NativeJsonStore.h"

#include <common-qt/json_store.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

#include <climits>

class NativeJsonStoreTest : public QObject {
    Q_OBJECT

private slots:
    void reportsMissingMalformedAndNonObjectDocuments();
    void writesObjectsAtomicallyAndCreatesParentDirectories();
    void refusesToReplaceInvalidDocuments();
    void configLoadOverlaysDefaultsAndKeepsBaseline();
    void configSavePatchesOnlyChangedFieldsAndPreservesConcurrentEdits();
    void configSaveRejectsNewerAndCorruptRevisions();
    void revisionZeroOptsOutOfRevisionGuard();
    void arrayReadAndWriteRoundTrip();

private:
    static bool writeBytes(const QString &path, const QByteArray &bytes) {
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly)) {
            return false;
        }
        return file.write(bytes) == bytes.size();
    }

    static QJsonObject readJsonObject(const QString &path) {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            return {};
        }
        const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
        return document.isObject() ? document.object() : QJsonObject{};
    }
};

void NativeJsonStoreTest::reportsMissingMalformedAndNonObjectDocuments() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    NativeJsonStore store;

    const QString missingPath = dir.filePath(QStringLiteral("missing.json"));
    const QVariantMap missing = store.readObjectResult(missingPath);
    QVERIFY(!missing.value(QStringLiteral("ok")).toBool());
    QVERIFY(!missing.value(QStringLiteral("error")).toString().isEmpty());
    QVERIFY(missing.value(QStringLiteral("value")).toMap().isEmpty());
    QVERIFY(store.readObject(missingPath).isEmpty());

    const QString malformedPath = dir.filePath(QStringLiteral("malformed.json"));
    QVERIFY(writeBytes(malformedPath, QByteArray("{not json")));
    const QVariantMap malformed = store.readObjectResult(malformedPath);
    QVERIFY(!malformed.value(QStringLiteral("ok")).toBool());
    QVERIFY(malformed.value(QStringLiteral("error")).toString().contains(
        QStringLiteral("Invalid JSON")));
    QVERIFY(store.readObject(malformedPath).isEmpty());

    const QString arrayPath = dir.filePath(QStringLiteral("array-root.json"));
    QVERIFY(writeBytes(arrayPath, QByteArray("[1, 2]")));
    const QVariantMap wrongRoot = store.readObjectResult(arrayPath);
    QVERIFY(!wrongRoot.value(QStringLiteral("ok")).toBool());
    QVERIFY(wrongRoot.value(QStringLiteral("error")).toString().contains(
        QStringLiteral("Expected a JSON object")));
}

void NativeJsonStoreTest::writesObjectsAtomicallyAndCreatesParentDirectories() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    NativeJsonStore store;
    const QString path = dir.filePath(QStringLiteral("nested/config/state.json"));

    const QVariantMap first{{QStringLiteral("name"), QStringLiteral("first")},
                            {QStringLiteral("enabled"), true}};
    const QVariantMap firstResult = store.writeObjectResult(path, first);
    QVERIFY2(firstResult.value(QStringLiteral("ok")).toBool(),
             qPrintable(firstResult.value(QStringLiteral("error")).toString()));
    QVERIFY(QFileInfo::exists(path));
    QCOMPARE(store.readObject(path), first);

    const QVariantMap second{{QStringLiteral("name"), QStringLiteral("second")},
                             {QStringLiteral("count"), 17}};
    const QVariantMap secondResult = store.writeObjectResult(path, second);
    QVERIFY2(secondResult.value(QStringLiteral("ok")).toBool(),
             qPrintable(secondResult.value(QStringLiteral("error")).toString()));
    QCOMPARE(readJsonObject(path), QJsonObject::fromVariantMap(second));

    // QSaveFile removes its temporary file after commit. JsonStore retains the
    // stable advisory lock inode beside the fully committed document.
    const QDir outputDirectory(QFileInfo(path).absolutePath());
    const QStringList files = outputDirectory.entryList(QDir::Files | QDir::Hidden |
                                                            QDir::NoDotAndDotDot,
                                                        QDir::Name);
    QStringList committedFiles = files;
    committedFiles.removeAll(QStringLiteral("state.json.lock"));
    QCOMPARE(committedFiles, QStringList({QStringLiteral("state.json")}));
}

void NativeJsonStoreTest::refusesToReplaceInvalidDocuments() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    NativeJsonStore store;

    const QString invalidPath = dir.filePath(QStringLiteral("invalid.json"));
    const QByteArray invalidBytes("{unfinished");
    QVERIFY(writeBytes(invalidPath, invalidBytes));
    const QVariantMap update = store.updateObjectResult(
        invalidPath, {{QStringLiteral("newKey"), QStringLiteral("value")}});
    QVERIFY(!update.value(QStringLiteral("ok")).toBool());
    QCOMPARE(update.value(QStringLiteral("error")).toString().contains(
                 QStringLiteral("Invalid JSON")),
             true);
    QFile invalidFile(invalidPath);
    QVERIFY(invalidFile.open(QIODevice::ReadOnly));
    QCOMPARE(invalidFile.readAll(), invalidBytes);

    const QString blocker = dir.filePath(QStringLiteral("not-a-directory"));
    const QByteArray blockerBytes("keep this file");
    QVERIFY(writeBytes(blocker, blockerBytes));
    const QString impossibleTarget = blocker + QStringLiteral("/state.json");
    const QVariantMap failed = store.writeObjectResult(
        impossibleTarget, {{QStringLiteral("value"), 1}});
    QVERIFY(!failed.value(QStringLiteral("ok")).toBool());
    QVERIFY(!failed.value(QStringLiteral("error")).toString().isEmpty());
    QFile blockerFile(blocker);
    QVERIFY(blockerFile.open(QIODevice::ReadOnly));
    QCOMPARE(blockerFile.readAll(), blockerBytes);
}

void NativeJsonStoreTest::configLoadOverlaysDefaultsAndKeepsBaseline() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    NativeJsonStore store;
    const QString path = dir.filePath(QStringLiteral("settings.json"));
    const QVariantMap defaults{{QStringLiteral("name"), QStringLiteral("default")},
                               {QStringLiteral("enabled"), false},
                               {QStringLiteral("newField"), QStringLiteral("added later")}};

    const QVariantMap missing = store.loadConfig(path, defaults);
    QVERIFY(!missing.value(QStringLiteral("ok")).toBool());
    QVERIFY(!missing.value(QStringLiteral("error")).toString().isEmpty());
    QVERIFY(!missing.value(QStringLiteral("exists")).toBool());
    QCOMPARE(missing.value(QStringLiteral("value")).toMap(), defaults);
    QVERIFY(missing.value(QStringLiteral("baseline")).toMap().isEmpty());

    QVERIFY(writeBytes(path, QJsonDocument(QJsonObject{
                               {QStringLiteral("name"), QStringLiteral("stored")},
                               {QStringLiteral("other"), 42},
                               {QStringLiteral("data_revision"), 3}})
                               .toJson(QJsonDocument::Compact)));
    const QVariantMap loaded = store.loadConfig(path, defaults);
    QVERIFY(loaded.value(QStringLiteral("ok")).toBool());
    QVERIFY(loaded.value(QStringLiteral("exists")).toBool());
    QCOMPARE(loaded.value(QStringLiteral("storedRevision")).toInt(), 3);
    const QVariantMap expected{{QStringLiteral("name"), QStringLiteral("stored")},
                               {QStringLiteral("enabled"), false},
                               {QStringLiteral("newField"), QStringLiteral("added later")},
                               {QStringLiteral("other"), 42},
                               {QStringLiteral("data_revision"), 3}};
    QCOMPARE(loaded.value(QStringLiteral("value")).toMap(), expected);
    QCOMPARE(loaded.value(QStringLiteral("baseline")).toMap(), expected);
}

void NativeJsonStoreTest::configSavePatchesOnlyChangedFieldsAndPreservesConcurrentEdits() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    NativeJsonStore store;
    const QString path = dir.filePath(QStringLiteral("shared.json"));

    const QVariantMap original{{QStringLiteral("name"), QStringLiteral("old")},
                               {QStringLiteral("theme"), QStringLiteral("dark")}};
    const QVariantMap seeded = store.saveConfig(path, original, {}, 2);
    QVERIFY2(seeded.value(QStringLiteral("ok")).toBool(),
             qPrintable(seeded.value(QStringLiteral("error")).toString()));
    QCOMPARE(seeded.value(QStringLiteral("patch")).toMap(), original);

    // Another writer updates a field the QML editor did not change, as well as
    // an unknown key. The save must merge only the changed mapped field.
    QVERIFY(CommonUi::JsonStore::update(path, [](QJsonObject &root) {
        root.insert(QStringLiteral("theme"), QStringLiteral("light"));
        root.insert(QStringLiteral("unmapped"), QStringLiteral("keep"));
    }));
    const QVariantMap current{{QStringLiteral("name"), QStringLiteral("new")},
                              {QStringLiteral("theme"), QStringLiteral("dark")}};
    const QVariantMap saved = store.saveConfig(path, current, original, 2);
    QVERIFY2(saved.value(QStringLiteral("ok")).toBool(),
             qPrintable(saved.value(QStringLiteral("error")).toString()));
    const QVariantMap expectedPatch{{QStringLiteral("name"), QStringLiteral("new")}};
    QCOMPARE(saved.value(QStringLiteral("patch")).toMap(), expectedPatch);

    const QJsonObject persisted = readJsonObject(path);
    QCOMPARE(persisted.value(QStringLiteral("name")).toString(), QStringLiteral("new"));
    QCOMPARE(persisted.value(QStringLiteral("theme")).toString(), QStringLiteral("light"));
    QCOMPARE(persisted.value(QStringLiteral("unmapped")).toString(), QStringLiteral("keep"));
    QCOMPARE(persisted.value(QStringLiteral("data_revision")).toInt(), 2);
}

void NativeJsonStoreTest::configSaveRejectsNewerAndCorruptRevisions() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    NativeJsonStore store;
    QSignalSpy conflictSpy(&store, &NativeJsonStore::revisionConflict);

    const QString newerPath = dir.filePath(QStringLiteral("newer.json"));
    const QJsonObject newer{{QStringLiteral("name"), QStringLiteral("newer")},
                            {QStringLiteral("data_revision"), 5}};
    QVERIFY(writeBytes(newerPath, QJsonDocument(newer).toJson(QJsonDocument::Compact)));
    const QVariantMap rejected = store.saveConfig(
        newerPath, {{QStringLiteral("name"), QStringLiteral("mine")}},
        {{QStringLiteral("name"), QStringLiteral("old")}}, 4);
    QVERIFY(!rejected.value(QStringLiteral("ok")).toBool());
    QVERIFY(rejected.value(QStringLiteral("conflict")).toBool());
    QCOMPARE(rejected.value(QStringLiteral("storedRevision")).toInt(), 5);
    QCOMPARE(readJsonObject(newerPath), newer);
    QCOMPARE(conflictSpy.count(), 1);

    const QString corruptPath = dir.filePath(QStringLiteral("corrupt-revision.json"));
    const QJsonObject corrupt{{QStringLiteral("name"), QStringLiteral("preserve")},
                              {QStringLiteral("data_revision"), QStringLiteral("bad")}};
    QVERIFY(writeBytes(corruptPath, QJsonDocument(corrupt).toJson(QJsonDocument::Compact)));
    const QVariantMap corruptRejected = store.saveConfig(
        corruptPath, {{QStringLiteral("name"), QStringLiteral("mine")}},
        {{QStringLiteral("name"), QStringLiteral("preserve")}}, 4);
    QVERIFY(!corruptRejected.value(QStringLiteral("ok")).toBool());
    QVERIFY(corruptRejected.value(QStringLiteral("conflict")).toBool());
    QCOMPARE(corruptRejected.value(QStringLiteral("storedRevision")).toInt(), INT_MAX);
    QCOMPARE(readJsonObject(corruptPath), corrupt);
    QCOMPARE(conflictSpy.count(), 2);
}

void NativeJsonStoreTest::revisionZeroOptsOutOfRevisionGuard() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    NativeJsonStore store;
    const QString path = dir.filePath(QStringLiteral("future.json"));
    const QJsonObject initial{{QStringLiteral("name"), QStringLiteral("old")},
                              {QStringLiteral("data_revision"), 9}};
    QVERIFY(writeBytes(path, QJsonDocument(initial).toJson(QJsonDocument::Compact)));

    const QVariantMap saved = store.saveConfig(
        path, {{QStringLiteral("name"), QStringLiteral("revisionless")}},
        {{QStringLiteral("name"), QStringLiteral("old")}}, 0);
    QVERIFY(saved.value(QStringLiteral("ok")).toBool());
    QVERIFY(!saved.value(QStringLiteral("conflict")).toBool());
    const QJsonObject persisted = readJsonObject(path);
    QCOMPARE(persisted.value(QStringLiteral("name")).toString(),
             QStringLiteral("revisionless"));
    QCOMPARE(persisted.value(QStringLiteral("data_revision")).toInt(), 9);
}

void NativeJsonStoreTest::arrayReadAndWriteRoundTrip() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    NativeJsonStore store;
    const QString path = dir.filePath(QStringLiteral("arrays/state.json"));
    const QVariantList expected{QStringLiteral("one"), 2, true};

    const QVariantMap written = store.writeArrayResult(path, expected);
    QVERIFY2(written.value(QStringLiteral("ok")).toBool(),
             qPrintable(written.value(QStringLiteral("error")).toString()));
    QCOMPARE(store.readArray(path), expected);
    const QVariantMap read = store.readArrayResult(path);
    QVERIFY(read.value(QStringLiteral("ok")).toBool());
    QCOMPARE(read.value(QStringLiteral("value")).toList(), expected);
}

QTEST_GUILESS_MAIN(NativeJsonStoreTest)
#include "tst_native_json_store.moc"
