#include "../NativeFileUtilities.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

namespace {

bool writeFile(const QString &path, const QByteArray &contents) {
    QFile file(path);
    return file.open(QIODevice::WriteOnly | QIODevice::Truncate) &&
           file.write(contents) == contents.size();
}

} // namespace

class NativeFileUtilitiesTest : public QObject {
    Q_OBJECT

private slots:
    void countTextLinesReturnsCountsAndRejectsOversizeAndBinary();
    void directoryTotalsSkipHiddenAndBuildDirectories();
    void backupAtomicallyCopiesAndRetainsNewestFiles();
    void backupRejectsMissingEmptyAndInvalidDestination();
    void fileLockIsExclusiveUntilReleased();
    void fileLockReleasesWhenBridgeIsDestroyed();
};

void NativeFileUtilitiesTest::countTextLinesReturnsCountsAndRejectsOversizeAndBinary() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    NativeFileUtilities utilities;

    const QString textPath = directory.filePath(QStringLiteral("notes.txt"));
    QVERIFY(writeFile(textPath, QByteArrayLiteral("one\ntwo\nthree")));
    const QVariantMap count = utilities.countTextLines(textPath);
    QVERIFY(count.value(QStringLiteral("ok")).toBool());
    QCOMPARE(count.value(QStringLiteral("lineCount")).toULongLong(), qulonglong(2));

    const QVariantMap tooLarge = utilities.countTextLines(textPath, 4);
    QVERIFY(!tooLarge.value(QStringLiteral("ok")).toBool());
    QVERIFY(!tooLarge.value(QStringLiteral("error")).toString().isEmpty());

    const QString binaryPath = directory.filePath(QStringLiteral("binary.dat"));
    const QByteArray binary("before\0after", 12);
    QVERIFY(writeFile(binaryPath, binary));
    QVERIFY(!utilities.countTextLines(binaryPath).value(QStringLiteral("ok")).toBool());

    const QUrl textUrl = QUrl::fromLocalFile(textPath);
    QVERIFY(utilities.countTextLines(textUrl.toString()).value(QStringLiteral("ok")).toBool());
    QVERIFY(!utilities.countTextLines(directory.filePath(QStringLiteral("missing.txt")))
                 .value(QStringLiteral("ok")).toBool());
}

void NativeFileUtilitiesTest::directoryTotalsSkipHiddenAndBuildDirectories() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QDir root(directory.path());
    QVERIFY(root.mkpath(QStringLiteral("source")));
    QVERIFY(root.mkpath(QStringLiteral("build")));
    QVERIFY(root.mkpath(QStringLiteral("target")));
    QVERIFY(root.mkpath(QStringLiteral(".hidden")));
    QVERIFY(writeFile(root.filePath(QStringLiteral("root.txt")), QByteArrayLiteral("1\n")));
    QVERIFY(writeFile(root.filePath(QStringLiteral("source/child.txt")), QByteArrayLiteral("abc")));
    QVERIFY(writeFile(root.filePath(QStringLiteral("build/ignored.txt")),
                      QByteArrayLiteral("ignored\n")));
    QVERIFY(writeFile(root.filePath(QStringLiteral("target/ignored.txt")),
                      QByteArrayLiteral("ignored\n")));
    QVERIFY(writeFile(root.filePath(QStringLiteral(".hidden/ignored.txt")),
                      QByteArrayLiteral("ignored\n")));

    NativeFileUtilities utilities;
    const QVariantMap totals = utilities.directoryTotals(directory.path());
    QVERIFY(totals.value(QStringLiteral("ok")).toBool());
    QCOMPARE(totals.value(QStringLiteral("totalBytes")).toULongLong(), qulonglong(5));
    QCOMPARE(totals.value(QStringLiteral("totalLines")).toULongLong(), qulonglong(1));

    const QVariantMap zeroDirectories = utilities.directoryTotals(directory.path(), 0);
    QVERIFY(zeroDirectories.value(QStringLiteral("ok")).toBool());
    QCOMPARE(zeroDirectories.value(QStringLiteral("totalBytes")).toULongLong(), qulonglong(0));
    QCOMPARE(zeroDirectories.value(QStringLiteral("totalLines")).toULongLong(), qulonglong(0));
    QVERIFY(!utilities.directoryTotals(directory.path(), -1)
                 .value(QStringLiteral("ok")).toBool());
    QVERIFY(!utilities.directoryTotals(root.filePath(QStringLiteral("missing")))
                 .value(QStringLiteral("ok")).toBool());
}

