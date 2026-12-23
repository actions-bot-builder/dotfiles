// Watchlist client integration tests against a local mock daemon, including
// cache reconciliation, offline edits, and event-stream recovery.
#include "core/config.h"
#include "core/imdbapi.h"
#include "core/models.h"
#include "core/watchlistcache.h"
#include "mock_http_server.h"
#include "support/test_support.h"
#include "test_environment.h"
#include "watchlist/watchlistclient.h"
#include "watchlist/watchlistpoller.h"
#include <QHash>
#include <QSignalSpy>
#include <QUrl>
#include <QUrlQuery>
#include <QThread>
#include <QtTest>
#include <common-qt/json_store.h>
#include <common-qt/widgets.h>

#include <atomic>

namespace {

class FailingPendingEditStore : public WatchlistCache::Store {
public:
  bool exists(const QString &) const override { return false; }
  QByteArray read(const QString &) const override { return {}; }
  bool write(const QString &, const QByteArray &) const override {
    return false;
  }
};

class CountingStore : public WatchlistCache::Store {
public:
  bool exists(const QString &path) const override { return m_files.contains(path); }
  QByteArray read(const QString &path) const override { return m_files.value(path); }
  bool write(const QString &path, const QByteArray &data) const override {
    ++writes;
    m_files.insert(path, data);
    return true;
  }

  mutable int writes = 0;
  mutable QHash<QString, QByteArray> m_files;
};

} // namespace

class WatchlistClientTest : public QObject, public TestEnvironment {
  Q_OBJECT

private slots:
  void initTestCase() { init(); }
  void clientAniListCallsUseDaemonEndpoints();
  void clientFetchesAniListAiringSchedule();
  void clientRestoresReadOnlyFirstPaintCache();
  void clientDoesNotLoopOnFailedRevisionFetch();
  void clientRepeatedRevisionRetriesAfterFailedFetch();
  void clientOfflineMutationsPersistAcrossRestart();
  void clientTitleUpdateKeepsTrashedShows();
  void clientFetchShowsParsesHttpModelCorrectly();
  void clientBatchUpdateShowsPostsOptionsAndReturnsCount();
  void clientBatchUpdatePreviewUsesTheDaemonPlan();
  void clientMetadataPreviewParsesDaemonPayload();
  void providerCoverCacheIsSeparateAndWinsOverStaleImdbPoster();
  void posterCacheLivesOutsideUserConfigDirectory();
  void clientIgnoreToggleKeepsCachedIgnoredIdsInSync();
  void clientRefusedIgnoreToggleRollsBackTheCachedFlag();
  void clientMutationsSendExpectedPayloads();
  void addCatalogueItemRoutesVideoAndLibraryItems();
  void gatewayCountsAllPersistentOperationsForShutdown();
  void noOpIgnoredSyncDoesNotInvalidateSnapshot();
  void gatewayUnreachableReplyUsesZeroHttpStatus();
  void gatewayParsedSuccessReleasesRawBody();
  void addShowUsesLastAirDateForInitialWatchedAt();
  void clientMediaProgressMutations();
  void calendarSyncOutcomes_data();
  void calendarSyncOutcomes();
  void setWatchedSeasonDeselectCallsUnwatchEndpoint();
  void setWatchedSeasonBelowTotalDoesNotCompleteShow();
  void setWatchedSeasonPersistsPendingEditBeforeUpdatingCache();
  void updateTagsPreservesExistingMetadataOnDisk();
  void customOrderDebouncesAndFlushesLatestValue();
  void pendingCustomOrderSurvivesFailuresAndRestarts();
  void pendingCustomOrderSendsTheNewestAfterALateReply();
  void pendingCustomOrderStaysWithItsServer();
  void malformedPendingCustomOrderIsNotSent();
  void itemEditsSurviveServerFailuresAndRestart();
  void pendingEditsAreSentOneAtATimeAndKeepNewerEdit();
  void parkedEditKeepsItsPlaceAfterRetryableFailure();
  void pendingItemEditIsNotSentWhenOutboxSaveFails();
  void failedOutboxSaveSettlesLifecycleCompletions();
  void movieSynopsisRefreshWaitsForQueuedCreate();
  void tvCreateUsesDaemonMetadataRefresh();
  void legacyPendingItemEditsArePreservedAndNotSent();
  void operationIdReuseConflictKeepsPendingEdit();
  void definitivePatchRefusalReloadsAuthoritativeValue();
  void contractMismatch426KeepsPendingEditDurable();
  void refusedCreateKeepsNothingCached();
  void offlineLifecycleOpsReplayOnceAfterRestart();
  void queuedCommandDrainsAfterApiRecovery();
  void queuedCommandDrainsOnUnchangedSseRevision();
  void flushPendingRequestsStopsTheEventStream();
  void staleSnapshotDoesNotOverwriteLocalEdits();
  void acknowledgedEditInvalidatesConcurrentSnapshot();
  void deleteMutationReportsOutcome();
  void permanentDeleteDropsQueuedEditsForTheItem();
  void permanentDeleteKeepsAQueuedSoftDelete();
  void alreadyGoneItemNotFoundIsNotReported();
  void backgroundPollsDoNotReportFailures();
  void pollerPollsLanAndHealthOffTheGuiThread();
  void pollerReportsUnreachableDaemonAndStopsPromptly();
  void airingLookupsAlwaysGoToTheDaemon();
  void concurrentAiringLookupsCoalesce();
  void airingAnilistIdResolvesLatestThenFallbackAndMainRecord();
  void fetchShowsAndPrefetchedWatchOrdersShareOneSnapshotRequest();
  void fetchPlaylistsCoalescesConcurrentRequests();
  void refreshWatchOrderTrustsTheDaemonsResolution();
  void refreshWatchOrderKeepsLocalOverrides();
  void watchOrderSnapshotNotifiesOnce();
  void airingLookupNotFoundKeepsTheDaemonOnline();
  void imdbLookupsComeFromTheDaemon();
  void fetchFailureDoesNotRewriteCache();
  void clientMalformedItemSnapshotKeepsCachedShows();
  void clientMalformedWatchOrderSnapshotKeepsCachedRecords();
  void clientMalformedIgnoredListKeepsCachedIds();
  void clientMalformedCustomOrderKeepsCachedOrder();
  void imdbCorruptPosterCacheIsRefetched();
};

void WatchlistClientTest::gatewayCountsAllPersistentOperationsForShutdown() {
  WatchlistGateway gateway(QUrl(QStringLiteral("http://127.0.0.1:8787")));
  const QStringList writes{
      QStringLiteral("addIgnored"),
      QStringLiteral("removeIgnored"),
      QStringLiteral("createItem"),
      QStringLiteral("deleteItem"),
      QStringLiteral("batchUpdateShows"),
      QStringLiteral("patchItem"),
      // New non-GET operations must count without updating an allowlist.
      QStringLiteral("futureMutation"),
  };
  for (const QString &operation : writes) {
    gateway.callStarted(operation, QStringLiteral("POST"));
    QCOMPARE(gateway.pendingWrites(), 1);
    gateway.callFinished(operation, QStringLiteral("POST"));
    QCOMPARE(gateway.pendingWrites(), 0);
  }
  for (const QString &method : {QStringLiteral("PATCH"), QStringLiteral("PUT"),
                                QStringLiteral("DELETE")}) {
    gateway.callStarted(QStringLiteral("patchItem"), method);
    QCOMPARE(gateway.pendingWrites(), 1);
    gateway.callFinished(QStringLiteral("patchItem"), method);
    QCOMPARE(gateway.pendingWrites(), 0);
  }

  for (const QString &operation :
       {QStringLiteral("listItems"), QStringLiteral("getWatchOrder")}) {
    gateway.callStarted(operation, QStringLiteral("GET"));
    QCOMPARE(gateway.pendingWrites(), 0);
    gateway.callFinished(operation, QStringLiteral("GET"));
  }
  gateway.callStarted(QStringLiteral("runMaintenance"), QStringLiteral("POST"));
  QCOMPARE(gateway.pendingWrites(), 0);
  gateway.callFinished(QStringLiteral("runMaintenance"), QStringLiteral("POST"));
}

void WatchlistClientTest::gatewayUnreachableReplyUsesZeroHttpStatus() {
  WatchlistGateway gateway(QUrl(QString::fromLatin1(TestSupport::kOfflineApiUrl)));
  ApiCallResult received;
  bool completed = false;
  gateway.send(WatchlistApi::getHealth(), 2000, false,
               [&received, &completed](const ApiCallResult &result) {
                 received = result;
                 completed = true;
               });
  QTRY_VERIFY_WITH_TIMEOUT(completed, 3000);
  QCOMPARE(received.httpStatus, 0);
  QVERIFY(received.networkFailed());
  QVERIFY(received.failed());
}

void WatchlistClientTest::gatewayParsedSuccessReleasesRawBody() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) -> QByteArray {
    return httpResponse(200, "OK", R"({"status":"ok"})",
                        "Content-Type: application/json\r\n");
  };
  WatchlistGateway gateway(QUrl(server.apiUrl()));
  ApiCallResult received;
  bool completed = false;
  gateway.send(WatchlistApi::getHealth(), 2000, false,
               [&received, &completed](const ApiCallResult &result) {
                 received = result;
                 completed = true;
               });
  QTRY_VERIFY_WITH_TIMEOUT(completed, 3000);
  QVERIFY(received.body.isEmpty());
  QCOMPARE(received.body.capacity(), qsizetype{0});
  QCOMPARE(received.parsedJson().object().value(QStringLiteral("status")).toString(),
           QStringLiteral("ok"));
}

void WatchlistClientTest::airingLookupsAlwaysGoToTheDaemon() {
  // The daemon owns the airing cache (six hours, keyed by AniList id) and paces
  // AniList, so every card open is one daemon call and the GUI stores nothing.
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  int airingRequests = 0;
  server.responseHandler =
      [&airingRequests](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/anime/airing")) {
      ++airingRequests;
      return jsonResponse(R"json({
        "id": 213805,
        "title": "Example Series A Season 2",
        "status": "RELEASING",
        "format": "TV",
        "next": {"episode": 7, "airing_at": 1794495360, "time_until_airing": 154093},
        "upcoming": [{"episode": 7, "airing_at": 1794495360, "time_until_airing": 154093}]
      })json");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);

  AniListAiringSchedule first;
  bool firstDone = false;
  client.fetchAnimeAiring(
      QString(), 213805,
      [&first, &firstDone](bool success, const AniListAiringSchedule &s) {
        QVERIFY(success);
        first = s;
        firstDone = true;
      });
  QTRY_VERIFY_WITH_TIMEOUT(firstDone, 3000);
  QCOMPARE(airingRequests, 1);

  // Opening the same card again asks the daemon again: it answers from its own
  // cache, and the GUI never keeps a second, differently-aged copy.
  bool secondDone = false;
  client.fetchAnimeAiring(
      QString(), 213805,
      [&secondDone](bool success, const AniListAiringSchedule &s) {
        QVERIFY(success);
        QCOMPARE(s.upcoming.size(), 1);
        QCOMPARE(s.next->episode, 7);
        secondDone = true;
      });
  QTRY_VERIFY_WITH_TIMEOUT(secondDone, 3000);
  QCOMPARE(airingRequests, 2);

  WatchlistClient reloaded(config);
  bool reloadedDone = false;
  reloaded.fetchAnimeAiring(
      QString(), 213805,
      [&reloadedDone](bool success, const AniListAiringSchedule &s) {
        QVERIFY(success);
        QCOMPARE(s.id, quint64{213805});
        reloadedDone = true;
      });
  QTRY_VERIFY_WITH_TIMEOUT(reloadedDone, 3000);
  QCOMPARE(airingRequests, 3);

  const QString cachePath =
      QDir(QStandardPaths::writableLocation(
               QStandardPaths::GenericCacheLocation))
          .filePath(QStringLiteral("mymedia/anime_airing_cache.json"));
  QVERIFY2(!QFile::exists(cachePath),
           "the GUI must not persist a second airing cache");
}

void WatchlistClientTest::concurrentAiringLookupsCoalesce() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseDelayMs = 80;
  int airingRequests = 0;
  server.responseHandler =
      [&airingRequests](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/anime/airing")) {
      ++airingRequests;
      return jsonResponse(R"json({
        "id": 213805,
        "title": "Example Series A Season 2",
        "status": "RELEASING",
        "format": "TV",
        "next": {"episode": 7, "airing_at": 1794495360, "time_until_airing": 154093},
        "upcoming": [{"episode": 7, "airing_at": 1794495360, "time_until_airing": 154093}]
      })json");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);

  bool firstDone = false;
  bool secondDone = false;
  client.fetchAnimeAiring(
      QString(), 213805,
      [&firstDone](bool success, const AniListAiringSchedule &schedule) {
        QVERIFY(success);
        QCOMPARE(schedule.id, quint64{213805});
        firstDone = true;
      });
  client.fetchAnimeAiring(
      QString(), 213805,
      [&secondDone](bool success, const AniListAiringSchedule &schedule) {
        QVERIFY(success);
        QCOMPARE(schedule.id, quint64{213805});
        secondDone = true;
      });
  QTRY_VERIFY_WITH_TIMEOUT(firstDone && secondDone, 3000);
  QCOMPARE(airingRequests, 1);

  // Once settled a later open still asks the daemon; only concurrent calls share.
  bool thirdDone = false;
  client.fetchAnimeAiring(
      QString(), 213805,
      [&thirdDone](bool success, const AniListAiringSchedule &) {
        QVERIFY(success);
        thirdDone = true;
      });
  QTRY_VERIFY_WITH_TIMEOUT(thirdDone, 3000);
  QCOMPARE(airingRequests, 2);
}

void WatchlistClientTest::
    airingAnilistIdResolvesLatestThenFallbackAndMainRecord() {
  Config config;
  config.watchlistApiUrl = "http://127.0.0.1:1/api";
  WatchlistClient client(config);

  WatchOrderRecord parent;
  parent.watchlistId = QStringLiteral("tt_parent");
  parent.latestAiringAnilistId = 213805;
  WatchOrderRecord child;
  child.watchlistId = QStringLiteral("tt_child");
  child.mainWatchlistId = QStringLiteral("tt_parent");
  WatchOrderRecord fallback;
  fallback.watchlistId = QStringLiteral("tt_fallback");
  fallback.anilistId = 186497;
  client.cacheWatchOrderRecord(parent);
  client.cacheWatchOrderRecord(child);
  client.cacheWatchOrderRecord(fallback);

  QCOMPARE(client.airingAnilistIdFor(QStringLiteral("tt_child")),
           quint64{213805});
  QCOMPARE(client.airingAnilistIdFor(QStringLiteral("tt_fallback")),
           quint64{186497});
  QCOMPARE(client.airingAnilistIdFor(QStringLiteral("tt_missing")),
           quint64{0});
}

void WatchlistClientTest::
    fetchShowsAndPrefetchedWatchOrdersShareOneSnapshotRequest() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseDelayMs = 80;
  int itemsRequests = 0;
  int watchOrderRequests = 0;
  server.responseHandler =
      [&itemsRequests, &watchOrderRequests](
          const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      ++itemsRequests;
      return jsonResponse("[]");
    }
    if (req.method == "GET" &&
        req.path.startsWith("/api/anime/watch-orders")) {
      ++watchOrderRequests;
      return jsonResponse("[]");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  QSignalSpy showsDone(&client, &WatchlistClient::showsFetchCompleted);
  QSignalSpy ordersDone(&client, &WatchlistClient::watchOrdersUpdated);
  QVERIFY(showsDone.isValid());
  QVERIFY(ordersDone.isValid());

  client.fetchShows();
  client.fetchWatchOrders();
  QTRY_VERIFY_WITH_TIMEOUT(
      showsDone.count() >= 1 && ordersDone.count() >= 1, 5000);
  // Let any duplicate queued fetch settle before counting.
  QTest::qWait(150);
  QCOMPARE(itemsRequests, 1);
  QCOMPARE(watchOrderRequests, 1);
  QCOMPARE(showsDone.count(), 1);
  QCOMPARE(ordersDone.count(), 1);
}

void WatchlistClientTest::fetchPlaylistsCoalescesConcurrentRequests() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseDelayMs = 80;
  int playlistRequests = 0;
  server.responseHandler =
      [&playlistRequests](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path == QStringLiteral("/api/playlists")) {
      ++playlistRequests;
      return jsonResponse(R"json({"playlists": []})json");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);

  bool firstDone = false;
  bool secondDone = false;
  client.fetchPlaylists([&firstDone](bool success) {
    QVERIFY(success);
    firstDone = true;
  });
  client.fetchPlaylists([&secondDone](bool success) {
    QVERIFY(success);
    secondDone = true;
  });
  QTRY_VERIFY_WITH_TIMEOUT(firstDone && secondDone, 3000);
  QCOMPARE(playlistRequests, 1);

  bool thirdDone = false;
  client.fetchPlaylists([&thirdDone](bool success) {
    QVERIFY(success);
    thirdDone = true;
  });
  QTRY_VERIFY_WITH_TIMEOUT(thirdDone, 3000);
  QCOMPARE(playlistRequests, 2);
}

