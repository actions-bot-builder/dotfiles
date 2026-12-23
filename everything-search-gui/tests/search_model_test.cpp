#include "search_model.h"

#include <QAbstractItemModelTester>
#include <QFile>
#include <QMap>
#include <QMimeData>
#include <QSet>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <memory>
#include <vector>

namespace {

/// Every shape a result row reaches the model in. The table-driven tests below
/// run each invariant over all of these, so an adapter change that drops an
/// empty name, a directory, or a non-UTF-8 identity shows up as a lost row.
SearchResultItem makeItem(int index) {
  SearchResultItem item;
  const int shape = index % 7;
  switch (shape) {
  case 0:
    item.fullPath = QStringLiteral("/home/user/plain-%1.txt").arg(index);
    break;
  case 1:
    item.fullPath = QStringLiteral("/home/user/Report %1.PDF").arg(index);
    break;
  case 2:
    item.fullPath = QStringLiteral("/home/user/ñandú-%1.mp3").arg(index);
    break;
  case 3:
    // A directory row: no size, no extension, the tooltip is the path.
    item.fullPath = QStringLiteral("/home/user/folder-%1").arg(index);
    item.kind = ES_KIND_DIR;
    item.isDir = true;
    break;
  case 4:
    // A symlink whose target has to survive the adapter.
    item.fullPath = QStringLiteral("/home/user/link-%1").arg(index);
    item.kind = ES_KIND_SYMLINK;
    item.symlinkTarget = QStringLiteral("/mnt/storage/target-%1").arg(index);
    break;
  case 5:
    // Two rows whose display text is identical but whose identity differs.
    item.fullPath = QStringLiteral("/home/user/same-\uFFFD.txt");
    item.fullPathBytes = QByteArrayLiteral("/home/user/same-") + char(0xF0 + (index % 8));
    break;
  default:
    // An empty display name with a usable identity: what a non-UTF-8 basename
    // yields once the lossy display form is empty or a replacement glyph.
    item.fullPath = QString();
    item.fullPathBytes = QByteArrayLiteral("/home/user/empty-") + QByteArray::number(index);
    break;
  }
  item.name = item.fullPath.section(QLatin1Char('/'), -1);
  item.dir = item.fullPath.section(QLatin1Char('/'), 0, -2);
  if (item.isDir) {
    item.sizeBytes = 0;
  } else {
    item.sizeBytes = static_cast<uint64_t>(index) * 1024 + 7;
  }
  item.mtimeSec = 1'000'000 + index * 60;
  item.sortTimeSec = item.mtimeSec;
  item.deprioritized = index % 5 == 0;
  item.matchPriority = index % 3 == 0;
  return item;
}

std::vector<SearchResultItem> makeItems(int count) {
  std::vector<SearchResultItem> items;
  items.reserve(static_cast<size_t>(count));
  for (int index = 0; index < count; ++index) {
    items.push_back(makeItem(index));
  }
  return items;
}

QMap<QByteArray, int> identityCounts(const SearchModel &model) {
  QMap<QByteArray, int> counts;
  for (int row = 0; row < model.rowCount(); ++row) {
    counts[model.index(row, SearchModel::ColName).data(SearchModel::PathIdentityRole).toByteArray()]++;
  }
  return counts;
}

/// What the model must contain after `setResults`: one slice per input row,
/// counted by raw path identity (display text can collide).
QMap<QByteArray, int> expectedIdentityCounts(const std::vector<SearchResultItem> &items) {
  QMap<QByteArray, int> counts;
  for (const SearchResultItem &item : items) {
    counts[item.pathIdentity()]++;
  }
  return counts;
}

bool deprioritizedRowsAreLast(const SearchModel &model) {
  bool seenDeprioritized = false;
  for (int row = 0; row < model.rowCount(); ++row) {
    const bool deprioritized =
        model.index(row, SearchModel::ColName).data(SearchModel::DeprioritizedRole).toBool();
    if (deprioritized) {
      seenDeprioritized = true;
    } else if (seenDeprioritized) {
      return false;
    }
  }
  return true;
}

} // namespace

class SearchModelTest : public QObject {
  Q_OBJECT

private slots:
  void formatsSize_data();
  void formatsSize();

  void iconsDistinguishTypeScriptFromTransportStreams();

  void setResultsKeepsEveryRow_data();
  void setResultsKeepsEveryRow();