void NativeFileUtilitiesTest::backupAtomicallyCopiesAndRetainsNewestFiles() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString sourcePath = directory.filePath(QStringLiteral("state.json"));
    const QByteArray contents(200000, 'x');
    QVERIFY(writeFile(sourcePath, contents));
    const QString backupDirectory = directory.filePath(QStringLiteral("backups"));

    NativeFileUtilities utilities;
    for (int i = 0; i < 4; ++i) {
        QVERIFY(utilities.backupFile(sourcePath, QStringLiteral("test"), 2, backupDirectory));
        const QString savedPath = utilities.lastBackupPath();
        const QStringList siblings = QDir(backupDirectory).entryList(
            {QStringLiteral("state.json.*")}, QDir::Files, QDir::Name);
        const QString failure = QStringLiteral(
            "iteration %1: committed backup %2 is missing; siblings: [%3]")
                                    .arg(i)
                                    .arg(savedPath, siblings.join(QStringLiteral(", ")));
        QVERIFY2(QFileInfo::exists(savedPath), qPrintable(failure));
        QFile saved(savedPath);
        QVERIFY(saved.open(QIODevice::ReadOnly));
        QCOMPARE(saved.readAll(), contents);
    }

    const QStringList copies = QDir(backupDirectory).entryList(
        {QStringLiteral("state.json.*")}, QDir::Files, QDir::Name);
    QCOMPARE(copies.size(), 2);
    QVERIFY(utilities.lastError().isEmpty());

    QVERIFY(utilities.backupFile(sourcePath, QStringLiteral("test"), 0, backupDirectory));
    QCOMPARE(QDir(backupDirectory).entryList(
                 {QStringLiteral("state.json.*")}, QDir::Files, QDir::Name).size(), 1);

    QVERIFY(utilities.backupFile(sourcePath, QStringLiteral("test"), 10,
                                 QUrl::fromLocalFile(backupDirectory).toString()));
    QCOMPARE(QDir(backupDirectory).entryList(
                 {QStringLiteral("state.json.*")}, QDir::Files, QDir::Name).size(), 2);
}

void NativeFileUtilitiesTest::backupRejectsMissingEmptyAndInvalidDestination() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    NativeFileUtilities utilities;

    QVERIFY(!utilities.backupFile(directory.filePath(QStringLiteral("missing.txt")),
                                  QStringLiteral("test"), 3, directory.path()));
    QVERIFY(!utilities.lastError().isEmpty());

    const QString emptyPath = directory.filePath(QStringLiteral("empty.txt"));
    QVERIFY(writeFile(emptyPath, QByteArray()));
    QVERIFY(!utilities.backupFile(emptyPath, QStringLiteral("test"), 3, directory.path()));

    const QString sourcePath = directory.filePath(QStringLiteral("source.txt"));
    QVERIFY(writeFile(sourcePath, QByteArrayLiteral("value")));
    const QString invalidDirectory = directory.filePath(QStringLiteral("not-a-directory"));
    QVERIFY(writeFile(invalidDirectory, QByteArrayLiteral("file")));
    QVERIFY(!utilities.backupFile(sourcePath, QStringLiteral("test"), 3, invalidDirectory));
    QVERIFY(utilities.lastBackupPath().isEmpty());
}

void NativeFileUtilitiesTest::fileLockIsExclusiveUntilReleased() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString lockPath = directory.filePath(QStringLiteral("nested/state.lock"));

    NativeFileUtilities first;
    NativeFileUtilities second;
    QSignalSpy firstChanged(&first, &NativeFileUtilities::lockChanged);
    QVERIFY(firstChanged.isValid());

    NativeFileUtilities invalid;
    QVERIFY(!invalid.acquireLock(QString()));
    QVERIFY(!invalid.lockHeld());

    QVERIFY(first.acquireLock(lockPath));
    QVERIFY(first.lockHeld());
    QCOMPARE(first.lockedPath(), lockPath);
    QVERIFY(!first.acquireLock(QString()));
    QVERIFY(first.lockHeld());
    QVERIFY(!second.acquireLock(lockPath));
    QVERIFY(!second.lockHeld());
    QVERIFY(!second.lastError().isEmpty());

    first.releaseLock();
    QVERIFY(!first.lockHeld());
    QVERIFY(first.lockedPath().isEmpty());
    QVERIFY(second.acquireLock(lockPath));
    QCOMPARE(firstChanged.count(), 2);
    QVERIFY(second.lockHeld());
}

void NativeFileUtilitiesTest::fileLockReleasesWhenBridgeIsDestroyed() {
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString lockPath = directory.filePath(QStringLiteral("moved/guard.lock"));

    {
        NativeFileUtilities owner;
        QVERIFY(owner.acquireLock(lockPath));
    }

    NativeFileUtilities nextOwner;
    QVERIFY(nextOwner.acquireLock(lockPath));
}

QTEST_GUILESS_MAIN(NativeFileUtilitiesTest)
#include "tst_native_file_utilities.moc"