void WatchlistClientTest::backgroundPollsDoNotReportFailures() {
  QTemporaryDir tempDir;
  Config config;
  config.watchlistApiUrl = "http://127.0.0.1:1/api";
  config.watchlistDir = tempDir.filePath("watchlist");

  WatchlistClient client(config);
  QSignalSpy failures(&client, &WatchlistClient::requestFailed);
  QVERIFY(failures.isValid());

  client.fetchUntrackedMedia([](bool, const QList<UntrackedMediaEntry> &) {});
  client.flushPendingRequests(3000);
  QCOMPARE(failures.size(), 0);

  // A request the user asked for still reports its failure.
  client.fetchCustomOrder([](const QStringList &) {});
  QTRY_COMPARE_WITH_TIMEOUT(failures.size(), 1, 5000);
  QCOMPARE(failures.first().at(0).value<CommonUi::ApiErrorInfo>().endpoint,
           QStringLiteral("getCustomOrder"));
}

void WatchlistClientTest::pollerPollsLanAndHealthOffTheGuiThread() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path == "/api/lan/peers") {
      return jsonResponse(R"json([
        {"hostname": "host-a", "address": "192.0.2.5", "port": 18086, "serving": true},
        {"hostname": "", "address": "10.0.0.6", "port": 0, "serving": false}
      ])json");
    }
    if (req.method == "GET" && req.path == "/api/health") {
      return jsonResponse(R"json({
        "status": "degraded",
        "skipped_events": 4,
        "jobs": [
          {"name": "tvmaze", "status": "failing",
           "message": "TVmaze request failed: HTTP 503",
           "consecutive_failures": 3, "failing_since": "2020-11-15T04:00:00Z"},
          {"name": "", "status": "ok"}
        ]
      })json");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WatchlistPoller poller;
  QVERIFY2(poller.findChildren<QThread *>().isEmpty(),
           "polls must run asynchronously on the GUI event loop without a worker thread");
  poller.setApiRoot(QUrl(server.apiUrl()));

  QSignalSpy peers(&poller, &WatchlistPoller::peersReceived);
  QSignalSpy health(&poller, &WatchlistPoller::healthReceived);
  QVERIFY(peers.isValid());
  QVERIFY(health.isValid());

  poller.pollPeers();
  poller.pollHealth();
  // QNetworkAccessManager completes asynchronously on the GUI event loop.
  QCOMPARE(peers.size(), 0);
  QCOMPARE(health.size(), 0);

  QTRY_COMPARE_WITH_TIMEOUT(peers.size(), 1, 5000);
  const QList<WatchlistLANPeer> reportedPeers =
      peers.first().at(0).value<QList<WatchlistLANPeer>>();
  QCOMPARE(reportedPeers.size(), 1);
  QCOMPARE(reportedPeers.first().hostname, QStringLiteral("host-a"));
  QCOMPARE(reportedPeers.first().address, QStringLiteral("192.0.2.5"));
  QCOMPARE(reportedPeers.first().port, 18086);
  QVERIFY(reportedPeers.first().serving);

  QTRY_COMPARE_WITH_TIMEOUT(health.size(), 1, 5000);
  QCOMPARE(health.first().at(0).toInt(), 4);
  QCOMPARE(health.first().at(1).toString(), QStringLiteral("degraded"));
  const QList<WatchlistJobHealth> jobs =
      health.first().at(2).value<QList<WatchlistJobHealth>>();
  QCOMPARE(jobs.size(), 1);
  QCOMPARE(jobs.first().name, QStringLiteral("tvmaze"));
  QCOMPARE(jobs.first().status, QStringLiteral("failing"));
  QCOMPARE(jobs.first().message,
           QStringLiteral("TVmaze request failed: HTTP 503"));
  QCOMPARE(jobs.first().consecutiveFailures, 3);
  QVERIFY(jobs.first().failingSince.isValid());
}

void WatchlistClientTest::pollerReportsUnreachableDaemonAndStopsPromptly() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  // A peer that accepts the connection but never answers: the poll must give
  // up rather than wait forever, but shutdown must not wait for it at all.
  server.responseDelayMs = 5000;

  QElapsedTimer shutdown;
  {
    WatchlistPoller poller;
    poller.setApiRoot(QUrl(server.apiUrl()));
    QSignalSpy peers(&poller, &WatchlistPoller::peersReceived);
    QVERIFY(peers.isValid());
    poller.pollPeers();
    // The server records the request before it answers, so this is the
    // observable hand-off rather than a guessed delay.
    QTRY_COMPARE_WITH_TIMEOUT(server.receivedRequests.size(), 1, 3000);
    shutdown.start();
  }
  QVERIFY2(shutdown.elapsed() < 1500,
           "a poll in flight must be aborted on shutdown, not waited out");

  WatchlistPoller offline;
  offline.setApiRoot(QUrl(QStringLiteral("http://127.0.0.1:1/api")));
  QSignalSpy unavailable(&offline, &WatchlistPoller::peersUnavailable);
  QSignalSpy healthUnavailable(&offline, &WatchlistPoller::healthUnavailable);
  QVERIFY(unavailable.isValid());
  QVERIFY(healthUnavailable.isValid());

  QElapsedTimer refused;
  refused.start();
  offline.pollPeers();
  offline.pollHealth();
  QTRY_COMPARE_WITH_TIMEOUT(unavailable.size(), 1, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(healthUnavailable.size(), 1, 5000);
  // A refused connection is reported at once instead of after the timeout.
  QVERIFY(refused.elapsed() < 4000);
}

void WatchlistClientTest::clientAniListCallsUseDaemonEndpoints() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/reading/search")) {
      return jsonResponse(R"json([{
        "id": "al:novel:42",
        "format": "NOVEL",
        "title": "Example Novel Y",
        "cover_url": "https://example.test/example-novel-y.png",
        "description": "A reader discovers an unfamiliar world.",
        "status": "Running",
        "start_date": "2020-07-30",
        "chapters": 0,
        "volumes": 16,
        "genres": ["Adventure", "Fantasy"]
      }])json");
    }
    if (req.method == "GET" &&
        req.path.startsWith("/api/anime/recommendations")) {
      return jsonResponse(R"json([{
        "id": 930061,
        "id_mal": 930061,
        "title": "Example Series R",
        "title_romaji": "Example Series R Original",
        "title_english": "Example Series R",
        "cover_image_url": "https://example.test/example-series-r.png",
        "average_score": 90,
        "rating": 142,
        "format": "TV",
        "site_url": "https://anilist.co/anime/930061",
        "genres": ["Action", "Adventure"]
      }])json");
    }
    if (req.method == "POST" &&
        req.path.startsWith("/api/anime/watch-order/check")) {
      return jsonResponse(R"json({"updated_count": 3})json");
    }
    if (req.method == "GET" && req.path.startsWith("/api/anime/watch-order")) {
      return jsonResponse(R"json({
        "anilist_id": 101,
        "watchlist_id": "tt_franchise",
        "title": "Franchise",
        "items": [
          {
            "id": 101,
            "title_romaji": "Franchise",
            "title_english": "Franchise",
            "site_url": "https://anilist.co/anime/101",
            "format": "TV",
            "episodes": 12,
            "status": "FINISHED",
            "start_date": "2018-01-01",
            "cover_image": "cover",
            "section": "main",
            "new": false
          },
          {
            "id": 102,
            "title_romaji": "Franchise Manga",
            "title_english": "Franchise Manga",
            "site_url": "https://anilist.co/manga/102",
            "format": "MANGA",
            "status": "RELEASING",
            "start_date": "2017-01-01",
            "cover_image": "cover",
            "section": "reading",
            "new": true,
            "linked_watchlist_id": "al:manga:102"
          }
        ]
      })json");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);

  bool readingDone = false;
  client.searchReadingMedia(
      QStringLiteral("example-novel-y"), true,
      [&readingDone](bool success,
                     const QList<AniListMediaSearchResult> &results) {
        QVERIFY(success);
        QCOMPARE(results.size(), 1);
        QCOMPARE(results.first().id, QStringLiteral("al:novel:42"));
        QCOMPARE(results.first().title, QStringLiteral("Example Novel Y"));
        QCOMPARE(results.first().volumes, 16);
        QCOMPARE(results.first().genres, QStringList({"Adventure", "Fantasy"}));
        readingDone = true;
      });
  QTRY_VERIFY_WITH_TIMEOUT(readingDone, 3000);
  const QString readingRequest = server.receivedRequests.first().path;
  QVERIFY(readingRequest.contains(QStringLiteral("q=example-novel-y")));
  QVERIFY(readingRequest.contains(QStringLiteral("format=novel")));

  bool recommendationsDone = false;
  client.fetchRecommendations(
      QStringLiteral("Example Series R"), 0,
      [&recommendationsDone](bool success,
                             const QList<AniListRecommendation> &results) {
        QVERIFY(success);
        QCOMPARE(results.size(), 1);
        QCOMPARE(results.first().id, quint64{930061});
        QCOMPARE(results.first().rating, 142);
        QCOMPARE(results.first().coverImageMediumUrl,
                 QStringLiteral("https://example.test/example-series-r.png"));
        recommendationsDone = true;
      });
  QTRY_VERIFY_WITH_TIMEOUT(recommendationsDone, 3000);
  QVERIFY(server.receivedRequests.last().path.contains(
      QStringLiteral("title=Example%20Series%20R")));

  // A known AniList id skips the daemon's title search.
  bool knownIdDone = false;
  client.fetchRecommendations(
      QStringLiteral("Example Series R"), 930061,
      [&knownIdDone](bool success, const QList<AniListRecommendation> &) {
        QVERIFY(success);
        knownIdDone = true;
      });
  QTRY_VERIFY_WITH_TIMEOUT(knownIdDone, 3000);
  QVERIFY(server.receivedRequests.last().path.contains(
      QStringLiteral("id=930061")));

  bool watchOrderDone = false;
  client.fetchWatchOrder(
      QStringLiteral("Franchise"), QStringLiteral("tt_franchise"), false,
      [&watchOrderDone](bool success, const WatchOrderRecord &record) {
        QVERIFY(success);
        QCOMPARE(record.anilistId, quint64{101});
        QCOMPARE(record.watchlistId, QStringLiteral("tt_franchise"));
        QCOMPARE(record.entries.size(), 2);
        QCOMPARE(record.entries.first().section, WatchOrderSection::Main);
        QCOMPARE(record.entries.last().section, WatchOrderSection::Reading);
        QVERIFY(record.entries.last().isNew);
        QCOMPARE(record.entries.last().linkedWatchlistId,
                 QStringLiteral("al:manga:102"));
        watchOrderDone = true;
      });
  QTRY_VERIFY_WITH_TIMEOUT(watchOrderDone, 3000);
  QVERIFY(server.receivedRequests.last().path.contains(
      QStringLiteral("id=tt_franchise")));
  QVERIFY(!server.receivedRequests.last().path.contains(
      QStringLiteral("force=true")));

  // Refreshing asks the daemon to bypass its stored record and re-fetch
  // AniList.
  bool forcedDone = false;
  client.fetchWatchOrder(QStringLiteral("Franchise"),
                         QStringLiteral("tt_franchise"), true,
                         [&forcedDone](bool success, const WatchOrderRecord &) {
                           QVERIFY(success);
                           forcedDone = true;
                         });
  QTRY_VERIFY_WITH_TIMEOUT(forcedDone, 3000);
  QVERIFY(server.receivedRequests.last().path.contains(
      QStringLiteral("force=true")));

  // The bulk check is one daemon call; the daemon paces AniList itself.
  bool checkDone = false;
  client.checkAnimeWatchOrders(false,
                               [&checkDone](bool success, int updatedCount,
                                            const QStringList &failures) {
                                 QVERIFY(success);
                                 QCOMPARE(updatedCount, 3);
                                 QVERIFY(failures.isEmpty());
                                 checkDone = true;
                               });
  QTRY_VERIFY_WITH_TIMEOUT(checkDone, 3000);
  QCOMPARE(server.receivedRequests.last().method, QStringLiteral("POST"));
  QCOMPARE(server.receivedRequests.last().path,
           QStringLiteral("/api/anime/watch-order/check"));
  const QJsonObject checkBody = server.lastBody("/api/anime/watch-order/check");
  QVERIFY(checkBody.contains(QStringLiteral("force")));
  QCOMPARE(checkBody.value(QStringLiteral("force")).toBool(), false);
}

void WatchlistClientTest::clientFetchesAniListAiringSchedule() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/anime/airing")) {
      return jsonResponse(R"json({
        "id": 213805,
        "id_mal": 64534,
        "title": "Example Series A Season 2",
        "status": "RELEASING",
        "format": "TV",
        "episodes": null,
        "next": {"episode": 7, "airing_at": 1794495360, "time_until_airing": 154093},
        "upcoming": [
          {"episode": 7, "airing_at": 1794495360, "time_until_airing": 154093},
          {"episode": 8, "airing_at": 1795100160, "time_until_airing": 758893}
        ]
      })json");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);

  bool done = false;
  client.fetchAnimeAiring(
      QStringLiteral("Example Series A Season 2"), 0,
      [&done](bool success, const AniListAiringSchedule &schedule) {
        QVERIFY(success);
        QCOMPARE(schedule.id, quint64{213805});
        QCOMPARE(schedule.idMal, quint64{64534});
        QCOMPARE(schedule.title, QStringLiteral("Example Series A Season 2"));
        // AniList has no announced total while the show is airing.
        QCOMPARE(schedule.episodes, 0);
        QVERIFY(schedule.next.has_value());
        QCOMPARE(schedule.next->episode, 7);
        QCOMPARE(schedule.next->airingAt, qint64{1794495360});
        QCOMPARE(schedule.next->airDate(),
                 QDateTime::fromSecsSinceEpoch(1794495360).toUTC());
        QCOMPARE(schedule.upcoming.size(), 2);
        QCOMPARE(schedule.announcedEpisode(), 8);
        QVERIFY(!schedule.isEmpty());
        done = true;
      });
  QTRY_VERIFY_WITH_TIMEOUT(done, 3000);
  const QUrl requestUrl =
      QUrl::fromEncoded((QByteArrayLiteral("http://localhost") +
                         server.receivedRequests.last().path.toUtf8()));
  QCOMPARE(QUrlQuery(requestUrl).queryItemValue(QStringLiteral("title")),
           QStringLiteral("Example Series A Season 2"));

  // Nothing to look up reports failure instead of asking the daemon.
  bool emptyDone = false;
  client.fetchAnimeAiring(
      QString(), 0, [&emptyDone](bool success, const AniListAiringSchedule &) {
        QVERIFY(!success);
        emptyDone = true;
      });
  QVERIFY(emptyDone);
}

void WatchlistClientTest::clientRestoresReadOnlyFirstPaintCache() {
  Config config;
  config.watchlistApiUrl = "http://127.0.0.1:1/api";
  WatchlistClient writer(config);
  MediaItem cached = makeShow("tt9999999", "Cached First Paint", 1, 2);
  writer.cacheShows({cached});

  WatchlistClient reader(config);
  QSignalSpy loaded(&reader, &WatchlistClient::showsLoaded);
  QVERIFY(loaded.isValid());
  reader.loadCachedShows();

  QCOMPARE(loaded.size(), 1);
  const auto shows = qvariant_cast<QList<MediaItem>>(loaded.first().first());
  QCOMPARE(shows.size(), 1);
  QCOMPARE(shows.first().title, QStringLiteral("Cached First Paint"));
}

void WatchlistClientTest::clientDoesNotLoopOnFailedRevisionFetch() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return httpResponse(503, "Service Unavailable", "{}",
                        "Content-Type: application/json\r\n");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  QSignalSpy completed(&client, &WatchlistClient::showsFetchCompleted);
  QVERIFY(completed.isValid());
  client.fetchShowsForRevision(QStringLiteral("revision-2"));

  QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 3000);
  QTest::qWait(100);
  QCOMPARE(server.receivedRequests.size(), 1);
}

void WatchlistClientTest::clientRepeatedRevisionRetriesAfterFailedFetch() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  int showFetches = 0;
  server.responseHandler = [&showFetches](const MockHttpServer::Request &req) {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      ++showFetches;
      if (showFetches == 1) {
        return httpResponse(503, "Service Unavailable", "{}",
                            "Content-Type: application/json\r\n");
      }
      const QByteArray body =
          R"json([{"id":"tt_rev_retry","type":"show","title":"R2 MediaItem","added_at":"2020-01-01T12:00:00Z"}])json";
      return jsonResponse(body, "X-Watchlist-Revision: r2\r\n");
    }
    return QByteArray("[]");
  };

  WatchlistCacheFileGuard cacheGuard;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  client.cacheShows({makeShow("tt_rev_retry", "Old MediaItem", 1, 1)});
  QSignalSpy completed(&client, &WatchlistClient::showsFetchCompleted);
  QVERIFY(completed.isValid());

  client.fetchShowsForRevision(QStringLiteral("r2"));
  QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 1, 3000);
  QCOMPARE(completed.first().at(1).toBool(), false);
  QCOMPARE(showFetches, 1);

  client.fetchShowsForRevision(QStringLiteral("r2"));
  QTRY_COMPARE_WITH_TIMEOUT(completed.size(), 2, 3000);
  QCOMPARE(completed.last().at(1).toBool(), true);
  QCOMPARE(showFetches, 2);

  const QList<MediaItem> shows = client.cachedActiveShows();
  QCOMPARE(shows.size(), 1);
  QCOMPARE(shows.first().title, QStringLiteral("R2 MediaItem"));
}

