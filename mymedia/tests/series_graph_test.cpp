#include "catalogue/addshowdialog.h"
#include "catalogue/recommendationsdialog.h"
#include "core/config.h"
#include "catalogue/imdbapi.h"
#include "core/models.h"
#include "streaming/core/streamassignments.h"
#include "mock_http_server.h"
#include "support/test_support.h"
#include "support/watchlist_features_support.h"
#include "support/widget_harness.h"
#include "test_environment.h"
#include "watchorder/inlinewatchorderwidget.h"
#include "watchlist/view/itemdetailswidget.h"
#include "api/watchlistclient.h"
#include "seriesgraph/seriesgraphdialog.h"
#include "seriesgraph/seriesgraphmodel.h"
#include "watchlist/view/watchlistdelegate.h"
#include "watchlist/model/watchlistmodel.h"
#include "api/watchlistmodels.h"
#include "watchlist/view/watchlistwidget.h"
#include "watchorder/watchordertable.h"
#include <QJsonArray>
#include <QJsonObject>
#include <QMouseEvent>
#include <QScrollArea>
#include <QSignalSpy>
#include <QToolTip>
#include <QJsonDocument>
#include <QtTest>
#include <atomic>
#include <common-qt/file_lock.h>
#include <common-qt/heatmap_grid_widget.h>
#include <common-qt/json_store.h>
#include <common-qt/resizable_text_edit.h>
#include <common-qt/standard_list_item_delegate.h>
#include <common-qt/table_widget.h>
#include <common-qt/widgets.h>
#include <thread>

/// The inline series graph panel and its dialog.
class SeriesGraphTest : public QObject, public TestEnvironment {
  Q_OBJECT

private slots:
  void initTestCase() { init(); }
  void seriesGraphDisplayHelpers();
  void seriesGraphWireFieldsMapOntoDomainStructs();
  void seriesGraphLoaderUsesImdbIdAndOverride();
  void seriesGraphLoaderReportsDaemonErrorsAndHonoursCancel();
  void seriesGraphAddsAniListUpcomingEpisodes();
  void seriesGraphAiringWaitsForWatchOrdersAndUsesResolvedId();
  void seriesGraphHeatmapTooltipIncludesReviewCount();
  void seriesGraphPanelShowsHeatmapForSeriesWithoutWatchOrder();
  void seriesGraphUnreleasedTitlesSkipFetching();
  void seriesGraphCanBeDisabledFromRowMenuAndPersists();
  void seriesGraphPanelScrollsWhenTheShowOutgrowsIt();
  void seriesGraphDialogTakesOverInlinePanelLoad();
  void inlineSeriesGraphPanelTakesOverDialogLoad();
  void seriesGraphDialogImdbDisambiguation_data();
  void seriesGraphDialogImdbDisambiguation();
  void seriesGraphDialogNoMatchPrefillsSearchAndShowsPopover();
  void seriesGraphDialogActivatingSearchResultLoadsOverride();
  void seriesGraphSearchClickLoadsTheClickedRowNotTheFirst();
  void seriesGraphMakeDefaultPersistsOverride();
  void seriesGraphButtonOpensDialogWhenTitleDoesNotMatch();
  void seriesGraphButtonOpensDialogForDetailsItemWithoutListSelection();
  void seriesGraphDialogOpeningWithMatchDoesNotShowSearchPopover();
  void seriesGraphSearchPopoverRowsAreFullWidth();
  void seriesGraphSearchDebouncesAtFiveHundredMs();
  void seriesGraphSearchKeepsFocusWhileDebounceFires();
};

void SeriesGraphTest::seriesGraphDisplayHelpers() {
  SeriesGraphShow show;
  show.name = QStringLiteral("Example Series A: New Season");
  show.year = QStringLiteral("2025");
  show.imdbId = QStringLiteral("tt7000007");
  show.expectedImdbId = QStringLiteral("tt7000007");
  show.imdbMatched = true;
  QCOMPARE(seriesGraphDisplayTitle(show),
           QStringLiteral("Example Series A: New Season (2025)"));
  QVERIFY(!show.matchWarning());
  show.imdbMatched = false;
  QVERIFY(show.matchWarning());

  QCOMPARE(seriesGraphImdbId(QStringLiteral("tt7000007")),
           QStringLiteral("tt7000007"));
  QVERIFY(seriesGraphImdbId(QStringLiteral("tt_heatmap_show")).isEmpty());
  QVERIFY(seriesGraphImdbId(QStringLiteral("tvdb-123")).isEmpty());

  QCOMPARE(parseSeriesGraphShowId(QStringLiteral(
               "https://seriesgraph.com/show/800002-example-series-a")),
           800002);
  QCOMPARE(parseSeriesGraphShowId(QStringLiteral(" 42 ")), 42);
  QCOMPARE(parseSeriesGraphShowId(QStringLiteral("not an id")), 0);
}

/// The wire shape maps through the generated table: nested seasons and
/// episodes, the AniList schedule, and the season-1 fallback the daemon leaves
/// to the client.
void SeriesGraphTest::seriesGraphWireFieldsMapOntoDomainStructs() {
  const QByteArray json = R"({
    "show": {
      "id": 800002,
      "name": "Example Series A: New Season",
      "year": "2025",
      "synopsis": "A new season of Example Series A.",
      "imdb_id": "tt7000007",
      "expected_imdb_id": "tt0000001",
      "imdb_matched": false
    },
    "seasons": [{
      "season_number": 1,
      "average_rating": 7.9,
      "episodes": [{
        "season_number": 1,
        "episode_number": 2,
        "name": "Episode Two",
        "rating": 8.1,
        "votes": 1200,
        "air_date": "2026-01-02",
        "overview": "What happened next.",
        "tconst": "tt9000001",
        "announced": true
      }]
    }],
    "start_season": 0,
    "airing": {
      "id": 21,
      "id_mal": 5,
      "site_url": "https://anilist.co/anime/21",
      "title": "Example Series P",
      "status": "RELEASING",
      "format": "TV",
      "episodes": 12,
      "next": {"episode": 7, "airing_at": 1790000000, "time_until_airing": 3600},
      "upcoming": [{"episode": 8, "airing_at": 1790600000, "time_until_airing": 86400}]
    }
  })";

  const SeriesGraphSeries series =
      seriesGraphSeriesFromApi(QJsonDocument::fromJson(json).object());

  QCOMPARE(series.show.id, qint64(800002));
  QCOMPARE(series.show.name, QStringLiteral("Example Series A: New Season"));
  QCOMPARE(series.show.year, QStringLiteral("2025"));
  QCOMPARE(series.show.synopsis,
           QStringLiteral("A new season of Example Series A."));
  QCOMPARE(series.show.imdbId, QStringLiteral("tt7000007"));
  QCOMPARE(series.show.expectedImdbId, QStringLiteral("tt0000001"));
  QVERIFY(!series.show.imdbMatched);
  QVERIFY(series.show.matchWarning());

  QCOMPARE(series.seasons.size(), 1);
  const SeriesGraphSeason &season = series.seasons.first();
  QCOMPARE(season.seasonNumber, 1);
  QCOMPARE(season.averageRating, 7.9);
  QCOMPARE(season.episodes.size(), 1);
  const SeriesGraphEpisode &episode = season.episodes.first();
  QCOMPARE(episode.seasonNumber, 1);
  QCOMPARE(episode.episodeNumber, 2);
  QCOMPARE(episode.name, QStringLiteral("Episode Two"));
  QCOMPARE(episode.rating, 8.1);
  QCOMPARE(episode.votes, 1200);
  QCOMPARE(episode.airDate, QStringLiteral("2026-01-02"));
  QCOMPARE(episode.overview, QStringLiteral("What happened next."));
  QCOMPARE(episode.tconst, QStringLiteral("tt9000001"));
  QVERIFY(episode.announced);

  // The daemon reports 0 until the item has progress; the graph opens on
  // season 1.
  QCOMPARE(series.startSeason, quint32(1));

  QCOMPARE(series.airing.id, quint64(21));
  QCOMPARE(series.airing.idMal, quint64(5));
  QCOMPARE(series.airing.title, QStringLiteral("Example Series P"));
  QCOMPARE(series.airing.status, QStringLiteral("RELEASING"));
  QCOMPARE(series.airing.format, QStringLiteral("TV"));
  QCOMPARE(series.airing.episodes, 12);
  QVERIFY(series.airing.next.has_value());
  QCOMPARE(series.airing.next->episode, 7);
  QCOMPARE(series.airing.next->airingAt, qint64(1790000000));
  QCOMPARE(series.airing.next->timeUntilAiring, qint64(3600));
  QCOMPARE(series.airing.upcoming.size(), 1);
  QCOMPARE(series.airing.upcoming.first().episode, 8);
  QCOMPARE(series.airing.announcedEpisode(), 8);

  // No schedule yet (an airing title AniList has not announced) decodes to
  // empty rather than to a schedule with a phantom episode.
  const SeriesGraphSeries withoutSchedule = seriesGraphSeriesFromApi(
      QJsonDocument::fromJson(
          R"({"show": {"id": 1, "name": "Show"}, "seasons": [], "start_season": 1})")
          .object());
  QVERIFY(withoutSchedule.airing.isEmpty());
  QCOMPARE(withoutSchedule.startSeason, quint32(1));
  QCOMPARE(withoutSchedule.seasons.size(), 0);
}

