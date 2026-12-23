#include <common-qt/async_asset_cache.h>

#include <QThread>
#include <QtTest>

#include <atomic>
#include <stdexcept>

class AsyncAssetCacheTest : public QObject {
  Q_OBJECT

private slots:
  void loadsOnceAndCachesTheValue();
  void deduplicatesConcurrentRequests();
  void clearDropsOutstandingResults();
  void invalidateForcesAReload();
  void evictsTheLeastRecentlyUsedValue();
  void peekReturnsOwnedValueWithoutStartingALoad();
  void reportsLoaderFailures();
};

void AsyncAssetCacheTest::loadsOnceAndCachesTheValue() {
  int loads = 0;
  CommonUi::AsyncAssetCache<QString, int> cache(
      [&loads](const QString &key) {
        ++loads;
        return key.size();
      },
      8, 2);

  QList<int> ready;
  cache.setReadyHandler([&ready](const QString &, int value) { ready.append(value); });

  cache.request(QStringLiteral("abcd"));
  QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 3000);
  QCOMPARE(ready.first(), 4);
  QCOMPARE(loads, 1);

  // A cached hit is re-delivered through the ready handler, without reloading.
  cache.request(QStringLiteral("abcd"));
  QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 2, 3000);
  QCOMPARE(ready.last(), 4);
  QCOMPARE(loads, 1);
  QVERIFY(cache.get(QStringLiteral("abcd")).has_value());
}

void AsyncAssetCacheTest::deduplicatesConcurrentRequests() {
  std::atomic_int loads{0};
  CommonUi::AsyncAssetCache<QString, int> cache(
      [&loads](const QString &) {
        ++loads;
        QThread::msleep(40);
        return 7;
      },
      8, 2);

  QList<int> ready;
  cache.setReadyHandler([&ready](const QString &, int value) { ready.append(value); });

  cache.request(QStringLiteral("key"));
  cache.request(QStringLiteral("key"));
  cache.request(QStringLiteral("key"));
  QCOMPARE(cache.pendingCount(), 1);

  QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 3000);
  QCOMPARE(loads.load(), 1);
  QCOMPARE(cache.pendingCount(), 0);
}

void AsyncAssetCacheTest::clearDropsOutstandingResults() {
  std::atomic_bool workerFinished{false};
  CommonUi::AsyncAssetCache<QString, int> cache(
      [&workerFinished](const QString &) {
        QThread::msleep(60);
        workerFinished = true;
        return 1;
      },
      8, 1);

  QList<int> ready;
  cache.setReadyHandler([&ready](const QString &, int value) { ready.append(value); });

  cache.request(QStringLiteral("slow"));
  cache.clear();
  // Wait for the loader itself, then drain the queued result it posted. The
  // cleared token is what has to suppress delivery, not elapsed time.
  QTRY_VERIFY_WITH_TIMEOUT(workerFinished.load(), 3000);
  QCoreApplication::processEvents();
  QCOMPARE(ready.size(), 0);
  QVERIFY(cache.isEmpty());
  QCOMPARE(cache.pendingCount(), 0);
}

void AsyncAssetCacheTest::invalidateForcesAReload() {
  int loads = 0;
  CommonUi::AsyncAssetCache<QString, int> cache(
      [&loads](const QString &) { return ++loads; },
      8, 1);

  QList<int> ready;
  cache.setReadyHandler([&ready](const QString &, int value) { ready.append(value); });

  cache.request(QStringLiteral("key"));
  QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 3000);
  cache.invalidate(QStringLiteral("key"));
  QVERIFY(!cache.contains(QStringLiteral("key")));

  cache.request(QStringLiteral("key"));
  QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 2, 3000);
  QCOMPARE(loads, 2);
}

void AsyncAssetCacheTest::evictsTheLeastRecentlyUsedValue() {
  CommonUi::AsyncAssetCache<QString, int> cache(
      [](const QString &key) { return key.size(); },
      1, 1);

  QList<QString> ready;
  cache.setReadyHandler([&ready](const QString &key, int) { ready.append(key); });

  cache.request(QStringLiteral("first"));
  QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 1, 3000);
  cache.request(QStringLiteral("second"));
  QTRY_COMPARE_WITH_TIMEOUT(ready.size(), 2, 3000);

  QVERIFY(!cache.contains(QStringLiteral("first")));
  QVERIFY(cache.contains(QStringLiteral("second")));
}

void AsyncAssetCacheTest::peekReturnsOwnedValueWithoutStartingALoad() {
  int loads = 0;
  CommonUi::AsyncAssetCache<QString, int> cache(
      [&loads](const QString &) {
        ++loads;
        return 1;
      },
      8, 1);
  cache.insert(QStringLiteral("cached"), 17);

  const auto value = cache.peek(QStringLiteral("cached"));
  QVERIFY(value.has_value());
  QCOMPARE(*value, 17);
  QVERIFY(!cache.peek(QStringLiteral("missing")).has_value());
  QCOMPARE(loads, 0);

  cache.invalidate(QStringLiteral("cached"));
  QVERIFY(!cache.peek(QStringLiteral("cached")).has_value());
  QCOMPARE(*value, 17);
}

void AsyncAssetCacheTest::reportsLoaderFailures() {
  CommonUi::AsyncAssetCache<QString, int> cache(
      [](const QString &) -> int { throw std::runtime_error("boom"); },
      8, 1);

  QString errorKey;
  QString errorMessage;
  cache.setErrorHandler([&errorKey, &errorMessage](const QString &key, const QString &message) {
    errorKey = key;
    errorMessage = message;
  });

  cache.request(QStringLiteral("bad"));
  QTRY_COMPARE_WITH_TIMEOUT(errorMessage, QStringLiteral("boom"), 3000);
  QCOMPARE(errorKey, QStringLiteral("bad"));
  QVERIFY(!cache.contains(QStringLiteral("bad")));
  QCOMPARE(cache.pendingCount(), 0);
}

QTEST_MAIN(AsyncAssetCacheTest)
#include "async_asset_cache_test.moc"