void WatchlistClientTest::clientOfflineMutationsPersistAcrossRestart() {
  WatchlistCacheFileGuard cacheGuard;
  Config config;
  config.watchlistApiUrl = "http://127.0.0.1:1/api";

  MediaItem noteShow = makeShow("tt_offline_note", "Original Title", 1, 1);
  MediaItem deleteShow = makeShow("tt_offline_delete", "Delete Me", 1, 1);
  MediaItem restoreShow = makeShow("tt_offline_restore", "Restore Me", 1, 1);
  restoreShow.isDeleted = true;

  WatchlistClient client(config);
  client.cacheShows({noteShow, deleteShow, restoreShow});
  QSignalSpy failures(&client, &WatchlistClient::requestFailed);
  QVERIFY(failures.isValid());

  client.updateNotes(noteShow.id, QStringLiteral("Offline note"));
  client.deleteShow(deleteShow.id);
  client.restoreShow(restoreShow.id);
  QTRY_COMPARE_WITH_TIMEOUT(failures.size(), 3, 3000);

  WatchlistClient reloaded(config);
  QSignalSpy loaded(&reloaded, &WatchlistClient::showsLoaded);
  reloaded.loadCachedShows();
  QCOMPARE(loaded.size(), 1);

  const QList<MediaItem> shows = reloaded.cachedShows();
  QCOMPARE(shows.size(), 3);
  bool foundNote = false;
  bool foundDelete = false;
  bool foundRestore = false;
  for (const MediaItem &show : shows) {
    if (show.id == noteShow.id) {
      foundNote = true;
      QCOMPARE(show.notes, QStringLiteral("Offline note"));
    } else if (show.id == deleteShow.id) {
      foundDelete = true;
      QVERIFY(show.isDeleted);
    } else if (show.id == restoreShow.id) {
      foundRestore = true;
      QVERIFY(!show.isDeleted);
    }
  }
  QVERIFY(foundNote);
  QVERIFY(foundDelete);
  QVERIFY(foundRestore);
}

void WatchlistClientTest::clientTitleUpdateKeepsTrashedShows() {
  WatchlistCacheFileGuard cacheGuard;
  Config config;
  config.watchlistApiUrl = "http://127.0.0.1:1/api";

  MediaItem active = makeShow("tt_title_active", "Old Title", 1, 1);
  MediaItem trashed = makeShow("tt_title_trashed", "Trashed Title", 1, 1);
  trashed.isDeleted = true;

  WatchlistClient client(config);
  client.cacheShows({active, trashed});
  QSignalSpy failures(&client, &WatchlistClient::requestFailed);
  QVERIFY(failures.isValid());

  client.updateTitle(active.id, QStringLiteral("Renamed Title"));
  QCOMPARE(client.cachedActiveShows().size(), 1);
  QCOMPARE(client.cachedTrash().size(), 1);
  QCOMPARE(client.cachedTrash().first().id, trashed.id);
  QTRY_COMPARE_WITH_TIMEOUT(failures.size(), 1, 3000);

  WatchlistClient reloaded(config);
  reloaded.loadCachedShows();
  QCOMPARE(reloaded.cachedActiveShows().size(), 1);
  QCOMPARE(reloaded.cachedTrash().size(), 1);
  QCOMPARE(reloaded.cachedActiveShows().value(0).title,
           QStringLiteral("Renamed Title"));
  QCOMPARE(reloaded.cachedTrash().first().id, trashed.id);
}

void WatchlistClientTest::clientFetchShowsParsesHttpModelCorrectly() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));

  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      return R"json([
        {
          "id": "tt9900001",
          "title": "Example Series B",
          "added_at": "2020-01-01T12:00:00Z",
          "tvmaze_id": 700006,
          "progress": 7,
          "total_units": 8,
          "progress_updated_at": "2020-10-05T18:30:00Z",
          "next_release_date": "2020-11-20",
          "next_release_unit": 9,
          "last_air_date": "2020-05-19",
          "status": "Ended",
          "notes": "Epic fantasy",
          "type": "tv",
          "local_path": "/media/Example Series B",
          "is_backlog": false,
          "collection": "Epics",
          "poster_status": "review",
          "last_read": "2020-09-30",
          "kindle_ignored": true,
          "tags": ["FANTASY", "DRAMA"],
          "synopsis": "Noble families compete for influence across a fictional realm."
        },
        {
          "id": "tt9900002",
          "title": "Example Novel C: Part Two",
          "added_at": "2020-02-01T10:00:00Z",
          "type": "movie",
          "is_backlog": true,
          "completed_at": "2020-02-15T20:00:00Z",
          "notes": "IMAX screening",
          "tags": ["SCI-FI"],
          "synopsis": "A young leader joins desert communities to protect their world."
        }
      ])json";
    }
    return "[]";
  };

  QTemporaryDir tempDir;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");

  WatchlistClient client(config);
  QSignalSpy spy(&client, &WatchlistClient::showsLoaded);
  client.fetchShows();

  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 3000);
  const QList<MediaItem> loaded =
      qvariant_cast<QList<MediaItem>>(spy.first().at(0));
  QCOMPARE(loaded.size(), 2);

  const MediaItem &got = loaded[0];
  QCOMPARE(got.id, QStringLiteral("tt9900001"));
  QCOMPARE(got.title, QStringLiteral("Example Series B"));
  QCOMPARE(got.tvmazeId.value_or(0), 700006ULL);
  QCOMPARE(got.progress.value_or(0), 7u);
  QCOMPARE(got.totalUnits.value_or(0), 8u);
  QCOMPARE(got.nextReleaseDate, QStringLiteral("2020-11-20"));
  QCOMPARE(got.nextReleaseUnit.value_or(0), 9u);
  QCOMPARE(got.lastAirDate, QStringLiteral("2020-05-19"));
  // The last watched mark travels from the daemon's journal; the NEW SEASON
  // rules compare a release date against it.
  QCOMPARE(got.progressUpdatedAt,
           QDateTime::fromString(QStringLiteral("2020-10-05T18:30:00Z"),
                                 Qt::ISODate));
  QCOMPARE(got.lastWatchedMark(), got.progressUpdatedAt);
  QCOMPARE(got.status, QStringLiteral("Ended"));
  QCOMPARE(got.notes, QStringLiteral("Epic fantasy"));
  QCOMPARE(got.localPath, QStringLiteral("/media/Example Series B"));
  // Read-only: the resolved path must never travel back to the daemon.
  QVERIFY(!got.toJsonObject().contains("local_path"));
  QCOMPARE(got.isMovie(), false);
  QCOMPARE(got.isBacklog, false);
  QCOMPARE(got.tags, QStringList({"FANTASY", "DRAMA"}));
  QCOMPARE(
      got.synopsis,
      QStringLiteral(
          "Noble families compete for influence across a fictional realm."));
  // A refresh that dropped these emptied the collection pills and reading log.
  QCOMPARE(got.collection, QStringLiteral("Epics"));
  QCOMPARE(got.posterStatus, QStringLiteral("review"));
  QCOMPARE(got.lastRead, QStringLiteral("2020-09-30"));
  QCOMPARE(got.kindleIgnored, true);

  const MediaItem &exampleNovel = loaded[1];
  QCOMPARE(exampleNovel.id, QStringLiteral("tt9900002"));
  QCOMPARE(exampleNovel.title, QStringLiteral("Example Novel C: Part Two"));
  QCOMPARE(exampleNovel.isMovie(), true);
  QCOMPARE(exampleNovel.isBacklog, true);
  QVERIFY(exampleNovel.completedAt.isValid());
  QCOMPARE(exampleNovel.notes, QStringLiteral("IMAX screening"));
  QCOMPARE(exampleNovel.tags, QStringList({"SCI-FI"}));
  QCOMPARE(
      exampleNovel.synopsis,
      QStringLiteral(
          "A young leader joins desert communities to protect their world."));
}

void WatchlistClientTest::
    providerCoverCacheIsSeparateAndWinsOverStaleImdbPoster() {
  QImage cover(8, 8, QImage::Format_RGB32);
  cover.fill(QColor("#1b5e20"));
  QByteArray coverBytes;
  QBuffer buffer(&coverBytes);
  QVERIFY(buffer.open(QIODevice::WriteOnly));
  QVERIFY(cover.save(&buffer, "JPEG"));
  buffer.close();

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [coverBytes](const MockHttpServer::Request &) {
    return httpResponse(200, "OK", coverBytes, "Content-Type: image/jpeg\r\n");
  };

  ImdbApi api;
  QSignalSpy posterSpy(&api, &ImdbApi::posterLoaded);
  api.fetchSearchPoster(
      "OL:OL19917236W",
      QString("http://127.0.0.1:%1/cover.jpg").arg(server.serverPort()));
  QTRY_COMPARE_WITH_TIMEOUT(posterSpy.count(), 1, 5000);

  QVERIFY(!api.cachedPoster("ol:ol19917236w").isNull());
  QVERIFY(!api.cachedPoster("OL:OL19917236W").isNull());

  api.promoteSearchPoster("OL:OL19917236W");
  const QString permanentPath = api.cacheFilePath("ol:ol19917236w");
  QVERIFY(QFile::exists(permanentPath));
  QVERIFY2(permanentPath.contains("/providers/"), qPrintable(permanentPath));

  QImage stale(8, 8, QImage::Format_RGB32);
  stale.fill(QColor("#b71c1c"));
  QVERIFY(stale.save(permanentPath, "JPEG"));
  api.promoteSearchPoster("ol:ol19917236w");
  const QImage restored(permanentPath);
  QVERIFY(!restored.isNull());
  const QColor restoredColor = restored.pixelColor(4, 4);
  QVERIFY2(qAbs(restoredColor.red() - 0x1b) < 24 &&
               qAbs(restoredColor.green() - 0x5e) < 24 &&
               qAbs(restoredColor.blue() - 0x20) < 24,
           qPrintable(restoredColor.name()));

  // only IMDb ids may be looked up on IMDb/TVmaze
  QVERIFY(ImdbApi::isImdbPosterId("tt7000006"));
  QVERIFY(ImdbApi::isImdbPosterId("TT7000006"));
  QVERIFY(ImdbApi::isImdbPosterId("tt9001"));
  QVERIFY(!ImdbApi::isImdbPosterId("tt"));
  QVERIFY(!ImdbApi::isImdbPosterId("tt../outside"));
  QVERIFY(!ImdbApi::isImdbPosterId("tt_ign_sync"));
  QVERIFY(!ImdbApi::isImdbPosterId("ol:OL19917236W"));
  QVERIFY(!ImdbApi::isImdbPosterId("al:manga:30013"));
  QVERIFY(!ImdbApi::isImdbPosterId("igdb:990001"));

  const int loadedBeforeOpaqueId = posterSpy.count();
  api.fetchSearchPoster(
      "../outside/poster",
      QString("http://127.0.0.1:%1/cover.jpg").arg(server.serverPort()));
  QTRY_VERIFY_WITH_TIMEOUT(posterSpy.count() > loadedBeforeOpaqueId, 5000);
  api.promoteSearchPoster("../outside/poster");
  const QString opaquePath = api.cacheFilePath("../outside/poster");
  QVERIFY(opaquePath.contains("/providers/"));
  QVERIFY(!opaquePath.contains("/../"));
  QVERIFY(opaquePath.endsWith("/2e2e2f6f7574736964652f706f73746572.jpg"));
}

void WatchlistClientTest::posterCacheLivesOutsideUserConfigDirectory() {
  // Downloaded artwork belongs in the cache tree, outside user configuration.
  QImage poster(8, 8, QImage::Format_RGB32);
  poster.fill(QColor("#1b5e20"));
  QByteArray posterBytes;
  QBuffer buffer(&posterBytes);
  QVERIFY(buffer.open(QIODevice::WriteOnly));
  QVERIFY(poster.save(&buffer, "JPEG"));
  buffer.close();

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [posterBytes](const MockHttpServer::Request &) {
    return httpResponse(200, "OK", posterBytes, "Content-Type: image/jpeg\r\n");
  };

  ImdbApi api;
  QSignalSpy posterSpy(&api, &ImdbApi::posterLoaded);
  api.fetchPoster(
      "tt9000001",
      QString("http://127.0.0.1:%1/poster.jpg").arg(server.serverPort()));
  QTRY_COMPARE_WITH_TIMEOUT(posterSpy.count(), 1, 5000);

  const QString cachedPath = api.cacheFilePath("tt9000001");
  QVERIFY2(QFile::exists(cachedPath), qPrintable(cachedPath));
  QVERIFY2(
      !cachedPath.startsWith(Config::defaultDataDir() + QStringLiteral("/")),
      qPrintable(cachedPath));
  QVERIFY2(cachedPath.startsWith(
               CommonUi::JsonStore::cacheDir(QStringLiteral("mymedia"))),
           qPrintable(cachedPath));
}

void WatchlistClientTest::clientIgnoreToggleKeepsCachedIgnoredIdsInSync() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      return R"json([{"id":"tt_ign_sync","title":"Ignored Sync","added_at":"2020-01-01T12:00:00Z","is_ignored":false}])json";
    }
    return "{}";
  };

  WatchlistCacheFileGuard cacheGuard;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  client.cacheShows({makeShow("tt_ign_sync", "Ignored Sync", 1, 1)});

  // the bookmark importer fills the standalone ignored set out-of-band
  client.setIgnoredIds({"tt_ign_sync"});
  QVERIFY(client.cachedIgnoredIds().contains("tt_ign_sync"));

  QSignalSpy loadedSpy(&client, &WatchlistClient::showsLoaded);
  QVERIFY(loadedSpy.isValid());
  client.setIgnored("tt_ign_sync", false);

  // optimistic: showsLoaded fires before the DELETE is acknowledged
  QVERIFY(loadedSpy.count() >= 1);
  QVERIFY(!client.cachedShows().first().isIgnored);

  QTRY_VERIFY_WITH_TIMEOUT(
      std::any_of(server.receivedRequests.cbegin(),
                  server.receivedRequests.cend(),
                  [](const MockHttpServer::Request &request) {
                    return request.method == "DELETE" &&
                           request.path == "/api/ignored/tt_ign_sync";
                  }),
      3000);
  QTRY_VERIFY_WITH_TIMEOUT(!client.cachedIgnoredIds().contains("tt_ign_sync"),
                           3000);
}

void WatchlistClientTest::noOpIgnoredSyncDoesNotInvalidateSnapshot() {
  WatchlistCacheFileGuard cacheGuard;
  Config config;
  config.watchlistApiUrl = TestSupport::kOfflineApiUrl;
  WatchlistClient client(config);
  client.cacheShows({makeShow("tt_ign_noop", "Ignored No-op", 1, 1)});

  QSignalSpy loadedSpy(&client, &WatchlistClient::showsLoaded);
  QVERIFY(loadedSpy.isValid());
  client.setIgnoredIds({});
  client.setIgnoredIds({QStringLiteral("  ")});
  QTest::qWait(50);
  QCOMPARE(loadedSpy.count(), 0);
}

void WatchlistClientTest::clientRefusedIgnoreToggleRollsBackTheCachedFlag() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      return R"json([{"id":"tt_ign_reject","title":"Rejected Ignore","added_at":"2020-01-01T12:00:00Z","is_ignored":false}])json";
    }
    return "{}";
  };

  WatchlistCacheFileGuard cacheGuard;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  client.cacheShows({makeShow("tt_ign_reject", "Rejected Ignore", 1, 1)});

  // The daemon refuses every mutation, and the follow-up listing fails too, so
  // nothing but the rollback itself can fix the cached state.
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET") {
      return httpResponse(500, "Internal Server Error", "ERROR",
                          "Content-Type: text/plain\r\n");
    }
    return httpResponse(422, "Unprocessable Entity", "{\"error\":\"no\"}",
                        "Content-Type: application/json\r\n");
  };

  client.setIgnored("tt_ign_reject", true);
  // Optimistic UI first, as before.
  QVERIFY(client.cachedShows().first().isIgnored);
  QVERIFY(client.cachedIgnoredIds().contains("tt_ign_reject"));

  QTRY_VERIFY_WITH_TIMEOUT(!client.cachedShows().first().isIgnored, 3000);
  QVERIFY(!client.cachedIgnoredIds().contains("tt_ign_reject"));
  QVERIFY(client.isServerOnline());
}