void SeriesGraphTest::seriesGraphLoaderUsesImdbIdAndOverride() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      if (request.path.contains(QStringLiteral("show_id=999"))) {
        return CommonQtTest::jsonResponse(seriesGraphAnswer(
            999, QStringLiteral("Overridden Show"),
            QJsonArray{seriesGraphSeasonObject(
                1, QJsonArray{seriesGraphEpisodeObject(1, 1, 8.0)})},
            1, {}, QStringLiteral("2021"), QStringLiteral("tt9990001"),
            QStringLiteral("tt7000007"), false));
      }
      return CommonQtTest::jsonResponse(seriesGraphAnswer(
          800002, QStringLiteral("Example Series A: New Season"),
          QJsonArray{seriesGraphSeasonObject(
              1, QJsonArray{seriesGraphEpisodeObject(1, 1, 8.0)})},
          1, {}, QStringLiteral("2025"), QStringLiteral("tt7000007"),
          QStringLiteral("tt7000007"), true));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  SeriesGraphDaemonClient daemon(server.apiUrl());
  WatchlistClient &controller = daemon.client;
  SeriesGraphLoader loader;
  loader.setController(&controller);

  SeriesGraphShow matched;
  connect(&loader, &SeriesGraphLoader::showResolved, this,
          [&matched](const SeriesGraphShow &show) { matched = show; });
  loader.load(QStringLiteral("Example Series A"), 0,
              QStringLiteral("tt7000007"));

  QTRY_COMPARE_WITH_TIMEOUT(matched.id, qint64(800002), 5000);
  QVERIFY(matched.imdbMatched);
  QCOMPARE(matched.name, QStringLiteral("Example Series A: New Season"));
  QCOMPARE(matched.year, QStringLiteral("2025"));
  QVERIFY(requestsWithPrefix(
              server,
              QStringLiteral(
                  "/api/shows/"
                  "graph?title=Example%20Series%20A&imdb_id=tt7000007")) > 0);

  SeriesGraphShow overridden;
  connect(&loader, &SeriesGraphLoader::showResolved, this,
          [&overridden](const SeriesGraphShow &show) { overridden = show; });
  loader.load(QStringLiteral("Example Series A"), 0,
              QStringLiteral("tt7000007"), 999);

  QTRY_COMPARE_WITH_TIMEOUT(overridden.id, qint64(999), 5000);
  QCOMPARE(overridden.name, QStringLiteral("Overridden Show"));
  QCOMPARE(overridden.year, QStringLiteral("2021"));
  QVERIFY(!overridden.imdbMatched);
  QVERIFY(overridden.matchWarning());
}

void SeriesGraphTest::seriesGraphLoaderReportsDaemonErrorsAndHonoursCancel() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.contains(QStringLiteral("show_id=404"))) {
      return httpResponse(
          502, "Bad Gateway",
          QByteArrayLiteral(
              R"({"code":"SERIESGRAPH_NOT_FOUND","message":"no matching series"})"),
          "Content-Type: application/json\r\n");
    }
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      return CommonQtTest::jsonResponse(seriesGraphAnswer(
          1399, QStringLiteral("Retry Show"),
          QJsonArray{seriesGraphSeasonObject(
              1, QJsonArray{seriesGraphEpisodeObject(1, 1, 8.4)})}));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  SeriesGraphDaemonClient daemon(server.apiUrl());
  WatchlistClient &controller = daemon.client;
  SeriesGraphLoader loader;
  loader.setController(&controller);

  QStringList statuses;
  QList<SeriesGraphSeason> loadedSeasons;
  bool noMatch = false;
  connect(&loader, &SeriesGraphLoader::statusChanged, this,
          [&statuses](const QString &status) { statuses.append(status); });
  connect(&loader, &SeriesGraphLoader::seasonsReady, this,
          [&loadedSeasons](const QList<SeriesGraphSeason> &seasons, quint32) {
            loadedSeasons = seasons;
          });
  connect(&loader, &SeriesGraphLoader::noMatchFound, this,
          [&noMatch]() { noMatch = true; });

  loader.load(QStringLiteral("Retry Show"), 0, QStringLiteral("tt1399000"));
  QTRY_COMPARE_WITH_TIMEOUT(loadedSeasons.size(), 1, 5000);
  QCOMPARE(loadedSeasons.first().episodes.size(), 1);
  QCOMPARE(loadedSeasons.first().episodes.first().rating, 8.4);

  statuses.clear();
  loader.load(QStringLiteral("Missing Override"), 0, QString(), 404);
  QTRY_VERIFY_WITH_TIMEOUT(noMatch, 5000);
  QVERIFY(
      statuses.join('\n').contains(QStringLiteral("No matching series found")));

  // A cancelled load drops the reply it was waiting for.
  loadedSeasons.clear();
  server.responseDelayMs = 200;
  loader.load(QStringLiteral("Cancelled Show"), 0);
  loader.cancel();
  QTest::qWait(350);
  QVERIFY(loadedSeasons.isEmpty());
}

