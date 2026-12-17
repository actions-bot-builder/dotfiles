#include "gen/apimodelfields.h"
#include <common-qt/date_utils.h>
#include "mock_http_server.h"
#include "support/test_support.h"
#include "test_environment.h"
#include "watchlist/watchlistmodels.h"
#include "watchlist/watchlistpoller.h"

#include "OAIAnimeAiringSchedule.h"
#include "OAIAnimeRecommendation.h"
#include "OAIBookSearchResult.h"
#include "OAIGameSearchResult.h"
#include "OAIImdbSearchResult.h"
#include "OAIMediaItem.h"
#include "OAIReadingSearchResult.h"
#include "OAIRelatedItem.h"
#include "OAIRelatedTitle.h"
#include "OAISeriesGraphSearchResult.h"

#include <QtTest>
#include <common-qt/json_store.h>

/// The wire payloads here follow what apps/watchlistd actually sends: its
/// generated Go models carry `omitempty` on every optional field, so an absent
/// key has to land on the struct's default rather than on a stale value.
class WatchlistApiModelsTest : public QObject, public TestEnvironment {
  Q_OBJECT

private slots:
  void initTestCase() { init(); }
  void imdbSearchResult();
  void bookSearchResult();
  void gameSearchResult();
  void readingSearchResult();
  void mediaItemCarriesViewHistory();
  void relatedTitle();
  void relatedItem();
  void animeRecommendationRenamesTheCoverUrl();
  void airingSchedule();
  void airingScheduleWithoutNext();
  void seriesGraphSearchResult();
  void healthJobIgnoresFailingSince();
  void pollerReadsTheDaemonsPeerPayload();
  void pollerReadsMillisecondFailingSince();
};

