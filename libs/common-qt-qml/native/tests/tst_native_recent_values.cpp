#include "../NativeRecentValues.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest>

class NativeRecentValuesTest : public QObject {
    Q_OBJECT

private slots:
    void rememberTrimsPromotesAndPersistsValues();
    void optionsControlMatchingAndEntryLimit();
    void saveNormalizesValuesAndPublishesChanges();
    void blankValuesAreIgnoredWithoutCreatingAFile();
    void malformedHistoryIsNotOverwritten();

private:
    static QString historyPath(const QTemporaryDir &dir) {
        return dir.filePath(QStringLiteral("recent.json"));
    }
};

void NativeRecentValuesTest::rememberTrimsPromotesAndPersistsValues() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    NativeRecentValues history;
    history.setStorageFilePath(historyPath(dir));
    QVERIFY(history.remember(QStringLiteral(" first ")));
    QVERIFY(history.remember(QStringLiteral("second")));
    QVERIFY(history.remember(QStringLiteral("FIRST")));

    QCOMPARE(history.values(), QStringList({QStringLiteral("FIRST"), QStringLiteral("second")}));
    QCOMPARE(history.load(), history.values());

    NativeRecentValues reloaded;
    reloaded.setStorageFilePath(historyPath(dir));
    QCOMPARE(reloaded.load(), history.values());
}

void NativeRecentValuesTest::optionsControlMatchingAndEntryLimit() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    NativeRecentValues history;
    history.setStorageFilePath(historyPath(dir));
    history.setMaxEntries(2);
    history.setCaseSensitive(true);

    QVERIFY(history.remember(QStringLiteral("/home/user/Repo")));
    QVERIFY(history.remember(QStringLiteral("/home/user/repo")));
    QVERIFY(history.remember(QStringLiteral("/tmp/next")));
    QCOMPARE(history.maxEntries(), 2);
    QCOMPARE(history.values(), QStringList({QStringLiteral("/tmp/next"),
                                            QStringLiteral("/home/user/repo")}));

    history.setMaxEntries(0);
    QCOMPARE(history.maxEntries(), 1);
    QCOMPARE(history.values(), QStringList({QStringLiteral("/tmp/next")}));
}

void NativeRecentValuesTest::saveNormalizesValuesAndPublishesChanges() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    NativeRecentValues history;
    history.setStorageFilePath(historyPath(dir));
    history.setMaxEntries(3);
    QSignalSpy valuesSpy(&history, &NativeRecentValues::valuesChanged);

    QVERIFY(history.save({QStringLiteral(" one "), QStringLiteral(""), QStringLiteral("two"),
                          QStringLiteral("ONE"), QStringLiteral("three")}));
    QCOMPARE(history.values(), QStringList({QStringLiteral("one"), QStringLiteral("two"),
                                            QStringLiteral("three")}));
    QCOMPARE(valuesSpy.count(), 1);

    QVERIFY(history.remember(QStringLiteral("four")));
    QCOMPARE(history.values(), QStringList({QStringLiteral("four"), QStringLiteral("one"),
                                            QStringLiteral("two")}));
    QCOMPARE(valuesSpy.count(), 2);

    QFile file(historyPath(dir));
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    QVERIFY(document.isArray());
    QCOMPARE(document.array(), QJsonArray::fromStringList(history.values()));
}

void NativeRecentValuesTest::blankValuesAreIgnoredWithoutCreatingAFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    NativeRecentValues history;
    const QString path = historyPath(dir);
    history.setStorageFilePath(path);
    QVERIFY(!history.remember(QStringLiteral("  \t ")));
    QVERIFY(history.values().isEmpty());
    QVERIFY(!QFile::exists(path));
}

void NativeRecentValuesTest::malformedHistoryIsNotOverwritten() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString path = historyPath(dir);
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write("{not json"), qint64(9));
    file.close();

    NativeRecentValues history;
    history.setStorageFilePath(path);
    QVERIFY(history.values().isEmpty());
    QVERIFY(!history.remember(QStringLiteral("next")));

    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArray("{not json"));
}

QTEST_MAIN(NativeRecentValuesTest)
#include "tst_native_recent_values.moc"