  void columnSortsNeverLoseOrDuplicateRows_data();
  void columnSortsNeverLoseOrDuplicateRows();

  void repeatedSetResultsKeepsEveryRow_data();
  void repeatedSetResultsKeepsEveryRow();

  void rolesDescribeEveryRow_data();
  void rolesDescribeEveryRow();

  void byteDistinctPathsStayDistinct_data();
  void byteDistinctPathsStayDistinct();

  void mimeDataCarriesEverySelectedRowOnce_data();
  void mimeDataCarriesEverySelectedRowOnce();
};

void SearchModelTest::formatsSize_data() {
  QTest::addColumn<uint64_t>("bytes");
  QTest::addColumn<EsFileKind>("kind");
  QTest::addColumn<QString>("expected");

  QTest::newRow("zero") << uint64_t(0) << ES_KIND_FILE << QStringLiteral("0 B");
  QTest::newRow("just under a KiB") << uint64_t(1023) << ES_KIND_FILE << QStringLiteral("1023 B");
  QTest::newRow("one KiB") << uint64_t(1024) << ES_KIND_FILE << QStringLiteral("1.0 KiB");
  QTest::newRow("fractional KiB") << uint64_t(1536) << ES_KIND_FILE << QStringLiteral("1.5 KiB");
  QTest::newRow("one MiB") << uint64_t(1024 * 1024) << ES_KIND_FILE << QStringLiteral("1.0 MiB");
  QTest::newRow("one GiB") << uint64_t(1024ULL * 1024 * 1024) << ES_KIND_FILE
                           << QStringLiteral("1.00 GiB");
  QTest::newRow("one TiB") << uint64_t(1024ULL * 1024 * 1024 * 1024) << ES_KIND_FILE
                           << QStringLiteral("1.00 TiB");
  QTest::newRow("directory has no size") << uint64_t(4096) << ES_KIND_DIR << QString();
  QTest::newRow("symlink to directory has no size")
      << uint64_t(4096) << ES_KIND_SYMLINK_DIR << QString();
}

void SearchModelTest::formatsSize() {
  QFETCH(uint64_t, bytes);
  QFETCH(EsFileKind, kind);
  QFETCH(QString, expected);

  QCOMPARE(SearchModel::formatSize(bytes, kind), expected);
}

// .ts and .mts are coding extensions and MPEG transport-stream extensions. The
// icon must follow the bytes, not let the video list swallow the source file.
void SearchModelTest::iconsDistinguishTypeScriptFromTransportStreams() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());

  const QByteArray source =
      "interface Point { x: number; }\nconst origin: Point = { x: 0 };\n";
  QByteArray transportStream(188 * 5, '\0');
  for (int packet = 0; packet < 5; ++packet) {
    transportStream[packet * 188] = '\x47';
  }

  for (const QString &suffix : {QStringLiteral("ts"), QStringLiteral("mts")}) {
    const QString sourcePath = dir.filePath(QStringLiteral("component.%1").arg(suffix));
    QFile sourceFile(sourcePath);
    QVERIFY(sourceFile.open(QIODevice::WriteOnly));
    sourceFile.write(source);
    sourceFile.close();
    QCOMPARE(SearchModel::iconNameForPath(sourcePath, ES_KIND_FILE),
             QStringLiteral("text-x-typescript"));

    const QString emptyPath = dir.filePath(QStringLiteral("empty.%1").arg(suffix));
    QFile emptyFile(emptyPath);
    QVERIFY(emptyFile.open(QIODevice::WriteOnly));
    emptyFile.close();
    QCOMPARE(SearchModel::iconNameForPath(emptyPath, ES_KIND_FILE),
             QStringLiteral("text-x-typescript"));

    const QString videoPath = dir.filePath(QStringLiteral("clip.%1").arg(suffix));
    QFile videoFile(videoPath);
    QVERIFY(videoFile.open(QIODevice::WriteOnly));
    videoFile.write(transportStream);
    videoFile.close();
    QCOMPARE(SearchModel::iconNameForPath(videoPath, ES_KIND_FILE),
             QStringLiteral("video-x-generic"));
  }
}

void SearchModelTest::setResultsKeepsEveryRow_data() {
  QTest::addColumn<int>("count");
  for (int count : {0, 1, 2, 7, 64, 1000}) {
    QTest::newRow(qPrintable(QStringLiteral("%1 rows").arg(count))) << count;
  }
}