void WatchlistApiModelsTest::imdbSearchResult() {
  const ImdbSearchResult result = imdbSearchResultFromApi(OpenAPI::OAIImdbSearchResult(
      QString::fromUtf8(R"json({
        "imdb_id": "tt7000007", "title": "Example Series A: New Season",
        "type": "tvSeries", "year": 2025, "cast": "Charlie Hunnam",
        "image_url": "https://images.example/tt7000007.jpg", "is_movie": false
      })json")));

  QCOMPARE(result.imdbId, QStringLiteral("tt7000007"));
  QCOMPARE(result.title, QStringLiteral("Example Series A: New Season"));
  QCOMPARE(result.type, QStringLiteral("tvSeries"));
  QCOMPARE(result.year, 2025);
  QCOMPARE(result.cast, QStringLiteral("Charlie Hunnam"));
  QCOMPARE(result.imageUrl, QStringLiteral("https://images.example/tt7000007.jpg"));
  QVERIFY(!result.isMovie);
}

// The daemon's newest-first list must survive the wire mapping in order, with
// the torrent identity that lets the menu reopen the same file.
void WatchlistApiModelsTest::mediaItemCarriesViewHistory() {
  const MediaItem item = mediaItemFromApi(OpenAPI::OAIMediaItem(QString::fromUtf8(R"json({
    "id": "tt7000007", "type": "tvSeries", "title": "Example Series A",
    "view_history": [
      {"path": "/media/Example Series A/S01E02.mkv", "at": "2026-01-02T10:00:00Z",
       "position": 620.5, "kind": "local", "hostname": "host-a"},
      {"path": "Season 1/Example Series A S01E01.mkv", "at": "2026-01-01T10:00:00Z",
       "kind": "torrent", "source": "magnet:?xt=urn:btih:abc", "hash": "abc",
       "file_id": 3}
    ]
  })json")));

  QCOMPARE(item.viewHistory.size(), 2);
  const ViewHistoryEntry &local = item.viewHistory.at(0);
  QCOMPARE(local.path, QStringLiteral("/media/Example Series A/S01E02.mkv"));
  QVERIFY(local.at.isValid());
  QCOMPARE(local.at.toUTC(), QDateTime(QDate(2026, 1, 2), QTime(10, 0), QTimeZone::UTC));
  QCOMPARE(local.position.value_or(0.0), 620.5);
  QCOMPARE(local.hostname, QStringLiteral("host-a"));
  QVERIFY(!local.isTorrentStream());

  const ViewHistoryEntry &stream = item.viewHistory.at(1);
  QCOMPARE(stream.path, QStringLiteral("Season 1/Example Series A S01E01.mkv"));
  QVERIFY(stream.isTorrentStream());
  QCOMPARE(stream.hash, QStringLiteral("abc"));
  QCOMPARE(stream.fileId.value_or(0), qint64(3));
  QVERIFY(!stream.position.has_value());
}

void WatchlistApiModelsTest::bookSearchResult() {
  const BookSearchResult complete = bookSearchResultFromApi(OpenAPI::OAIBookSearchResult(
      QString::fromUtf8(R"json({
        "id": "ol:OL893415W", "title": "Example Novel C", "author": "Example Author A",
        "first_publish_year": 1965, "page_count": 412,
        "cover_url": "https://covers.example/example novel.jpg"
      })json")));

  QCOMPARE(complete.id, QStringLiteral("ol:OL893415W"));
  QCOMPARE(complete.title, QStringLiteral("Example Novel C"));
  QCOMPARE(complete.author, QStringLiteral("Example Author A"));
  QCOMPARE(complete.firstPublishYear, 1965);
  QCOMPARE(complete.pageCount, 412);
  QCOMPARE(complete.coverUrl, QStringLiteral("https://covers.example/example novel.jpg"));

  const BookSearchResult bare = bookSearchResultFromApi(
      OpenAPI::OAIBookSearchResult(QString::fromUtf8(R"json({"id": "ol:OL1W", "title": "Bare"})json")));
  QCOMPARE(bare.firstPublishYear, 0);
  QCOMPARE(bare.pageCount, 0);
  QVERIFY(bare.author.isEmpty());
}

void WatchlistApiModelsTest::gameSearchResult() {
  const GameSearchResult result = gameSearchResultFromApi(OpenAPI::OAIGameSearchResult(
      QString::fromUtf8(R"json({
        "id": "igdb:990002", "title": "Example Game B", "creator": "Example Studio",
        "release_date": "2020-09-17", "cover_url": "https://images.example/example-game-b.jpg",
        "platforms": ["PC", "Nintendo Switch"], "genres": ["Roguelike", "Action"],
        "summary": "Escape the underworld.", "rating": 93.5
      })json")));

  QCOMPARE(result.id, QStringLiteral("igdb:990002"));
  QCOMPARE(result.title, QStringLiteral("Example Game B"));
  QCOMPARE(result.creator, QStringLiteral("Example Studio"));
  QCOMPARE(result.releaseDate, QStringLiteral("2020-09-17"));
  QCOMPARE(result.coverUrl, QStringLiteral("https://images.example/example-game-b.jpg"));
  const QStringList platforms{QStringLiteral("PC"), QStringLiteral("Nintendo Switch")};
  const QStringList genres{QStringLiteral("Roguelike"), QStringLiteral("Action")};
  QCOMPARE(result.platforms, platforms);
  QCOMPARE(result.genres, genres);
  QCOMPARE(result.summary, QStringLiteral("Escape the underworld."));
  QCOMPARE(result.rating, 93.5);
}

void WatchlistApiModelsTest::readingSearchResult() {
  const AniListMediaSearchResult result = readingSearchResultFromApi(
      OpenAPI::OAIReadingSearchResult(QString::fromUtf8(R"json({
        "id": "al:manga:9930013", "format": "MANGA", "title": "Example Novel X",
        "cover_url": "https://images.example/example-novel-x.jpg", "description": "A swordsman.",
        "status": "RELEASING", "start_date": "2020-01-08", "chapters": 374,
        "volumes": 41, "genres": ["Action", "Horror"]
      })json")));

  QCOMPARE(result.id, QStringLiteral("al:manga:9930013"));
  QCOMPARE(result.format, QStringLiteral("MANGA"));
  QCOMPARE(result.title, QStringLiteral("Example Novel X"));
  QCOMPARE(result.coverUrl, QStringLiteral("https://images.example/example-novel-x.jpg"));
  QCOMPARE(result.description, QStringLiteral("A swordsman."));
  QCOMPARE(result.status, QStringLiteral("RELEASING"));
  QCOMPARE(result.startDate, QStringLiteral("2020-01-08"));
  QCOMPARE(result.chapters, 374);
  QCOMPARE(result.volumes, 41);
  const QStringList genres{QStringLiteral("Action"), QStringLiteral("Horror")};
  QCOMPARE(result.genres, genres);

  const AniListMediaSearchResult bare = readingSearchResultFromApi(
      OpenAPI::OAIReadingSearchResult(QString::fromUtf8(R"json({"id": "al:novel:1", "title": "Bare"})json")));
  QCOMPARE(bare.chapters, 0);
  QCOMPARE(bare.volumes, 0);
  QVERIFY(bare.genres.isEmpty());
}

void WatchlistApiModelsTest::animeRecommendationRenamesTheCoverUrl() {
  const AniListRecommendation result = animeRecommendationFromApi(OpenAPI::OAIAnimeRecommendation(
      QString::fromUtf8(R"json({
        "id": 21, "id_mal": 5, "title": "Example Series P", "title_romaji": "Example Series P",
        "title_english": "Example Series P", "cover_image_url": "https://images.example/example-series-p.jpg",
        "average_score": 88, "rating": 84, "format": "TV",
        "site_url": "https://anilist.co/anime/21", "genres": ["Action", "Adventure"]
      })json")));

  QCOMPARE(result.id, quint64(21));
  QCOMPARE(result.idMal, quint64(5));
  QCOMPARE(result.titleRomaji, QStringLiteral("Example Series P"));
  QCOMPARE(result.titleEnglish, QStringLiteral("Example Series P"));
  QCOMPARE(result.coverImageMediumUrl, QStringLiteral("https://images.example/example-series-p.jpg"));
  QCOMPARE(result.averageScore, 88);
  QCOMPARE(result.rating, 84);
  QCOMPARE(result.format, QStringLiteral("TV"));
  QCOMPARE(result.siteUrl, QStringLiteral("https://anilist.co/anime/21"));
  const QStringList genres{QStringLiteral("Action"), QStringLiteral("Adventure")};
  QCOMPARE(result.genres, genres);
}

void WatchlistApiModelsTest::airingSchedule() {
  const AniListAiringSchedule schedule = animeAiringScheduleFromApi(
      OpenAPI::OAIAnimeAiringSchedule(QString::fromUtf8(R"json({
        "id": 21, "id_mal": 5, "site_url": "https://anilist.co/anime/21",
        "title": "Example Series P", "status": "RELEASING", "format": "TV", "episodes": 12,
        "next": {"episode": 7, "airing_at": 1790000000, "time_until_airing": 3600},
        "upcoming": [{"episode": 8, "airing_at": 1790600000, "time_until_airing": 86400}]
      })json")));

  QCOMPARE(schedule.id, quint64(21));
  QCOMPARE(schedule.idMal, quint64(5));
  QCOMPARE(schedule.title, QStringLiteral("Example Series P"));
  QCOMPARE(schedule.status, QStringLiteral("RELEASING"));
  QCOMPARE(schedule.format, QStringLiteral("TV"));
  QCOMPARE(schedule.episodes, 12);
  QVERIFY(schedule.next.has_value());
  QCOMPARE(schedule.next->episode, 7);
  QCOMPARE(schedule.next->airingAt, qint64(1790000000));
  QCOMPARE(schedule.next->timeUntilAiring, qint64(3600));
  QCOMPARE(schedule.upcoming.size(), 1);
  QCOMPARE(schedule.upcoming.first().episode, 8);
  QVERIFY(!schedule.isEmpty());
  QCOMPARE(schedule.announcedEpisode(), 8);
}

void WatchlistApiModelsTest::airingScheduleWithoutNext() {
  const AniListAiringSchedule schedule = animeAiringScheduleFromApi(
      OpenAPI::OAIAnimeAiringSchedule(QString::fromUtf8(
          R"json({"id": 7, "title": "Quiet Show", "episodes": null, "upcoming": []})json")));

  QCOMPARE(schedule.id, quint64(7));
  QCOMPARE(schedule.episodes, 0);
  QVERIFY(!schedule.next.has_value());
  QVERIFY(schedule.upcoming.isEmpty());
  QVERIFY(schedule.isEmpty());
  QCOMPARE(schedule.announcedEpisode(), 0);
}

void WatchlistApiModelsTest::seriesGraphSearchResult() {
  const SeriesGraphSearchResult result = seriesGraphSearchResultFromApi(
      OpenAPI::OAISeriesGraphSearchResult(QString::fromUtf8(R"json({
        "id": 800002, "name": "Example Series A: New Season", "original_name": "Example Series A",
        "popularity": 123.4, "first_air_date": "2025-09-25",
        "overview": "A new season of Example Series A.",
        "poster_url": "https://images.example/sample-poster.jpg"
      })json")));

  QCOMPARE(result.id, qint64(800002));
  QCOMPARE(result.name, QStringLiteral("Example Series A: New Season"));
  QCOMPARE(result.originalName, QStringLiteral("Example Series A"));
  QCOMPARE(result.popularity, 123.4);
  QCOMPARE(result.firstAirDate, QStringLiteral("2025-09-25"));
  QCOMPARE(result.overview, QStringLiteral("A new season of Example Series A."));
  QCOMPARE(result.posterUrl, QStringLiteral("https://images.example/sample-poster.jpg"));
}

void WatchlistApiModelsTest::relatedTitle() {
  const RelatedTitle result = relatedTitleFromApi(OpenAPI::OAIRelatedTitle(
      QString::fromUtf8(R"json({
        "id": "tt9243946", "title": "El Camino", "relation": "sequel",
        "year": 2019, "type": "movie",
        "poster_url": "https://images.example/tt9243946.jpg",
        "release_date": "2019-10-11",
        "imdb_rating": 7.3, "imdb_votes": 315000
      })json")));

  QCOMPARE(result.year, 2019);
  QCOMPARE(result.type, QStringLiteral("movie"));
  QCOMPARE(result.posterUrl, QStringLiteral("https://images.example/tt9243946.jpg"));
  QCOMPARE(result.releaseDate, QStringLiteral("2019-10-11"));
  QCOMPARE(result.imdbRating, 7.3);
  QCOMPARE(result.imdbVotes, qint64(315000));

  // OMDb knows no score for the title, so both keys are absent from the wire
  // payload and the card falls back to the year and type row.
  const RelatedTitle unscored = relatedTitleFromApi(OpenAPI::OAIRelatedTitle(
      QString::fromUtf8(R"json({"id": "tt1000001", "title": "Bare", "relation": "prequel"})json")));
  QCOMPARE(unscored.imdbRating, 0.0);
  QCOMPARE(unscored.imdbVotes, qint64(0));
  QVERIFY(unscored.releaseDate.isEmpty());
}

void WatchlistApiModelsTest::relatedItem() {
  const RelatedItem result = relatedItemFromApi(OpenAPI::OAIRelatedItem(
      QString::fromUtf8(R"json({
        "source_id": "tt9000001", "source_title": "Example Series B",
        "id": "tt9243946", "title": "El Camino", "relation": "sequel",
        "type": "movie", "poster_url": "https://images.example/tt9243946.jpg",
        "source_poster_url": "https://images.example/tt9000001.jpg",
        "release_date": "2019-10-11"
      })json")));

  QCOMPARE(result.sourceId, QStringLiteral("tt9000001"));
  QCOMPARE(result.sourceTitle, QStringLiteral("Example Series B"));
  QCOMPARE(result.id, QStringLiteral("tt9243946"));
  QCOMPARE(result.title, QStringLiteral("El Camino"));
  QCOMPARE(result.relation, QStringLiteral("sequel"));
  QCOMPARE(result.type, QStringLiteral("movie"));
  QCOMPARE(result.posterUrl, QStringLiteral("https://images.example/tt9243946.jpg"));
  QCOMPARE(result.sourcePosterUrl, QStringLiteral("https://images.example/tt9000001.jpg"));
  QCOMPARE(result.releaseDate, QStringLiteral("2019-10-11"));
}

void WatchlistApiModelsTest::healthJobIgnoresFailingSince() {
  const WatchlistJobHealth job = CommonUi::JsonMapping::fromJson<WatchlistJobHealth>(
      QJsonObject{{QStringLiteral("name"), QStringLiteral("tvmaze")},
                  {QStringLiteral("status"), QStringLiteral("failing")},
                  {QStringLiteral("message"), QStringLiteral("TVmaze request failed: HTTP 503")},
                  {QStringLiteral("consecutive_failures"), 4},
                  {QStringLiteral("failing_since"), QStringLiteral("2026-11-15T04:00:00.123Z")}});

  QCOMPARE(job.name, QStringLiteral("tvmaze"));
  QCOMPARE(job.status, QStringLiteral("failing"));
  QCOMPARE(job.message, QStringLiteral("TVmaze request failed: HTTP 503"));
  QCOMPARE(job.consecutiveFailures, 4);
  // The poller reads this one itself: CommonUi::Dates::instant takes the milliseconds the
  // shared decoder would drop.
  QVERIFY(!job.failingSince.isValid());
}

void WatchlistApiModelsTest::pollerReadsTheDaemonsPeerPayload() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path == "/api/lan/peers") {
      return CommonQtTest::jsonResponse(R"json([
        {"hostname": " host-a ", "address": " 10.0.0.5 ", "port": 18086,
         "serving": true, "last_seen": "2026-11-25T10:00:00Z"}
      ])json");
    }
    return QByteArrayLiteral("[]");
  };

  WatchlistPoller poller;
  poller.setApiRoot(QUrl(server.apiUrl()));
  QList<WatchlistLANPeer> peers;
  connect(&poller, &WatchlistPoller::peersReceived, this,
          [&peers](const QList<WatchlistLANPeer> &received) { peers = received; });

  poller.pollPeers();

  QTRY_COMPARE_WITH_TIMEOUT(peers.size(), 1, 5000);
  QCOMPARE(peers.first().hostname, QStringLiteral("host-a"));
  QCOMPARE(peers.first().address, QStringLiteral("10.0.0.5"));
  QCOMPARE(peers.first().port, 18086);
  QVERIFY(peers.first().serving);
}

void WatchlistApiModelsTest::pollerReadsMillisecondFailingSince() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path == "/api/health") {
      return CommonQtTest::jsonResponse(R"json({
        "status": "degraded", "skipped_events": 2,
        "jobs": [{"name": "anilist", "status": "retrying", "consecutive_failures": 1,
                  "failing_since": "2026-11-15T04:00:00.123Z"}]
      })json");
    }
    return QByteArrayLiteral("[]");
  };

  WatchlistPoller poller;
  poller.setApiRoot(QUrl(server.apiUrl()));
  QList<WatchlistJobHealth> jobs;
  connect(&poller, &WatchlistPoller::healthReceived, this,
          [&jobs](int, const QString &, const QList<WatchlistJobHealth> &received) {
            jobs = received;
          });

  poller.pollHealth();

  QTRY_COMPARE_WITH_TIMEOUT(jobs.size(), 1, 5000);
  QCOMPARE(jobs.first().name, QStringLiteral("anilist"));
  QCOMPARE(jobs.first().status, QStringLiteral("retrying"));
  QCOMPARE(jobs.first().consecutiveFailures, 1);
  QVERIFY(jobs.first().failingSince.isValid());
  QCOMPARE(jobs.first().failingSince,
           CommonUi::Dates::instant(QStringLiteral("2026-11-15T04:00:00.123Z")));
}

QTEST_MAIN(WatchlistApiModelsTest)
#include "watchlist_api_models_test.moc"