void WatchlistClientTest::clientMutationsSendExpectedPayloads() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &req) {
    return req.method == "GET" ? QByteArray("[]") : QByteArray("{}");
  };

  QTemporaryDir tempDir;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");
  WatchlistClient client(config);

  const auto expect =
      [&server](const QString &method, const QString &path,
                const std::function<void(const QJsonObject &)> &check = {}) {
        const MockHttpServer::Request request =
            waitForRequest(server, path, method);
        QCOMPARE(request.method, method);
        QCOMPARE(request.path, path);
        if (check) {
          check(QJsonDocument::fromJson(request.body).object());
        }
      };

  client.addShow("tt123", "Test Title", 1, false, false, "Note 1", {"TAG1"});
  expect("POST", "/api/items", [](const QJsonObject &body) {
    QCOMPARE(body.value("id").toString(), QStringLiteral("tt123"));
    QCOMPARE(body.value("title").toString(), QStringLiteral("Test Title"));
    QVERIFY(!body.value("watched").toBool());
  });
  QTest::qWait(100);
  QVERIFY(std::none_of(server.receivedRequests.cbegin(),
                       server.receivedRequests.cend(),
                       [](const MockHttpServer::Request &request) {
                         return request.path.endsWith("/refresh");
                       }));

  client.addShow("tt_tv", "Watched TV MediaItem", std::nullopt, false, true, "",
                 {});
  expect("POST", "/api/items", [](const QJsonObject &body) {
    QCOMPARE(body.value("id").toString(), QStringLiteral("tt_tv"));
    QCOMPARE(body.value("type").toString(), QStringLiteral("tv"));
    QVERIFY(body.value("completed").toBool());
    QCOMPARE(body.value("completed_at").toString(),
             QStringLiteral("2000-01-01T00:00:00Z"));
  });

  client.updateNotes("tt123", "New note body");
  expect("PATCH", "/api/items/tt123", [](const QJsonObject &body) {
    QCOMPARE(body.value("notes").toString(), QStringLiteral("New note body"));
  });

  client.updateTags("tt123", {"NEWTAG"});
  expect("PATCH", "/api/items/tt123", [](const QJsonObject &body) {
    QCOMPARE(body.value("tags").toArray().first().toString(),
             QStringLiteral("NEWTAG"));
  });

  client.setTrackNextSeason("tt123", true);
  expect("PATCH", "/api/items/tt123", [](const QJsonObject &body) {
    QCOMPARE(body.keys().size(), 2);
    QVERIFY(!body.value(QStringLiteral("operation_id")).toString().isEmpty());
    QCOMPARE(body.value("track_next_season").toBool(), true);
  });
  client.setTrackNextSeason("tt123", false);
  expect("PATCH", "/api/items/tt123", [](const QJsonObject &body) {
    QVERIFY(!body.value(QStringLiteral("operation_id")).toString().isEmpty());
    QCOMPARE(body.value("track_next_season").toBool(), false);
  });

  // Tracking never asks the daemon to re-poll providers, so a checked box on a
  // show with no announced date just waits for the next scheduled scan.
  QTest::qWait(100);
  QVERIFY(std::none_of(
      server.receivedRequests.cbegin(), server.receivedRequests.cend(),
      [](const MockHttpServer::Request &request) {
        return request.method == "POST" && request.path.endsWith("/refresh");
      }));

  client.setBacklog("tt123", true);
  expect("POST", "/api/items/tt123/backlog", [](const QJsonObject &body) {
    QCOMPARE(body.value("backlog").toBool(), true);
  });

  client.setIgnored("tt123", true);
  expect("POST", "/api/ignored/tt123");
  client.setIgnored("tt123", false);
  expect("DELETE", "/api/ignored/tt123");
  client.fullyIgnoreShow("tt123");
  expect("POST", "/api/items/tt123/fully-ignore");

  client.markWatched("tt123", 2);
  expect("POST", "/api/items/tt123/progress", [](const QJsonObject &body) {
    QCOMPARE(body.value("progress").toInt(), 2);
    QVERIFY(body.value("completed").toBool());
    QVERIFY(body.contains("completed_at"));
  });

  client.deleteShow("tt123");
  expect("DELETE", "/api/items/tt123");
  client.restoreShow("tt123");
  expect("POST", "/api/items/tt123/restore");

  client.setWatchedSeason("tt123", std::nullopt);
  expect("DELETE", "/api/items/tt123/progress");

  bool calendarCallbackFired = false;
  client.syncCalendar([&calendarCallbackFired](bool success, bool) {
    calendarCallbackFired = success;
  });
  expect("POST", "/api/calendar/sync");
  QTRY_VERIFY(calendarCallbackFired);
}

void WatchlistClientTest::addCatalogueItemRoutesVideoAndLibraryItems() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &req) {
    return req.method == "GET" ? QByteArray("[]") : QByteArray("{}");
  };

  QTemporaryDir tempDir;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");
  WatchlistClient client(config);

  const auto expect = [&server](const QString &method, const QString &path,
                                const std::function<void(const QJsonObject &)> &check) {
    const MockHttpServer::Request request = waitForRequest(server, path, method);
    QCOMPARE(request.method, method);
    QCOMPARE(request.path, path);
    check(QJsonDocument::fromJson(request.body).object());
  };

  MediaItem movie;
  movie.id = QStringLiteral("tt_catalogue_movie");
  movie.title = QStringLiteral("Catalogue Movie");
  movie.type = QStringLiteral("movie");
  movie.progress = 2;
  movie.notes = QStringLiteral("Movie note");
  movie.tags = {QStringLiteral("anime")};
  movie.creator = QStringLiteral("Director");
  movie.isBacklog = true;
  movie.completedAt = QDateTime(QDate(2020, 5, 1), QTime(0, 0), QTimeZone::UTC);
  client.addCatalogueItem(movie, true);
  expect("POST", "/api/items", [](const QJsonObject &body) {
    QCOMPARE(body.value("id").toString(), QStringLiteral("tt_catalogue_movie"));
    QCOMPARE(body.value("type").toString(), QStringLiteral("movie"));
    QCOMPARE(body.value("progress").toInt(), 2);
    QCOMPARE(body.value("notes").toString(), QStringLiteral("Movie note"));
    QCOMPARE(body.value("creator").toString(), QStringLiteral("Director"));
    QCOMPARE(body.value("unit_name").toString(), QStringLiteral("Season"));
    QCOMPARE(body.value("tags").toArray().first().toString(), QStringLiteral("ANIME"));
    QVERIFY(body.value("is_backlog").toBool());
    QVERIFY(body.value("completed").toBool());
    QCOMPARE(body.value("completed_at").toString(), QStringLiteral("2020-05-01T00:00:00Z"));
  });

  MediaItem book;
  book.id = QStringLiteral("ol:OL123W");
  book.title = QStringLiteral("Catalogue Book");
  book.type = QStringLiteral("book");
  book.progress = 42;
  book.unitName = QStringLiteral("Page");
  book.notes = QStringLiteral("Book note");
  book.tags = {QStringLiteral("fiction")};
  client.addCatalogueItem(book, false);
  expect("POST", "/api/items", [](const QJsonObject &body) {
    QCOMPARE(body.value("id").toString(), QStringLiteral("ol:OL123W"));
    QCOMPARE(body.value("type").toString(), QStringLiteral("book"));
    QCOMPARE(body.value("progress").toInt(), 42);
    QCOMPARE(body.value("unit_name").toString(), QStringLiteral("Page"));
    QCOMPARE(body.value("notes").toString(), QStringLiteral("Book note"));
    QCOMPARE(body.value("tags").toArray().first().toString(), QStringLiteral("FICTION"));
    QVERIFY(!body.value("completed").toBool());
  });
}

void WatchlistClientTest::addShowUsesLastAirDateForInitialWatchedAt() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &req) {
    return req.method == "GET" ? QByteArray("[]") : QByteArray("{}");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);

  MediaItem cached = makeShow("tt_last_air", "Old Show", 0, 1);
  cached.lastAirDate = QStringLiteral("2019-05-19");
  client.cacheShows({cached});

  client.addShow("tt_last_air", "Old Show", std::nullopt, false, true);

  const MockHttpServer::Request request =
      waitForRequest(server, "/api/items", "POST");
  const QJsonObject body = QJsonDocument::fromJson(request.body).object();
  QVERIFY(body.value("completed").toBool());
  QCOMPARE(body.value("completed_at").toString(),
           QStringLiteral("2019-05-19T00:00:00Z"));
}

void WatchlistClientTest::clientMediaProgressMutations() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &req) {
    return req.method == "GET" ? QByteArray("[]") : QByteArray("{}");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);

  const QString progressPath =
      QStringLiteral("/api/items/ol:OL893415W/progress");
  const auto findRequest = [&](const QString &path, const QString &method) {
    auto req = waitForRequest(server, path, method, 300);
    if (req.path.isEmpty()) {
      const QString alt =
          path.contains('%')
              ? QUrl::fromPercentEncoding(path.toUtf8())
              : QString::fromUtf8(QUrl::toPercentEncoding(path, "/"));
      req = waitForRequest(server, alt, method, 3000);
    }
    return req;
  };
  const auto patchProgress = [&](int progress) {
    const auto request = findRequest(progressPath, "POST");
    const QJsonObject body = QJsonDocument::fromJson(request.body).object();
    QTest::qCompare(body.value("progress").toInt(), progress, "progress",
                    "progress", __FILE__, __LINE__);
    return body;
  };

  MediaItem book;
  book.id = "ol:OL893415W";
  book.type = "book";
  book.title = "Example Novel C";
  book.progress = 120;
  book.totalUnits = 400;

  client.setItemProgress(book, 200);
  const QJsonObject partial = patchProgress(200);
  QCOMPARE(partial.value("completed").toBool(), false);
  QVERIFY(!partial.contains("completed_at"));

  client.setItemProgress(book, 400);
  const QJsonObject completedProgress = patchProgress(400);
  QCOMPARE(completedProgress.value("completed").toBool(), true);
  QVERIFY(completedProgress.contains("completed_at"));

  book.progress = 400;
  client.setItemCompleted(book, false);
  QCOMPARE(patchProgress(399).value("completed").toBool(), false);

  client.setItemCompleted(book, true);
  const auto request = findRequest(progressPath, "POST");
  const QJsonObject completed = QJsonDocument::fromJson(request.body).object();
  QCOMPARE(completed.value("completed").toBool(), true);
  QVERIFY(!completed.contains("progress"));

  const auto expectStatus = [&](const QString &status) {
    const auto req = findRequest("/api/items/igdb:990001", "PATCH");
    const QJsonObject body = QJsonDocument::fromJson(req.body).object();
    QVERIFY(body.value(QStringLiteral("status")).isString());
    QCOMPARE(body.value("status").toString(), status);
    QVERIFY(!body.value("operation_id").toString().isEmpty());
  };
  client.setItemStatus("igdb:990001", "Playing");
  expectStatus("Playing");
  client.setItemStatus("igdb:990001", QString());
  expectStatus(QString());
}

void WatchlistClientTest::calendarSyncOutcomes_data() {
  QTest::addColumn<int>("delayMs");
  QTest::addColumn<QByteArray>("response");
  QTest::addColumn<bool>("expectedSuccess");
  QTest::addColumn<bool>("expectedDeferred");

  // A reply that arrives after the call returned proves the callback is async;
  // how many seconds it takes is not part of the contract.
  QTest::newRow("slow-synced")
      << 400 << QByteArray(R"json({"status":"synced"})json") << true << false;
  QTest::newRow("deferred-202")
      << 0
      << httpResponse(202, "Accepted", R"({"status":"deferred"})",
                      "Content-Type: application/json\r\n")
      << false << true;
}

void WatchlistClientTest::calendarSyncOutcomes() {
  QFETCH(int, delayMs);
  QFETCH(QByteArray, response);
  QFETCH(bool, expectedSuccess);
  QFETCH(bool, expectedDeferred);

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseDelayMs = delayMs;
  server.responseHandler = [&response](const MockHttpServer::Request &) {
    return response;
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  bool callbackFired = false;
  bool syncSucceeded = !expectedSuccess;
  bool deferred = !expectedDeferred;
  client.syncCalendar([&](bool success, bool wasDeferred) {
    callbackFired = true;
    syncSucceeded = success;
    deferred = wasDeferred;
  });

  QTRY_VERIFY_WITH_TIMEOUT(callbackFired, 5000);
  QCOMPARE(syncSucceeded, expectedSuccess);
  QCOMPARE(deferred, expectedDeferred);
  QCOMPARE(server.receivedRequests.size(), 1);
  QCOMPARE(server.receivedRequests.first().path,
           QStringLiteral("/api/calendar/sync"));
}

void WatchlistClientTest::setWatchedSeasonDeselectCallsUnwatchEndpoint() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "DELETE" &&
        req.path == "/api/items/tt_unwatch/progress") {
      return "{}";
    }
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      MediaItem show = makeShow("tt_unwatch", "Unwatch MediaItem", 0, 2);
      show.progress.reset();
      return QJsonDocument(QJsonArray{show.toJsonObject()})
          .toJson(QJsonDocument::Compact);
    }
    return "{}";
  };

  QTemporaryDir tempDir;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");

  MediaItem show = makeShow("tt_unwatch", "Unwatch MediaItem", 2, 2);
  QVERIFY(writeShowToDir(config.watchlistDir, show));

  WatchlistClient client(config);
  client.cacheShows({show});
  client.setWatchedSeason("tt_unwatch", std::nullopt);

  QTRY_VERIFY_WITH_TIMEOUT(
      std::any_of(server.receivedRequests.cbegin(),
                  server.receivedRequests.cend(),
                  [](const MockHttpServer::Request &r) {
                    return r.method == "DELETE" &&
                           r.path == "/api/items/tt_unwatch/progress";
                  }),
      3000);

  QJsonObject diskObj;
  QVERIFY(readShowFromClient(&client, "tt_unwatch", diskObj));
  QVERIFY(!diskObj.value("completed_at").isString());
  QVERIFY(!diskObj.value("progress").isDouble());
}

void WatchlistClientTest::setWatchedSeasonBelowTotalDoesNotCompleteShow() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    return req.method == "GET" ? QByteArray("[]") : QByteArray("{}");
  };

  QTemporaryDir tempDir;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");
  WatchlistClient client(config);

  MediaItem show = makeShow("tt7000004", "Example Series F", 2, 5);
  client.cacheShows({show});

  const QString progressPath = QStringLiteral("/api/items/tt7000004/progress");
  const auto postSeason = [&](quint32 season) {
    client.setWatchedSeason(show.id, season, show.totalUnits);
    const auto request = waitForRequest(server, progressPath, "POST");
    return QJsonDocument::fromJson(request.body).object();
  };

  const QJsonObject partial = postSeason(2);
  QCOMPARE(partial.value("progress").toInt(), 2);
  QCOMPARE(partial.value("completed").toBool(), false);
  QVERIFY(!partial.contains("completed_at"));

  const QJsonObject complete = postSeason(5);
  QCOMPARE(complete.value("progress").toInt(), 5);
  QCOMPARE(complete.value("completed").toBool(), true);
  QVERIFY(complete.contains("completed_at"));
}

void WatchlistClientTest::setWatchedSeasonPersistsPendingEditBeforeUpdatingCache() {
  WatchlistCacheFileGuard cacheGuard;
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  Config config;
  config.watchlistApiUrl = TestSupport::kOfflineApiUrl;
  config.watchlistDir = tempDir.filePath(QStringLiteral("watchlist"));
  FailingPendingEditStore store;
  WatchlistClient client(config, store);

  MediaItem show = makeShow("tt_season_outbox", "Season Outbox", 2, 5);
  show.premiereStartedSeason = 2;
  show.premiereStartedDate = QStringLiteral("2026-01-15");
  client.cacheShows({show});
  QSignalSpy failures(&client, &WatchlistClient::requestFailed);

  client.setWatchedSeason(show.id, 4, 5);
  QCOMPARE(failures.size(), 1);
  QCOMPARE(failures.takeFirst().at(0).value<ApiErrorInfo>().errorCode,
           QStringLiteral("PENDING_EDIT_SAVE_FAILED"));
  const MediaItem afterSeason = client.cachedShows().first();
  QCOMPARE(afterSeason.progress.value_or(0), 2u);
  QVERIFY(!afterSeason.completedAt.isValid());
  QCOMPARE(afterSeason.premiereStartedSeason.value_or(0), 2u);
  QCOMPARE(afterSeason.premiereStartedDate, QStringLiteral("2026-01-15"));

  client.setWatchedSeason(show.id, std::nullopt, 5);
  QCOMPARE(failures.size(), 1);
  QCOMPARE(failures.takeFirst().at(0).value<ApiErrorInfo>().errorCode,
           QStringLiteral("PENDING_EDIT_SAVE_FAILED"));
  const MediaItem afterClear = client.cachedShows().first();
  QCOMPARE(afterClear.progress.value_or(0), 2u);
  QVERIFY(!afterClear.completedAt.isValid());
  QCOMPARE(afterClear.premiereStartedSeason.value_or(0), 2u);
  QCOMPARE(afterClear.premiereStartedDate, QStringLiteral("2026-01-15"));
}