void SearchModelTest::setResultsKeepsEveryRow() {
  QFETCH(int, count);
  const std::vector<SearchResultItem> items = makeItems(count);
  const QMap<QByteArray, int> expected = expectedIdentityCounts(items);

  SearchModel model;
  QAbstractItemModelTester modelTester(&model);
  model.setResults(makeItems(count));

  QCOMPARE(model.rowCount(), count);
  QCOMPARE(identityCounts(model), expected);
}

void SearchModelTest::columnSortsNeverLoseOrDuplicateRows_data() {
  QTest::addColumn<int>("count");
  QTest::addColumn<int>("column");
  QTest::addColumn<Qt::SortOrder>("order");

  const QList<QPair<SearchModel::Column, Qt::SortOrder>> sorts = {
      {SearchModel::ColName, Qt::AscendingOrder},
      {SearchModel::ColName, Qt::DescendingOrder},
      {SearchModel::ColDirectory, Qt::AscendingOrder},
      {SearchModel::ColDirectory, Qt::DescendingOrder},
      {SearchModel::ColModified, Qt::AscendingOrder},
      {SearchModel::ColModified, Qt::DescendingOrder},
      {SearchModel::ColSize, Qt::AscendingOrder},
      {SearchModel::ColSize, Qt::DescendingOrder},
  };
  for (int count : {1, 7, 257}) {
    for (const auto &sort : sorts) {
      QTest::addRow("%d rows, column %d, order %d", count, sort.first, int(sort.second))
          << count << int(sort.first) << sort.second;
    }
  }
}

void SearchModelTest::columnSortsNeverLoseOrDuplicateRows() {
  QFETCH(int, count);
  QFETCH(int, column);
  QFETCH(Qt::SortOrder, order);

  const std::vector<SearchResultItem> items = makeItems(count);
  const QMap<QByteArray, int> expected = expectedIdentityCounts(items);

  SearchModel model;
  QAbstractItemModelTester modelTester(&model);
  model.setResults(makeItems(count));
  model.sort(column, order);

  QCOMPARE(model.rowCount(), count);
  QCOMPARE(identityCounts(model), expected);
  QVERIFY2(deprioritizedRowsAreLast(model), "a deprioritized row outranked a normal one");
}

void SearchModelTest::repeatedSetResultsKeepsEveryRow_data() {
  QTest::addColumn<int>("first");
  QTest::addColumn<int>("second");
  QTest::addColumn<int>("column");

  QTest::newRow("grow after a first page") << 1 << 500 << -1;
  QTest::newRow("shrink after a broad result") << 500 << 1 << -1;
  QTest::newRow("grow and keep the user's column sort") << 3 << 900 << int(SearchModel::ColName);
  QTest::newRow("same size, different rows") << 40 << 40 << int(SearchModel::ColModified);
}

void SearchModelTest::repeatedSetResultsKeepsEveryRow() {
  QFETCH(int, first);
  QFETCH(int, second);
  QFETCH(int, column);

  SearchModel model;
  QAbstractItemModelTester modelTester(&model);
  model.setResults(makeItems(first));
  if (column >= 0) {
    model.sort(column, Qt::DescendingOrder);
  }

  const std::vector<SearchResultItem> secondPage = makeItems(second);
  const QMap<QByteArray, int> expected = expectedIdentityCounts(secondPage);
  model.setResults(makeItems(second));

  // A later response replaces the earlier one wholesale: nothing from the
  // previous page may linger and nothing from the new page may be dropped.
  QCOMPARE(model.rowCount(), second);
  QCOMPARE(identityCounts(model), expected);
  if (column >= 0) {
    QVERIFY(deprioritizedRowsAreLast(model));
  } else {
    // Without a column sort the engine's ranking is what the table shows.
    QCOMPARE(model.index(0, SearchModel::ColName).data(SearchModel::PathIdentityRole).toByteArray(),
             secondPage.front().pathIdentity());
  }
}

void SearchModelTest::rolesDescribeEveryRow_data() {
  QTest::addColumn<int>("count");
  for (int count : {1, 7, 257}) {
    QTest::newRow(qPrintable(QStringLiteral("%1 rows").arg(count))) << count;
  }
}

