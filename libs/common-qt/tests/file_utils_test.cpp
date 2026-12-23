#include <common-qt/file_backup.h>
#include <common-qt/file_lock.h>
#include <common-qt/file_mtime_guard.h>
#include <common-qt/file_scan.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>
#include <utility>

namespace {

bool writeFile(const QString &path, const QByteArray &contents) {
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    return false;
  }
  return file.write(contents) == contents.size();
}

QDateTime fixedMtime() {
  // A whole second: utimes() keeps microseconds, but the filesystems a test
  // runs on may round finer values, and this test compares the whole value.
  return QDateTime::fromSecsSinceEpoch(1577836800);
}

} // namespace

class FileUtilsTest : public QObject {
  Q_OBJECT

private slots:
  void backupSkipsMissingAndEmptyFiles();
  void backupCopiesAndRetainsNewest();
  void defaultBackupDirectoryFollowsTheApp();
  void fileLockIsExclusiveUntilReleased();
  void fileLockRejectsAnEmptyPath();
  void movedFileLockKeepsTheLockAlive();
  void mtimeGuardRestoresModificationTime();
  void mtimeGuardDismissKeepsTheNewTime();
  void movedMtimeGuardRestoresTheOriginalTime();
  void countTextLinesCountsNewlines();
  void countTextLinesRejectsBinaryAndOversizedFiles();
  void directoryTotalsSkipsBuildAndDotEntries();
};

void FileUtilsTest::backupSkipsMissingAndEmptyFiles() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());

  QVERIFY(!CommonUi::FileBackup::backup(dir.filePath(QStringLiteral("missing.txt")),
                                        QStringLiteral("test"), 3, dir.path()));

  const QString empty = dir.filePath(QStringLiteral("empty.txt"));
  QVERIFY(writeFile(empty, QByteArray()));
  QVERIFY(!CommonUi::FileBackup::backup(empty, QStringLiteral("test"), 3, dir.path()));
}

void FileUtilsTest::backupCopiesAndRetainsNewest() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString source = dir.filePath(QStringLiteral("state.json"));
  QVERIFY(writeFile(source, QByteArrayLiteral("{}")));
  const QDir backups(dir.filePath(QStringLiteral("backups")));

  for (int i = 0; i < 4; ++i) {
    QVERIFY(CommonUi::FileBackup::backup(source, QStringLiteral("test"), 2, backups.path()));
  }

  const QStringList copies =
      backups.entryList({QStringLiteral("state.json.*")}, QDir::Files, QDir::Name);
  QCOMPARE(copies.size(), 2);
  for (const QString &copy : copies) {
    QFile file(backups.filePath(copy));
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), QByteArrayLiteral("{}"));
  }
}

void FileUtilsTest::defaultBackupDirectoryFollowsTheApp() {
  const QString path = CommonUi::FileBackup::defaultBackupDirectory(QStringLiteral("mymedia"));
  QVERIFY(path.endsWith(QStringLiteral("/mymedia/backups")));
}

void FileUtilsTest::fileLockIsExclusiveUntilReleased() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString lockPath = dir.filePath(QStringLiteral("nested/state.lock"));

  CommonUi::FileLock first(lockPath, false);
  QVERIFY(first.held());

  CommonUi::FileLock second(lockPath, false);
  QVERIFY(!second.held());

  first.release();
  QVERIFY(!first.held());

  CommonUi::FileLock third(lockPath, false);
  QVERIFY(third.held());
}

void FileUtilsTest::fileLockRejectsAnEmptyPath() {
  CommonUi::FileLock lock{QString()};
  QVERIFY(!lock.held());
}

void FileUtilsTest::movedFileLockKeepsTheLockAlive() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString lockPath = dir.filePath(QStringLiteral("moved.lock"));

  CommonUi::FileLock original(lockPath, false);
  QVERIFY(original.held());
  CommonUi::FileLock moved(std::move(original));
  QVERIFY(!original.held());
  QVERIFY(moved.held());

  CommonUi::FileLock contender(lockPath, false);
  QVERIFY(!contender.held());

  moved.release();
  CommonUi::FileLock afterRelease(lockPath, false);
  QVERIFY(afterRelease.held());
}

void FileUtilsTest::mtimeGuardRestoresModificationTime() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("notes.txt"));
  QVERIFY(writeFile(path, QByteArrayLiteral("a")));

  const QDateTime original = fixedMtime();
  QVERIFY(CommonUi::PathUtils::setFileModificationTime(path, original));

  {
    CommonUi::FileMtimeGuard guard(path);
    QCOMPARE(guard.originalMtime().toSecsSinceEpoch(), original.toSecsSinceEpoch());
    QVERIFY(writeFile(path, QByteArrayLiteral("changed")));
    QVERIFY(QFileInfo(path).lastModified().toSecsSinceEpoch() != original.toSecsSinceEpoch());
  }

  QCOMPARE(QFileInfo(path).lastModified().toSecsSinceEpoch(), original.toSecsSinceEpoch());
}