void WatchlistClientTest::updateTagsPreservesExistingMetadataOnDisk() {
  // Only an unreachable daemon writes the change into the cache for the next
  // sync; a refusal (HTTP error) would reload the daemon's own state instead.
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  Config config;
  config.watchlistApiUrl = TestSupport::kOfflineApiUrl;
  config.watchlistDir = tempDir.filePath("watchlist");
  QVERIFY(QDir().mkpath(config.watchlistDir));

  const QString imdbId = "tt_custom_meta_tags";
  const QString filePath = config.watchlistDir + "/" + imdbId + ".json";

  QJsonObject initialJson;
  initialJson["id"] = imdbId;
  initialJson["title"] = "Tags Test MediaItem";
  initialJson["notes"] = "Keep this note";
  initialJson["custom_field_tag"] = "custom_data";
  initialJson["progress"] = 1;
  initialJson["total_units"] = 2;
  initialJson["tags"] = QJsonArray{"OLD_TAG"};

  QFile file(filePath);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write(QJsonDocument(initialJson).toJson(QJsonDocument::Indented));
  file.close();

  WatchlistClient client(config);
  MediaItem original = MediaItem::fromJsonObject(initialJson);
  client.cacheShows({original});
  client.updateTags(imdbId, {"NEW_TAG1", "NEW_TAG2"});

  const auto verifyTags = [&client, &imdbId]() {
    QJsonObject obj;
    if (!readShowFromClient(&client, imdbId, obj))
      return false;
    const QJsonArray tags = obj.value("tags").toArray();
    return tags.size() == 2 && tags[0].toString() == "NEW_TAG1" &&
           tags[1].toString() == "NEW_TAG2" &&
           obj.value("notes").toString() == "Keep this note";
  };
  QTRY_VERIFY_WITH_TIMEOUT(verifyTags(), 3000);
}

void WatchlistClientTest::deleteMutationReportsOutcome() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &req) {
    return req.method == "GET" ? QByteArray("[]") : QByteArray("{}");
  };

  QTemporaryDir tempDir;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");
  WatchlistClient client(config);

  std::optional<MutationOutcome> outcome;
  client.deleteShow("tt_delete",
                    [&outcome](MutationOutcome value) { outcome = value; });
  QTRY_VERIFY_WITH_TIMEOUT(outcome.has_value(), 3000);
  QCOMPARE(*outcome, MutationOutcome::Applied);

  // A client error is a refusal: the daemon answered and will never apply it.
  server.responseHandler = [](const MockHttpServer::Request &) -> QByteArray {
    return httpResponse(422, "Unprocessable Entity", "{\"error\":\"no\"}",
                        "Content-Type: application/json\r\n");
  };
  outcome.reset();
  client.restoreShow("tt_delete",
                     [&outcome](MutationOutcome value) { outcome = value; });
  QTRY_VERIFY_WITH_TIMEOUT(outcome.has_value(), 3000);
  QCOMPARE(*outcome, MutationOutcome::Rejected);
  // A refusal proves the daemon answered: only an unreachable daemon may put
  // the client in offline mode, where the local cache is treated as pending.
  QVERIFY(client.isServerOnline());

  // A server-side failure is not a refusal: the daemon answered but did not
  // complete the change, so discarding the local edit would lose it outright.
  // It stays cached for a later sync even though the daemon is reachable.
  server.responseHandler = [](const MockHttpServer::Request &) -> QByteArray {
    return httpResponse(500, "Internal Server Error", "ERROR",
                        "Content-Type: text/plain\r\n");
  };
  outcome.reset();
  client.restoreShow("tt_delete",
                     [&outcome](MutationOutcome value) { outcome = value; });
  QTRY_VERIFY_WITH_TIMEOUT(outcome.has_value(), 3000);
  QCOMPARE(*outcome, MutationOutcome::Offline);
  QVERIFY(client.isServerOnline());

  // unreachable is neither: the change stays cached locally
  Config offline;
  offline.watchlistApiUrl = TestSupport::kOfflineApiUrl;
  offline.watchlistDir = tempDir.filePath("offline-watchlist");
  WatchlistClient offlineClient(offline);
  outcome.reset();
  offlineClient.deleteShow(
      "tt_delete", [&outcome](MutationOutcome value) { outcome = value; });
  QTRY_VERIFY_WITH_TIMEOUT(outcome.has_value(), 3000);
  QCOMPARE(*outcome, MutationOutcome::Offline);
  QVERIFY(!offlineClient.isServerOnline());
}

// A permanent delete erases the row; the queued create that would re-add it has
// to go with it, or the replay recreates the title the user erased.
void WatchlistClientTest::permanentDeleteDropsQueuedEditsForTheItem() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  bool writesAccepted = false;
  server.responseHandler =
      [&writesAccepted](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      return jsonResponse("[]");
    }
    if (!writesAccepted) {
      return httpResponse(500, "Internal Server Error", "{}",
                          "Content-Type: application/json\r\n");
    }
    return httpResponse(201, "Created", "{}",
                        "Content-Type: application/json\r\n");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  MediaItem item = makeShow("tt_purge_queued", "Purge Queued", 0, 0);
  {
    WatchlistClient client(config);
    bool addAccepted = false;
    client.addItem(item,
                   [&addAccepted](bool success, bool offline, const QString &) {
                     addAccepted = success && offline;
                   });
    QTRY_VERIFY_WITH_TIMEOUT(addAccepted, 3000);
    QCOMPARE(WatchlistCache::loadPendingItemEdits().operations.size(), 1);

    std::optional<MutationOutcome> purgeOutcome;
    client.permanentlyDeleteShow(
        item.id,
        [&purgeOutcome](MutationOutcome outcome) { purgeOutcome = outcome; });
    QTRY_VERIFY_WITH_TIMEOUT(purgeOutcome.has_value(), 3000);
    QCOMPARE(*purgeOutcome, MutationOutcome::Offline);
    QVERIFY(WatchlistCache::loadPendingItemEdits().operations.isEmpty());
    QCOMPARE(server.requestCount("POST", "/api/items"), 1);
  }

  // A restart reloads the outbox: the dropped create must not come back and
  // re-add a title the user erased while the daemon was failing writes.
  writesAccepted = true;
  server.receivedRequests.clear();
  WatchlistClient restarted(config);
  restarted.fetchShows();
  QTest::qWait(250);
  QCOMPARE(server.requestCount("POST", "/api/items"), 0);
  QVERIFY(WatchlistCache::loadPendingItemEdits().operations.isEmpty());
}

// A purge is not queued, so when it cannot reach the daemon the queued soft
// delete is the only request that removes the row. Dropping it would bring the
// title back to the active list instead of the trash.
void WatchlistClientTest::permanentDeleteKeepsAQueuedSoftDelete() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  bool writesAccepted = false;
  server.responseHandler =
      [&writesAccepted](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      return jsonResponse("[]");
    }
    if (writesAccepted) {
      return httpResponse(200, "OK", "{}",
                          "Content-Type: application/json\r\n");
    }
    return httpResponse(500, "Internal Server Error", "{}",
                        "Content-Type: application/json\r\n");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  {
    WatchlistClient client(config);
    client.deleteShow(QStringLiteral("tt_queue_soft"), [](MutationOutcome) {});
    QTRY_COMPARE_WITH_TIMEOUT(
        WatchlistCache::loadPendingItemEdits().operations.size(), 1, 3000);

    std::optional<MutationOutcome> purgeOutcome;
    client.permanentlyDeleteShow(
        QStringLiteral("tt_queue_soft"),
        [&purgeOutcome](MutationOutcome outcome) { purgeOutcome = outcome; });
    QTRY_VERIFY_WITH_TIMEOUT(purgeOutcome.has_value(), 3000);
    QCOMPARE(*purgeOutcome, MutationOutcome::Offline);
    const auto pending = WatchlistCache::loadPendingItemEdits().operations;
    QCOMPARE(pending.size(), 1);
    QCOMPARE(pending.first().op, WatchlistCache::PendingItemOp::Delete);
  }

  // The daemon comes back: the delete lands, so the title is in the trash and
  // not in the active list the next fetch paints.
  writesAccepted = true;
  server.receivedRequests.clear();
  WatchlistClient restarted(config);
  restarted.fetchShows();
  QTRY_COMPARE_WITH_TIMEOUT(
      server.requestCount("DELETE", "/api/items/tt_queue_soft"), 1, 3000);
}

// A 404 for an item-scoped request means the row is already gone; the list
// refresh reconciles the UI, so an error toast would ask the user to act on a
// title that no longer exists. Other refusals on the same endpoint still
// report.
void WatchlistClientTest::alreadyGoneItemNotFoundIsNotReported() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" &&
        (req.path.startsWith("/api/items") ||
         req.path.startsWith("/api/anime/watch-orders"))) {
      return jsonResponse("[]");
    }
    return httpResponse(
        404, "Not Found",
        R"({"code":"ITEM_NOT_FOUND","message":"item was not found"})",
        "Content-Type: application/json\r\n");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  QSignalSpy failures(&client, &WatchlistClient::requestFailed);

  client.markWatched(QStringLiteral("tt_gone"), std::nullopt);
  QTRY_VERIFY_WITH_TIMEOUT(
      WatchlistCache::loadPendingItemEdits().operations.isEmpty(), 3000);
  QTest::qWait(100);
  QCOMPARE(failures.size(), 0);

  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" &&
        (req.path.startsWith("/api/items") ||
         req.path.startsWith("/api/anime/watch-orders"))) {
      return jsonResponse("[]");
    }
    return httpResponse(
        400, "Bad Request",
        R"({"code":"INVALID_PROGRESS_PAYLOAD","message":"progress is invalid"})",
        "Content-Type: application/json\r\n");
  };
  client.markWatched(QStringLiteral("tt_gone"), std::nullopt);
  QTRY_COMPARE_WITH_TIMEOUT(failures.size(), 1, 3000);
  QCOMPARE(failures.first().at(0).value<ApiErrorInfo>().errorCode,
           QStringLiteral("INVALID_PROGRESS_PAYLOAD"));
}

void WatchlistClientTest::customOrderDebouncesAndFlushesLatestValue() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return QByteArray("{}");
  };
  Config config;
  config.watchlistApiUrl = server.apiUrl();

  WatchlistClient client(config);
  client.setCustomOrder({"tt1234567", "tt2345678"});
  client.setCustomOrder({"tt2345678", "tt1234567"});
  QCOMPARE(client.cachedCustomOrder(), QStringList({"tt2345678", "tt1234567"}));
  // The debounce is the behavior under test: no request may reach the server
  // before its window closes.
  QTest::qWait(100);
  QVERIFY(server.receivedRequests.isEmpty());

  client.flushPendingRequests();
  QTRY_COMPARE_WITH_TIMEOUT(server.receivedRequests.size(), 1, 3000);
  const auto &request = server.receivedRequests.first();
  QCOMPARE(request.method, QStringLiteral("PUT"));
  QCOMPARE(request.path, QStringLiteral("/api/custom-order"));
  QCOMPARE(QJsonDocument::fromJson(request.body).array(),
           QJsonArray({"tt2345678", "tt1234567"}));
}

void WatchlistClientTest::pendingCustomOrderSurvivesFailuresAndRestarts() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  int puts = 0;
  bool failPuts = true;
  server.responseHandler =
      [&puts, &failPuts](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "PUT" && req.path == "/api/custom-order") {
      ++puts;
      return failPuts ? httpResponse(500, "Internal Server Error", "ERROR",
                                     "Content-Type: text/plain\r\n")
                      : httpResponse(200, "OK", "{}",
                                     "Content-Type: application/json\r\n");
    }
    return jsonResponse("[]");
  };
  Config config;
  config.watchlistApiUrl = server.apiUrl();

  {
    WatchlistClient client(config);
    client.setCustomOrder({"tt_first", "tt_second"});
    const auto written = WatchlistCache::loadPendingCustomOrder();
    QVERIFY(written.has_value());
    QCOMPARE(written->order, QStringList({"tt_first", "tt_second"}));

    client.flushPendingCustomOrder();
    QTRY_COMPARE_WITH_TIMEOUT(puts, 1, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(
        WatchlistCache::loadPendingCustomOrder().has_value(), 3000);
    QCOMPARE(WatchlistCache::loadPendingCustomOrder()->order,
             QStringList({"tt_first", "tt_second"}));
  }

  failPuts = false;
  WatchlistClient restarted(config);
  QVERIFY(WatchlistCache::loadPendingCustomOrder().has_value());
  restarted.flushPendingRequests(2000);
  QCOMPARE(puts, 2);
  QVERIFY(!WatchlistCache::loadPendingCustomOrder().has_value());
}

// A success for the previous order must not clear the reorder the user made
// while that request was in flight, and the newest order is what lands last.
void WatchlistClientTest::pendingCustomOrderSendsTheNewestAfterALateReply() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseDelayMs = 250;
  int puts = 0;
  QByteArray lastBody;
  server.responseHandler =
      [&puts, &lastBody](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "PUT" && req.path == "/api/custom-order") {
      ++puts;
      lastBody = req.body;
    }
    return jsonResponse("{}");
  };
  Config config;
  config.watchlistApiUrl = server.apiUrl();

  WatchlistClient client(config);
  client.setCustomOrder({"tt_first"});
  client.flushPendingCustomOrder();
  // The reply for the first order is still in flight.
  client.setCustomOrder({"tt_second"});

  QTRY_COMPARE_WITH_TIMEOUT(puts, 2, 5000);
  QCOMPARE(QJsonDocument::fromJson(lastBody).array(),
           QJsonArray({"tt_second"}));
  QTRY_VERIFY_WITH_TIMEOUT(
      !WatchlistCache::loadPendingCustomOrder().has_value(), 5000);
}

void WatchlistClientTest::pendingCustomOrderStaysWithItsServer() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer first;
  MockHttpServer second;
  QVERIFY(first.listen(QHostAddress::LocalHost, 0));
  QVERIFY(second.listen(QHostAddress::LocalHost, 0));

  Config firstConfig;
  firstConfig.watchlistApiUrl = first.apiUrl();
  Config secondConfig;
  secondConfig.watchlistApiUrl = second.apiUrl();

  WatchlistClient client(firstConfig);
  client.setCustomOrder({"tt_kept"});
  // The user points the app at another daemon before the order is sent.
  client.setConfig(secondConfig);
  client.flushPendingCustomOrder();
  QTest::qWait(100);
  QVERIFY(second.receivedRequests.isEmpty());

  const auto pending = WatchlistCache::loadPendingCustomOrder();
  QVERIFY(pending.has_value());
  QCOMPARE(pending->order, QStringList({"tt_kept"}));
  QCOMPARE(pending->destination, QUrl(first.apiUrl()).toString());

  // Switching back sends it to the server it belongs to.
  client.setConfig(firstConfig);
  client.flushPendingCustomOrder();
  QTRY_COMPARE_WITH_TIMEOUT(
      first.requestCount(QStringLiteral("PUT"),
                         QStringLiteral("/api/custom-order")),
      1, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(
      !WatchlistCache::loadPendingCustomOrder().has_value(), 3000);
}

void WatchlistClientTest::malformedPendingCustomOrderIsNotSent() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));

  const QByteArray legacyBytes = R"json({"order":["tt_a"]})json";
  const QString path = WatchlistCache::pendingCustomOrderPath();
  QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write(legacyBytes);
  file.close();

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  client.flushPendingCustomOrder();
  QTest::qWait(100);
  QVERIFY(server.receivedRequests.isEmpty());
  QFile unchanged(path);
  QVERIFY(unchanged.open(QIODevice::ReadOnly));
  QCOMPARE(unchanged.readAll(), legacyBytes);
}