void SeriesGraphTest::seriesGraphAddsAniListUpcomingEpisodes() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  QString graphQuery;
  QString airingQuery;
  int airingRequests = 0;
  const qint64 firstAir = QDateTime(QDate(2026, 12, 1), QTime(0, 0), QTimeZone::UTC)
                             .toSecsSinceEpoch();
  server.responseHandler =
      [&](const MockHttpServer::Request &request) {
        if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
          graphQuery = request.path;
          QJsonArray episodes;
          for (int episode = 1; episode <= 6; ++episode) {
            episodes.append(
                seriesGraphEpisodeObject(1, episode, 7.0 + episode / 10.0));
          }
          // Ratings stay a pure SeriesGraph answer: AniList's upcoming
          // episodes are fetched separately so the graph never waits on it.
          return CommonQtTest::jsonResponse(seriesGraphAnswer(
              213805, QStringLiteral("Example Series A Original Season 2"),
              QJsonArray{seriesGraphSeasonObject(1, episodes)}, 1));
        }
        if (request.path.startsWith(QStringLiteral("/api/anime/airing"))) {
          ++airingRequests;
          airingQuery = request.path;
          return jsonResponse(
              QStringLiteral(R"json({
                "id": 213805,
                "title": "Example Series A Original Season 2",
                "status": "RELEASING",
                "next": {"episode": 7, "airing_at": %1, "time_until_airing": 3600},
                "upcoming": [
                  {"episode": 7, "airing_at": %1, "time_until_airing": 3600},
                  {"episode": 8, "airing_at": %2, "time_until_airing": 86400},
                  {"episode": 9, "airing_at": %3, "time_until_airing": 172800}
                ]
              })json")
                  .arg(firstAir)
                  .arg(firstAir + 86400)
                  .arg(firstAir + 2 * 86400)
                  .toUtf8());
        }
        return httpResponse(404, "Not Found", QByteArray());
      };

  SeriesGraphDaemonClient daemon(server.apiUrl());
  WatchlistClient &controller = daemon.client;
  SeriesGraphLoader loader;
  loader.setController(&controller);
  loader.setAnimeContext(QStringLiteral("Example Series A Original Season 2"),
                         213805);

  QList<SeriesGraphSeason> seasons;
  AniListAiringSchedule airing;
  connect(&loader, &SeriesGraphLoader::seasonsReady, this,
          [&seasons](const QList<SeriesGraphSeason> &loaded, quint32) {
            seasons = loaded;
          });
  connect(
      &loader, &SeriesGraphLoader::airingScheduleReady, this,
      [&airing](const AniListAiringSchedule &schedule) { airing = schedule; });
  loader.load(QStringLiteral("Example Series A Original Season 2"), 0);

  QTRY_COMPARE_WITH_TIMEOUT(seasons.size(), 1, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(seasons.first().episodes.size(), 9, 5000);
  QVERIFY(!graphQuery.contains(QStringLiteral("anime_id=")));
  QVERIFY(!graphQuery.contains(QStringLiteral("anime_title=")));
  QVERIFY(airingQuery.contains(QStringLiteral("id=213805")));
  const SeriesGraphEpisode &episode7 = seasons.first().episodes.at(6);
  QCOMPARE(episode7.episodeNumber, 7);
  QVERIFY(episode7.announced);
  QCOMPARE(episode7.rating, 0.0);
  QCOMPARE(episode7.airDate, QStringLiteral("2026-12-01"));

  QVERIFY(airing.next.has_value());
  QCOMPARE(airing.next->episode, 7);

  // Without an AniList id the loader resolves the airing title through the
  // single /api/anime/airing call, never through the ratings graph.
  graphQuery.clear();
  airingQuery.clear();
  loader.setAnimeContext(QStringLiteral("Example Series A Original Season 2"));
  loader.load(QStringLiteral("Example Series A Original Season 2"), 0);
  QTRY_COMPARE_WITH_TIMEOUT(airingRequests, 2, 5000);
  QVERIFY(airingQuery.contains(QStringLiteral(
      "title=Example%20Series%20A%20Original%20Season%202")));
  QVERIFY(!airingQuery.contains(QStringLiteral("id=")));
  QVERIFY(!graphQuery.contains(QStringLiteral("anime_title=")));
  QVERIFY(!graphQuery.contains(QStringLiteral("anime_id=")));
}

void SeriesGraphTest::seriesGraphAiringWaitsForWatchOrdersAndUsesResolvedId() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseDelayMs = 120;
  QString graphQuery;
  QString airingQuery;
  const qint64 firstAir = QDateTime(QDate(2026, 12, 1), QTime(0, 0), QTimeZone::UTC)
                             .toSecsSinceEpoch();
  server.responseHandler = [&](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == QStringLiteral("GET") &&
        request.path.startsWith(QStringLiteral("/api/items"))) {
      return jsonResponse("[]");
    }
    if (request.method == QStringLiteral("GET") &&
        request.path.startsWith(QStringLiteral("/api/anime/watch-orders"))) {
      return jsonResponse(
          R"json([{"anilist_id":186497,"latest_airing_anilist_id":213805,
                    "watchlist_id":"tt_airing_wait","title":"Airing Wait","items":[]}])json");
    }
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      graphQuery = request.path;
      QJsonArray episodes;
      for (int episode = 1; episode <= 6; ++episode) {
        episodes.append(seriesGraphEpisodeObject(1, episode, 7.0 + episode / 10.0));
      }
      return CommonQtTest::jsonResponse(seriesGraphAnswer(
          213805, QStringLiteral("Airing Wait"),
          QJsonArray{seriesGraphSeasonObject(1, episodes)}, 1));
    }
    if (request.path.startsWith(QStringLiteral("/api/anime/airing"))) {
      airingQuery = request.path;
      return jsonResponse(
          QStringLiteral(R"json({
            "id": 213805,
            "title": "Airing Wait Season 2",
            "status": "RELEASING",
            "next": {"episode": 7, "airing_at": %1, "time_until_airing": 3600},
            "upcoming": [
              {"episode": 7, "airing_at": %1, "time_until_airing": 3600},
              {"episode": 8, "airing_at": %2, "time_until_airing": 86400}
            ]
          })json")
              .arg(firstAir)
              .arg(firstAir + 86400)
              .toUtf8());
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  WatchlistClient &controller = client;
  SeriesGraphLoader loader;
  loader.setController(&controller);
  loader.setAnimeContext(QStringLiteral("Airing Wait"));

  QList<SeriesGraphSeason> seasons;
  AniListAiringSchedule airing;
  connect(&loader, &SeriesGraphLoader::seasonsReady, this,
          [&seasons](const QList<SeriesGraphSeason> &loaded, quint32) {
            seasons = loaded;
          });
  connect(&loader, &SeriesGraphLoader::airingScheduleReady, this,
          [&airing](const AniListAiringSchedule &schedule) { airing = schedule; });

  loader.load(QStringLiteral("Airing Wait"), 0, QStringLiteral("tt_airing_wait"), 0,
              QStringLiteral("tt_airing_wait"));
  QTRY_VERIFY_WITH_TIMEOUT(
      requestsWithPrefix(server, QStringLiteral("/api/shows/graph")) > 0, 3000);
  // The graph request is already in flight; now start the items fetch so the
  // ratings reply lands while listFetchPending() is true.
  client.fetchShows();
  QTRY_COMPARE_WITH_TIMEOUT(seasons.size(), 1, 5000);
  QCOMPARE(seasons.first().episodes.size(), 6);
  QVERIFY(graphQuery.contains(QStringLiteral("title=Airing%20Wait")));
  QVERIFY(!graphQuery.contains(QStringLiteral("anime_title=")));
  QVERIFY(!graphQuery.contains(QStringLiteral("anime_id=")));
  QVERIFY(airingQuery.isEmpty());

  // The items snapshot settles, fetchWatchOrders() lands the record, and only
  // then does the single airing call go out with the real AniList id.
  QTRY_VERIFY_WITH_TIMEOUT(!airingQuery.isEmpty(), 5000);
  QVERIFY(airingQuery.contains(QStringLiteral("id=213805")));
  QTRY_COMPARE_WITH_TIMEOUT(seasons.first().episodes.size(), 8, 5000);
  const SeriesGraphEpisode &announced = seasons.first().episodes.at(6);
  QCOMPARE(announced.episodeNumber, 7);
  QVERIFY(announced.announced);
  QCOMPARE(announced.airDate, QStringLiteral("2026-12-01"));
  QVERIFY(airing.next.has_value());
  QCOMPARE(airing.next->episode, 7);
}

void SeriesGraphTest::seriesGraphHeatmapTooltipIncludesReviewCount() {
  SeriesGraphEpisode episode;
  episode.episodeNumber = 2;
  episode.seasonNumber = 1;
  episode.name = QStringLiteral("Second Episode");
  episode.rating = 8.4;
  episode.votes = 37;
  episode.airDate = QStringLiteral("2026-01-02");
  SeriesGraphSeason season;
  season.seasonNumber = 1;
  season.episodes.append(episode);

  CommonUi::HeatmapGridWidget grid;
  populateSeriesGraphHeatmap(&grid, {season}, 1, -1, -1);
  grid.resize(grid.sizeHint());
  grid.show();
  QVERIFY(QTest::qWaitForWindowExposed(&grid));
  QTest::mouseMove(&grid, QPoint(grid.width() - 21, 43));

  QTRY_VERIFY_WITH_TIMEOUT(
      QToolTip::text().contains(QStringLiteral("(37 reviews)")), 1000);
  QVERIFY(QToolTip::text().contains(QStringLiteral("S1E2: Second Episode")));
}

