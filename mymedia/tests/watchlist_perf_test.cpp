#include "mock_http_server.h"
#include "test_environment.h"
#include "support/test_support.h"
#include "support/widget_harness.h"
#include "core/config.h"
#include "watchlist/watchlistclient.h"
#include "watchlist/watchlistmodel.h"

#include <common-qt/prelude.h>
#include <QSignalSpy>
#include <QtTest>

#include <atomic>

namespace {

QByteArray readFileBytes(const QString &path) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  return file.readAll();
}

} // namespace

/// Performance and coalescing invariants for the watchlist model and client.
class WatchlistPerfTest : public QObject, public TestEnvironment {
  Q_OBJECT

private slots:
  void initTestCase() { TestEnvironment::init(); }

  void setShowsAppliesDaemonLocalPaths();
  void pendingCountFollowsCachedRuleEvaluations();
  void noOpRefreshSkipsModelReset();
  void torrentPlaybackIdentityRefreshIsNotDroppedAsNoOp();
  void sourceRowsStayUnfilteredWhenProxyIsFiltered();
  void localFolderForDoesNotTreatHistoryAsAvailability();
  void localFolderSortKeepsAvailableItemsFirst();

  void widgetRefreshDoesNotRewriteCacheTwice();
  void clientCoalescesRapidRevisions();

};

void WatchlistPerfTest::setShowsAppliesDaemonLocalPaths() {
  WatchlistModel model;
  installModelTester(&model);
  // These assertions read row 0 directly; keep every seeded title visible.
  model.setSortByRecentlyWatched(false);
  MediaItem show = makeShow("tt_wb", "Example Series D", 1, 1);
  const QString serverPath = QStringLiteral("/media/Example Series D");
  show.localPath = serverPath;
  model.setShows({show});

  QCOMPARE(model.showAt(0)->localPath, serverPath);
  QCOMPARE(model.data(model.index(0, 0), WatchlistModel::LocalFolderRole).toString(), serverPath);

  // A cleared path means the media is gone; the badge must clear rather than
  // survive the refresh.
  MediaItem refreshed = show;
  refreshed.localPath.clear();
  model.setShows({refreshed});
  QVERIFY(model.showAt(0)->localPath.isEmpty());

}

void WatchlistPerfTest::pendingCountFollowsCachedRuleEvaluations() {
  RuleEngine::instance().resetToDefaults();
  WatchlistModel model;
  installModelTester(&model);
  model.setShows({makeShow("tt_a", "Fresh Show", 0, 1), makeShow("tt_b", "Finished Show", 2, 2)});
  QCOMPARE(model.pendingCount(), 1);

  model.setProgress("tt_a", 1, true);
  QCOMPARE(model.pendingCount(), 0);

  model.setProgress("tt_b", 0, false);
  QCOMPARE(model.pendingCount(), 1);

}

void WatchlistPerfTest::localFolderForDoesNotTreatHistoryAsAvailability() {
  WatchlistModel model;
  model.setMarkedFolders({QDir::tempPath() + QStringLiteral("/mymedia-never-created")});
  model.setSortByRecentlyWatched(false);

  MediaItem show = makeShow("tt_gone", "Gone Show", 1, 1);
  const QString missing = QDir::tempPath() +
                          QStringLiteral("/mymedia-never-created/Gone Show/Gone S01E01.mkv");
  QVERIFY(!QFileInfo::exists(missing));
  show.lastWatchedPath = missing;
  model.setShows({show});

  // A deleted file remains useful playback history, but does not prove that
  // the title is still available locally.
  QCOMPARE(model.data(model.index(0, 0), WatchlistModel::LocalFolderRole).toString(),
           QString());
  QVERIFY(model.localFolderFor(*model.showAt(0)).isEmpty());

}

void WatchlistPerfTest::localFolderSortKeepsAvailableItemsFirst() {
  WatchlistModel model;
  model.setSortByRecentlyWatched(false);
  model.setSortByAddedDate(false);
  model.setSortByModifiedDate(false);

  MediaItem unavailable = makeShow("tt_no_local", "Unavailable", 1, 1);
  MediaItem available = makeShow("tt_has_local", "Available", 1, 1);
  available.localPath = QStringLiteral("/missing-media/Available");
  model.setShows({unavailable, available});

  QCOMPARE(model.showAt(0)->id, QStringLiteral("tt_has_local"));
  QCOMPARE(model.data(model.index(0, 0), WatchlistModel::LocalFolderRole).toString(),
           QStringLiteral("/missing-media/Available"));

}

void WatchlistPerfTest::noOpRefreshSkipsModelReset() {
  WatchlistModel model;
  installModelTester(&model);
  const QList<MediaItem> shows{makeShow("tt_a", "Alpha", 1, 2), makeShow("tt_b", "Beta", 2, 2)};
  model.setShows(shows);

  const QStringList before = idsOf(model);

  QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
  QVERIFY(resetSpy.isValid());
  model.setShows(QList<MediaItem>{shows.at(1), shows.at(0)});
  QCOMPARE(resetSpy.count(), 0);
  QCOMPARE(idsOf(model), before);

  MediaItem changed = shows.at(0);
  changed.progress = 2;
  model.setShows(QList<MediaItem>{changed, shows.at(1)});
  QCOMPARE(resetSpy.count(), 1);

}