void FileUtilsTest::mtimeGuardDismissKeepsTheNewTime() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("notes.txt"));
  QVERIFY(writeFile(path, QByteArrayLiteral("a")));

  const QDateTime original = fixedMtime();
  QVERIFY(CommonUi::PathUtils::setFileModificationTime(path, original));

  {
    CommonUi::FileMtimeGuard guard(path);
    QVERIFY(writeFile(path, QByteArrayLiteral("changed")));
    guard.dismiss();
  }

  QVERIFY(QFileInfo(path).lastModified().toSecsSinceEpoch() != original.toSecsSinceEpoch());
}

void FileUtilsTest::movedMtimeGuardRestoresTheOriginalTime() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("notes.txt"));
  QVERIFY(writeFile(path, QByteArrayLiteral("a")));

  const QDateTime original = fixedMtime();
  QVERIFY(CommonUi::PathUtils::setFileModificationTime(path, original));

  {
    CommonUi::FileMtimeGuard guard(path);
    {
      CommonUi::FileMtimeGuard moved(std::move(guard));
      // The moved-from guard must not restore the time when it dies here.
      QVERIFY(writeFile(path, QByteArrayLiteral("changed")));
    }
    QCOMPARE(QFileInfo(path).lastModified().toSecsSinceEpoch(), original.toSecsSinceEpoch());
  }
}

void FileUtilsTest::countTextLinesCountsNewlines() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("lines.txt"));
  QVERIFY(writeFile(path, QByteArrayLiteral("one\ntwo\nthree\n")));

  const auto size = static_cast<quint64>(QFileInfo(path).size());
  const auto lines = CommonUi::FileScan::countTextLines(path, size);
  QVERIFY(lines.has_value());
  QCOMPARE(*lines, 3u);

  const QString noTrailing = dir.filePath(QStringLiteral("short.txt"));
  QVERIFY(writeFile(noTrailing, QByteArrayLiteral("one\ntwo")));
  const auto shortLines = CommonUi::FileScan::countTextLines(
      noTrailing, static_cast<quint64>(QFileInfo(noTrailing).size()));
  QVERIFY(shortLines.has_value());
  QCOMPARE(*shortLines, 1u);
}

void FileUtilsTest::countTextLinesRejectsBinaryAndOversizedFiles() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());

  const QString binary = dir.filePath(QStringLiteral("binary.bin"));
  QVERIFY(writeFile(binary, QByteArray("text\0more", 9)));
  QVERIFY(!CommonUi::FileScan::countTextLines(binary, 9).has_value());

  const QString text = dir.filePath(QStringLiteral("text.txt"));
  QVERIFY(writeFile(text, QByteArrayLiteral("a\n")));
  QVERIFY(!CommonUi::FileScan::countTextLines(text, 2, 1).has_value());
  QVERIFY(!CommonUi::FileScan::countTextLines(dir.filePath(QStringLiteral("missing.txt")), 10)
               .has_value());
}

void FileUtilsTest::directoryTotalsSkipsBuildAndDotEntries() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QDir root(dir.path());
  QVERIFY(root.mkpath(QStringLiteral("sub")));
  QVERIFY(root.mkpath(QStringLiteral("build")));
  QVERIFY(root.mkpath(QStringLiteral(".hidden")));

  QVERIFY(writeFile(root.filePath(QStringLiteral("a.txt")), QByteArrayLiteral("1\n2\n")));
  QVERIFY(writeFile(root.filePath(QStringLiteral("sub/b.txt")), QByteArrayLiteral("x\n")));
  QVERIFY(writeFile(root.filePath(QStringLiteral("build/ignored.txt")),
                    QByteArrayLiteral("ignored\n")));
  QVERIFY(writeFile(root.filePath(QStringLiteral(".hidden/ignored.txt")),
                    QByteArrayLiteral("ignored\n")));

  const auto totals = CommonUi::FileScan::directoryTotals(root.path());
  QCOMPARE(totals.first, 6u);
  QCOMPARE(totals.second, 3u);

  const auto rootOnly = CommonUi::FileScan::directoryTotals(root.path(), 1);
  QCOMPARE(rootOnly.first, 4u);
  QCOMPARE(rootOnly.second, 2u);

  const auto noDirectories = CommonUi::FileScan::directoryTotals(root.path(), 0);
  QCOMPARE(noDirectories.first, 0u);
  QCOMPARE(noDirectories.second, 0u);
}

QTEST_MAIN(FileUtilsTest)
#include "file_utils_test.moc"