void SeriesGraphTest::seriesGraphPanelShowsHeatmapForSeriesWithoutWatchOrder() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.method == QStringLiteral("GET") &&
        request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      return CommonQtTest::jsonResponse(seriesGraphAnswer(
          1399, QStringLiteral("Heatmap Show"),
          QJsonArray{seriesGraphSeasonObject(
                         1, QJsonArray{seriesGraphEpisodeObject(1, 1, 8.2),
                                       seriesGraphEpisodeObject(1, 2, 7.4)}),
                     seriesGraphSeasonObject(
                         2, QJsonArray{seriesGraphEpisodeObject(2, 1, 8.0)}),
                     seriesGraphSeasonObject(
                         3, QJsonArray{seriesGraphEpisodeObject(3, 1, 8.1)})},
          3, {}, QStringLiteral("2020")));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h(
      [&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());
  auto &widget = h.widget;
  shortenSeriesGraphLoad(widget);

  const auto graphRequests = [&daemon]() {
    return requestsWithPrefix(daemon, QStringLiteral("/api/shows/graph"));
  };

  MediaItem show = makeShow("tt_heatmap_show", "Heatmap Show", 2, 4);
  show.lastWatchedPath =
      QStringLiteral("/media/Heatmap Show/Heatmap Show S01E02.mkv");
  MediaItem movie = makeMovie("tt_heatmap_movie", "Heatmap Movie");
  h.loadAndShowAndSelect({show, movie}, show.id);

  auto *panel = h.control<QWidget>("watchlistSeriesGraphPanel");
  auto *graph = h.control<QWidget>("watchlistSeriesGraphView");
  auto *showTitle = h.control<QLabel>("watchlistSeriesGraphTitle");
  QVERIFY(panel->isVisible());
  QTRY_VERIFY_WITH_TIMEOUT(graph->isVisible(), 5000);
  QTRY_COMPARE_WITH_TIMEOUT(graphRequests(), 1, 5000);
  QCOMPARE(showTitle->text(), QStringLiteral("Heatmap Show (2020)"));
  QVERIFY(!showTitle->text().contains(QStringLiteral("Not matched")));

  h.selectId(movie.id);
  QVERIFY(!panel->isVisible());

  // No response cache: coming back to the series fetches the graph again.
  h.selectId(show.id);
  QVERIFY(panel->isVisible());
  QTRY_COMPARE_WITH_TIMEOUT(graphRequests(), 2, 5000);
  QTRY_VERIFY_WITH_TIMEOUT(graph->isVisible(), 5000);
}

