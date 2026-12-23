#include <common-qt/recent_values.h>

#include <common-qt/json_store.h>

#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

namespace {

bool writeFileBytes(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    return false;
  }
  return file.write(bytes) == bytes.size();
}

QByteArray readFileBytes(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

CommonUi::RecentValues::Options versionedOptions() {
  return {.maxEntries = 3,
          .duplicateMatch = Qt::CaseInsensitive,
          .normalizer = {},
          .dataRevision = 1,
          .valuesKey = QStringLiteral("queries")};
}

} // namespace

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
  void versionedStoreMigratesLegacyAndArrayShapes();
  void versionedStorePreservesUnknownKeysAndIsIdempotent();
  void versionedStoreRefusesNewerOrCorruptRevisions();
  void versionedStorePreservesMalformedFiles();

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

void RecentValuesTest::versionedStoreMigratesLegacyAndArrayShapes() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());

  const QString legacyPath = dir.filePath(QStringLiteral("legacy.json"));
  QVERIFY(writeFileBytes(
      legacyPath, R"json({"queries":["Older Query","older query","  Another Show  "]})json"));
  CommonUi::RecentValues legacy(legacyPath, versionedOptions());
  QCOMPARE(legacy.load(), QStringList({QStringLiteral("Older Query"), QStringLiteral("Another Show")}));
  QVERIFY(legacy.remember(QStringLiteral("Newest Query")));
  QCOMPARE(legacy.load(), QStringList({QStringLiteral("Newest Query"),
                                       QStringLiteral("Older Query"),
                                       QStringLiteral("Another Show")}));
  const QJsonObject legacyRoot = CommonUi::JsonStore::read(legacyPath);
  QCOMPARE(legacyRoot.value(QStringLiteral("data_revision")).toInt(), 1);
  QCOMPARE(legacyRoot.value(QStringLiteral("queries")).toArray().size(), 3);
  QVERIFY(CommonUi::JsonStore::readArray(legacyPath).isEmpty());

  const QString arrayPath = dir.filePath(QStringLiteral("array.json"));
  QVERIFY(writeFileBytes(arrayPath, R"json(["Array Old","array old","Array Other"])json"));
  CommonUi::RecentValues array(arrayPath, versionedOptions());
  QCOMPARE(array.load(),
           QStringList({QStringLiteral("Array Old"), QStringLiteral("Array Other")}));
  QVERIFY(array.remember(QStringLiteral("Array New")));
  const QJsonObject arrayRoot = CommonUi::JsonStore::read(arrayPath);
  QCOMPARE(arrayRoot.value(QStringLiteral("data_revision")).toInt(), 1);
  QCOMPARE(arrayRoot.value(QStringLiteral("queries")).toArray().size(), 3);
}

void RecentValuesTest::versionedStorePreservesUnknownKeysAndIsIdempotent() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("versioned.json"));
  QVERIFY(writeFileBytes(
      path,
      R"json({"data_revision":0,"queries":["First"],"future":{"nested":{"keep":[1,2]}},"other":"keep"})json"));

  CommonUi::RecentValues history(path, versionedOptions());
  QVERIFY(history.remember(QStringLiteral("Second")));
  QJsonObject root = CommonUi::JsonStore::read(path);
  QCOMPARE(root.value(QStringLiteral("data_revision")).toInt(), 1);
  QJsonArray queries = root.value(QStringLiteral("queries")).toArray();
  QCOMPARE(queries.size(), 2);
  QCOMPARE(queries.at(0).toString(), QStringLiteral("Second"));
  QCOMPARE(queries.at(1).toString(), QStringLiteral("First"));
  QCOMPARE(root.value(QStringLiteral("future"))
               .toObject()
               .value(QStringLiteral("nested"))
               .toObject()
               .value(QStringLiteral("keep"))
               .toArray()
               .size(),
           2);
  QCOMPARE(root.value(QStringLiteral("other")).toString(), QStringLiteral("keep"));

  // Re-running the migration keeps the version and unknown data unchanged.
  QVERIFY(history.remember(QStringLiteral("Third")));
  root = CommonUi::JsonStore::read(path);
  QCOMPARE(root.value(QStringLiteral("data_revision")).toInt(), 1);
  queries = root.value(QStringLiteral("queries")).toArray();
  QCOMPARE(queries.size(), 3);
  QCOMPARE(root.value(QStringLiteral("future"))
               .toObject()
               .value(QStringLiteral("nested"))
               .toObject()
               .value(QStringLiteral("keep"))
               .toArray()
               .size(),
           2);
  QCOMPARE(root.value(QStringLiteral("other")).toString(), QStringLiteral("keep"));

  QVERIFY(history.save(QStringList({QStringLiteral("Saved")})));
  root = CommonUi::JsonStore::read(path);
  QCOMPARE(root.value(QStringLiteral("queries")).toArray().size(), 1);
  QCOMPARE(root.value(QStringLiteral("future"))
               .toObject()
               .value(QStringLiteral("nested"))
               .toObject()
               .value(QStringLiteral("keep"))
               .toArray()
               .size(),
           2);
  QCOMPARE(root.value(QStringLiteral("other")).toString(), QStringLiteral("keep"));
}

void RecentValuesTest::versionedStoreRefusesNewerOrCorruptRevisions() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QList<QByteArray> payloads{
      R"json({"data_revision":2,"queries":["Future Query"],"future":{"keep":true}})json",
      R"json({"data_revision":"newer","queries":["Future Query"]})json",
      R"json({"data_revision":-1,"queries":["Future Query"]})json",
      R"json({"data_revision":1.5,"queries":["Future Query"]})json",
      R"json({"data_revision":true,"queries":["Future Query"]})json",
  };
  for (qsizetype index = 0; index < payloads.size(); ++index) {
    const QString path = dir.filePath(QStringLiteral("blocked-%1.json").arg(index));
    QVERIFY(writeFileBytes(path, payloads.at(index)));
    CommonUi::RecentValues history(path, versionedOptions());
    QCOMPARE(history.load(), QStringList({QStringLiteral("Future Query")}));
    QVERIFY(!history.remember(QStringLiteral("Blocked")));
    QVERIFY(!history.save(QStringList({QStringLiteral("Blocked")})));
    QCOMPARE(readFileBytes(path), payloads.at(index));
  }
}

void RecentValuesTest::versionedStorePreservesMalformedFiles() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QList<QByteArray> payloads{
      QByteArrayLiteral("{not json"),
      QByteArrayLiteral(R"json({"data_revision":1,"queries":"not-an-array"})json"),
      QByteArrayLiteral(R"json({"data_revision":1,"queries":["ok",7]})json"),
      QByteArrayLiteral("42"),
  };
  const QList<QStringList> expected{QStringList(), QStringList(),
                                    QStringList({QStringLiteral("ok")}), QStringList()};
  for (qsizetype index = 0; index < payloads.size(); ++index) {
    const QString path = dir.filePath(QStringLiteral("malformed-%1.json").arg(index));
    QVERIFY(writeFileBytes(path, payloads.at(index)));
    CommonUi::RecentValues history(path, versionedOptions());
    QCOMPARE(history.load(), expected.at(index));
    QVERIFY(!history.remember(QStringLiteral("New")));
    QVERIFY(!history.save(QStringList({QStringLiteral("Saved")})));
    QCOMPARE(readFileBytes(path), payloads.at(index));
  }
}

QTEST_MAIN(RecentValuesTest)
#include "recent_values_test.moc"
