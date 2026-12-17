#include <common-qt/recent_values.h>

#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

class RecentValuesTest : public QObject {
  Q_OBJECT

private slots:
  void rememberKeepsNewestFirstAndMovesRepeatsToTheFront();
  void rememberMatchesCaseInsensitivelyByDefault();
  void rememberAppliesItsValueNormalizerBeforeDeduplication();
  void rememberCanMatchCaseSensitively();
  void rememberCapsTheList();
  void emptyValuesAreIgnored();
  void saveNormalizesTheStoredList();
  void invalidJsonReadsAsEmpty();
  void missingFileReadsAsEmpty();

private:
  static QString historyPath(const QTemporaryDir &dir) {
    return dir.filePath(QStringLiteral("history.json"));
  }
};

void RecentValuesTest::rememberKeepsNewestFirstAndMovesRepeatsToTheFront() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  CommonUi::RecentValues history(historyPath(dir));

  QVERIFY(history.remember(QStringLiteral("first")));
  QVERIFY(history.remember(QStringLiteral("second")));
  QVERIFY(history.remember(QStringLiteral("first")));

  QCOMPARE(history.load(),
           QStringList({QStringLiteral("first"), QStringLiteral("second")}));
}

void RecentValuesTest::rememberMatchesCaseInsensitivelyByDefault() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  CommonUi::RecentValues history(historyPath(dir));

  QVERIFY(history.remember(QStringLiteral("Example Series A")));
  QVERIFY(history.remember(QStringLiteral("example series a")));

  QCOMPARE(history.load(), QStringList({QStringLiteral("example series a")}));
}

void RecentValuesTest::rememberAppliesItsValueNormalizerBeforeDeduplication() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  CommonUi::RecentValues history(
      historyPath(dir),
      {.normalizer = [](const QString &value) { return value.toLower(); }});

  QVERIFY(history.remember(QStringLiteral(" Example ")));
  QVERIFY(history.remember(QStringLiteral("example")));

  QCOMPARE(history.load(), QStringList({QStringLiteral("example")}));
}

void RecentValuesTest::rememberCanMatchCaseSensitively() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  CommonUi::RecentValues history(
      dir.filePath(QStringLiteral("repositories.json")),
      {.maxEntries = 25, .duplicateMatch = Qt::CaseSensitive, .normalizer = {}});

  QVERIFY(history.remember(QStringLiteral("/home/user/Repo")));
  QVERIFY(history.remember(QStringLiteral("/home/user/repo")));

  QCOMPARE(history.load(), QStringList({QStringLiteral("/home/user/repo"),
                                        QStringLiteral("/home/user/Repo")}));
}

void RecentValuesTest::rememberCapsTheList() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  CommonUi::RecentValues history(historyPath(dir), {.maxEntries = 3, .normalizer = {}});

  for (int index = 0; index < 5; ++index) {
    QVERIFY(history.remember(QStringLiteral("query-%1").arg(index)));
  }

  QCOMPARE(history.load(), QStringList({QStringLiteral("query-4"), QStringLiteral("query-3"),
                                        QStringLiteral("query-2")}));
}

void RecentValuesTest::emptyValuesAreIgnored() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = historyPath(dir);
  CommonUi::RecentValues history(path);

  QVERIFY(!history.remember(QStringLiteral("   ")));
  QVERIFY(!QFile::exists(path));
  QCOMPARE(history.load(), QStringList());
}

void RecentValuesTest::saveNormalizesTheStoredList() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  CommonUi::RecentValues history(historyPath(dir), {.maxEntries = 3, .normalizer = {}});

  QVERIFY(history.save({QStringLiteral(" one "), QStringLiteral(""), QStringLiteral("two"),
                        QStringLiteral("ONE"), QStringLiteral("three")}));

  QCOMPARE(history.load(), QStringList({QStringLiteral("one"), QStringLiteral("two"),
                                        QStringLiteral("three")}));
}

void RecentValuesTest::invalidJsonReadsAsEmpty() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = historyPath(dir);
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write("{not json");
  file.close();

  CommonUi::RecentValues history(path);
  QCOMPARE(history.load(), QStringList());
  QVERIFY(!history.remember(QStringLiteral("next")));

  // A corrupt history stays corrupt instead of being replaced by the new value.
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), QByteArray("{not json"));
}

void RecentValuesTest::missingFileReadsAsEmpty() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  CommonUi::RecentValues history(historyPath(dir));

  QCOMPARE(history.load(), QStringList());
}

QTEST_MAIN(RecentValuesTest)
#include "recent_values_test.moc"