void SeriesGraphTest::seriesGraphUnreleasedTitlesSkipFetching() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      return CommonQtTest::jsonResponse(seriesGraphAnswer(
          1399, QStringLiteral("Released Show"),
          QJsonArray{seriesGraphSeasonObject(
              1, QJsonArray{seriesGraphEpisodeObject(1, 1, 8.0)})},
          1, {}, QStringLiteral("2020")));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h(
      [&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());
  shortenSeriesGraphLoad(h.widget);
  const auto graphRequests = [&daemon]() {
    return requestsWithPrefix(daemon, QStringLiteral("/api/shows/graph"));
  };

  const QString unreleasedDate =
      QDate::currentDate().addYears(100).toString(Qt::ISODate);
  MediaItem released = makeShow("tt_released_show", "Released Show", 0, 1);
  MediaItem futureShow = makeShow("tt_future_show", "Future Show", 0, 1);
  futureShow.releaseDate = unreleasedDate;
  MediaItem futureMovie = makeMovie("tt_future_movie", "Future Movie");
  futureMovie.releaseDate = unreleasedDate;
  h.loadAndShowAndSelect({released, futureShow, futureMovie}, futureShow.id);

  auto *panel = h.control<QWidget>("watchlistSeriesGraphPanel");
  auto *graph = h.control<QWidget>("watchlistSeriesGraphView");
  auto *status = h.control<QLabel>("watchlistSeriesGraphStatus");
  auto *button = h.control<QPushButton>("watchlistSeriesGraph");
  QVERIFY(panel->isVisible());
  QVERIFY(status->text().contains(QStringLiteral("unavailable for unreleased")));
  QVERIFY(!graph->isVisible());
  QVERIFY(!button->isEnabled());

  h.selectId(futureMovie.id);
  QVERIFY(!panel->isVisible());
  QTest::qWait(150);
  QCOMPARE(graphRequests(), 0);

  // A released series still fetches normally.
  h.selectId(released.id);
  QTRY_COMPARE_WITH_TIMEOUT(graphRequests(), 1, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(graph->isVisible(), 3000);

  // The dialog must not start a SeriesGraph lookup for an unreleased title.
  SeriesGraphDaemonClient client(daemon.apiUrl());
  WatchlistClient &controller = client.client;
  SeriesGraphDialog dialog(futureShow, nullptr, &controller);
  QTest::qWait(150);
  QCOMPARE(graphRequests(), 1);
  QCOMPARE(requestsWithPrefix(daemon, QStringLiteral("/api/shows/search")), 0);
  bool showedBlockedStatus = false;
  for (QLabel *label : dialog.findChildren<QLabel *>()) {
    if (label->text().contains(QStringLiteral("unavailable for unreleased"))) {
      showedBlockedStatus = true;
      break;
    }
  }
  QVERIFY(showedBlockedStatus);
}

void SeriesGraphTest::seriesGraphCanBeDisabledFromRowMenuAndPersists() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      return CommonQtTest::jsonResponse(seriesGraphAnswer(
          1399, QStringLiteral("Disable Show"),
          QJsonArray{seriesGraphSeasonObject(
              1, QJsonArray{seriesGraphEpisodeObject(1, 1, 8.0)})},
          1, {}, QStringLiteral("2020")));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h(
      [&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());
  shortenSeriesGraphLoad(h.widget);
  const auto graphRequests = [&daemon]() {
    return requestsWithPrefix(daemon, QStringLiteral("/api/shows/graph"));
  };
  const auto rowMenuFor = [&h](const QString &id) {
    const QModelIndex index =
        h.list->model()->index(TestSupport::rowOf(*h.list->model(), id), 0);
    return h.widget.buildRowMenu(h.list, index, true);
  };
  const auto actionWithText = [](QMenu *menu, const QString &text) -> QAction * {
    for (QAction *candidate : menu->actions()) {
      if (candidate->text() == text) {
        return candidate;
      }
    }
    return nullptr;
  };

  MediaItem show = makeShow("tt_disable_show", "Disable Show", 0, 1);
  h.loadAndShowAndSelect({show}, show.id);
  auto *panel = h.control<QWidget>("watchlistSeriesGraphPanel");
  auto *graph = h.control<QWidget>("watchlistSeriesGraphView");
  auto *status = h.control<QLabel>("watchlistSeriesGraphStatus");
  auto *button = h.control<QPushButton>("watchlistSeriesGraph");
  QTRY_COMPARE_WITH_TIMEOUT(graphRequests(), 1, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(graph->isVisible(), 3000);

  QMenu *menu = rowMenuFor(show.id);
  QAction *disable = actionWithText(menu, QStringLiteral("Disable SeriesGraph"));
  QVERIFY(disable);
  disable->trigger();
  delete menu;

  const QJsonObject savedAfterDisable =
      CommonUi::JsonStore::readObject(Config::configFilePath());
  QVERIFY(savedAfterDisable.value(QStringLiteral("disabled_series_graph_ids"))
              .toArray()
              .contains(QJsonValue(show.id)));
  QVERIFY(panel->isVisible());
  QVERIFY(status->text().contains(QStringLiteral("disabled for this title")));
  QVERIFY(!graph->isVisible());
  QVERIFY(!button->isEnabled());
  QTest::qWait(150);
  QCOMPARE(graphRequests(), 1);

  QMenu *enableMenu = rowMenuFor(show.id);
  QAction *enable = actionWithText(enableMenu, QStringLiteral("Enable SeriesGraph"));
  QVERIFY(enable);
  enable->trigger();
  delete enableMenu;

  const QJsonObject savedAfterEnable =
      CommonUi::JsonStore::readObject(Config::configFilePath());
  QVERIFY(!savedAfterEnable.value(QStringLiteral("disabled_series_graph_ids"))
               .toArray()
               .contains(QJsonValue(show.id)));
  QTRY_COMPARE_WITH_TIMEOUT(graphRequests(), 2, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(graph->isVisible(), 3000);
  QVERIFY(button->isEnabled());
}

// A long show must scroll inside the panel instead of being cut off.
void SeriesGraphTest::seriesGraphPanelScrollsWhenTheShowOutgrowsIt() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.method == QStringLiteral("GET") &&
        request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      QJsonArray seasons;
      for (int season = 1; season <= 24; ++season) {
        QJsonArray episodes;
        for (int episode = 1; episode <= 24; ++episode) {
          episodes.append(seriesGraphEpisodeObject(season, episode, 8.0));
        }
        seasons.append(seriesGraphSeasonObject(season, episodes));
      }
      return CommonQtTest::jsonResponse(
          seriesGraphAnswer(1399, QStringLiteral("Long Show"), seasons, 1, {},
                            QStringLiteral("2010")));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h(
      [&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());
  shortenSeriesGraphLoad(h.widget);
  MediaItem show = makeShow("tt_long_show", "Long Show", 0, 1);
  h.loadAndShowAndSelect({show}, show.id);

  auto *scroll = h.control<QScrollArea>("watchlistSeriesGraphScroll");
  auto *graph = h.control<QWidget>("watchlistSeriesGraphView");
  QTRY_VERIFY_WITH_TIMEOUT(graph->isVisible(), 5000);
  QVERIFY2(scroll->verticalScrollBar()->maximum() > 0,
           "seasons past the panel must scroll, not be clipped");
  QVERIFY2(scroll->horizontalScrollBar()->maximum() > 0,
           "episodes past the panel must scroll, not be clipped");
}

void SeriesGraphTest::seriesGraphDialogTakesOverInlinePanelLoad() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  // Long enough that the panel's request is still in flight when the dialog
  // takes over, short enough not to pad the suite.
  daemon.responseDelayMs = 100;
  daemon.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      return CommonQtTest::jsonResponse(seriesGraphAnswer(
          1399, QStringLiteral("Shared Load Show"),
          QJsonArray{seriesGraphSeasonObject(
              1, QJsonArray{seriesGraphEpisodeObject(1, 1, 8.0)})},
          1, {}, QStringLiteral("2020")));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h(
      [&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());
  shortenSeriesGraphLoad(h.widget);
  MediaItem anime = makeShow("tt10000001", "Shared Load Show", 0, 1);
  anime.tags = {QStringLiteral("ANIME")};
  h.loadAndShow({anime});

  const auto graphRequests = [&daemon]() {
    return requestsWithPrefix(daemon, QStringLiteral("/api/shows/graph"));
  };

  auto *dialogButton = h.control<QPushButton>("watchlistSeriesGraph");
  QTRY_COMPARE_WITH_TIMEOUT(graphRequests(), 1, 3000);

  dialogButton->click();
  QDialog *dialog = h.widget.findChild<QDialog *>();
  QVERIFY(dialog);
  // The dialog shares the panel's loader, so its load replaces the panel's
  // in-flight one instead of leaving two answers to race.
  QTRY_COMPARE_WITH_TIMEOUT(graphRequests(), 2, 5000);
  QTest::qWait(180);
  QCOMPARE(graphRequests(), 2);

  dialog->close();
  QTRY_COMPARE_WITH_TIMEOUT(graphRequests(), 3, 5000);
}

void SeriesGraphTest::inlineSeriesGraphPanelTakesOverDialogLoad() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseDelayMs = 100;
  daemon.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      return CommonQtTest::jsonResponse(seriesGraphAnswer(
          1399, QStringLiteral("Shared Load Show"),
          QJsonArray{seriesGraphSeasonObject(
              1, QJsonArray{seriesGraphEpisodeObject(1, 1, 8.0)})},
          1, {}, QStringLiteral("2020")));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h(
      [&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());
  MediaItem anime = makeShow("tt10000001", "Shared Load Show", 0, 1);
  anime.tags = {QStringLiteral("ANIME")};
  h.loadAndShow({anime});

  const auto graphRequests = [&daemon]() {
    return requestsWithPrefix(daemon, QStringLiteral("/api/shows/graph"));
  };

  QTRY_COMPARE_WITH_TIMEOUT(graphRequests(), 1, 3000);
  h.clickButton("watchlistSeriesGraph");
  QDialog *dialog = h.widget.findChild<QDialog *>();
  QVERIFY(dialog);
  QTRY_COMPARE_WITH_TIMEOUT(graphRequests(), 2, 5000);
  dialog->close();
  QTRY_VERIFY_WITH_TIMEOUT(h.widget.findChild<QDialog *>() == nullptr, 3000);
  QTRY_COMPARE_WITH_TIMEOUT(graphRequests(), 3, 5000);
}

void SeriesGraphTest::seriesGraphDialogImdbDisambiguation_data() {
  QTest::addColumn<bool>("imdbMatched");
  QTest::addColumn<QString>("expectedTitle");
  QTest::addColumn<QString>("expectedSynopsis");
  QTest::addColumn<int>("expectedFilterCount");

  QTest::newRow("unmatched-fallback-warns")
      << false << QStringLiteral("Example Series A (2004)")
      << QStringLiteral("Example anime plot.") << 3;
  QTest::newRow("imdb-disambiguates")
      << true << QStringLiteral("Example Series A: New Season (2025)")
      << QStringLiteral("Example series plot.") << 2;
}

void SeriesGraphTest::seriesGraphDialogImdbDisambiguation() {
  QFETCH(bool, imdbMatched);
  QFETCH(QString, expectedTitle);
  QFETCH(QString, expectedSynopsis);
  QFETCH(int, expectedFilterCount);

  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler =
      [imdbMatched](const MockHttpServer::Request &request) {
        if (!request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
          return httpResponse(404, "Not Found", QByteArray());
        }
        if (imdbMatched) {
          return CommonQtTest::jsonResponse(seriesGraphAnswer(
              800002, QStringLiteral("Example Series A: New Season"),
              QJsonArray{seriesGraphSeasonObject(
                  1, QJsonArray{seriesGraphEpisodeObject(1, 1, 8.0)})},
              1, {}, QStringLiteral("2025"), QStringLiteral("tt7000007"),
              QStringLiteral("tt7000007"), true,
              QStringLiteral("Example series plot.")));
        }
        return CommonQtTest::jsonResponse(seriesGraphAnswer(
            800001, QStringLiteral("Example Series A"),
            QJsonArray{seriesGraphSeasonObject(
                           1, QJsonArray{seriesGraphEpisodeObject(1, 1, 8.0)}),
                       seriesGraphSeasonObject(
                           2, QJsonArray{seriesGraphEpisodeObject(2, 1, 8.5)})},
            1, {}, QStringLiteral("2004"), QStringLiteral("tt0000001"),
            QStringLiteral("tt7000007"), false,
            QStringLiteral("Example anime plot.")));
      };

  MediaItem show =
      makeShow("tt7000007", "Example Series A", 1, imdbMatched ? 1 : 2);
  SeriesGraphDaemonClient client(daemon.apiUrl());
  WatchlistClient &controller = client.client;
  SeriesGraphDialog dialog(show, nullptr, &controller);
  auto *title = dialog.findChild<QLabel *>("seriesGraphTitle");
  auto *warning = dialog.findChild<QLabel *>("seriesGraphMatchWarning");
  auto *synopsis = dialog.findChild<QLabel *>("seriesGraphShowSynopsis");
  auto *seasonFilter = dialog.findChild<QComboBox *>("seriesGraphSeasonFilter");
  QVERIFY(title && warning && synopsis && seasonFilter);

  QTRY_COMPARE_WITH_TIMEOUT(title->text(), expectedTitle, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(seasonFilter->count(), expectedFilterCount, 5000);
  QCOMPARE(synopsis->text(), expectedSynopsis);
  QCOMPARE(warning->isHidden(), imdbMatched);
  if (!imdbMatched) {
    QVERIFY(warning->toolTip().contains(QStringLiteral("tt7000007")));
    QCOMPARE(seasonFilter->itemText(0), QStringLiteral("Show all seasons"));
  }
}

void SeriesGraphTest::seriesGraphDialogNoMatchPrefillsSearchAndShowsPopover() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      return httpResponse(
          502, "Bad Gateway",
          QByteArrayLiteral(
              R"({"code":"SERIESGRAPH_NOT_FOUND","message":"no match"})"),
          "Content-Type: application/json\r\n");
    }
    if (request.path.startsWith(QStringLiteral("/api/shows/search"))) {
      return CommonQtTest::jsonResponse(seriesGraphSearchAnswer(
          QJsonArray{seriesGraphSearchRow(777, QStringLiteral("Different Show"),
                                          QStringLiteral("Different Show"),
                                          QStringLiteral("2021-06-01"))}));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  MediaItem show = makeShow("tt_no_match_dialog", "Unfindable Title", 0, 1);
  SeriesGraphDaemonClient client(daemon.apiUrl());
  WatchlistClient &controller = client.client;
  SeriesGraphDialog dialog(show, nullptr, &controller);
  dialog.show();

  auto *search =
      dialog.findChild<QLineEdit *>(QStringLiteral("seriesGraphSearchEdit"));
  auto *popover =
      dialog.findChild<QWidget *>(QStringLiteral("seriesGraphSearchPopover"));
  auto *results = dialog.findChild<QListWidget *>();
  QVERIFY(search && popover && results);

  QTRY_VERIFY_WITH_TIMEOUT(popover->isVisible(), 5000);
  QCOMPARE(search->text(), QStringLiteral("Unfindable Title"));
  QTRY_COMPARE_WITH_TIMEOUT(results->count(), 1, 5000);
  QCOMPARE(results->item(0)->text(), QStringLiteral("Different Show"));
  QVERIFY(results->item(0)
              ->data(CommonUi::SubtitleRole)
              .toString()
              .contains(QStringLiteral("2021")));
}

void SeriesGraphTest::seriesGraphDialogActivatingSearchResultLoadsOverride() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      if (request.path.contains(QStringLiteral("show_id=777"))) {
        return CommonQtTest::jsonResponse(seriesGraphAnswer(
            777, QStringLiteral("Different Show"),
            QJsonArray{seriesGraphSeasonObject(
                1, QJsonArray{seriesGraphEpisodeObject(1, 1, 8.0)})},
            1, {}, QStringLiteral("2021"), QStringLiteral("tt7777777")));
      }
      return httpResponse(
          502, "Bad Gateway",
          QByteArrayLiteral(
              R"({"code":"SERIESGRAPH_NOT_FOUND","message":"no match"})"),
          "Content-Type: application/json\r\n");
    }
    if (request.path.startsWith(QStringLiteral("/api/shows/search"))) {
      return CommonQtTest::jsonResponse(seriesGraphSearchAnswer(
          QJsonArray{seriesGraphSearchRow(777, QStringLiteral("Different Show"),
                                          QStringLiteral("Different Show"),
                                          QStringLiteral("2021-06-01"))}));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  MediaItem show = makeShow("tt_no_match_select", "Unfindable Title", 0, 1);
  SeriesGraphDaemonClient client(daemon.apiUrl());
  WatchlistClient &controller = client.client;
  SeriesGraphDialog dialog(show, nullptr, &controller);
  dialog.show();

  auto *results = dialog.findChild<QListWidget *>();
  QVERIFY(results);
  QTRY_COMPARE_WITH_TIMEOUT(results->count(), 1, 5000);

  const auto overrideRequests = [&daemon]() {
    int count = 0;
    for (const MockHttpServer::Request &request : daemon.receivedRequests) {
      if (request.path.startsWith(QStringLiteral("/api/shows/graph")) &&
          request.path.contains(QStringLiteral("show_id=777"))) {
        ++count;
      }
    }
    return count;
  };
  QCOMPARE(overrideRequests(), 0);
  QTRY_VERIFY_WITH_TIMEOUT(results->visualItemRect(results->item(0)).isValid(),
                           5000);
  QTest::mouseClick(results->viewport(), Qt::LeftButton, Qt::NoModifier,
                    results->visualItemRect(results->item(0)).center());

  QTRY_COMPARE_WITH_TIMEOUT(overrideRequests(), 1, 5000);
  auto *title = dialog.findChild<QLabel *>(QStringLiteral("seriesGraphTitle"));
  QVERIFY(title);
  QTRY_COMPARE_WITH_TIMEOUT(title->text(),
                            QStringLiteral("Different Show (2021)"), 5000);
}

void SeriesGraphTest::seriesGraphSearchClickLoadsTheClickedRowNotTheFirst() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.startsWith(QStringLiteral("/api/shows/search"))) {
      if (request.path.contains(QStringLiteral("q=Right"))) {
        return CommonQtTest::jsonResponse(seriesGraphSearchAnswer(QJsonArray{
            seriesGraphSearchRow(100, QStringLiteral("Wrong Show"), QString(),
                                 QStringLiteral("2020-01-01"), 9.0),
            seriesGraphSearchRow(200, QStringLiteral("Right Show"), QString(),
                                 QStringLiteral("2021-03-01"), 8.0)}));
      }
      return CommonQtTest::jsonResponse(seriesGraphSearchAnswer(QJsonArray{
          seriesGraphSearchRow(100, QStringLiteral("Wrong Show"), QString(),
                               QStringLiteral("2020-01-01"), 9.0)}));
    }
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      if (request.path.contains(QStringLiteral("show_id=200"))) {
        return CommonQtTest::jsonResponse(seriesGraphAnswer(
            200, QStringLiteral("Right Show"),
            QJsonArray{seriesGraphSeasonObject(
                1, QJsonArray{seriesGraphEpisodeObject(1, 1, 8.0)})},
            1, {}, QStringLiteral("2021")));
      }
      return CommonQtTest::jsonResponse(seriesGraphAnswer(
          100, QStringLiteral("Wrong Show"),
          QJsonArray{seriesGraphSeasonObject(
              1, QJsonArray{seriesGraphEpisodeObject(1, 1, 8.0)})},
          1, {}, QStringLiteral("2020")));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  MediaItem show = makeShow("tt_wrong_show", "Wrong Show", 0, 1);
  SeriesGraphDaemonClient client(daemon.apiUrl());
  WatchlistClient &controller = client.client;
  SeriesGraphDialog dialog(show, nullptr, &controller);
  dialog.show();

  auto *title = dialog.findChild<QLabel *>(QStringLiteral("seriesGraphTitle"));
  auto *search =
      dialog.findChild<QLineEdit *>(QStringLiteral("seriesGraphSearchEdit"));
  auto *results = dialog.findChild<QListWidget *>(
      QStringLiteral("seriesGraphSearchResults"));
  QVERIFY(title && search && results);
  QTRY_COMPARE_WITH_TIMEOUT(title->text(), QStringLiteral("Wrong Show (2020)"),
                            5000);

  search->setText(QStringLiteral("Right"));
  QTRY_COMPARE_WITH_TIMEOUT(results->count(), 2, 5000);
  QCOMPARE(results->item(0)->text(), QStringLiteral("Wrong Show"));
  QCOMPARE(results->item(1)->text(), QStringLiteral("Right Show"));

  QTRY_VERIFY_WITH_TIMEOUT(results->visualItemRect(results->item(1)).isValid(),
                           5000);
  QTest::mouseClick(results->viewport(), Qt::LeftButton, Qt::NoModifier,
                    results->visualItemRect(results->item(1)).center());

  QTRY_COMPARE_WITH_TIMEOUT(title->text(), QStringLiteral("Right Show (2021)"),
                            5000);
  QTRY_VERIFY_WITH_TIMEOUT(daemon.receivedRequests.size() > 0, 1000);
  bool requestedOverride = false;
  for (const MockHttpServer::Request &request : daemon.receivedRequests) {
    if (request.path.contains(QStringLiteral("show_id=200"))) {
      requestedOverride = true;
    }
  }
  QVERIFY(requestedOverride);
}