// A retryable server failure must not erase the user's only copy of an edit.
// The next successful fetch has to replay it to the daemon.
void WatchlistClientTest::itemEditsSurviveServerFailuresAndRestart() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  bool patchAccepted = false;
  int patchAttempts = 0;
  QByteArray firstPatchBody;
  QByteArray lastPatchBody;
  server.responseHandler =
      [&patchAccepted, &patchAttempts, &firstPatchBody,
       &lastPatchBody](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      return jsonResponse(
          R"json([{"id":"tt_offline_notes","type":"tv","title":"Offline Notes","added_at":"2020-01-01T12:00:00Z","notes":"server note"}])json");
    }
    if (req.method == "PATCH" && req.path == "/api/items/tt_offline_notes") {
      ++patchAttempts;
      if (patchAttempts == 1) {
        firstPatchBody = req.body;
      }
      lastPatchBody = req.body;
      return patchAccepted ? jsonResponse("{}")
                           : httpResponse(500, "Internal Server Error", "{}",
                                          "Content-Type: application/json\r\n");
    }
    return jsonResponse("[]");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  MediaItem show = makeShow("tt_offline_notes", "Offline Notes", 0, 0);
  show.notes = QStringLiteral("server note");

  {
    WatchlistClient client(config);
    client.cacheShows({show});
    client.updateNotes(show.id, QStringLiteral("typed offline note"));
    QTRY_COMPARE_WITH_TIMEOUT(
        WatchlistCache::loadPendingItemEdits().operations.size(), 1, 3000);
    QTRY_VERIFY_WITH_TIMEOUT(!firstPatchBody.isEmpty(), 3000);
    const QJsonObject failedRequest =
        QJsonDocument::fromJson(firstPatchBody).object();
    const QString firstOperationId =
        failedRequest.value(QStringLiteral("operation_id")).toString();
    QVERIFY(!firstOperationId.isEmpty());
    QCOMPARE(
        WatchlistCache::loadPendingItemEdits().operations.front().operationId,
        firstOperationId);
    QCOMPARE(client.cachedShows().value(0).notes,
             QStringLiteral("typed offline note"));
  }

  const QString firstOperationId =
      WatchlistCache::loadPendingItemEdits().operations.front().operationId;
  // Model a crash after the durable outbox write but before a cached snapshot
  // with the edit reached disk. First paint must overlay the queued intent.
  QVERIFY(WatchlistCache::save({show}));
  patchAccepted = true;
  WatchlistClient restarted(config);
  restarted.loadCachedShows();
  QCOMPARE(restarted.cachedShows().value(0).notes,
           QStringLiteral("typed offline note"));
  QCOMPARE(WatchlistCache::load().first().notes, QStringLiteral("server note"));

  restarted.fetchShows();
  QTRY_COMPARE_WITH_TIMEOUT(QJsonDocument::fromJson(lastPatchBody)
                                .object()
                                .value(QStringLiteral("notes"))
                                .toString(),
                            QStringLiteral("typed offline note"), 3000);
  QCOMPARE(QJsonDocument::fromJson(lastPatchBody)
               .object()
               .value(QStringLiteral("operation_id"))
               .toString(),
           firstOperationId);
  QCOMPARE(QJsonDocument::fromJson(firstPatchBody)
               .object()
               .value(QStringLiteral("operation_id"))
               .toString(),
           firstOperationId);
  QTRY_VERIFY_WITH_TIMEOUT(
      WatchlistCache::loadPendingItemEdits().operations.isEmpty(), 3000);
  // The fetch must keep the acknowledged edit instead of the daemon's old
  // value.
  QCOMPARE(restarted.cachedShows().value(0).notes,
           QStringLiteral("typed offline note"));
}

// A newer edit made while an older one is in flight gets its own immutable
// operation and is sent only after the first operation settles.
void WatchlistClientTest::pendingEditsAreSentOneAtATimeAndKeepNewerEdit() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseDelayMs = 300;
  QList<QByteArray> patchBodies;
  server.responseHandler =
      [&patchBodies](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "PATCH") {
      patchBodies.append(req.body);
    }
    return req.method == "GET" ? jsonResponse("[]") : jsonResponse("{}");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  const QString path = QStringLiteral("/api/items/tt_concurrent_edits");

  client.updateNotes(QStringLiteral("tt_concurrent_edits"),
                     QStringLiteral("older note"));
  QTRY_COMPARE_WITH_TIMEOUT(server.requestCount("PATCH", path), 1, 3000);
  client.updateNotes(QStringLiteral("tt_concurrent_edits"),
                     QStringLiteral("newer note"));
  const auto queued = WatchlistCache::loadPendingItemEdits();
  QCOMPARE(queued.operations.size(), 2);
  QVERIFY(queued.operations.at(0).operationId !=
          queued.operations.at(1).operationId);
  QCOMPARE(server.requestCount("PATCH", path), 1);

  QTRY_COMPARE_WITH_TIMEOUT(server.requestCount("PATCH", path), 2, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(
      WatchlistCache::loadPendingItemEdits().operations.isEmpty(), 5000);
  QCOMPARE(server.requestCount("PATCH", path), 2);
  QCOMPARE(patchBodies.size(), 2);
  const QJsonObject first = QJsonDocument::fromJson(patchBodies.at(0)).object();
  const QJsonObject second =
      QJsonDocument::fromJson(patchBodies.at(1)).object();
  QCOMPARE(first.value(QStringLiteral("notes")).toString(),
           QStringLiteral("older note"));
  QCOMPARE(second.value(QStringLiteral("notes")).toString(),
           QStringLiteral("newer note"));
  QVERIFY(first.value(QStringLiteral("operation_id")).toString() !=
          second.value(QStringLiteral("operation_id")).toString());
}

void WatchlistClientTest::parkedEditKeepsItsPlaceAfterRetryableFailure() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  MediaItem item = makeShow("tt_parked_edit", "Parked Edit", 0, 0);
  const QString itemPath = QStringLiteral("/api/items/tt_parked_edit");
  const QString otherPath = QStringLiteral("/api/items/tt_independent_edit");
  int failuresRemaining = 2;
  QStringList acceptedNotes;
  server.responseHandler =
      [&](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == "PATCH" && request.path == itemPath) {
      if (failuresRemaining > 0) {
        --failuresRemaining;
        return httpResponse(503, "Unavailable", "{}",
                            "Content-Type: application/json\r\n");
      }
      item.notes = QJsonDocument::fromJson(request.body)
                       .object()
                       .value("notes")
                       .toString();
      acceptedNotes.append(item.notes);
      return jsonResponse("{}");
    }
    if (request.method == "GET" && request.path.startsWith("/api/items?")) {
      return jsonResponse(QJsonDocument(QJsonArray{item.toJsonObject()})
                              .toJson(QJsonDocument::Compact));
    }
    return jsonResponse("{}");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  client.cacheShows({item});
  QSignalSpy failures(&client, &WatchlistClient::requestFailed);
  client.updateNotes(item.id, QStringLiteral("older"));
  QTRY_COMPARE_WITH_TIMEOUT(failures.size(), 1, 3000);

  client.updateNotes(item.id, QStringLiteral("newer"));
  client.updateNotes(QStringLiteral("tt_independent_edit"),
                     QStringLiteral("other item"));
  QTRY_COMPARE_WITH_TIMEOUT(server.requestCount("PATCH", otherPath), 1, 3000);
  QTRY_COMPARE_WITH_TIMEOUT(
      WatchlistCache::loadPendingItemEdits().operations.size(), 2, 3000);
  QCOMPARE(server.requestCount("PATCH", itemPath), 1);

  client.fetchShows();
  QTRY_COMPARE_WITH_TIMEOUT(failures.size(), 2, 3000);
  QCOMPARE(server.requestCount("PATCH", itemPath), 2);
  QCOMPARE(WatchlistCache::loadPendingItemEdits().operations.size(), 2);
  QCOMPARE(client.cachedShows().first().notes, QStringLiteral("newer"));

  client.fetchShows();
  QTRY_VERIFY_WITH_TIMEOUT(
      WatchlistCache::loadPendingItemEdits().operations.isEmpty(), 3000);
  QCOMPARE(acceptedNotes, QStringList({"older", "newer"}));
  QCOMPARE(client.cachedShows().first().notes, QStringLiteral("newer"));
}

void WatchlistClientTest::pendingItemEditIsNotSentWhenOutboxSaveFails() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return jsonResponse("{}");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  FailingPendingEditStore store;
  WatchlistClient client(config, store);
  MediaItem show = makeShow("tt_no_outbox", "No Outbox", 0, 0);
  show.notes = QStringLiteral("before");
  client.cacheShows({show});
  QSignalSpy failures(&client, &WatchlistClient::requestFailed);

  client.updateNotes(show.id, QStringLiteral("must be durable first"));

  QCOMPARE(failures.size(), 1);
  const ApiErrorInfo error = failures.takeFirst().at(0).value<ApiErrorInfo>();
  QCOMPARE(error.errorCode, QStringLiteral("PENDING_EDIT_SAVE_FAILED"));
  QCOMPARE(client.cachedShows().first().notes, QStringLiteral("before"));
  QCOMPARE(server.requestCount("PATCH", "/api/items/tt_no_outbox"), 0);
  QVERIFY(server.receivedRequests.isEmpty());
}

// The delete and restore controller reports its own pending state through the
// completion callback, so an outbox that cannot persist the command must settle
// it rather than leave the row waiting for a request that will never be sent.
void WatchlistClientTest::failedOutboxSaveSettlesLifecycleCompletions() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return jsonResponse("{}");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  FailingPendingEditStore store;
  WatchlistClient client(config, store);
  MediaItem show = makeShow("tt_no_outbox", "No Outbox", 0, 0);
  client.cacheShows({show});

  std::optional<MutationOutcome> deletedOutcome;
  client.deleteShow(show.id, [&deletedOutcome](MutationOutcome outcome) {
    deletedOutcome = outcome;
  });
  QVERIFY(deletedOutcome.has_value());
  QCOMPARE(*deletedOutcome, MutationOutcome::Rejected);
  QVERIFY(!client.cachedShows().first().isDeleted);

  show.isDeleted = true;
  client.cacheShows({show});
  std::optional<MutationOutcome> restoredOutcome;
  client.restoreShow(show.id, [&restoredOutcome](MutationOutcome outcome) {
    restoredOutcome = outcome;
  });
  QVERIFY(restoredOutcome.has_value());
  QCOMPARE(*restoredOutcome, MutationOutcome::Rejected);
  QVERIFY(client.cachedShows().first().isDeleted);
  QVERIFY(server.receivedRequests.isEmpty());
}

void WatchlistClientTest::legacyPendingItemEditsArePreservedAndNotSent() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    return req.method == "GET" ? jsonResponse("[]") : jsonResponse("{}");
  };

  const QByteArray legacyBytes =
      R"json({"edits":{"TT_LEGACY_OUTBOX":{"notes":"keep rather than drop"}}})json";
  const QString path = WatchlistCache::pendingItemEditsPath();
  QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write(legacyBytes);
  file.close();

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  QSignalSpy failures(&client, &WatchlistClient::requestFailed);

  client.fetchShows();
  QTRY_COMPARE_WITH_TIMEOUT(
      server.requestCount("GET", "/api/items?include_trash=true"), 1, 3000);
  QCOMPARE(server.requestCount("PATCH", "/api/items/tt_legacy_outbox"), 0);

  client.updateNotes(QStringLiteral("tt_legacy_outbox"),
                     QStringLiteral("new edit"));
  QCOMPARE(failures.size(), 1);
  QCOMPARE(failures.takeFirst().at(0).value<ApiErrorInfo>().errorCode,
           QStringLiteral("PENDING_EDIT_SAVE_FAILED"));
  QCOMPARE(server.requestCount("PATCH", "/api/items/tt_legacy_outbox"), 0);
  const WatchlistCache::PendingItemEditsLoad rejected =
      WatchlistCache::loadPendingItemEdits();
  QVERIFY(!rejected.valid);
  QVERIFY(rejected.operations.isEmpty());
  QFile unchanged(path);
  QVERIFY(unchanged.open(QIODevice::ReadOnly));
  QCOMPARE(unchanged.readAll(), legacyBytes);
}

void WatchlistClientTest::operationIdReuseConflictKeepsPendingEdit() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      return jsonResponse(
          R"json([{"id":"tt_reused_id","type":"tv","title":"Conflict","added_at":"2020-01-01T12:00:00Z","notes":"server"}])json");
    }
    if (req.method == "PATCH") {
      return httpResponse(
          409, "Conflict",
          R"json({"code":"OPERATION_ID_REUSED","error":"different payload"})json",
          "Content-Type: application/json\r\n");
    }
    return jsonResponse("[]");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  QSignalSpy failures(&client, &WatchlistClient::requestFailed);
  client.updateNotes(QStringLiteral("tt_reused_id"),
                     QStringLiteral("keep this intent"));

  QTRY_VERIFY_WITH_TIMEOUT(!failures.isEmpty(), 3000);
  QCOMPARE(failures.takeFirst().at(0).value<ApiErrorInfo>().errorCode,
           QStringLiteral("OPERATION_ID_REUSED"));
  QTRY_COMPARE_WITH_TIMEOUT(
      WatchlistCache::loadPendingItemEdits().operations.size(), 1, 3000);
  client.fetchShows();
  QTRY_VERIFY_WITH_TIMEOUT(
      server.requestCount("GET", "/api/items?include_trash=true") >= 1, 3000);
  QTest::qWait(100);
  QCOMPARE(server.requestCount("PATCH", "/api/items/tt_reused_id"), 1);
  QCOMPARE(WatchlistCache::loadPendingItemEdits().operations.size(), 1);
}

void WatchlistClientTest::definitivePatchRefusalReloadsAuthoritativeValue() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      return jsonResponse(
          R"json([{"id":"tt_refused_patch","type":"tv","title":"Refused","added_at":"2020-01-01T12:00:00Z","notes":"server value"}])json");
    }
    if (req.method == "PATCH") {
      return httpResponse(422, "Unprocessable Entity",
                          R"json({"code":"VALIDATION_ERROR"})json",
                          "Content-Type: application/json\r\n");
    }
    return jsonResponse("[]");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  MediaItem show = makeShow("tt_refused_patch", "Refused", 0, 0);
  show.notes = QStringLiteral("server value");
  client.cacheShows({show});

  client.updateNotes(show.id, QStringLiteral("refused value"));

  QTRY_VERIFY_WITH_TIMEOUT(
      server.requestCount("GET", "/api/items?include_trash=true") >= 1, 3000);
  QTRY_COMPARE_WITH_TIMEOUT(client.cachedShows().value(0).notes,
                            QStringLiteral("server value"), 3000);
  QTRY_VERIFY_WITH_TIMEOUT(
      WatchlistCache::loadPendingItemEdits().operations.isEmpty(), 3000);
}

void WatchlistClientTest::contractMismatch426KeepsPendingEditDurable() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  int patches = 0;
  server.responseHandler =
      [&patches](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      return jsonResponse(
          R"json([{"id":"tt_contract_426","type":"tv","title":"Contract","added_at":"2020-01-01T12:00:00Z","notes":"server value"}])json");
    }
    if (req.method == "PATCH") {
      ++patches;
      return httpResponse(
          426, "Upgrade Required",
          R"json({"code":"CONTRACT_MISMATCH","message":"update MyMedia"})json",
          "Content-Type: application/json\r\nX-Contract-Revision: sha256:server\r\n");
    }
    return jsonResponse("[]");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  MediaItem show = makeShow("tt_contract_426", "Contract", 0, 0);
  show.notes = QStringLiteral("server value");
  client.cacheShows({show});

  client.updateNotes(show.id, QStringLiteral("local edit"));
  QTRY_VERIFY_WITH_TIMEOUT(patches >= 1, 3000);
  QTest::qWait(150);
  auto queued = WatchlistCache::loadPendingItemEdits();
  QCOMPARE(queued.operations.size(), 1);
  QCOMPARE(queued.operations.front().itemId, QStringLiteral("tt_contract_426"));
  QVERIFY(client.isServerOnline());

  // The next successful snapshot replays the queued edit, and another 426
  // must keep it durable instead of treating it as a final refusal.
  const int patchesBeforeReplay = patches;
  client.fetchShows();
  QTRY_VERIFY_WITH_TIMEOUT(patches > patchesBeforeReplay, 3000);
  QTest::qWait(150);
  queued = WatchlistCache::loadPendingItemEdits();
  QCOMPARE(queued.operations.size(), 1);
}

void WatchlistClientTest::refusedCreateKeepsNothingCached() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "POST" && req.path == "/api/items") {
      return httpResponse(422, "Unprocessable Entity",
                          R"json({"error":"refused"})json",
                          "Content-Type: application/json\r\n");
    }
    return jsonResponse("[]");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  QSignalSpy completed(&client, &WatchlistClient::itemAddCompleted);
  bool called = false;
  bool succeeded = true;
  bool offline = true;
  client.addShow(
      "tt_refused", "Refused Show", std::nullopt, false, false,
      QStringLiteral("typed note"), {}, false, false, QString(), QString(),
      QDateTime(),
      [&called, &succeeded, &offline](bool success, bool wasOffline) {
        called = true;
        succeeded = success;
        offline = wasOffline;
      });

  QTRY_VERIFY_WITH_TIMEOUT(called, 3000);
  QVERIFY(!succeeded);
  QVERIFY(!offline);
  QVERIFY(client.cachedShows().isEmpty());
  QCOMPARE(completed.size(), 1);
  QVERIFY(!completed.first().at(1).toBool());
  QVERIFY(!completed.first().at(2).toBool());
}

void WatchlistClientTest::movieSynopsisRefreshWaitsForQueuedCreate() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  std::atomic_bool createAccepted = false;
  std::atomic_bool refreshBeforeCreate = false;
  server.responseHandler = [&createAccepted, &refreshBeforeCreate](
                               const MockHttpServer::Request &req) {
    if (req.method == "POST" && req.path == "/api/items") {
      createAccepted.store(true);
      return httpResponse(201, "Created", "{}",
                          "Content-Type: application/json\r\n");
    }
    if (req.method == "POST" && req.path == "/api/items/tt99999991/refresh") {
      if (!createAccepted.load()) {
        refreshBeforeCreate.store(true);
        return httpResponse(404, "Not Found",
                            R"json({"code":"ITEM_NOT_FOUND"})json",
                            "Content-Type: application/json\r\n");
      }
      return jsonResponse(
          R"json({"id":"tt99999991","type":"movie","title":"Race Movie","added_at":"2020-11-30T00:00:00Z","synopsis":"Resolved after create."})json");
    }
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      return jsonResponse("[]");
    }
    return jsonResponse("{}");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  connect(&client, &WatchlistClient::showsLoaded, &client,
          [&client](const QList<MediaItem> &shows) {
            for (const MediaItem &show : shows) {
              if (show.id == QStringLiteral("tt99999991") &&
                  show.synopsis.isEmpty()) {
                client.ensureSynopsis(show.id);
                // The details panel asks for a film's synopsis directly; both
                // entry points must wait for the create to land.
                client.ensureMovieSynopsis(show.id);
              }
            }
          });

  client.addItem(makeMovie("tt99999991", "Race Movie"));
  QTRY_COMPARE_WITH_TIMEOUT(server.requestCount("POST", "/api/items"), 1, 3000);
  QTRY_COMPARE_WITH_TIMEOUT(
      server.requestCount("POST", "/api/items/tt99999991/refresh"), 1, 3000);
  QVERIFY(createAccepted.load());
  QVERIFY(!refreshBeforeCreate.load());
}