void WatchlistPerfTest::torrentPlaybackIdentityRefreshIsNotDroppedAsNoOp() {
  WatchlistModel model;
  installModelTester(&model);
  model.setSortByRecentlyWatched(false);
  MediaItem show = makeShow("tt_torrent_identity", "Streamed Show", 1, 1);
  model.setShows({show});


  QSignalSpy resetSpy(&model, &QAbstractItemModel::modelReset);
  QVERIFY(resetSpy.isValid());

  show.torrentLastWatchedSource = QStringLiteral("http://127.0.0.1:8090/stream");
  show.torrentLastWatchedHash = QStringLiteral("new-info-hash");
  show.torrentLastWatchedFileID = 42;
  model.setShows({show});

  QCOMPARE(resetSpy.count(), 1);
  const MediaItem *updated = model.showById(show.id);
  QVERIFY(updated);
  QCOMPARE(updated->torrentLastWatchedSource, show.torrentLastWatchedSource);
  QCOMPARE(updated->torrentLastWatchedHash, show.torrentLastWatchedHash);
  QCOMPARE(updated->torrentLastWatchedFileID.value_or(0), 42);

}

void WatchlistPerfTest::sourceRowsStayUnfilteredWhenProxyIsFiltered() {
  WatchlistModel model;
  model.setSortByRecentlyWatched(false);
  model.setShows({makeShow("tt_alpha", "Alpha", 1, 1),
                  makeShow("tt_beta", "Beta", 1, 1),
                  makeShow("tt_gamma", "Gamma", 1, 1)});
  model.setFilter(QStringLiteral("Gamma"));

  QCOMPARE(model.rowCount(), 1);
  QCOMPARE(model.data(model.index(0, 0), Qt::DisplayRole).toString(), QStringLiteral("Gamma"));

  const QAbstractItemModel *source = model.sourceModel();
  QVERIFY(source);
  QCOMPARE(source->rowCount(), 3);
  QStringList sourceTitles;
  for (int row = 0; row < source->rowCount(); ++row) {
    sourceTitles.append(source->data(source->index(row, 0), Qt::DisplayRole).toString());
  }
  sourceTitles.sort(Qt::CaseInsensitive);
  QCOMPARE(sourceTitles, QStringList({QStringLiteral("Alpha"), QStringLiteral("Beta"),
                                      QStringLiteral("Gamma")}));

}

void WatchlistPerfTest::widgetRefreshDoesNotRewriteCacheTwice() {
  WatchlistCacheFileGuard cacheGuard;
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem cached = makeShow("tt_cache_sentinel", "Cached Sentinel", 1, 1);
  h.client->cacheShows({cached});
  QVERIFY2(writeShowToDir(h.config.watchlistDir, cached), "failed to seed show for cache test");
  h.loadAndShow({cached}, -1, false);
  QVERIFY(!readFileBytes(watchlistCacheFilePath()).isEmpty());

  // the widget's refresh broadcast updates the in-memory view only; the client owns persistence
  MediaItem serverShow = makeShow("tt_from_server", "From Server", 1, 1);
  h.loadAndShow({serverShow}, -1, false);

  const QByteArray persisted = readFileBytes(watchlistCacheFilePath());
  const QJsonDocument document = QJsonDocument::fromJson(persisted);
  QVERIFY(document.isArray());
  QCOMPARE(document.array().size(), 1);
  QCOMPARE(document.array().first().toObject().value("id").toString(),
           QStringLiteral("tt_cache_sentinel"));

  QCOMPARE(h.client->cachedActiveShows().size(), 1);
  QCOMPARE(h.client->cachedActiveShows().first().id, QStringLiteral("tt_from_server"));
}

void WatchlistPerfTest::clientCoalescesRapidRevisions() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseDelayMs = 120;
  std::atomic_int itemRequests{0};
  server.responseHandler = [&itemRequests](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      const int request = ++itemRequests;
      const QByteArray body = request == 1
                                  ? R"json([{"id":"tt_rev","title":"Old revision","added_at":"2026-01-01T12:00:00Z"}])json"
                                  : R"json([{"id":"tt_rev","title":"Latest revision","added_at":"2026-01-01T12:00:00Z"}])json";
      const QByteArray revision = request == 1 ? "revision-0" : "revision-5";
      return jsonResponse(body, "X-Watchlist-Revision: " + revision + "\r\n");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = QDir::tempPath() + QStringLiteral("/mymedia-perf-revisions-") +
                        QString::number(QCoreApplication::applicationPid());
  WatchlistClient client(config);
  QSignalSpy completed(&client, &WatchlistClient::showsFetchCompleted);
  QVERIFY(completed.isValid());

  for (int i = 0; i < 6; ++i) {
    client.fetchShowsForRevision(QStringLiteral("revision-%1").arg(i));
  }

  QTRY_VERIFY_WITH_TIMEOUT(completed.count() >= 2, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(client.cachedActiveShows().size(), 1, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(client.cachedActiveShows().first().title,
                            QStringLiteral("Latest revision"), 5000);

  // newest revision wins: 1 in-flight + 1 coalesced follow-up, not one per event
  const int requests = server.requestCount("GET", "/api/items?include_trash=true");
  QCOMPARE(requests, 2);
  QCOMPARE(client.cachedActiveShows().size(), 1);
}

QTEST_MAIN(WatchlistPerfTest)
#include "watchlist_perf_test.moc"