void SeriesGraphTest::seriesGraphMakeDefaultPersistsOverride() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.method == QStringLiteral("PUT") &&
        request.path.startsWith(QStringLiteral("/api/shows/overrides/"))) {
      return httpResponse(200, "OK", QByteArray(),
                          "Content-Type: application/json\r\n");
    }
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      return CommonQtTest::jsonResponse(seriesGraphAnswer(
          1399, QStringLiteral("Make Default Show"),
          QJsonArray{seriesGraphSeasonObject(
              1, QJsonArray{seriesGraphEpisodeObject(1, 1, 8.0)})},
          1, {}, QStringLiteral("2020"), QStringLiteral("tt_make_default")));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  MediaItem show = makeShow("tt_make_default", "Make Default Show", 0, 1);
  SeriesGraphDaemonClient client(daemon.apiUrl());

  {
    WatchlistClient &controller = client.client;
    SeriesGraphDialog dialog(show, nullptr, &controller);
    auto *title =
        dialog.findChild<QLabel *>(QStringLiteral("seriesGraphTitle"));
    auto *makeDefault = dialog.findChild<CommonUi::ConfirmButton *>(
        QStringLiteral("seriesGraphMakeDefault"));
    QVERIFY(title && makeDefault);
    QTRY_COMPARE_WITH_TIMEOUT(title->text(),
                              QStringLiteral("Make Default Show (2020)"), 5000);

    makeDefault->click();
    QVERIFY(makeDefault->isConfirming());
    QCOMPARE(makeDefault->text(), QStringLiteral("Confirm: set as default"));
    makeDefault->click();
    QTRY_COMPARE_WITH_TIMEOUT(
        daemon.requestCount(
            QStringLiteral("PUT"),
            QStringLiteral("/api/shows/overrides/tt_make_default")),
        1, 5000);
    QCOMPARE(client.client.cachedSeriesGraphOverride(show.id), qint64(1399));
  }

  {
    WatchlistClient &controller = client.client;
    SeriesGraphDialog dialog(show, nullptr, &controller);
    auto *title =
        dialog.findChild<QLabel *>(QStringLiteral("seriesGraphTitle"));
    QVERIFY(title);
    QTRY_COMPARE_WITH_TIMEOUT(title->text(),
                              QStringLiteral("Make Default Show (2020)"), 5000);
  }
  bool sentItemOverride = false;
  for (const MockHttpServer::Request &request : daemon.receivedRequests) {
    if (request.path.startsWith(QStringLiteral("/api/shows/graph")) &&
        request.path.contains(QStringLiteral("item_id=tt_make_default"))) {
      sentItemOverride = true;
    }
  }
  QVERIFY(sentItemOverride);
  // The daemon resolves the stored override, so the app never searches by title
  // again.
  QCOMPARE(requestsWithPrefix(daemon, QStringLiteral("/api/shows/search")), 0);
}