void WatchlistClientTest::tvCreateUsesDaemonMetadataRefresh() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &req) {
    if (req.method == "POST" && req.path == "/api/items") {
      return httpResponse(201, "Created", "{}",
                          "Content-Type: application/json\r\n");
    }
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      return jsonResponse("[]");
    }
    return jsonResponse("{}");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  bool completed = false;
  bool succeeded = false;
  client.addItem(makeShow("tt99999992", "Daemon Refreshed Show", 0, 0),
                 [&completed, &succeeded](bool success, bool, const QString &) {
                   completed = true;
                   succeeded = success;
                 });

  QTRY_VERIFY_WITH_TIMEOUT(completed, 3000);
  QVERIFY(succeeded);
  client.flushPendingRequests(3000);
  QCOMPARE(server.requestCount("POST", "/api/items/tt99999992/refresh"), 0);
}

// An add, a delete and a watch mark made while the daemon is unreachable are
// durable commands, not just cached rows: a restart replays each exactly once,
// and the add still carries the notes the user typed with it.
void WatchlistClientTest::offlineLifecycleOpsReplayOnceAfterRestart() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  bool writesAccepted = false;
  server.responseHandler =
      [&writesAccepted](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      return jsonResponse(
          R"json([{"id":"tt_gone","type":"tv","title":"Gone","added_at":"2020-01-01T12:00:00Z"},
                   {"id":"tt_watched","type":"tv","title":"Watched","added_at":"2020-01-01T12:00:00Z","total_units":8}])json");
    }
    if (!writesAccepted) {
      return httpResponse(500, "Internal Server Error", "{}",
                          "Content-Type: application/json\r\n");
    }
    if (req.method == "POST" && req.path == "/api/items") {
      return httpResponse(201, "Created", "{}",
                          "Content-Type: application/json\r\n");
    }
    if (req.method == "DELETE") {
      return httpResponse(204, "No Content", QByteArray());
    }
    return jsonResponse("{}");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  MediaItem created = makeShow("tt_offline_add", "Offline Add", 0, 0);
  created.notes = QStringLiteral("typed while offline");

  bool addAcceptedOffline = false;
  {
    WatchlistClient client(config);
    client.fetchShows();
    QTRY_COMPARE_WITH_TIMEOUT(client.cachedShows().size(), 2, 3000);

    client.addItem(created, [&addAcceptedOffline](bool success, bool offline,
                                                  const QString &) {
      addAcceptedOffline = success && offline;
    });
    QTRY_VERIFY_WITH_TIMEOUT(addAcceptedOffline, 3000);

    std::optional<MutationOutcome> deleteOutcome;
    client.deleteShow(
        QStringLiteral("tt_gone"),
        [&deleteOutcome](MutationOutcome outcome) { deleteOutcome = outcome; });
    QTRY_VERIFY_WITH_TIMEOUT(deleteOutcome.has_value(), 3000);
    QCOMPARE(*deleteOutcome, MutationOutcome::Offline);

    client.markWatched(QStringLiteral("tt_watched"), quint32(2), true);

    const WatchlistCache::PendingItemEditsLoad queued =
        WatchlistCache::loadPendingItemEdits();
    QVERIFY(queued.valid);
    QCOMPARE(queued.operations.size(), 3);
    QVERIFY(queued.operations.at(0).op ==
            WatchlistCache::PendingItemOp::Create);
    QVERIFY(queued.operations.at(1).op ==
            WatchlistCache::PendingItemOp::Delete);
    QVERIFY(queued.operations.at(2).op ==
            WatchlistCache::PendingItemOp::Progress);
    const QList<MediaItem> painted = client.cachedShows();
    const bool addShown = std::any_of(
        painted.cbegin(), painted.cend(), [](const MediaItem &item) {
          return item.id == QStringLiteral("tt_offline_add") && !item.isDeleted;
        });
    QVERIFY(addShown);

    // Each command is attempted once and then waits: a daemon that cannot take
    // writes must not be retried on every further edit.
    QTRY_COMPARE_WITH_TIMEOUT(server.requestCount("POST", "/api/items"), 1,
                              3000);
    QTRY_COMPARE_WITH_TIMEOUT(
        server.requestCount("DELETE", "/api/items/tt_gone"), 1, 3000);
    QTRY_COMPARE_WITH_TIMEOUT(
        server.requestCount("POST", "/api/items/tt_watched/progress"), 1, 3000);
  }

  server.receivedRequests.clear();
  writesAccepted = true;
  WatchlistClient restarted(config);
  restarted.loadCachedShows();
  const QList<MediaItem> restored = restarted.cachedShows();
  const bool queuedAddRestored = std::any_of(
      restored.cbegin(), restored.cend(), [](const MediaItem &item) {
        return item.id == QStringLiteral("tt_offline_add");
      });
  QVERIFY(queuedAddRestored);

  restarted.fetchShows();
  QTRY_VERIFY_WITH_TIMEOUT(
      WatchlistCache::loadPendingItemEdits().operations.isEmpty(), 5000);
  QCOMPARE(server.requestCount("POST", "/api/items"), 1);
  QCOMPARE(server.requestCount("DELETE", "/api/items/tt_gone"), 1);
  QCOMPARE(server.requestCount("POST", "/api/items/tt_watched/progress"), 1);
  const QJsonObject createPayload =
      server.lastBody(QStringLiteral("/api/items"));
  QCOMPARE(createPayload.value(QStringLiteral("id")).toString(),
           QStringLiteral("tt_offline_add"));
  QCOMPARE(createPayload.value(QStringLiteral("notes")).toString(),
           QStringLiteral("typed while offline"));
}

void WatchlistClientTest::queuedCommandDrainsAfterApiRecovery() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer reserved;
  QVERIFY(reserved.listen(QHostAddress::LocalHost, 0));
  const quint16 port = reserved.serverPort();
  reserved.close();

  Config config;
  config.watchlistApiUrl = QStringLiteral("http://127.0.0.1:%1/api").arg(port);
  MediaItem item = makeShow("tt_reconnect_add", "Reconnect Add", 0, 0);
  item.notes = QStringLiteral("typed offline");

  bool addAcceptedOffline = false;
  int completions = 0;
  WatchlistClient client(config);
  client.addItem(item, [&](bool success, bool offline, const QString &) {
    ++completions;
    addAcceptedOffline = success && offline;
  });
  QTRY_VERIFY_WITH_TIMEOUT(addAcceptedOffline, 3000);
  QCOMPARE(WatchlistCache::loadPendingItemEdits().operations.size(), 1);

  // The daemon appears on the port this client already points at.
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, port));
  QList<QByteArray> createBodies;
  server.responseHandler =
      [&createBodies](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "POST" && req.path == "/api/items") {
      createBodies.append(req.body);
      return httpResponse(201, "Created", "{}",
                          "Content-Type: application/json\r\n");
    }
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      return jsonResponse("[]");
    }
    return jsonResponse("{}");
  };

  // No fetchShows(): an unrelated successful call is the only signal.
  client.fetchCustomOrder([](const QStringList &) {});

  QTRY_VERIFY_WITH_TIMEOUT(
      WatchlistCache::loadPendingItemEdits().operations.isEmpty(), 5000);
  QCOMPARE(completions, 1);
  QCOMPARE(createBodies.size(), 1);
  const QJsonObject createBody =
      QJsonDocument::fromJson(createBodies.first()).object();
  QCOMPARE(createBody.value(QStringLiteral("notes")).toString(),
           QStringLiteral("typed offline"));
}

void WatchlistClientTest::queuedCommandDrainsOnUnchangedSseRevision() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  const quint16 port = server.serverPort();
  MediaItem item = makeShow("tt_sse_reconnect", "SSE Reconnect", 0, 0);
  server.responseHandler =
      [&item](const MockHttpServer::Request &request) -> QByteArray {
    if (request.path == "/api/events") {
      return sseResponse(
          "event: state\ndata: {\"revision\":\"same-revision\"}\n\n");
    }
    if (request.method == "DELETE" &&
        request.path == "/api/items/tt_sse_reconnect") {
      item.isDeleted = true;
      return httpResponse(204, "No Content", QByteArray());
    }
    if (request.method == "GET" && request.path.startsWith("/api/items?")) {
      return jsonResponse(QJsonDocument(QJsonArray{item.toJsonObject()})
                              .toJson(QJsonDocument::Compact),
                          "X-Watchlist-Revision: same-revision\r\n");
    }
    return jsonResponse("[]");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  QList<MutationOutcome> outcomes;
  WatchlistClient client(config);
  QSignalSpy fetched(&client, &WatchlistClient::showsFetchCompleted);
  QSignalSpy watchOrdersLoaded(&client, &WatchlistClient::watchOrdersUpdated);
  client.fetchShows();
  QTRY_COMPARE_WITH_TIMEOUT(fetched.size(), 1, 3000);
  QCOMPARE(fetched.first().at(0).toString(), QStringLiteral("same-revision"));
  QVERIFY(fetched.first().at(1).toBool());
  QTRY_COMPARE_WITH_TIMEOUT(watchOrdersLoaded.size(), 1, 3000);

  client.enableEventStream();
  QTRY_VERIFY_WITH_TIMEOUT(server.requestCount("GET", "/api/events") > 0, 3000);
  server.close();
  client.deleteShow(item.id, [&outcomes](MutationOutcome outcome) {
    outcomes.append(outcome);
  });
  QTRY_COMPARE_WITH_TIMEOUT(outcomes.size(), 1, 3000);
  QCOMPARE(outcomes.first(), MutationOutcome::Offline);
  QCOMPARE(WatchlistCache::loadPendingItemEdits().operations.size(), 1);

  server.receivedRequests.clear();
  QVERIFY(server.listen(QHostAddress::LocalHost, port));
  QTRY_VERIFY_WITH_TIMEOUT(server.requestCount("GET", "/api/events") > 0, 4000);
  QTRY_VERIFY_WITH_TIMEOUT(
      WatchlistCache::loadPendingItemEdits().operations.isEmpty(), 3000);
  QCOMPARE(server.requestCount("DELETE", "/api/items/tt_sse_reconnect"), 1);
  QVERIFY(item.isDeleted);
  QCOMPARE(outcomes.size(), 1);
}

void WatchlistClientTest::flushPendingRequestsStopsTheEventStream() {
  Config config;
  config.watchlistApiUrl = TestSupport::kOfflineApiUrl;
  WatchlistClient client(config);
  client.enableEventStream();
  QVERIFY(client.isEventStreamActive());
  client.flushPendingRequests(50);
  QVERIFY(!client.isEventStreamActive());
}

void WatchlistClientTest::staleSnapshotDoesNotOverwriteLocalEdits() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  int listCalls = 0;
  server.responseHandler =
      [&listCalls](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      ++listCalls;
      MediaItem show = makeShow("tt_stale_edit", "Stale Edit", 1, 1);
      show.isIgnored =
          listCalls > 1; // the daemon applies the toggle after the snapshot
      return jsonResponse(QJsonDocument(QJsonArray{show.toJsonObject()})
                              .toJson(QJsonDocument::Compact),
                          "X-Watchlist-Revision: rev-1\r\n");
    }
    return jsonResponse("[]");
  };
  server.responseDelayMs = 200;

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  client.cacheShows({makeShow("tt_stale_edit", "Stale Edit", 1, 1)});

  bool staleSnapshotApplied = false;
  connect(&client, &WatchlistClient::showsLoaded, this,
          [&staleSnapshotApplied](const QList<MediaItem> &shows) {
            for (const MediaItem &show : shows) {
              if (show.id == QStringLiteral("tt_stale_edit") &&
                  !show.isIgnored) {
                staleSnapshotApplied = true;
              }
            }
          });

  QSignalSpy completed(&client, &WatchlistClient::showsFetchCompleted);
  client.fetchShows();
  client.setIgnoredIds({QStringLiteral("tt_stale_edit")});
  QTRY_VERIFY_WITH_TIMEOUT(completed.count() >= 2, 5000);

  QVERIFY(!staleSnapshotApplied);
  QVERIFY(!client.cachedShows().isEmpty());
  QVERIFY(client.cachedShows().first().isIgnored);
}

void WatchlistClientTest::acknowledgedEditInvalidatesConcurrentSnapshot() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  MediaItem stale = makeShow(QStringLiteral("tt_ack_race"),
                             QStringLiteral("Ack Race"), 1, 1);
  stale.notes = QStringLiteral("server");
  int listCalls = 0;
  server.responseHandler =
      [stale, &listCalls](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      ++listCalls;
      MediaItem item = stale;
      if (listCalls > 1) {
        item.notes = QStringLiteral("pending");
      }
      return jsonResponse(
          QJsonDocument(QJsonArray{item.toJsonObject()}).toJson(QJsonDocument::Compact));
    }
    if (req.method == "PATCH" && req.path == "/api/items/tt_ack_race") {
      return jsonResponse("{}");
    }
    return jsonResponse("[]");
  };
  // The PATCH is acknowledged before the stale list response arrives.
  server.responseDelayMs = 250;

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  client.cacheShows({stale});
  client.updateNotes(stale.id, QStringLiteral("pending"));
  QTRY_COMPARE_WITH_TIMEOUT(
      server.requestCount("PATCH", "/api/items/tt_ack_race"), 1, 3000);
  QSignalSpy completed(&client, &WatchlistClient::showsFetchCompleted);
  client.fetchShows();
  QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(
      WatchlistCache::loadPendingItemEdits().operations.isEmpty(), 3000);
  QTRY_COMPARE_WITH_TIMEOUT(client.cachedShows().value(0).notes,
                            QStringLiteral("pending"), 3000);
}

void WatchlistClientTest::clientBatchUpdateShowsPostsOptionsAndReturnsCount() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "POST" && req.path == "/api/shows/batch-update") {
      return QByteArrayLiteral(R"json({"updated_count":3})json");
    }
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      return jsonResponse("[]", "X-Watchlist-Revision: after-batch\r\n");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  QTemporaryDir tempDir;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");

  WatchlistClient client(config);
  bool callbackFired = false;
  bool succeeded = false;
  int updated = -1;
  client.batchUpdateShows(true, true, false,
                          [&](bool success, int updatedCount) {
                            callbackFired = true;
                            succeeded = success;
                            updated = updatedCount;
                          });

  QTRY_VERIFY_WITH_TIMEOUT(callbackFired, 5000);
  QVERIFY(succeeded);
  QCOMPARE(updated, 3);

  const auto batchRequests = server.receivedRequests;
  bool sentOptions = false;
  for (const auto &request : batchRequests) {
    if (request.method != "POST" || request.path != "/api/shows/batch-update") {
      continue;
    }
    const QJsonObject body = QJsonDocument::fromJson(request.body).object();
    QCOMPARE(body.value("force").toBool(), true);
    QCOMPARE(body.value("include_ended").toBool(), true);
    QCOMPARE(body.value("include_future").toBool(), false);
    sentOptions = true;
  }
  QVERIFY(sentOptions);
  QTRY_VERIFY_WITH_TIMEOUT(
      server.requestCount("GET", "/api/items?include_trash=true") >= 1, 3000);
}

void WatchlistClientTest::clientBatchUpdatePreviewUsesTheDaemonPlan() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" &&
        req.path.startsWith("/api/shows/batch-update/preview")) {
      return QByteArrayLiteral(
          R"json({"tracked_count":12,"selected_count":4})json");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  QTemporaryDir tempDir;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");

  WatchlistClient client(config);
  bool callbackFired = false;
  bool succeeded = false;
  int tracked = -1;
  int selected = -1;
  client.batchUpdatePreview(
      false, true, false,
      [&](bool success, int trackedCount, int selectedCount) {
        callbackFired = true;
        succeeded = success;
        tracked = trackedCount;
        selected = selectedCount;
      });

  QTRY_VERIFY_WITH_TIMEOUT(callbackFired, 5000);
  QVERIFY(succeeded);
  QCOMPARE(tracked, 12);
  QCOMPARE(selected, 4);

  QCOMPARE(server.receivedRequests.size(), 1);
  const QString path = server.receivedRequests.first().path;
  QVERIFY(path.contains(QStringLiteral("force=false")));
  QVERIFY(path.contains(QStringLiteral("include_ended=true")));
  QVERIFY(path.contains(QStringLiteral("include_future=false")));
}