void SearchModelTest::rolesDescribeEveryRow() {
  QFETCH(int, count);

  SearchModel model;
  QAbstractItemModelTester modelTester(&model);
  model.setResults(makeItems(count));
  QCOMPARE(model.rowCount(), count);

  for (int row = 0; row < count; ++row) {
    const QModelIndex nameIndex = model.index(row, SearchModel::ColName);
    QVERIFY(nameIndex.isValid());
    QVERIFY(!nameIndex.data(SearchModel::PathIdentityRole).toByteArray().isEmpty());
    QVERIFY(nameIndex.data(SearchModel::FullPathRole).isValid());
    QVERIFY(nameIndex.data(SearchModel::KindRole).isValid());
    QVERIFY(nameIndex.data(SearchModel::DolphinStatusRole).isValid());
    QVERIFY(nameIndex.data(SearchModel::DeprioritizedRole).isValid());
    QVERIFY(nameIndex.data(SearchModel::IsDirRole).isValid());
    QVERIFY(nameIndex.data(SearchModel::SortTimeRole).isValid());
    QVERIFY(nameIndex.flags().testFlag(Qt::ItemIsSelectable));
    QVERIFY(nameIndex.flags().testFlag(Qt::ItemIsDragEnabled));
  }
}

void SearchModelTest::byteDistinctPathsStayDistinct_data() {
  QTest::addColumn<QByteArray>("firstBytes");
  QTest::addColumn<QByteArray>("secondBytes");

  QTest::newRow("0xff and 0xfe") << QByteArrayLiteral("/fixture/name-\xff.txt")
                                 << QByteArrayLiteral("/fixture/name-\xfe.txt");
  QTest::newRow("0xf0 and 0xf1") << QByteArrayLiteral("/fixture/name-\xf0.txt")
                                 << QByteArrayLiteral("/fixture/name-\xf1.txt");
  QTest::newRow("valid and invalid") << QByteArrayLiteral("/fixture/name-é.txt")
                                     << QByteArrayLiteral("/fixture/name-\xe9.txt");
}

void SearchModelTest::byteDistinctPathsStayDistinct() {
  QFETCH(QByteArray, firstBytes);
  QFETCH(QByteArray, secondBytes);

  SearchResultItem first = makeItem(0);
  first.fullPath = QStringLiteral("/fixture/name-\uFFFD.txt");
  first.fullPathBytes = firstBytes;
  SearchResultItem second = makeItem(1);
  second.fullPath = first.fullPath;
  second.fullPathBytes = secondBytes;

  SearchModel model;
  QAbstractItemModelTester modelTester(&model);
  model.setResults({first, second});
  QCOMPARE(model.rowCount(), 2);
  QCOMPARE(model.itemAt(0)->fullPath, model.itemAt(1)->fullPath);
  QVERIFY(model.itemAt(0)->pathIdentity() != model.itemAt(1)->pathIdentity());

  std::unique_ptr<QMimeData> mime(model.mimeData({model.index(0, 0), model.index(1, 0)}));
  QVERIFY(mime);
  QCOMPARE(mime->urls().size(), 2);
  QVERIFY(mime->urls().at(0) != mime->urls().at(1));
}

void SearchModelTest::mimeDataCarriesEverySelectedRowOnce_data() {
  QTest::addColumn<int>("count");
  QTest::addColumn<QList<int>>("selectedRows");

  QTest::newRow("one row") << 5 << QList<int>{2};
  QTest::newRow("first and last") << 5 << QList<int>{0, 4};
  QTest::newRow("every row") << 5 << QList<int>{0, 1, 2, 3, 4};
  // With SelectRows the view repeats each row once per column; the model must
  // still carry each path once.
  QTest::newRow("full row selection") << 4 << QList<int>{1, 1, 1, 3, 3};
}

void SearchModelTest::mimeDataCarriesEverySelectedRowOnce() {
  QFETCH(int, count);
  QFETCH(QList<int>, selectedRows);

  SearchModel model;
  QAbstractItemModelTester modelTester(&model);
  model.setResults(makeItems(count));

  QModelIndexList indexes;
  for (int row : selectedRows) {
    indexes.append(model.index(row, SearchModel::ColName));
  }
  std::unique_ptr<QMimeData> mime(model.mimeData(indexes));
  QVERIFY(mime);

  QSet<QByteArray> expected;
  for (int row : selectedRows) {
    expected.insert(model.itemAt(row)->pathIdentity());
  }
  QCOMPARE(mime->urls().size(), expected.size());
  QCOMPARE(mime->text().split(QLatin1Char('\n')).size(), expected.size());
}

QTEST_MAIN(SearchModelTest)
#include "search_model_test.moc"