void SeriesGraphTest::seriesGraphButtonOpensDialogWhenTitleDoesNotMatch() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      return httpResponse(
          502, "Bad Gateway",
          QByteArrayLiteral(
              R"({"code":"SERIESGRAPH_NOT_FOUND","message":"no match"})"),
          "Content-Type: application/json\r\n");
    }
    if (request.path.startsWith(QStringLiteral("/api/shows/search"))) {
      return CommonQtTest::jsonResponse(seriesGraphSearchAnswer(QJsonArray{
          seriesGraphSearchRow(888, QStringLiteral("Some Unrelated Show"),
                               QString(), QStringLiteral("2022-01-01"), 1.0)}));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h(
      [&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());
  shortenSeriesGraphLoad(h.widget);
  MediaItem show = makeShow("tt_unmatched_button", "No Match Show", 0, 1);
  h.loadAndShow({show}, 0);

  auto *seriesGraph = h.control<QPushButton>("watchlistSeriesGraph");
  QVERIFY(seriesGraph->isEnabled());
  seriesGraph->click();

  QDialog *dialog = nullptr;
  const auto findDialog = [&h, &dialog] {
    dialog =
        h.widget.findChild<QDialog *>(QStringLiteral("seriesGraphDialog"));
    return dialog != nullptr;
  };
  QTRY_VERIFY_WITH_TIMEOUT(findDialog(), 5000);
  QVERIFY(dialog->isVisible());

  auto *popover =
      dialog->findChild<QWidget *>(QStringLiteral("seriesGraphSearchPopover"));
  QVERIFY(popover);
  QTRY_VERIFY_WITH_TIMEOUT(popover->isVisible(), 5000);
  QTest::qWait(300);
  QVERIFY(dialog->isVisible());
}

void SeriesGraphTest::
    seriesGraphButtonOpensDialogForDetailsItemWithoutListSelection() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      return CommonQtTest::jsonResponse(seriesGraphAnswer(
          46195, QStringLiteral("Example Series B"),
          QJsonArray{seriesGraphSeasonObject(
              1, QJsonArray{seriesGraphEpisodeObject(1, 1, 8.0)})},
          1, {}, QStringLiteral("2009")));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h(
      [&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());
  MediaItem show = makeShow("tt_bakemonogatari", "Example Series B", 0, 1);
  show.tags = {QStringLiteral("ANIME")};
  h.loadAndShow({show}, 0);

  auto *details = h.widget.findChild<ItemDetailsWidget *>();
  QVERIFY(details);
  h.list->selectionModel()->clearSelection();
  h.list->setCurrentIndex(QModelIndex());
  details->setItemById(show.id);
  QVERIFY(!h.list->currentIndex().isValid());
  QCOMPARE(details->currentImdbId(), show.id);

  auto *seriesGraph = h.control<QPushButton>("watchlistSeriesGraph");
  QVERIFY(seriesGraph->isEnabled());
  seriesGraph->click();

  QDialog *dialog = nullptr;
  const auto findDialog = [&h, &dialog] {
    dialog =
        h.widget.findChild<QDialog *>(QStringLiteral("seriesGraphDialog"));
    return dialog != nullptr;
  };
  QTRY_VERIFY_WITH_TIMEOUT(findDialog(), 5000);
  QVERIFY(dialog->isVisible());

  auto *title = dialog->findChild<QLabel *>(QStringLiteral("seriesGraphTitle"));
  QVERIFY(title);
  QTRY_COMPARE_WITH_TIMEOUT(title->text(),
                            QStringLiteral("Example Series B (2009)"), 5000);
  QTRY_VERIFY_WITH_TIMEOUT(
      requestsWithPrefix(daemon, QStringLiteral("/api/shows/graph")) >= 1,
      5000);
}

void SeriesGraphTest::
    seriesGraphDialogOpeningWithMatchDoesNotShowSearchPopover() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      return CommonQtTest::jsonResponse(seriesGraphAnswer(
          4242, QStringLiteral("Matched Show"),
          QJsonArray{seriesGraphSeasonObject(
              1, QJsonArray{seriesGraphEpisodeObject(1, 1, 8.0)})},
          1, {}, QStringLiteral("2020"), QStringLiteral("tt42424242"),
          QStringLiteral("tt42424242"), true));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  MediaItem show = makeShow("tt42424242", "Matched Show", 0, 1);
  SeriesGraphDaemonClient client(daemon.apiUrl());
  WatchlistClient &controller = client.client;
  SeriesGraphDialog dialog(show, nullptr, &controller);
  dialog.show();

  auto *title = dialog.findChild<QLabel *>(QStringLiteral("seriesGraphTitle"));
  auto *search =
      dialog.findChild<QLineEdit *>(QStringLiteral("seriesGraphSearchEdit"));
  auto *popover =
      dialog.findChild<QWidget *>(QStringLiteral("seriesGraphSearchPopover"));
  QVERIFY(title && search && popover);
  QTRY_COMPARE_WITH_TIMEOUT(title->text(),
                            QStringLiteral("Matched Show (2020)"), 5000);

  QVERIFY(search->text().isEmpty());
  QVERIFY(!popover->isVisible());

  auto *transpose =
      dialog.findChild<QPushButton *>(QStringLiteral("seriesGraphTranspose"));
  auto *web = dialog.findChild<QPushButton *>(QStringLiteral("seriesGraphWeb"));
  auto *makeDefault = dialog.findChild<CommonUi::ConfirmButton *>(
      QStringLiteral("seriesGraphMakeDefault"));
  auto *close =
      dialog.findChild<QPushButton *>(QStringLiteral("seriesGraphClose"));
  QVERIFY(transpose && web && makeDefault && close);
  QVERIFY(web->x() > transpose->x());
  QVERIFY(makeDefault->x() < close->x());
  for (const QPushButton *button : dialog.findChildren<QPushButton *>()) {
    QVERIFY(button->text() != QStringLiteral("Search"));
  }
}