void WatchlistClientTest::clientMetadataPreviewParsesDaemonPayload() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method != "GET" || !req.path.startsWith("/api/metadata/preview")) {
      return httpResponse(404, "Not Found", QByteArray());
    }
    if (!req.path.contains(QStringLiteral("type=tv"))) {
      return httpResponse(400, "Bad Request", QByteArray());
    }
    return QByteArrayLiteral(R"json({
      "synopsis": "Space opera.",
      "genres": ["Drama", "Sci-Fi"],
      "poster_url": "https://img.test/show.jpg",
      "status": "Running",
      "total_units": 4
    })json");
  };

  QTemporaryDir tempDir;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");

  WatchlistClient client(config);
  bool callbackFired = false;
  bool succeeded = false;
  MetadataPreview preview;
  client.fetchMetadataPreview("tt7000001", false,
                              [&](bool success, const MetadataPreview &result) {
                                callbackFired = true;
                                succeeded = success;
                                preview = result;
                              });

  QTRY_VERIFY_WITH_TIMEOUT(callbackFired, 5000);
  QVERIFY(succeeded);
  QCOMPARE(preview.synopsis, QStringLiteral("Space opera."));
  QCOMPARE(preview.genres, QStringList({"Drama", "Sci-Fi"}));
  QCOMPARE(preview.posterUrl, QStringLiteral("https://img.test/show.jpg"));
  QCOMPARE(preview.status, QStringLiteral("Running"));
  QCOMPARE(preview.totalUnits.value_or(0), 4u);

  QCOMPARE(server.receivedRequests.size(), 1);
  QVERIFY(server.receivedRequests.first().path.contains(
      QStringLiteral("id=tt7000001")));
}

// A snapshot must wake cache consumers once, not per record (that was
// quadratic).
void WatchlistClientTest::watchOrderSnapshotNotifiesOnce() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == QStringLiteral("GET") &&
        req.path == QStringLiteral("/api/anime/watch-orders")) {
      return jsonResponse(R"json([
        {"anilist_id": 1, "watchlist_id": "tt9900001", "title": "One", "items": []},
        {"anilist_id": 2, "watchlist_id": "tt9900002", "title": "Two", "items": []},
        {"anilist_id": 3, "watchlist_id": "tt9900003", "title": "Three", "items": []}
      ])json");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  QSignalSpy perRecord(&client, &WatchlistClient::watchOrderUpdated);
  QSignalSpy snapshot(&client, &WatchlistClient::watchOrdersUpdated);
  QVERIFY(perRecord.isValid());
  QVERIFY(snapshot.isValid());

  bool done = false;
  client.fetchWatchOrders([&done](bool success) {
    QVERIFY(success);
    done = true;
  });
  QTRY_VERIFY_WITH_TIMEOUT(done, 3000);
  QCOMPARE(snapshot.count(), 1);
  QCOMPARE(perRecord.count(), 0);
  QCOMPARE(client.cachedWatchOrder(QStringLiteral("tt9900002")).title,
           QStringLiteral("Two"));
}

// The daemon resolves and verifies the title against AniList, including
// synonyms its timeline does not carry ("Heavenly Delusion" is only
// "Tengoku Daimakyo" there). The client must not re-check the entry titles: it
// cannot see the synonym, and doing so rejected legitimate records.
void WatchlistClientTest::refreshWatchOrderTrustsTheDaemonsResolution() {
  QFile::remove(Config::defaultDataDir() +
                QStringLiteral("/watch_orders.json"));

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == QStringLiteral("GET") &&
        req.path.startsWith(QStringLiteral("/api/anime/watch-order"))) {
      return jsonResponse(R"json({
        "anilist_id": 155783,
        "watchlist_id": "tt22248372",
        "title": "Heavenly Delusion",
        "items": [
          {"id": 155783, "title_romaji": "Tengoku Daimakyo",
           "title_english": "", "format": "TV", "section": "main", "new": false}
        ]
      })json");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);

  MediaItem item;
  item.id = QStringLiteral("tt22248372");
  item.title = QStringLiteral("Heavenly Delusion");
  item.type = QStringLiteral("tv");
  item.tags = {QStringLiteral("ANIME")};

  bool done = false;
  bool succeeded = false;
  client.refreshWatchOrder(item,
                           [&](bool success, const WatchOrderRecord &record) {
                             succeeded = success;
                             QVERIFY(!record.isEmpty());
                             QCOMPARE(record.entries.size(), 1);
                             QCOMPARE(record.entries.first().node.titleRomaji,
                                      QStringLiteral("Tengoku Daimakyo"));
                             done = true;
                           });
  QTRY_VERIFY_WITH_TIMEOUT(done, 3000);
  QVERIFY(succeeded);
  QVERIFY(
      !client.cachedWatchOrder(QStringLiteral("tt22248372")).entries.isEmpty());
  // The daemon owns watch_orders.json; the client never writes it.
  QVERIFY(!QFile::exists(Config::defaultDataDir() +
                         QStringLiteral("/watch_orders.json")));
}

void WatchlistClientTest::airingLookupNotFoundKeepsTheDaemonOnline() {
  // A 404 from AniList means "no anime found", not that the daemon is offline.
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == QStringLiteral("GET") &&
        req.path.startsWith(QStringLiteral("/api/anime/airing"))) {
      return httpResponse(
          404, "Not Found",
          QByteArrayLiteral(R"json({"code":"ANILIST_NOT_FOUND"})json"));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);

  bool done = false;
  bool succeeded = true;
  client.fetchAnimeAiring(QString(), 587001,
                          [&](bool success, const AniListAiringSchedule &) {
                            succeeded = success;
                            done = true;
                          });
  QTRY_VERIFY_WITH_TIMEOUT(done, 3000);
  QVERIFY(!succeeded);
  QVERIFY2(client.isServerOnline(),
           "a 404 answer proves the daemon is reachable");
}

void WatchlistClientTest::refreshWatchOrderKeepsLocalOverrides() {
  QFile::remove(Config::defaultDataDir() +
                QStringLiteral("/watch_orders.json"));

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == QStringLiteral("GET") &&
        req.path.startsWith(QStringLiteral("/api/anime/watch-order"))) {
      return jsonResponse(R"json({
        "anilist_id": 9001,
        "watchlist_id": "tt9001",
        "title": "Pinned Show",
        "manual_order": true,
        "overrides": {"901": {"ignored": "true"}},
        "items": [
          {"id": 901, "title_english": "Pinned Show", "format": "TV",
           "start_date": "2020-01-01", "section": "main", "new": false},
          {"id": 902, "title_english": "Pinned Show Season 2", "format": "TV",
           "start_date": "2023-01-01", "section": "main", "new": false}
        ]
      })json");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);

  MediaItem item;
  item.id = QStringLiteral("tt9001");
  item.title = QStringLiteral("Pinned Show");
  item.type = QStringLiteral("tv");

  bool done = false;
  bool succeeded = false;
  client.refreshWatchOrder(item, [&](bool success, const WatchOrderRecord &) {
    succeeded = success;
    done = true;
  });
  QTRY_VERIFY_WITH_TIMEOUT(done, 3000);
  QVERIFY(succeeded);

  const WatchOrderRecord cached = client.cachedWatchOrder(item.id);
  QVERIFY(!cached.isEmpty());
  QVERIFY(cached.overrides.contains(QStringLiteral("901")));
  QCOMPARE(cached.overrides.value(QStringLiteral("901"))
               .toObject()
               .value(QStringLiteral("ignored"))
               .toString(),
           QStringLiteral("true"));
  QVERIFY(cached.manualOrder);
  QCOMPARE(cached.entries.size(), 2);
}

void WatchlistClientTest::imdbLookupsComeFromTheDaemon() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));

  QImage cover(8, 8, QImage::Format_RGB32);
  cover.fill(QColor("#1b5e20"));
  QByteArray coverBytes;
  QBuffer buffer(&coverBytes);
  QVERIFY(buffer.open(QIODevice::WriteOnly));
  QVERIFY(cover.save(&buffer, "JPEG"));

  int searches = 0;
  int posterLookups = 0;
  int downloads = 0;
  const QString coverUrl =
      QStringLiteral("http://127.0.0.1:%1/cover.jpg").arg(server.serverPort());
  server.responseHandler =
      [&, coverUrl](const MockHttpServer::Request &req) -> QByteArray {
    if (req.path.startsWith(QStringLiteral("/api/imdb/search"))) {
      ++searches;
      return jsonResponse(
          R"json([{"imdb_id":"tt23148340","title":"Crystal Lake","type":"TV series","year":2026,"cast":"A cast","is_movie":false}])json");
    }
    if (req.path.startsWith(QStringLiteral("/api/imdb/poster"))) {
      ++posterLookups;
      return jsonResponse(QStringLiteral(R"json({"image_url":"%1"})json")
                              .arg(coverUrl)
                              .toUtf8());
    }
    if (req.path == QStringLiteral("/cover.jpg")) {
      ++downloads;
      return httpResponse(200, "OK", coverBytes,
                          "Content-Type: image/jpeg\r\n");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  ImdbApi api;
  api.setWatchlistClient(&client);

  bool searched = false;
  QList<ImdbSearchResult> found;
  connect(&api, &ImdbApi::searchCompleted, this,
          [&](const QList<ImdbSearchResult> &results) {
            searched = true;
            found = results;
          });
  api.search(QStringLiteral("Crystal Lake"));
  QTRY_VERIFY_WITH_TIMEOUT(searched, 5000);
  QCOMPARE(searches, 1);
  QCOMPARE(found.size(), 1);
  QCOMPARE(found.first().imdbId, QStringLiteral("tt23148340"));
  QCOMPARE(found.first().year, 2026);
  QCOMPARE(found.first().isMovie, false);

  // The daemon names the poster URL; the app only downloads those bytes.
  bool posted = false;
  connect(&api, &ImdbApi::posterLoaded, this, [&](const QString &id) {
    if (id.compare(QStringLiteral("tt23148340"), Qt::CaseInsensitive) == 0) {
      posted = true;
    }
  });
  api.ensurePoster(QStringLiteral("tt23148340"),
                   QStringLiteral("Crystal Lake"));
  QTRY_VERIFY_WITH_TIMEOUT(posted, 5000);
  QCOMPARE(posterLookups, 1);
  QCOMPARE(downloads, 1);
  QVERIFY(!api.cachedPoster(QStringLiteral("tt23148340")).isNull());
}

void WatchlistClientTest::fetchFailureDoesNotRewriteCache() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      return httpResponse(500, "Internal Server Error", QByteArray());
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  CountingStore store;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config, store);

  const MediaItem cached =
      makeShow("tt_failed_fetch_cache", "Failed Fetch Cache", 1, 2);
  client.cacheShows({cached});
  QCOMPARE(store.writes, 1);

  QSignalSpy completed(&client, &WatchlistClient::showsFetchCompleted);
  client.fetchShows();
  QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 5000);
  QCOMPARE(completed.first().at(1).toBool(), false);

  // A failed fetch keeps the existing cache bytes untouched.
  QCOMPARE(store.writes, 1);
  const QList<MediaItem> inMemory = client.cachedShows();
  QCOMPARE(inMemory.size(), 1);
  QCOMPARE(inMemory.first().id, cached.id);
}

void WatchlistClientTest::clientMalformedItemSnapshotKeepsCachedShows() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path.startsWith("/api/items")) {
      // A JSON object is the wrong shape for a list endpoint and must not empty
      // the cache.
      return jsonResponse("{}");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  QTemporaryDir tempDir;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");
  WatchlistClient client(config);

  const MediaItem cached =
      makeShow("tt_cached_snapshot", "Cached Snapshot", 1, 2);
  client.cacheShows({cached});

  QSignalSpy completed(&client, &WatchlistClient::showsFetchCompleted);
  client.fetchShows();
  QTRY_COMPARE_WITH_TIMEOUT(completed.count(), 1, 5000);
  QCOMPARE(completed.first().at(1).toBool(), false);

  const QList<MediaItem> inMemory = client.cachedShows();
  QCOMPARE(inMemory.size(), 1);
  QCOMPARE(inMemory.first().id, cached.id);
  const QList<MediaItem> onDisk = WatchlistCache::load();
  QCOMPARE(onDisk.size(), 1);
  QCOMPARE(onDisk.first().id, cached.id);
}

void WatchlistClientTest::
    clientMalformedWatchOrderSnapshotKeepsCachedRecords() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" &&
        req.path.startsWith(QStringLiteral("/api/anime/watch-orders"))) {
      return jsonResponse("not json");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);

  WatchOrderRecord record;
  record.watchlistId = QStringLiteral("tt_wo_snapshot");
  record.title = QStringLiteral("Snapshot");
  WatchOrderStoredEntry entry;
  entry.node.id = 42;
  entry.node.titleRomaji = QStringLiteral("Entry");
  entry.section = WatchOrderSection::Main;
  entry.displayOrder = 1;
  record.entries.append(entry);
  client.cacheWatchOrderRecord(record);

  bool done = false;
  bool succeeded = true;
  client.fetchWatchOrders([&](bool success) {
    done = true;
    succeeded = success;
  });
  QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
  QVERIFY(!succeeded);

  const WatchOrderRecord cached = client.cachedWatchOrder(record.watchlistId);
  QCOMPARE(cached.watchlistId, record.watchlistId);
  QCOMPARE(cached.entries.size(), 1);
  QCOMPARE(cached.entries.first().node.id, quint64{42});
}

void WatchlistClientTest::clientMalformedIgnoredListKeepsCachedIds() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" && req.path == QStringLiteral("/api/ignored")) {
      return jsonResponse("{}");
    }
    // The optimistic add request; its body is irrelevant here.
    return jsonResponse("{}");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  client.setIgnoredIds({QStringLiteral("tt_keep_ignored")});

  bool done = false;
  QSet<QString> received;
  client.fetchIgnoredIds([&](const QSet<QString> &ids) {
    done = true;
    received = ids;
  });
  QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
  QVERIFY(received.contains(QStringLiteral("tt_keep_ignored")));
}

void WatchlistClientTest::clientMalformedCustomOrderKeepsCachedOrder() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) -> QByteArray {
    return jsonResponse("{}");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  client.setCustomOrder({QStringLiteral("tt_keep_order")});

  bool done = false;
  QStringList received;
  client.fetchCustomOrder([&](const QStringList &order) {
    done = true;
    received = order;
  });
  QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
  QCOMPARE(received, QStringList({QStringLiteral("tt_keep_order")}));
  QCOMPARE(client.cachedCustomOrder(),
           QStringList({QStringLiteral("tt_keep_order")}));
}

void WatchlistClientTest::imdbCorruptPosterCacheIsRefetched() {
  const QString id = QStringLiteral("tt123456789");
  const QString posterRoot = ImdbApi::posterCacheRoot();
  const QString posterPath =
      posterRoot + QStringLiteral("/") + id + QStringLiteral(".jpg");
  const QString thumbPath =
      posterRoot + QStringLiteral("/thumbnails/") + id + QStringLiteral(".jpg");
  QDir().mkpath(posterRoot + QStringLiteral("/thumbnails"));
  QFile::remove(posterPath);
  QFile::remove(thumbPath);
  QFile corrupt(posterPath);
  QVERIFY(corrupt.open(QIODevice::WriteOnly));
  QCOMPARE(corrupt.write("not an image"), qint64(12));
  corrupt.close();

  QImage cover(8, 8, QImage::Format_RGB32);
  cover.fill(QColor("#1b5e20"));
  QByteArray coverBytes;
  QBuffer buffer(&coverBytes);
  QVERIFY(buffer.open(QIODevice::WriteOnly));
  QVERIFY(cover.save(&buffer, "JPEG"));

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  int posterLookups = 0;
  int downloads = 0;
  const QString coverUrl =
      QStringLiteral("http://127.0.0.1:%1/cover.jpg").arg(server.serverPort());
  server.responseHandler =
      [&, coverUrl](const MockHttpServer::Request &req) -> QByteArray {
    if (req.path.startsWith(QStringLiteral("/api/imdb/poster"))) {
      ++posterLookups;
      return jsonResponse(QStringLiteral(R"json({"image_url":"%1"})json")
                              .arg(coverUrl)
                              .toUtf8());
    }
    if (req.path == QStringLiteral("/cover.jpg")) {
      ++downloads;
      return httpResponse(200, "OK", coverBytes,
                          "Content-Type: image/jpeg\r\n");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  QTemporaryDir tempDir;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");
  WatchlistClient client(config);
  ImdbApi api;
  api.setWatchlistClient(&client);

  QSignalSpy posterSpy(&api, &ImdbApi::posterLoaded);
  api.ensurePoster(id, QStringLiteral("Corrupt Poster"));
  QTRY_COMPARE_WITH_TIMEOUT(posterSpy.count(), 1, 5000);
  QCOMPARE(posterLookups, 1);
  QCOMPARE(downloads, 1);
  QVERIFY(!api.cachedPoster(id).isNull());
  QVERIFY(QFile::exists(posterPath));

  QFile::remove(posterPath);
  QFile::remove(thumbPath);
}

QTEST_MAIN(WatchlistClientTest)
#include "watchlist_client_test.moc"