void SeriesGraphTest::seriesGraphSearchPopoverRowsAreFullWidth() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      return httpResponse(
          502, "Bad Gateway",
          QByteArrayLiteral(
              R"({"code":"SERIESGRAPH_NOT_FOUND","message":"no match"})"),
          "Content-Type: application/json\r\n");
    }
    if (request.path.startsWith(QStringLiteral("/api/shows/search"))) {
      return CommonQtTest::jsonResponse(seriesGraphSearchAnswer(
          QJsonArray{seriesGraphSearchRow(777, QStringLiteral("Different Show"),
                                          QStringLiteral("Different Original"),
                                          QStringLiteral("2021-06-01"))}));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  MediaItem show = makeShow("tt_full_width_rows", "Unfindable Title", 0, 1);
  SeriesGraphDaemonClient client(daemon.apiUrl());
  WatchlistClient &controller = client.client;
  SeriesGraphDialog dialog(show, nullptr, &controller);
  dialog.show();

  auto *popover =
      dialog.findChild<QWidget *>(QStringLiteral("seriesGraphSearchPopover"));
  auto *results = dialog.findChild<QListWidget *>(
      QStringLiteral("seriesGraphSearchResults"));
  QVERIFY(popover && results);
  QTRY_VERIFY_WITH_TIMEOUT(popover->isVisible(), 5000);
  QTRY_COMPARE_WITH_TIMEOUT(results->count(), 1, 5000);

  QCOMPARE(results->viewMode(), QListView::ListMode);
  QVERIFY(qobject_cast<CommonUi::StandardListItemDelegate *>(
      results->itemDelegate()));
  QCOMPARE(results->item(0)->text(), QStringLiteral("Different Show"));
  const QString subtitle =
      results->item(0)->data(CommonUi::SubtitleRole).toString();
  QVERIFY(subtitle.contains(QStringLiteral("2021")));
  QVERIFY(subtitle.contains(QStringLiteral("Different Original")));
  QVERIFY(results->item(0)->data(CommonUi::HeightRole).toInt() >= 60);
  QVERIFY(
      results->item(0)->data(CommonUi::ThumbnailSizeRole).toSize().isValid());
  QVERIFY(!results->item(0)
               ->data(CommonUi::PlaceholderTextRole)
               .toString()
               .isEmpty());
}

void SeriesGraphTest::seriesGraphSearchDebouncesAtFiveHundredMs() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      return httpResponse(
          502, "Bad Gateway",
          QByteArrayLiteral(
              R"({"code":"SERIESGRAPH_NOT_FOUND","message":"no match"})"),
          "Content-Type: application/json\r\n");
    }
    if (request.path.startsWith(QStringLiteral("/api/shows/search"))) {
      return CommonQtTest::jsonResponse(seriesGraphSearchAnswer(
          QJsonArray{seriesGraphSearchRow(777, QStringLiteral("Different Show"),
                                          QStringLiteral("Different Show"),
                                          QStringLiteral("2021-06-01"))}));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  MediaItem show = makeShow("tt_debounce_500", "Unfindable Title", 0, 1);
  SeriesGraphDaemonClient client(daemon.apiUrl());
  WatchlistClient &controller = client.client;
  SeriesGraphDialog dialog(show, nullptr, &controller);
  dialog.show();

  auto *search =
      dialog.findChild<QLineEdit *>(QStringLiteral("seriesGraphSearchEdit"));
  auto *results = dialog.findChild<QListWidget *>(
      QStringLiteral("seriesGraphSearchResults"));
  QVERIFY(search && results);
  QTRY_COMPARE_WITH_TIMEOUT(results->count(), 1, 5000);
  // The mock records the query string in `path`, so count by prefix.
  const auto searchRequests = [&daemon]() {
    return requestsWithPrefix(daemon, QStringLiteral("/api/shows/search"));
  };
  const int before = searchRequests();

  search->setText(QStringLiteral("Different"));
  QTest::qWait(250);
  QCOMPARE(searchRequests(), before);
  QTRY_COMPARE_WITH_TIMEOUT(searchRequests(), before + 1, 3000);
}

void SeriesGraphTest::seriesGraphSearchKeepsFocusWhileDebounceFires() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.startsWith(QStringLiteral("/api/shows/graph"))) {
      return httpResponse(
          502, "Bad Gateway",
          QByteArrayLiteral(
              R"({"code":"SERIESGRAPH_NOT_FOUND","message":"no match"})"),
          "Content-Type: application/json\r\n");
    }
    if (request.path.startsWith(QStringLiteral("/api/shows/search"))) {
      return CommonQtTest::jsonResponse(seriesGraphSearchAnswer(
          QJsonArray{seriesGraphSearchRow(777, QStringLiteral("Different Show"),
                                          QStringLiteral("Different Show"),
                                          QStringLiteral("2021-06-01"))}));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  MediaItem show = makeShow("tt_focus_debounce", "Unfindable Title", 0, 1);
  SeriesGraphDaemonClient client(daemon.apiUrl());
  WatchlistClient &controller = client.client;
  SeriesGraphDialog dialog(show, nullptr, &controller);
  dialog.show();
  dialog.activateWindow();

  auto *search =
      dialog.findChild<QLineEdit *>(QStringLiteral("seriesGraphSearchEdit"));
  auto *popover =
      dialog.findChild<QWidget *>(QStringLiteral("seriesGraphSearchPopover"));
  QVERIFY(search && popover);

  search->setFocus();
  QTRY_COMPARE(QApplication::focusWidget(), search);

  QTest::keyClicks(search, QStringLiteral(" again"));
  QTRY_VERIFY_WITH_TIMEOUT(popover->isVisible(), 5000);
  QCOMPARE(QApplication::focusWidget(), search);
  QVERIFY(search->hasFocus());
}

QTEST_MAIN(SeriesGraphTest)
#include "series_graph_test.moc"
