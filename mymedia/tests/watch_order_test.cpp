#include "mock_http_server.h"
#include "test_environment.h"
#include "support/test_support.h"
#include "support/widget_harness.h"
#include "catalogue/addshowdialog.h"
#include "core/config.h"
#include <common-qt/file_lock.h>
#include "core/imdbapi.h"
#include "media/streamassignments.h"
#include "watchlist/inlinewatchorderwidget.h"
#include "watchlist/itemdetailswidget.h"
#include "core/models.h"
#include "catalogue/recommendationsdialog.h"
#include "watchlist/seriesgraphdialog.h"
#include "watchlist/watchordertable.h"
#include "watchlist/watchlistclient.h"
#include "watchlist/watchlistmodels.h"
#include "OAIWatchOrderRecord.h"
#include "watchlist/watchlistdelegate.h"
#include "watchlist/watchlistmodel.h"
#include "watchlist/watchlistwidget.h"
#include <common-qt/json_store.h>
#include <common-qt/master_detail_view.h>
#include <common-qt/proxy_style.h>
#include <common-qt/resizable_text_edit.h>
#include <common-qt/standard_list_item_delegate.h>
#include <common-qt/table_widget.h>
#include <common-qt/widgets.h>
#include <algorithm>
#include <QJsonArray>
#include <QJsonObject>
#include <QFontMetrics>
#include <QCommonStyle>
#include <QMouseEvent>
#include <QScopeGuard>
#include <QScrollBar>
#include <QSignalSpy>
#include <QStyleOptionViewItem>
#include <QWindow>
#include <QtTest>
#include <atomic>
#include <thread>
#include "support/watchlist_features_support.h"

namespace {

class SeasonTitleCaptureStyle : public QCommonStyle {
public:
  mutable QString capturedText;
  mutable Qt::TextElideMode capturedElideMode = Qt::ElideRight;

  void drawControl(ControlElement element, const QStyleOption *option, QPainter *painter,
                   const QWidget *widget = nullptr) const override {
    if (element == CE_ItemViewItem) {
      const auto *item = qstyleoption_cast<const QStyleOptionViewItem *>(option);
      if (item && item->text.startsWith(QStringLiteral("Trevor"))) {
        capturedText = item->text;
        capturedElideMode = item->textElideMode;
      }
    }
    QCommonStyle::drawControl(element, option, painter, widget);
  }
};

} // namespace

/// Watch order rows, their inline table and premiere tracking.
class WatchOrderTest : public QObject, public TestEnvironment {
  Q_OBJECT

private slots:
  void initTestCase() { init(); }
  void watchOrderPredecessorsUseTheSeasonRow();
  void watchOrderPredecessorsFallBackForMovies();
  void inlineWatchOrderOvaMarksItselfInsteadOfTheShow();
  void watchOrderNotASeasonAndIgnoredDoNotMutateShowOrWarn();
  void watchOrderTitleSeasonTagFollowsHeuristicsAndOverride();
  void inlineWatchOrderSeasonTagElidesAtTheLastFittingCharacter();
  void inlineWatchOrderStatusComboRaisesWatchedSeason();
  void inlineWatchOrderAiringStatusWinsUntilWatched();
  void inlineWatchOrderUnchangedRefreshDoesNotRebuildTable();
  void inlineWatchOrderAiringReplyRefreshesOnlyItsRow();
  void inlineWatchOrderStatusComboIgnoresRow();
  void inlineWatchOrderShowsBothSidesInOneTable();
  void inlineWatchOrderAiringSeason_data();
  void inlineWatchOrderAiringSeason();
  void inlineWatchOrderStatusColoursDistinguishWatchingFromWatched();
  void inlineWatchOrderFetchesTheSelectedAnimesOrder();
  void inlineWatchOrderFetchesOnCardOpen();
  void inlineWatchOrderViewButtonSelectsTitle_data();
  void inlineWatchOrderViewButtonSelectsTitle();
  void inlineWatchOrderPlayButtonStreamsAssignedSeason();
  void watchOrderSideStoryDoesNotFalselyLinkToBaseShow();
  void inlineWatchOrderAddButtonOpensPrefilledAddDialog();
  void inlineWatchOrderCellsCopyWithCtrlC();
  void inlineWatchOrderFormatColumnOpensCorrectComboBox();
  void inlineWatchOrderFormatColumnPersistsComboChoice();
  void watchOrderTracksOppositeSideOnceFinished();
  void watchOrderHidesNewBadgeForReleasesBeforeWatchedMark();
};

void WatchOrderTest::watchOrderPredecessorsUseTheSeasonRow() {
  WatchOrderRecord record;
  record.watchlistId = QStringLiteral("tt_mono");
  WatchOrderStoredEntry first = makeOrderEntry(5081, QStringLiteral("Example Series B"),
                                               QStringLiteral("TV"), QStringLiteral("2009-07-03"),
                                               WatchOrderSection::Main, 0, record.watchlistId);
  first.season = 1;
  WatchOrderStoredEntry second = makeOrderEntry(11597, QStringLiteral("Example Series B Part 2"),
                                                QStringLiteral("TV"), QStringLiteral("2012-01-08"),
                                                WatchOrderSection::Main, 0, record.watchlistId);
  second.season = 2;
  second.missingEarlier = {QStringLiteral("Example Series B")};
  WatchOrderStoredEntry last =
      makeOrderEntry(9000001, QStringLiteral("Example Series Z"), QStringLiteral("ONA"),
                     QStringLiteral("2024-07-06"), WatchOrderSection::Main, 0, record.watchlistId);
  last.season = 9;
  last.missingEarlier = {QStringLiteral("Example Series B"), QStringLiteral("Example Series B Part 2")};
  record.entries = {first, second, last};

  QVERIFY(watchOrderPredecessors(record, record.watchlistId, 1).isEmpty());
  QCOMPARE(watchOrderPredecessors(record, record.watchlistId, 2),
           QStringList{QStringLiteral("Example Series B")});
  QCOMPARE(watchOrderPredecessors(record, record.watchlistId, 9), last.missingEarlier);
}

void WatchOrderTest::watchOrderPredecessorsFallBackForMovies() {
  WatchOrderRecord record;
  record.watchlistId = QStringLiteral("tt_movie");
  WatchOrderStoredEntry movie = makeOrderEntry(1, QStringLiteral("Movie"), QStringLiteral("MOVIE"),
                                               QStringLiteral("2020-01-01"),
                                               WatchOrderSection::Main, 0, record.watchlistId);
  movie.missingEarlier = {QStringLiteral("Prequel")};
  WatchOrderStoredEntry other = makeOrderEntry(2, QStringLiteral("Other"), QStringLiteral("MOVIE"),
                                               QStringLiteral("2021-01-01"),
                                               WatchOrderSection::Main, 0, QStringLiteral("tt_other"));
  other.missingEarlier = {QStringLiteral("Wrong Show")};
  WatchOrderStoredEntry ignored = makeOrderEntry(3, QStringLiteral("Ignored"),
                                                 QStringLiteral("MOVIE"), QStringLiteral("2019-01-01"),
                                                 WatchOrderSection::Main, 0, record.watchlistId);
  ignored.ignored = true;
  ignored.missingEarlier = {QStringLiteral("Ignored Prequel")};
  record.entries = {movie, other, ignored};

  QCOMPARE(watchOrderPredecessors(record, record.watchlistId, 1),
           QStringList{QStringLiteral("Prequel")});
}

void WatchOrderTest::inlineWatchOrderOvaMarksItselfInsteadOfTheShow() {
  resetWatchOrders();
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem anime = makeShow(QStringLiteral("tt_ova_link"), QStringLiteral("Link Anime"), 2, 5);
  anime.tags = {"ANIME"};

  WatchOrderStoredEntry first = makeOrderEntry(
      15583, QStringLiteral("Link Anime"), QStringLiteral("TV"), QStringLiteral("2013-04-06"),
      WatchOrderSection::Main, 0, anime.id, false, QStringLiteral("FINISHED"), 12);
  first.season = 1;
  first.statusState = QStringLiteral("watched");
  first.statusText = QStringLiteral("Watched");
  WatchOrderStoredEntry second = makeOrderEntry(
      19163, QStringLiteral("Link Anime II"), QStringLiteral("TV"), QStringLiteral("2014-04-12"),
      WatchOrderSection::Main, 0, QString(), false, QStringLiteral("FINISHED"), 10);
  second.season = 2;
  second.statusState = QStringLiteral("watched");
  second.statusText = QStringLiteral("Watched");
  WatchOrderStoredEntry ova = makeOrderEntry(
      20767, QStringLiteral("Link Anime II: Festival"), QStringLiteral("OVA"),
      QStringLiteral("2014-12-09"), WatchOrderSection::Main, 0, QString(), false,
      QStringLiteral("FINISHED"), 1);
  ova.statusState = QStringLiteral("missing");
  ova.statusText = QStringLiteral("Not added");
  WatchOrderStoredEntry third = makeOrderEntry(
      100722, QStringLiteral("Link Anime III"), QStringLiteral("TV"), QStringLiteral("2019-01-11"),
      WatchOrderSection::Main, 0, QString(), false, QStringLiteral("FINISHED"), 12);
  third.season = 3;
  third.statusState = QStringLiteral("not_started");
  third.statusText = QStringLiteral("Not started");
  WatchOrderRecord record;
  record.watchlistId = anime.id;
  record.anilistId = 15583;
  record.title = anime.title;
  record.entries = {first, second, ova, third};
  seedOrderRecord(record);

  h.loadAndShowAndSelect({anime}, anime.id);
  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QVERIFY(table->isVisible());
  QCOMPARE(table->rowCount(), 4);

  const auto rowOfNode = [&h](quint64 id) {
    auto *rows = h.control<QTableWidget>("watchOrderInlineTable");
    for (int row = 0; row < rows->rowCount(); ++row) {
      if (rows->item(row, 0)->data(WatchOrderTable::kEntryIdRole).toULongLong() == id) {
        return row;
      }
    }
    return -1;
  };

  constexpr int kStatusColumn = 4;
  const int ovaRow = rowOfNode(20767);
  QVERIFY(ovaRow >= 0);
  QCOMPARE(watchOrderStatusText(table, ovaRow, kStatusColumn), QStringLiteral("Not added"));
  QVERIFY(h.widget.findChild<QPushButton *>(QStringLiteral("watchOrderInlineAdd_20767")));

  QVERIFY(activateWatchOrderStatus(table, ovaRow, kStatusColumn, 0));
  QTRY_VERIFY_WITH_TIMEOUT(h.model->showById(anime.id) != nullptr, 3000);
  QTRY_COMPARE_WITH_TIMEOUT(h.model->showById(anime.id)->progress.value_or(0), 2u, 3000);

  const MediaItem *afterMark = h.model->showById(anime.id);
  QVERIFY(afterMark);
  QVERIFY(!afterMark->isCompleted());
  table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(watchOrderStatusText(table, rowOfNode(20767), kStatusColumn), QStringLiteral("Not added"));
}

void WatchOrderTest::watchOrderNotASeasonAndIgnoredDoNotMutateShowOrWarn() {
  resetWatchOrders();
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem anime =
      makeShow(QStringLiteral("tt_pin_guard"), QStringLiteral("Pin Guard Show"), 1, 3);
  anime.tags = {QStringLiteral("ANIME")};

  WatchOrderRecord record;
  record.anilistId = 8501;
  record.watchlistId = anime.id;
  record.title = anime.title;
  WatchOrderStoredEntry ignored = makeOrderEntry(
      8500, QStringLiteral("Bogus Prequel"), QStringLiteral("TV"), QStringLiteral("2019-01-01"),
      WatchOrderSection::Main, 0, QString(), false, QStringLiteral("FINISHED"));
  ignored.ignored = true;
  ignored.statusState = QStringLiteral("ignored");
  ignored.statusText = QStringLiteral("Ignored");
  WatchOrderStoredEntry main = makeOrderEntry(
      8501, QStringLiteral("Pin Guard Show"), QStringLiteral("TV"), QStringLiteral("2020-01-01"),
      WatchOrderSection::Main, 0, anime.id, false, QStringLiteral("FINISHED"));
  main.season = 1;
  main.statusState = QStringLiteral("watched");
  main.statusText = QStringLiteral("Watched");
  WatchOrderStoredEntry recap = makeOrderEntry(
      8502, QStringLiteral("Pin Guard Recap"), QStringLiteral("TV"), QStringLiteral("2021-01-01"),
      WatchOrderSection::Main, 0, QString(), false, QStringLiteral("FINISHED"));
  recap.hasSeasonOverride = true;
  recap.statusState = QStringLiteral("not_started");
  recap.statusText = QStringLiteral("Not started");
  WatchOrderStoredEntry continuation = makeOrderEntry(
      8503, QStringLiteral("Pin Guard Continuation"), QStringLiteral("TV"),
      QStringLiteral("2022-01-01"), WatchOrderSection::Main, 0, QString(), false,
      QStringLiteral("FINISHED"));
  continuation.season = 2;
  continuation.statusState = QStringLiteral("not_started");
  continuation.statusText = QStringLiteral("Not started");
  record.entries = {ignored, main, recap, continuation};
  seedOrderRecord(record);

  h.loadAndShowAndSelect({anime}, anime.id);
  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(table->rowCount(), 4);

  QVERIFY(activateWatchOrderStatus(table, 2, 4, 0));
  QCoreApplication::processEvents();

  const MediaItem *afterMark = h.model->showById(anime.id);
  QVERIFY(afterMark);
  QCOMPARE(afterMark->progress.value_or(0), 1u);
  QVERIFY(!afterMark->isCompleted());
  table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(watchOrderStatusText(table, 2, 4), QStringLiteral("Not started"));

  QVERIFY(activateWatchOrderStatus(table, 2, 4, 1));
  QCoreApplication::processEvents();
  QCOMPARE(h.model->showById(anime.id)->progress.value_or(0), 1u);
  table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(watchOrderStatusText(table, 2, 4), QStringLiteral("Not started"));
}

void WatchOrderTest::watchOrderTitleSeasonTagFollowsHeuristicsAndOverride() {
  resetWatchOrders();
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem anime = makeShow(QStringLiteral("tt_season_tag"), QStringLiteral("Tag Anime"), 1, 2);
  anime.tags = {"ANIME"};
  const auto seed = [&](int sequelSeason, bool sequelOverride) {
    WatchOrderRecord record;
    record.watchlistId = anime.id;
    record.anilistId = 8101;
    record.title = anime.title;
    WatchOrderStoredEntry first = makeOrderEntry(
        8101, QStringLiteral("Tag Anime"), QStringLiteral("TV"), QStringLiteral("2020-01-01"),
        WatchOrderSection::Main, 0, anime.id, false, QStringLiteral("FINISHED"));
    first.season = 1;
    first.statusState = QStringLiteral("watched");
    first.statusText = QStringLiteral("Watched");
    WatchOrderStoredEntry sequel = makeOrderEntry(
        8102, QStringLiteral("Tag Anime Season 2"), QStringLiteral("TV"),
        QStringLiteral("2021-01-01"), WatchOrderSection::Main, 0, QString(), false,
        QStringLiteral("FINISHED"));
    sequel.season = sequelSeason;
    sequel.hasSeasonOverride = sequelOverride;
    sequel.statusState = QStringLiteral("not_started");
    sequel.statusText = QStringLiteral("Not started");
    WatchOrderStoredEntry movie = makeOrderEntry(
        8103, QStringLiteral("Tag Anime Movie"), QStringLiteral("MOVIE"),
        QStringLiteral("2021-01-01"), WatchOrderSection::Main, 0, QString(), false,
        QStringLiteral("FINISHED"));
    movie.statusState = QStringLiteral("missing");
    movie.statusText = QStringLiteral("Not added");
    record.entries = {first, sequel, movie};
    seedOrderRecord(record);
  };
  seed(2, false);

  h.loadAndShowAndSelect({anime}, anime.id);
  auto *inlineWidget = h.widget.findChild<InlineWatchOrderWidget *>();
  QVERIFY(inlineWidget);
  const auto rowOfNode = [&h](quint64 id) {
    auto *table = h.control<QTableWidget>("watchOrderInlineTable");
    for (int row = 0; row < table->rowCount(); ++row) {
      if (table->item(row, 0)->data(WatchOrderTable::kEntryIdRole).toULongLong() == id) {
        return row;
      }
    }
    return -1;
  };

  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(table->item(rowOfNode(8101), 0)->data(WatchOrderTable::kSeasonTagRole).toString(),
           QStringLiteral(" [S1]"));
  const int sequelRow = rowOfNode(8102);
  QVERIFY(sequelRow >= 0);
  QCOMPARE(table->item(sequelRow, 0)->text(), QStringLiteral("Tag Anime Season 2"));
  QCOMPARE(table->item(sequelRow, 0)->data(WatchOrderTable::kSeasonTagRole).toString(),
           QStringLiteral(" [S2]"));
  QVERIFY(
      table->item(rowOfNode(8103), 0)->data(WatchOrderTable::kSeasonTagRole).toString().isEmpty());
  QCOMPARE(WatchOrderTable::seasonTagColor(),
           CommonUi::themeColor(CommonUi::ColorRole::AccentText));

  const auto action = [](QMenu *menu, const QString &prefix) -> QAction * {
    for (QAction *candidate : menu->actions()) {
      if (candidate->text().startsWith(prefix)) {
        return candidate;
      }
    }
    return nullptr;
  };
  QScopedPointer<QMenu> menu(inlineWidget->createTableContextMenu(8102));
  QVERIFY(menu);
  QAction *setSeason = action(menu.data(), QStringLiteral("Set as season"));
  QVERIFY(setSeason);
  QCOMPARE(setSeason->text(), QStringLiteral("Set as season…"));
  QVERIFY(setSeason->isEnabled());
  QAction *resetSeason = action(menu.data(), QStringLiteral("Reset season to automatic"));
  QVERIFY(resetSeason);
  QVERIFY(!resetSeason->isEnabled());
  QScopedPointer<QMenu> movieMenu(inlineWidget->createTableContextMenu(8103));
  QVERIFY(movieMenu);
  QAction *movieSeason = action(movieMenu.data(), QStringLiteral("Set as season"));
  QVERIFY(movieSeason);
  QVERIFY(!movieSeason->isEnabled());

  seed(3, true);
  h.loadAndShowAndSelect({anime}, anime.id);
  table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(table->item(rowOfNode(8102), 0)->data(WatchOrderTable::kSeasonTagRole).toString(),
           QStringLiteral(" [S3]"));
  inlineWidget = h.widget.findChild<InlineWatchOrderWidget *>();
  QScopedPointer<QMenu> pinnedMenu(inlineWidget->createTableContextMenu(8102));
  QVERIFY(pinnedMenu);
  QAction *pinnedReset = action(pinnedMenu.data(), QStringLiteral("Reset season to automatic"));
  QVERIFY(pinnedReset);
  QVERIFY(pinnedReset->isEnabled());

  seed(0, true);
  h.loadAndShowAndSelect({anime}, anime.id);
  table = h.control<QTableWidget>("watchOrderInlineTable");
  QVERIFY(
      table->item(rowOfNode(8102), 0)->data(WatchOrderTable::kSeasonTagRole).toString().isEmpty());

  seed(2, false);
  h.loadAndShowAndSelect({anime}, anime.id);
  table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(table->item(rowOfNode(8102), 0)->data(WatchOrderTable::kSeasonTagRole).toString(),
           QStringLiteral(" [S2]"));
}

void WatchOrderTest::inlineWatchOrderSeasonTagElidesAtTheLastFittingCharacter() {
  resetWatchOrders();
  SeasonTitleCaptureStyle captureStyle;
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString title =
      QStringLiteral("Trevor SomethingAndThisArtistNameIsLongEnoughToNeedEllipsis");
  MediaItem anime = makeShow(QStringLiteral("tt_season_title_elide"), title, 0, 2);
  anime.tags = {QStringLiteral("ANIME")};
  WatchOrderStoredEntry entry = makeOrderEntry(
      8201, title, QStringLiteral("TV"), QStringLiteral("2021-01-01"), WatchOrderSection::Main, 0,
      anime.id, false, QStringLiteral("FINISHED"));
  entry.season = 2;
  WatchOrderRecord record;
  record.watchlistId = anime.id;
  record.anilistId = entry.node.id;
  record.title = anime.title;
  record.entries = {entry};
  seedOrderRecord(record);

  h.loadAndShowAndSelect({anime}, anime.id);
  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QVERIFY(table);
  table->setStyle(&captureStyle);
  table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Fixed);
  QVERIFY(table->item(0, 0)->data(WatchOrderTable::kSeasonTagRole).toString() ==
          QStringLiteral(" [S2]"));

  table->setColumnWidth(0, CommonUi::scalePx(270));
  captureStyle.capturedText.clear();
  table->viewport()->grab();
  QVERIFY2(captureStyle.capturedText.startsWith(QStringLiteral("Trevor SomethingAnd")),
           qPrintable(captureStyle.capturedText));
  QVERIFY(captureStyle.capturedText.endsWith(QChar(0x2026)));
  QCOMPARE(captureStyle.capturedElideMode, Qt::ElideNone);
}

void WatchOrderTest::inlineWatchOrderStatusComboRaisesWatchedSeason() {
  QFile::remove(Config::defaultDataDir() + QStringLiteral("/watch_orders.json"));
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem anime = makeShow("tt_combo_anime", "Combo Anime", 1, 3);
  anime.tags = {"ANIME"};

  AniListAnimeNode season1;
  season1.id = 8001;
  season1.titleEnglish = QStringLiteral("Combo Anime");
  season1.format = QStringLiteral("TV");
  season1.startDate = QStringLiteral("2020-01-01");
  season1.status = QStringLiteral("FINISHED");
  AniListAnimeNode season2;
  season2.id = 8002;
  season2.titleEnglish = QStringLiteral("Combo Anime Season 2");
  season2.format = QStringLiteral("TV");
  season2.startDate = QStringLiteral("2021-01-01");
  season2.status = QStringLiteral("FINISHED");

  WatchOrderRecord record;
  record.anilistId = season1.id;
  record.watchlistId = anime.id;
  record.title = anime.title;
  WatchOrderStoredEntry first{season1, WatchOrderSection::Main, 0, false, anime.id};
  first.season = 1;
  first.seasonStarted = true;
  first.statusState = QStringLiteral("watched");
  first.statusText = QStringLiteral("Watched");
  WatchOrderStoredEntry second{season2, WatchOrderSection::Main, 0, false, anime.id};
  second.season = 2;
  second.seasonStarted = true;
  second.statusState = QStringLiteral("in_progress");
  second.statusText = QStringLiteral("Watching");
  record.entries = {first, second};
  seedOrderRecord(record);

  h.loadAndShowAndSelect({anime}, anime.id);

  constexpr int kStatusColumn = 4;
  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QVERIFY(table->isVisible());
  QCOMPARE(table->rowCount(), 2);
  QCOMPARE(watchOrderStatusText(table, 0, kStatusColumn), QStringLiteral("Watched"));
  QCOMPARE(watchOrderStatusText(table, 1, kStatusColumn), QStringLiteral("Watching"));
  // The row's watched state is already covered by the show's progress, so its
  // dropdown keeps only the ignore action and its cell explains why.
  auto *lockedCombo = openWatchOrderStatusEditor(table, 0, kStatusColumn);
  QVERIFY(lockedCombo);
  QCOMPARE(lockedCombo->count(), 1);
  QCOMPARE(lockedCombo->itemText(0), QStringLiteral("Ignored"));
  QVERIFY(lockedCombo->toolTip().contains(QStringLiteral("already watched")));
  QVERIFY(table->item(0, kStatusColumn)->toolTip().contains(QStringLiteral("already watched")));

  QVERIFY(activateWatchOrderStatus(table, 1, kStatusColumn, 1));
  QCoreApplication::processEvents();
  const MediaItem *afterUnwatch = h.model->showById(anime.id);
  QVERIFY(afterUnwatch);
  QCOMPARE(afterUnwatch->progress.value_or(0), 1u);
  table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(watchOrderStatusText(table, 1, kStatusColumn), QStringLiteral("Watching"));

  QVERIFY(activateWatchOrderStatus(table, 1, kStatusColumn, 0));
  QCoreApplication::processEvents();

  const MediaItem *updated = h.model->showById(anime.id);
  QVERIFY(updated);
  QCOMPARE(updated->progress.value_or(0), 1u);
  QVERIFY(!updated->isCompleted());
  auto *markWatched = h.control<QPushButton>("watchlistMarkWatched");
  QCOMPARE(markWatched->text(), QStringLiteral("Watched (S1)"));

  table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(watchOrderStatusText(table, 0, kStatusColumn), QStringLiteral("Watched"));
  QCOMPARE(watchOrderStatusText(table, 1, kStatusColumn), QStringLiteral("Watching"));
  auto *locked = openWatchOrderStatusEditor(table, 0, kStatusColumn);
  QVERIFY(locked);
  QCOMPARE(locked->count(), 1);
  QCOMPARE(locked->itemText(0), QStringLiteral("Ignored"));
}

void WatchOrderTest::inlineWatchOrderAiringStatusWinsUntilWatched() {
  WatchlistCacheFileGuard cacheGuard;
  const qint64 airingAt = QDateTime::currentDateTimeUtc().addSecs(86400).toSecsSinceEpoch();
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [airingAt](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == "GET" && request.path.startsWith(QStringLiteral("/api/anime/airing"))) {
      return jsonResponse(QStringLiteral(R"json({
        "id": 9501,
        "title": "Airing Guard Season 2",
        "status": "RELEASING",
        "episodes": null,
        "next": {"episode": 7, "airing_at": %1, "time_until_airing": 86400}
      })json")
                              .arg(airingAt)
                              .toUtf8());
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  resetWatchOrders();
  WidgetHarness h([&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());

  MediaItem anime =
      makeShow(QStringLiteral("tt_airing_guard"), QStringLiteral("Airing Guard"), 0, 2);
  anime.tags = {"ANIME"};
  WatchOrderStoredEntry entry = makeOrderEntry(
      9501, QStringLiteral("Airing Guard Season 2"), QStringLiteral("TV"),
      QStringLiteral("2026-10-01"), WatchOrderSection::Main, 0, anime.id, false,
      QStringLiteral("RELEASING"));
  entry.season = 2;
  entry.seasonStarted = true;
  entry.statusState = QStringLiteral("not_started");
  entry.statusText = QStringLiteral("Not started");
  WatchOrderRecord record;
  record.watchlistId = anime.id;
  record.anilistId = 9501;
  record.title = anime.title;
  record.entries = {entry};
  seedOrderRecord(record);

  h.loadAndShowAndSelect({anime}, anime.id);

  constexpr int kStatusColumn = 4;
  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(table->rowCount(), 1);
  QTRY_COMPARE_WITH_TIMEOUT(watchOrderStatusText(table, 0, kStatusColumn), QStringLiteral("Airing"),
                            5000);

  QVERIFY(activateWatchOrderStatus(table, 0, kStatusColumn, 1));
  QCoreApplication::processEvents();
  const MediaItem *afterEdit = h.model->showById(anime.id);
  QVERIFY(afterEdit);
  QCOMPARE(afterEdit->progress.value_or(0), 0u);
  table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(watchOrderStatusText(table, 0, kStatusColumn), QStringLiteral("Airing"));

  anime.progress = 2;
  anime.completedAt = QDateTime::currentDateTimeUtc();
  record.entries[0].statusState = QStringLiteral("watched");
  record.entries[0].statusText = QStringLiteral("Watched");
  seedOrderRecord(record);
  h.loadAndShowAndSelect({anime}, anime.id);
  table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(table->rowCount(), 1);
  QCOMPARE(watchOrderStatusText(table, 0, kStatusColumn), QStringLiteral("Watched"));
  auto *lockedCombo = openWatchOrderStatusEditor(table, 0, kStatusColumn);
  QVERIFY(lockedCombo);
  QCOMPARE(lockedCombo->count(), 1);
  QCOMPARE(lockedCombo->itemText(0), QStringLiteral("Ignored"));
  auto *markWatched = h.control<QPushButton>("watchlistMarkWatched");
  QCOMPARE(markWatched->text(), QStringLiteral("Watched (S2)"));
}

void WatchOrderTest::inlineWatchOrderUnchangedRefreshDoesNotRebuildTable() {
  resetWatchOrders();
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem anime =
      makeShow(QStringLiteral("tt_rebuild_guard"), QStringLiteral("Rebuild Guard"), 0, 2);
  anime.tags = {"ANIME"};
  saveOrderRecord(anime.id, 7101, anime.title,
                  {makeOrderEntry(7101, QStringLiteral("Rebuild Guard"), QStringLiteral("TV"),
                                  QStringLiteral("2025-01-01"), WatchOrderSection::Main, 0,
                                  anime.id, false, QStringLiteral("FINISHED"))});
  h.loadAndShowAndSelect({anime}, anime.id);

  constexpr int kTitleColumn = 0;
  constexpr int kStatusColumn = 4;
  constexpr int kActionsColumn = 5;
  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(table->rowCount(), 1);
  QVERIFY(table->cellWidget(0, kActionsColumn));
  QVERIFY(table->item(0, kTitleColumn));

  QSignalSpy rowsRemoved(table->model(), &QAbstractItemModel::rowsRemoved);
  QVERIFY(rowsRemoved.isValid());

  h.client->showsLoaded({anime});
  QCoreApplication::processEvents();
  QApplication::processEvents();
  QVERIFY2(rowsRemoved.isEmpty(), "an unchanged refresh rebuilt the watch order table");

  WatchOrderRecord updated = h.client->cachedWatchOrder(anime.id);
  QVERIFY(updated.entryFor(7101));
  updated.entryFor(7101)->statusState = QStringLiteral("watched");
  updated.entryFor(7101)->statusText = QStringLiteral("Watched");
  rowsRemoved.clear();
  h.client->cacheWatchOrderRecord(updated);
  QCoreApplication::processEvents();
  QApplication::processEvents();
  QVERIFY2(!rowsRemoved.isEmpty(), "a changed daemon view must rebuild the watch order table");
  QCOMPARE(watchOrderStatusText(table, 0, kStatusColumn), QStringLiteral("Watched"));

  MediaItem other =
      makeShow(QStringLiteral("tt_rebuild_other"), QStringLiteral("Other Order"), 1, 1);
  other.tags = {"ANIME"};
  saveOrderRecord(other.id, 7201, other.title,
                  {makeOrderEntry(7201, QStringLiteral("Other Order"), QStringLiteral("TV"),
                                  QStringLiteral("2024-01-01"), WatchOrderSection::Main, 0,
                                  other.id, false, QStringLiteral("FINISHED"))});
  rowsRemoved.clear();
  h.loadAndShow({anime, other}, -1, false);
  h.selectId(other.id);
  QTRY_COMPARE(table->item(0, kTitleColumn)->text(), QStringLiteral("Other Order"));
  QVERIFY2(!rowsRemoved.isEmpty(), "a different order must replace the table rows");
}

void WatchOrderTest::inlineWatchOrderAiringReplyRefreshesOnlyItsRow() {
  WatchlistCacheFileGuard cacheGuard;
  const qint64 airingAt = QDateTime::currentDateTimeUtc().addSecs(86400).toSecsSinceEpoch();
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [airingAt](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == "GET" && request.path.startsWith(QStringLiteral("/api/anime/airing"))) {
      return jsonResponse(QStringLiteral(R"json({
        "id": 7301,
        "title": "Airing Row",
        "status": "RELEASING",
        "episodes": null,
        "next": {"episode": 5, "airing_at": %1, "time_until_airing": 86400}
      })json")
                              .arg(airingAt)
                              .toUtf8());
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  resetWatchOrders();
  WidgetHarness h([&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());

  MediaItem anime = makeShow(QStringLiteral("tt_airing_row"), QStringLiteral("Airing Row"), 0, 2);
  anime.tags = {"ANIME"};
  WatchOrderStoredEntry finished = makeOrderEntry(
      7300, QStringLiteral("Finished Season"), QStringLiteral("TV"), QStringLiteral("2020-01-01"),
      WatchOrderSection::Main, 0, anime.id, false, QStringLiteral("FINISHED"));
  finished.season = 1;
  finished.statusState = QStringLiteral("watched");
  finished.statusText = QStringLiteral("Watched");
  WatchOrderStoredEntry airing = makeOrderEntry(
      7301, QStringLiteral("Airing Row"), QStringLiteral("TV"), QStringLiteral("2026-10-01"),
      WatchOrderSection::Main, 0, anime.id, false, QStringLiteral("RELEASING"));
  airing.season = 2;
  airing.seasonStarted = true;
  airing.statusState = QStringLiteral("not_started");
  airing.statusText = QStringLiteral("Not started");
  WatchOrderRecord record;
  record.watchlistId = anime.id;
  record.anilistId = 7301;
  record.title = anime.title;
  record.entries = {finished, airing};
  seedOrderRecord(record);
  h.loadAndShowAndSelect({anime}, anime.id);

  constexpr int kTitleColumn = 0;
  constexpr int kStatusColumn = 4;
  constexpr int kActionsColumn = 5;
  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(table->rowCount(), 2);
  QCOMPARE(table->item(0, kTitleColumn)->text(), QStringLiteral("Finished Season"));
  QWidget *finishedActionsCell = table->cellWidget(0, kActionsColumn);
  QTableWidgetItem *finishedStatusItem = table->item(0, kStatusColumn);
  QTableWidgetItem *finishedTitleItem = table->item(0, kTitleColumn);
  QVERIFY(finishedActionsCell);
  QVERIFY(finishedStatusItem);

  QTRY_COMPARE_WITH_TIMEOUT(watchOrderStatusText(table, 1, kStatusColumn), QStringLiteral("Airing"),
                            5000);

  QCOMPARE(table->rowCount(), 2);
  QCOMPARE(table->cellWidget(0, kActionsColumn), finishedActionsCell);
  QCOMPARE(table->item(0, kStatusColumn), finishedStatusItem);
  QCOMPARE(table->item(0, kTitleColumn), finishedTitleItem);
  QCOMPARE(table->item(0, kTitleColumn)->text(), QStringLiteral("Finished Season"));
}

void WatchOrderTest::inlineWatchOrderStatusComboIgnoresRow() {
  QFile::remove(Config::defaultDataDir() + QStringLiteral("/watch_orders.json"));
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem anime = makeShow("tt_ignored_order", "Ignored Order", 1, 3);
  anime.tags = {"ANIME"};

  AniListAnimeNode season1;
  season1.id = 9001;
  season1.titleEnglish = QStringLiteral("Ignored Order");
  season1.format = QStringLiteral("TV");
  season1.startDate = QStringLiteral("2020-01-01");
  season1.status = QStringLiteral("FINISHED");
  AniListAnimeNode bogus;
  bogus.id = 9002;
  bogus.titleEnglish = QStringLiteral("Ignored Order Season 2");
  bogus.format = QStringLiteral("TV");
  bogus.startDate = QStringLiteral("2021-01-01");
  bogus.status = QStringLiteral("FINISHED");

  WatchOrderRecord record;
  record.anilistId = season1.id;
  record.watchlistId = anime.id;
  record.title = anime.title;
  WatchOrderStoredEntry first{season1, WatchOrderSection::Main, 0, false, anime.id};
  first.season = 1;
  first.statusState = QStringLiteral("watched");
  first.statusText = QStringLiteral("Watched");
  WatchOrderStoredEntry second{bogus, WatchOrderSection::Main, 0, false, anime.id};
  second.season = 2;
  second.statusState = QStringLiteral("in_progress");
  second.statusText = QStringLiteral("Watching");
  record.entries = {first, second};
  seedOrderRecord(record);

  h.loadAndShowAndSelect({anime}, anime.id);

  constexpr int kStatusColumn = 4;
  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QVERIFY(table->isVisible());
  QCOMPARE(table->rowCount(), 2);
  auto *combo = openWatchOrderStatusEditor(table, 1, kStatusColumn);
  QVERIFY(combo);
  QCOMPARE(combo->count(), 3);
  QVERIFY(activateWatchOrderStatus(table, 1, kStatusColumn, 2));
  QCoreApplication::processEvents();

  table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(watchOrderStatusText(table, 1, kStatusColumn), QStringLiteral("Watching"));
  combo = openWatchOrderStatusEditor(table, 1, kStatusColumn);
  QVERIFY(combo);
  // The offline harness never confirms the ignore patch, so the row keeps
  // offering the action; what matters is that choosing it reached the client.
  QCOMPARE(combo->count(), 3);
  QCOMPARE(combo->itemText(2), QStringLiteral("Ignored"));

  QCOMPARE(watchOrderStatusText(table, 1, kStatusColumn), QStringLiteral("Watching"));
}

void WatchOrderTest::inlineWatchOrderShowsBothSidesInOneTable() {
  QFile::remove(Config::defaultDataDir() + QStringLiteral("/watch_orders.json"));
  WidgetHarness h;
  QVERIFY(h.ready());
  h.clickButton("watchlistCategoryPill0");

  MediaItem anime = makeShow("tt_inline_anime", "Inline Anime", 1, 2);
  anime.tags = {"ANIME"};
  MediaItem manga = makeMediaItem("al:manga:903", QStringLiteral("manga"), "Inline Manga");

  WatchOrderStoredEntry main{AniListAnimeNode{901, 0, QStringLiteral("Inline Anime"), QString(),
                                              QString(), QStringLiteral("TV"), 12, QString(),
                                              QStringLiteral("2018-01-01"), QString()},
                             WatchOrderSection::Main, 0, false, anime.id};
  main.season = 1;
  main.statusState = QStringLiteral("watched");
  main.statusText = QStringLiteral("Watched");
  WatchOrderStoredEntry side{AniListAnimeNode{902, 0, QStringLiteral("Inline Side Story"),
                                              QString(), QString(), QStringLiteral("OVA"), 1,
                                              QString(), QStringLiteral("2019-01-01"),
                                              QString()},
                             WatchOrderSection::SideStory, 901, false, QString()};
  side.statusState = QStringLiteral("missing");
  side.statusText = QStringLiteral("Not added");
  WatchOrderStoredEntry reading{AniListAnimeNode{903, 0, QStringLiteral("Inline Manga"),
                                                 QString(), QString(), QStringLiteral("MANGA"),
                                                 0, QString(), QStringLiteral("2017-01-01"),
                                                 QString()},
                                WatchOrderSection::Reading, 0, false, manga.id};
  reading.statusState = QStringLiteral("not_started");
  reading.statusText = QStringLiteral("Not started");
  WatchOrderRecord record;
  record.watchlistId = anime.id;
  record.title = anime.title;
  record.entries = {main, side, reading};
  seedOrderRecord(record);
  // The daemon lists the owner's side first: reading, then the anime rows.
  WatchOrderRecord mangaRecord = record;
  mangaRecord.watchlistId = manga.id;
  mangaRecord.title = manga.title;
  mangaRecord.entries = {reading, main, side};
  seedOrderRecord(mangaRecord);

  h.loadAndShowAndSelect({anime, manga}, anime.id);

  constexpr int kTitleColumn = 0;
  constexpr int kTypeColumn = 1;
  constexpr int kEpisodesColumn = 2;
  constexpr int kStatusColumn = 4;
  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QVERIFY(table->isVisible());
  QCOMPARE(table->columnCount(), 6);
  QCOMPARE(table->horizontalHeaderItem(kTypeColumn)->text(), QStringLiteral("Type"));
  QCOMPARE(table->horizontalHeaderItem(5)->text(), QStringLiteral("Actions"));

  QCOMPARE(table->rowCount(), 3);
  QCOMPARE(table->item(0, kTitleColumn)->text(), QStringLiteral("Inline Anime"));
  QCOMPARE(table->item(2, kTitleColumn)->text(), QStringLiteral("Inline Manga"));
  QCOMPARE(table->item(0, kEpisodesColumn)->text(), QStringLiteral("12"));
  QCOMPARE(watchOrderStatusText(table, 0, kStatusColumn), QStringLiteral("Watched"));
  QCOMPARE(watchOrderStatusText(table, 1, kStatusColumn), QStringLiteral("Not added"));
  QVERIFY(!table->item(1, kStatusColumn)->data(WatchOrderTable::kStatusActionsRole)
               .toStringList()
               .isEmpty());
  QVERIFY(h.widget.findChild<QPushButton *>(QStringLiteral("watchOrderInlineAdd_902")));
  QVERIFY(!h.widget.findChild<QPushButton *>(QStringLiteral("watchOrderInlineAdd_901")));
  QCOMPARE(watchOrderStatusText(table, 2, kStatusColumn), QStringLiteral("Not started"));

  h.selectId(manga.id);
  QCOMPARE(table->rowCount(), 3);
  QCOMPARE(table->item(0, kTitleColumn)->text(), QStringLiteral("Inline Manga"));
}

void WatchOrderTest::inlineWatchOrderAiringSeason_data() {
  QTest::addColumn<bool>("seedDaemonStringIds");
  QTest::newRow("seeded-record") << false;
  QTest::newRow("daemon-json-string-ids") << true;
}

void WatchOrderTest::inlineWatchOrderAiringSeason() {
  QFETCH(bool, seedDaemonStringIds);

  resetWatchOrders();
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == "GET" && request.path.startsWith(QStringLiteral("/api/anime/airing"))) {
      return jsonResponse(R"json({
        "id": 213805,
        "title": "Example Series A Season 2",
        "status": "RELEASING",
        "episodes": 120,
        "next": {"episode": 100, "airing_at": 1794495360, "time_until_airing": 154093},
        "upcoming": [
          {"episode": 100, "airing_at": 1794495360, "time_until_airing": 154093},
          {"episode": 105, "airing_at": 1797519360, "time_until_airing": 3178093}
        ]
      })json");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h([&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());

  MediaItem show =
      makeShow(QStringLiteral("tt39123061"), QStringLiteral("Example Series A"), 1, 1);
  show.tags = {QStringLiteral("ANIME")};

  WatchOrderRecord record;
  if (seedDaemonStringIds) {
    const QByteArray json = R"json({
      "anilist_id": "186497",
      "items": [
        {"anchor_id":"0","episodes":0,"format":"MANGA","id":"166742","id_mal":"160303",
         "new":false,"section":"reading","start_date":"2018-05-04","status":"FINISHED",
         "title_english":"Example Series A","title_romaji":"Example Series A Original"},
        {"anchor_id":"0","episodes":14,"format":"TV","id":"186497","id_mal":"60852",
         "linked_watchlist_id":"tt39123061","new":false,"section":"main",
         "start_date":"2026-04-02","status":"FINISHED",
         "title_english":"Example Series A","title_romaji":"Example Series A Original"},
        {"anchor_id":"0","episodes":0,"format":"TV","id":"213805","id_mal":"64534",
         "new":false,"section":"main","start_date":"2026-10-01","status":"RELEASING",
         "title_english":"Example Series A Season 2","title_romaji":"Example Series A Original Season 2"}
      ],
      "last_checked_at": "2026-11-10T20:44:24.235Z",
      "title": "Example Series A",
      "watchlist_id": "tt39123061"
    })json";
    record = watchOrderRecordFromApi(OpenAPI::OAIWatchOrderRecord(QString::fromUtf8(json)));
  } else {
    record.watchlistId = show.id;
    record.anilistId = 186497;
    record.title = show.title;
    record.entries = {
        makeOrderEntry(186497, QStringLiteral("Example Series A"), QStringLiteral("TV"),
                       QStringLiteral("2026-04-02"), WatchOrderSection::Main, 0, show.id, false,
                       QStringLiteral("FINISHED"), 0),
        makeOrderEntry(213805, QStringLiteral("Example Series A Season 2"),
                       QStringLiteral("TV"), QStringLiteral("2026-10-01"), WatchOrderSection::Main,
                       0, QString(), false, QStringLiteral("RELEASING"), 0)};
  }
  // The daemon lists the anime side first and computes the row states.
  QList<WatchOrderStoredEntry> ordered;
  for (const WatchOrderStoredEntry &entry : record.entries) {
    if (entry.node.id != 166742) {
      ordered.append(entry);
    }
  }
  for (const WatchOrderStoredEntry &entry : record.entries) {
    if (entry.node.id == 166742) {
      ordered.append(entry);
    }
  }
  record.entries = ordered;
  for (WatchOrderStoredEntry &entry : record.entries) {
    if (entry.node.id == 186497) {
      entry.season = 1;
      entry.statusState = QStringLiteral("watched");
      entry.statusText = QStringLiteral("Watched");
    } else {
      entry.statusState = QStringLiteral("not_started");
      entry.statusText = QStringLiteral("Not started");
      if (entry.node.id == 213805) {
        entry.season = 2;
        entry.seasonStarted = true;
        entry.linkedWatchlistId = show.id;
      }
    }
  }
  seedOrderRecord(record);

  h.loadAndShowAndSelect({show}, show.id);

  constexpr int kTitleColumn = 0;
  constexpr int kEpisodesColumn = 2;
  constexpr int kStatusColumn = 4;
  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(table->rowCount(), seedDaemonStringIds ? 3 : 2);

  int seasonTwoRow = -1;
  for (int row = 0; row < table->rowCount(); ++row) {
    if (table->item(row, kTitleColumn)->data(WatchOrderTable::kEntryIdRole).toULongLong() ==
        213805) {
      seasonTwoRow = row;
    }
  }
  QVERIFY(seasonTwoRow >= 0);
  QCOMPARE(watchOrderStatusText(table, 0, kStatusColumn), QStringLiteral("Watched"));

  QVERIFY(h.widget.findChild<QPushButton *>(QStringLiteral("watchOrderInlineView_213805")));
  QVERIFY(!h.widget.findChild<QPushButton *>(QStringLiteral("watchOrderInlineAdd_213805")));
  QTRY_COMPARE_WITH_TIMEOUT(watchOrderStatusText(table, seasonTwoRow, kStatusColumn),
                            QStringLiteral("Airing"), 5000);
  QCOMPARE(table->item(seasonTwoRow, kStatusColumn)->foreground().color(),
           CommonUi::themeColor(CommonUi::ColorRole::WarningText));
  const QString episodesText = QStringLiteral("99 / 120");
  QTRY_COMPARE_WITH_TIMEOUT(table->item(seasonTwoRow, kEpisodesColumn)->text(), episodesText, 5000);
  const int episodesTextWidth = QFontMetrics(table->font()).horizontalAdvance(episodesText);
  QTRY_VERIFY(table->visualItemRect(table->item(seasonTwoRow, kEpisodesColumn)).width() >=
              episodesTextWidth);

  auto *label = h.control<QLabel>("watchlistSeasons");
  QTRY_VERIFY_WITH_TIMEOUT(label->text().contains(QStringLiteral("Next ep 100")), 5000);
  // The scheduled episode paints in the warning ink through the text-style
  // contract, not through a label stylesheet.
  QCOMPARE(label->property(CommonUi::StyleProperties::TextRole).toInt(),
           static_cast<int>(CommonUi::ColorRole::WarningText));
}

void WatchOrderTest::inlineWatchOrderStatusColoursDistinguishWatchingFromWatched() {
  QFile::remove(Config::defaultDataDir() + QStringLiteral("/watch_orders.json"));
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem anime = makeShow("tt_status_anime", "Status Anime", 1, 3);
  anime.tags = {"ANIME"};
  MediaItem movie = makeMovie("tt_status_movie", "Status Movie");
  movie.lastWatchedAt = QDateTime::currentDateTimeUtc();
  movie.lastWatchedPath = "/media/Status Movie.mkv";
  MediaItem manga = makeMediaItem("al:manga:985", QStringLiteral("manga"), "Status Manga");
  manga.progress = 5;
  manga.totalUnits = 12;
  MediaItem novel = makeMediaItem("al:novel:986", QStringLiteral("novel"), "Status Novel");
  novel.completedAt = QDateTime::currentDateTimeUtc();

  const auto node = [](quint64 id, const QString &title, const QString &format,
                       const QString &date) {
    return AniListAnimeNode{id,     0,  title,     QString(), QString(),
                            format, 12, QString(), date,      QString()};
  };

  const auto entry = [&](quint64 id, const QString &title, const QString &format,
                         const QString &date, WatchOrderSection section,
                         const QString &linkedId, const QString &state, const QString &text) {
    WatchOrderStoredEntry value{node(id, title, format, date), section, 0, false, linkedId};
    value.statusState = state;
    value.statusText = text;
    return value;
  };
  WatchOrderRecord record;
  record.watchlistId = anime.id;
  record.title = anime.title;
  record.entries = {
      entry(981, "Status Anime", "TV", "2018-01-01", WatchOrderSection::Main, anime.id,
            QStringLiteral("watched"), QStringLiteral("Watched")),
      entry(982, "Status Movie", "MOVIE", "2020-01-01", WatchOrderSection::Main, movie.id,
            QStringLiteral("in_progress"), QStringLiteral("Watching")),
      entry(983, "Status OVA", "OVA", "2021-01-01", WatchOrderSection::SideStory, QString(),
            QStringLiteral("missing"), QStringLiteral("Not added")),
      entry(985, "Status Manga", "MANGA", "2019-01-01", WatchOrderSection::Reading, manga.id,
            QStringLiteral("in_progress"), QStringLiteral("Watching 5 / 12")),
      entry(986, "Status Novel", "NOVEL", "2017-01-01", WatchOrderSection::Reading, novel.id,
            QStringLiteral("watched"), QStringLiteral("Watched"))};
  seedOrderRecord(record);

  h.loadAndShowAndSelect({anime, movie, manga, novel}, anime.id);

  constexpr int kTitleColumn = 0;
  constexpr int kStatusColumn = 4;
  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(table->rowCount(), 5);

  const auto statusAt = [table](int row) {
    return qMakePair(watchOrderStatusText(table, row, kStatusColumn),
                     table->item(row, kStatusColumn)->foreground().color());
  };
  const auto rowOfNode = [table](quint64 id) {
    for (int row = 0; row < table->rowCount(); ++row) {
      if (table->item(row, kTitleColumn)->data(WatchOrderTable::kEntryIdRole).toULongLong() == id) {
        return row;
      }
    }
    return -1;
  };

  QCOMPARE(statusAt(rowOfNode(981)).first, QStringLiteral("Watched"));
  QCOMPARE(statusAt(rowOfNode(981)).second, CommonUi::themeColor(CommonUi::ColorRole::SuccessText));
  QCOMPARE(statusAt(rowOfNode(982)).first, QStringLiteral("Watching"));
  QCOMPARE(statusAt(rowOfNode(985)).first, QStringLiteral("Watching 5 / 12"));
  QCOMPARE(statusAt(rowOfNode(985)).second, CommonUi::themeColor(CommonUi::ColorRole::WarningText));
  QCOMPARE(statusAt(rowOfNode(986)).first, QStringLiteral("Watched"));
  QCOMPARE(statusAt(rowOfNode(986)).second, CommonUi::themeColor(CommonUi::ColorRole::SuccessText));
  QCOMPARE(statusAt(rowOfNode(983)).first, QStringLiteral("Not added"));
  QCOMPARE(statusAt(rowOfNode(983)).second, CommonUi::themeColor(CommonUi::ColorRole::DimText));
}

void WatchOrderTest::inlineWatchOrderFetchesTheSelectedAnimesOrder() {
  QFile::remove(Config::defaultDataDir() + QStringLiteral("/watch_orders.json"));

  const auto node = [](quint64 id, const QString &title, const QString &format, int year) {
    AniListAnimeNode result;
    result.id = id;
    result.idMal = id + 1000;
    result.siteUrl = QStringLiteral("https://anilist.co/anime/%1").arg(id);
    result.titleRomaji = title;
    result.titleEnglish = title;
    result.format = format;
    result.episodes = format == QStringLiteral("MOVIE") ? 1 : 12;
    result.status = QStringLiteral("FINISHED");
    result.startDate = QStringLiteral("%1-01-01").arg(year);
    result.coverImage = QStringLiteral("cover");
    return result;
  };

  WatchOrderRecord record;
  record.anilistId = 402;
  record.title = QStringLiteral("Fetched Order Season 2");
  record.entries = {WatchOrderStoredEntry{node(401, "Fetched Order", "TV", 2018),
                                          WatchOrderSection::Main, 0, false, QString()},
                    WatchOrderStoredEntry{node(402, "Fetched Order Season 2", "TV", 2020),
                                          WatchOrderSection::Main, 0, false, QString()},
                    WatchOrderStoredEntry{node(403, "Fetched Order OVA", "OVA", 2021),
                                          WatchOrderSection::SideStory, 402, false, QString()}};

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [record](const MockHttpServer::Request &request) {
    if (request.method == QStringLiteral("GET") &&
        request.path.startsWith(QStringLiteral("/api/anime/watch-order"))) {
      return CommonQtTest::jsonResponse(watchOrderRecordJson(record));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h([&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());

  MediaItem show =
      makeShow(QStringLiteral("tt_fetched_order"), QStringLiteral("Fetched Order Season 2"), 1, 2);
  show.tags = {QStringLiteral("ANIME")};
  MediaItem other =
      makeShow(QStringLiteral("tt_fetched_other"), QStringLiteral("Other Show"), 0, 1);
  h.loadAndShowAndSelect({other, show}, show.id);
  h.clickButton("watchlistRefreshData");

  QTRY_COMPARE_WITH_TIMEOUT(h.client->cachedWatchOrder(show.id).entries.size(), 3, 5000);
  // Count only the per-title lookup: the plain prefix also matches the bulk
  // `/api/anime/watch-orders` snapshot the refresh button asks for.
  const auto watchOrderRequests =
      std::count_if(server.receivedRequests.cbegin(), server.receivedRequests.cend(),
                    [](const MockHttpServer::Request &request) {
                      return request.path.startsWith(QStringLiteral("/api/anime/watch-order?"));
                    });
  QCOMPARE(watchOrderRequests, 1);

  h.selectId(other.id);
  h.selectId(show.id);
  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(table->rowCount(), 3);
  QCOMPARE(table->item(0, 0)->text(), QStringLiteral("Fetched Order"));
  QCOMPARE(table->item(1, 0)->text(), QStringLiteral("Fetched Order Season 2"));
  QCOMPARE(table->item(2, 0)->text(), QStringLiteral("Fetched Order OVA"));
  QVERIFY(h.widget.findChild<QPushButton *>(QStringLiteral("watchOrderInlineAdd_403")));
}

void WatchOrderTest::inlineWatchOrderFetchesOnCardOpen() {
  resetWatchOrders();

  WatchOrderStoredEntry entry = makeOrderEntry(601, QStringLiteral("Open Fetch"),
                                               QStringLiteral("TV"), QStringLiteral("2020-01-01"),
                                               WatchOrderSection::Main, 0,
                                               QStringLiteral("tt_open_fetch"));
  entry.season = 1;
  entry.statusState = QStringLiteral("watched");
  entry.statusText = QStringLiteral("Watched");
  WatchOrderRecord record;
  record.watchlistId = QStringLiteral("tt_open_fetch");
  record.anilistId = 601;
  record.title = QStringLiteral("Open Fetch");
  record.entries = {entry};

  int requests = 0;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [&record, &requests](const MockHttpServer::Request &request) {
    if (request.method == QStringLiteral("GET") &&
        request.path.startsWith(QStringLiteral("/api/anime/watch-order"))) {
      ++requests;
      return jsonResponse(watchOrderRecordJson(record));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h([&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());
  MediaItem show = makeShow(QStringLiteral("tt_open_fetch"), QStringLiteral("Open Fetch"), 1, 1);
  show.tags = {QStringLiteral("ANIME")};
  h.loadAndShowAndSelect({show}, show.id);

  QTRY_COMPARE_WITH_TIMEOUT(h.client->cachedWatchOrder(show.id).entries.size(), 1, 5000);
  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QTRY_COMPARE(table->rowCount(), 1);
  QCOMPARE(table->item(0, 0)->text(), QStringLiteral("Open Fetch"));
  QCOMPARE(requests, 1);
}

void WatchOrderTest::inlineWatchOrderViewButtonSelectsTitle_data() {
  QTest::addColumn<bool>("useStartupView");
  QTest::newRow("visible-list") << false;
  QTest::newRow("filtered-out-in-recent-view") << true;
}

void WatchOrderTest::inlineWatchOrderViewButtonSelectsTitle() {
  QFETCH(bool, useStartupView);

  resetWatchOrders();
  WidgetHarness h({}, nullptr, useStartupView);
  QVERIFY(h.ready());

  MediaItem anime = makeShow("tt_view_anime", "View Anime", 1, 1);
  anime.tags = {"ANIME"};
  if (useStartupView) {
    anime.lastWatchedAt = QDateTime::currentDateTimeUtc();
  }
  MediaItem movie = makeMovie("tt_view_movie", "View Movie");

  saveOrderRecord(
      anime.id, 0, anime.title,
      {makeOrderEntry(991, "View Anime", "TV", "2018-01-01", WatchOrderSection::Main, 0, anime.id),
       makeOrderEntry(992, "View Movie", "MOVIE", "2020-01-01", WatchOrderSection::Main, 0,
                      movie.id)});

  h.loadAndShowAndSelect({anime, movie}, anime.id);
  QCOMPARE(h.list->model()->rowCount(), useStartupView ? 1 : 2);
  QCOMPARE(currentId(*h.list), anime.id);

  QVERIFY(!h.widget.findChild<QPushButton *>(QStringLiteral("watchOrderInlineAdd_992")));
  auto *viewButton = h.control<QPushButton>("watchOrderInlineView_992");
  viewButton->click();

  QCOMPARE(currentId(*h.list), movie.id);
  QCOMPARE(h.widget.currentlyOpenedImdbId(), movie.id);
}

void WatchOrderTest::inlineWatchOrderPlayButtonStreamsAssignedSeason() {
  resetWatchOrders();
  const QString previousStyle = QApplication::style()->objectName();
  const auto restoreStyle = qScopeGuard([previousStyle] { QApplication::setStyle(previousStyle); });
  CommonUi::installProxyStyle(qApp);
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem anime = makeShow("tt_play_assign", "Play Assign", 1, 2);
  anime.tags = {"ANIME"};
  WatchOrderStoredEntry first = makeOrderEntry(8201, "Play Assign", "TV", "2020-01-01",
                                               WatchOrderSection::Main, 0, anime.id, false,
                                               QStringLiteral("FINISHED"));
  first.season = 1;
  first.statusState = QStringLiteral("watched");
  first.statusText = QStringLiteral("Watched");
  WatchOrderStoredEntry second = makeOrderEntry(8202, "Play Assign S2", "TV", "2021-01-01",
                                                WatchOrderSection::Main, 0, QString(), false,
                                                QStringLiteral("FINISHED"));
  second.season = 2;
  second.statusState = QStringLiteral("not_started");
  second.statusText = QStringLiteral("Not started");
  WatchOrderRecord order;
  order.watchlistId = anime.id;
  order.anilistId = 8201;
  order.title = anime.title;
  order.entries = {first, second};
  seedOrderRecord(order);

  StreamAssignment assignment;
  assignment.itemID = anime.id;
  assignment.targetKey = streamAssignmentSeasonKey(1);
  assignment.label = QStringLiteral("Season 1");
  assignment.source = QStringLiteral("magnet:?xt=urn:btih:abc");
  assignment.hash = QStringLiteral("abc");
  assignment.title = QStringLiteral("Play Assign pack");
  assignment.folder = QStringLiteral("Show/Season 1");
  QVERIFY(assignment.isValid());
  StreamAssignmentStore().save(assignment);

  // Leave enough width for the details pane to shrink when the splitter moves;
  // at 1300 px the pane's minimum width clamps setSizes() on current Qt.
  h.widget.resize(1600, 750);
  h.loadAndShowAndSelect({anime}, anime.id);
  auto *inlineWidget = h.widget.findChild<InlineWatchOrderWidget *>();
  QVERIFY(inlineWidget);
  QSignalSpy spy(inlineWidget, &InlineWatchOrderWidget::playStreamAssignmentRequested);

  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(table->rowCount(), 2);
  auto *play = table->findChild<QPushButton *>(QStringLiteral("watchOrderInlinePlay_8201"));
  QVERIFY(play);
  QVERIFY(play->text().isEmpty());
  QVERIFY(!play->icon().isNull());
  QVERIFY(!table->findChild<QPushButton *>(QStringLiteral("watchOrderInlinePlay_8202")));

  constexpr int kActionsColumn = 5;
  QTRY_COMPARE(table->horizontalScrollBar()->maximum(), 0);
  for (const auto *button : {play,
                             table->findChild<QPushButton *>(QStringLiteral("watchOrderInlineView_8201")),
                             table->findChild<QPushButton *>(QStringLiteral("watchOrderInlineAdd_8202"))}) {
    QVERIFY(button);
    const auto *cell = button->parentWidget();
    QVERIFY2(cell->rect().contains(button->geometry()), qPrintable(button->objectName()));
    QVERIFY(table->viewport()->rect().contains(
        QRect(button->mapTo(table->viewport(), QPoint()), button->size())));
    QVERIFY(button->width() >= button->sizeHint().width());
  }

  auto *masterDetail = h.widget.findChild<CommonUi::MasterDetailView *>();
  QVERIFY(masterDetail);
  auto *splitter = masterDetail->splitter();
  const int actionWidth = table->columnWidth(kActionsColumn);
  const int initialWidth = table->viewport()->width();
  auto sizes = splitter->sizes();
  QCOMPARE(sizes.size(), 2);
  const int detailMinimum = splitter->widget(1)->minimumSizeHint().width();
  if (sizes[1] - detailMinimum < 80) {
    QSKIP("offscreen screen leaves less than 80 px of splitter resize room");
  }
  sizes[0] += 80;
  sizes[1] -= 80;
  splitter->setSizes(sizes);
  QTRY_VERIFY(table->viewport()->width() != initialWidth);
  QCOMPARE(table->columnWidth(kActionsColumn), actionWidth);

  play->click();
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.takeFirst().at(0).toString(), streamAssignmentSeasonKey(1));
  QFile::remove(StreamAssignmentStore::defaultFilePath());
}

void WatchOrderTest::watchOrderSideStoryDoesNotFalselyLinkToBaseShow() {
  QFile::remove(Config::defaultDataDir() + QStringLiteral("/watch_orders.json"));
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem show = makeShow("tt7000002", "Example Series C", 0, 1);
  show.tags = {"ANIME"};
  show.lastWatchedAt = QDateTime::currentDateTimeUtc();
  show.lastWatchedPath = QStringLiteral("/media/Example Series C/Season 00/S00E04.mkv");

  const auto node = [](quint64 id, const QString &title, const QString &format, const QString &date,
                       WatchOrderSection section, quint64 anchor = 0) {
    return WatchOrderStoredEntry{AniListAnimeNode{id, 0, title, QString(), QString(), format, 12,
                                                  QString(), date, QString()},
                                 section, anchor, false, QString()};
  };

  WatchOrderRecord record;
  record.watchlistId = show.id;
  record.title = show.title;
  record.anilistId = 900001;
  WatchOrderStoredEntry mainEntry =
      node(900001, "Example Series C", "TV", "2025-06-28", WatchOrderSection::Main);
  mainEntry.linkedWatchlistId = show.id;
  mainEntry.statusState = QStringLiteral("in_progress");
  mainEntry.statusText = QStringLiteral("Watching");
  WatchOrderStoredEntry sideEntry = node(900002, "Example Series C: Chibi Theatre", "TV",
                                         "2025-06-28", WatchOrderSection::SideStory, 900001);
  sideEntry.statusState = QStringLiteral("missing");
  sideEntry.statusText = QStringLiteral("Not added");

  record.entries = {mainEntry, sideEntry};
  seedOrderRecord(record);

  h.loadAndShowAndSelect({show}, show.id);

  QVERIFY(h.widget.findChild<QPushButton *>(QStringLiteral("watchOrderInlineAdd_900002")));
  QVERIFY(!h.widget.findChild<QPushButton *>(QStringLiteral("watchOrderInlineView_900002")));

  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QVERIFY(table);
  QCOMPARE(table->rowCount(), 2);
  QCOMPARE(watchOrderStatusText(table, 1, 4), QStringLiteral("Not added"));
}

void WatchOrderTest::inlineWatchOrderAddButtonOpensPrefilledAddDialog() {
  QFile::remove(Config::defaultDataDir() + QStringLiteral("/watch_orders.json"));
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem anime = makeShow("tt_add_anime", "Add Anime", 1, 1);
  anime.tags = {"ANIME"};

  const auto node = [](quint64 id, const QString &title, const QString &format,
                       const QString &date) {
    return AniListAnimeNode{id,     0,  title,     QString(), QString(),
                            format, 12, QString(), date,      QString()};
  };

  WatchOrderRecord record;
  record.watchlistId = anime.id;
  record.title = anime.title;
  record.entries = {WatchOrderStoredEntry{node(961, "Add Anime", "TV", "2018-01-01"),
                                          WatchOrderSection::Main, 0, false, anime.id},
                    WatchOrderStoredEntry{node(962, "Add Anime Movie", "MOVIE", "2020-01-01"),
                                          WatchOrderSection::Main, 0, false, QString()},
                    WatchOrderStoredEntry{node(963, "Add Anime Manga", "MANGA", "2019-01-01"),
                                          WatchOrderSection::Reading, 0, false, QString()}};
  seedOrderRecord(record);

  h.loadAndShowAndSelect({anime}, anime.id);

  const auto clickAndCapture = [](QPushButton *button, const char *prefilledInput,
                                  const char *otherInput) {
    QString queried;
    QString otherQuery;
    bool dialogShown = false;
    QTimer::singleShot(0, [&]() {
      auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
      if (!dialog) {
        return;
      }
      dialogShown = true;
      if (auto *input = dialog->findChild<QLineEdit *>(QString::fromUtf8(prefilledInput))) {
        queried = input->text();
      }
      if (auto *input = dialog->findChild<QLineEdit *>(QString::fromUtf8(otherInput))) {
        otherQuery = input->text();
      }
      dialog->reject();
    });
    button->click();
    return qMakePair(dialogShown, qMakePair(queried, otherQuery));
  };

  auto *movieAdd = h.control<QPushButton>("watchOrderInlineAdd_962");
  const auto movie = clickAndCapture(movieAdd, "addMediaSearchVideo", "addMediaSearchManga");
  QVERIFY(movie.first);
  QCOMPARE(movie.second.first, QStringLiteral("Add Anime Movie"));
  QCOMPARE(movie.second.second, QString());

  auto *mangaAdd = h.control<QPushButton>("watchOrderInlineAdd_963");
  const auto manga = clickAndCapture(mangaAdd, "addMediaSearchManga", "addMediaSearchVideo");
  QVERIFY(manga.first);
  QCOMPARE(manga.second.first, QStringLiteral("Add Anime Manga"));
  QCOMPARE(manga.second.second, QString());
}

void WatchOrderTest::inlineWatchOrderCellsCopyWithCtrlC() {
  QFile::remove(Config::defaultDataDir() + QStringLiteral("/watch_orders.json"));
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem anime = makeShow("tt_copy_anime", "Copy Anime", 1, 2);
  anime.tags = {"ANIME"};

  WatchOrderRecord record;
  record.watchlistId = anime.id;
  record.title = anime.title;
  record.entries = {
      WatchOrderStoredEntry{AniListAnimeNode{911, 0, QStringLiteral("Copy Anime"), QString(),
                                             QString(), QStringLiteral("TV"), 12, QString(),
                                             QStringLiteral("2018-01-01"), QString()},
                            WatchOrderSection::Main, 0, false, anime.id}};
  seedOrderRecord(record);

  h.loadAndShowAndSelect({anime}, anime.id);

  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(table->rowCount(), 1);
  table->setCurrentCell(0, 0);
  table->setFocus();
  QApplication::processEvents();

  QTest::keyClick(table, Qt::Key_C, Qt::ControlModifier);
  QCOMPARE(QGuiApplication::clipboard()->text(), QStringLiteral("Copy Anime"));
}

void WatchOrderTest::inlineWatchOrderFormatColumnOpensCorrectComboBox() {
  QFile::remove(Config::defaultDataDir() + QStringLiteral("/watch_orders.json"));
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem anime = makeShow("tt_format_combo", "Format Combo Anime", 0, 1);
  anime.tags = {"ANIME"};

  const auto node = [](quint64 id, const QString &title, const QString &format,
                       const QString &date) {
    return AniListAnimeNode{id,     0,  title,     QString(), QString(),
                            format, 12, QString(), date,      QString()};
  };

  WatchOrderRecord record;
  record.watchlistId = anime.id;
  record.anilistId = 99999;
  record.title = anime.title;
  record.entries = {WatchOrderStoredEntry{node(99999, "Format Combo Anime", "TV", "2020-01-01"),
                                          WatchOrderSection::Main, 0, false, anime.id}};
  seedOrderRecord(record);

  h.loadAndShowAndSelect({anime}, anime.id);

  constexpr int kFormatColumn = 1;
  constexpr int kStatusColumn = 4;
  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(table->rowCount(), 1);

  QAbstractItemDelegate *formatDelegate = table->itemDelegateForColumn(kFormatColumn);
  QVERIFY(formatDelegate);

  QModelIndex formatIndex = table->model()->index(0, kFormatColumn);
  QRect cellRect = table->visualRect(formatIndex);
  QVERIFY(cellRect.isValid());
  QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, cellRect.center());

  QTRY_VERIFY_WITH_TIMEOUT(QApplication::focusWidget() != nullptr, 1000);

  QComboBox *editorCombo = qobject_cast<QComboBox *>(QApplication::focusWidget());
  QVERIFY2(editorCombo, "Expected Format column editor combobox to have focus after click");

  QStringList formatOptions;
  for (int i = 0; i < editorCombo->count(); ++i) {
    formatOptions << editorCombo->itemText(i);
  }
  for (const QString &opt : {QStringLiteral("TV"), QStringLiteral("MOVIE"), QStringLiteral("MANGA"),
                             QStringLiteral("OVA"), QStringLiteral("ONA")}) {
    QVERIFY(formatOptions.contains(opt));
  }
  for (const QString &disallowed : {QStringLiteral("Watched"), QStringLiteral("Not watched"), QStringLiteral("Ignored")}) {
    QVERIFY(!formatOptions.contains(disallowed));
  }

  editorCombo->hidePopup();
  QTRY_VERIFY_WITH_TIMEOUT(QApplication::activePopupWidget() == nullptr, 1000);
  QCoreApplication::processEvents();

  // The Status cell is the same dropdown-editor cell as Type, not a per-row
  // combo widget: a click opens the editor, which keeps the row's status as
  // its placeholder and lists the actions that status allows.
  QVERIFY(!table->cellWidget(0, kStatusColumn));
  const QRect statusRect = table->visualRect(table->model()->index(0, kStatusColumn));
  QVERIFY(statusRect.isValid());
  const QString originalStatus = watchOrderStatusText(table, 0, kStatusColumn);
  QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, statusRect.center());
  QTRY_VERIFY_WITH_TIMEOUT(qobject_cast<QComboBox *>(QApplication::focusWidget()) != nullptr, 1000);

  auto *statusCombo = qobject_cast<QComboBox *>(QApplication::focusWidget());
  QVERIFY(statusCombo);
  QCOMPARE(statusCombo->placeholderText(), originalStatus);
  QStringList statusOptions;
  for (int i = 0; i < statusCombo->count(); ++i) {
    statusOptions << statusCombo->itemText(i);
  }
  for (const QString &opt : {QStringLiteral("Watched"), QStringLiteral("Not watched"), QStringLiteral("Ignored")}) {
    QVERIFY(statusOptions.contains(opt));
  }
  statusCombo->hidePopup();
  QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier,
                    table->visualRect(table->model()->index(0, 0)).center());
  QTRY_VERIFY_WITH_TIMEOUT(QApplication::focusWidget() != statusCombo, 1000);
  QCOMPARE(watchOrderStatusText(table, 0, kStatusColumn), originalStatus);
}

void WatchOrderTest::inlineWatchOrderFormatColumnPersistsComboChoice() {
  resetWatchOrders();

  WatchOrderStoredEntry entry = makeOrderEntry(971, QStringLiteral("Format Persist"),
                                               QStringLiteral("TV"), QStringLiteral("2018-01-01"),
                                               WatchOrderSection::Main, 0,
                                               QStringLiteral("tt_format_persist"));
  WatchOrderRecord record;
  record.watchlistId = QStringLiteral("tt_format_persist");
  record.anilistId = 971;
  record.title = QStringLiteral("Format Persist");
  record.entries = {entry};

  QString patchedField;
  QString patchedValue;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [&record, &patchedField,
                            &patchedValue](const MockHttpServer::Request &request) {
    if (request.method == QStringLiteral("PATCH") &&
        request.path == QStringLiteral("/api/anime/watch-order/mutation")) {
      const QJsonObject body = QJsonDocument::fromJson(request.body).object();
      if (body.value(QStringLiteral("field")).toString() == QStringLiteral("format")) {
        patchedField = body.value(QStringLiteral("field")).toString();
        patchedValue = body.value(QStringLiteral("value")).toString();
        record.entries[0].node.format = patchedValue;
      }
      return jsonResponse(watchOrderRecordJson(record));
    }
    if (request.method == QStringLiteral("GET") &&
        request.path.startsWith(QStringLiteral("/api/anime/watch-order"))) {
      return jsonResponse(watchOrderRecordJson(record));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h([&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());
  MediaItem anime =
      makeShow(QStringLiteral("tt_format_persist"), QStringLiteral("Format Persist"), 1, 1);
  anime.tags = {QStringLiteral("ANIME")};
  h.loadAndShowAndSelect({anime}, anime.id);

  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QTRY_COMPARE_WITH_TIMEOUT(table->rowCount(), 1, 5000);
  constexpr int kFormatColumn = 1;
  QCOMPARE(table->item(0, kFormatColumn)->text(), QStringLiteral("TV"));

  const auto clickThroughWindow = [](QWidget *widget, const QPoint &position) {
    QWindow *window = widget->window()->windowHandle();
    if (!window) {
      return false;
    }
    const QPoint globalPosition = widget->mapToGlobal(position);
    QTest::mouseClick(window, Qt::LeftButton, Qt::NoModifier,
                      window->mapFromGlobal(globalPosition));
    return true;
  };

  // Clicking the Type cell opens the delegate editor and its popup, exactly
  // as the cellClicked handler does for a user.
  const QRect cellRect = table->visualRect(table->model()->index(0, kFormatColumn));
  QVERIFY(cellRect.isValid());
  QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, cellRect.center());

  QComboBox *combo = nullptr;
  auto visibleCombo = [table]() -> QComboBox * {
    for (QComboBox *candidate : table->viewport()->findChildren<QComboBox *>()) {
      if (candidate->isVisible() && candidate->view() && candidate->view()->isVisible()) {
        return candidate;
      }
    }
    return nullptr;
  };
  QTRY_VERIFY_WITH_TIMEOUT(visibleCombo() != nullptr, 2000);
  combo = visibleCombo();
  QVERIFY(combo);

  const int option = combo->findText(QStringLiteral("MOVIE"));
  QVERIFY(option >= 0);
  const QRect optionRect = combo->view()->visualRect(combo->view()->model()->index(option, 0));
  QVERIFY(optionRect.isValid());

  // Send the option click through the popup's top-level window. A direct
  // viewport click skips the application filter's QWindow event path.
  QVERIFY(clickThroughWindow(combo->view()->viewport(), optionRect.center()));

  QTRY_COMPARE_WITH_TIMEOUT(patchedField, QStringLiteral("format"), 5000);
  QCOMPARE(patchedValue, QStringLiteral("MOVIE"));
  QTRY_COMPARE_WITH_TIMEOUT(table->item(0, kFormatColumn)->text(), QStringLiteral("MOVIE"), 5000);
}

void WatchOrderTest::watchOrderTracksOppositeSideOnceFinished() {
  QFile::remove(Config::defaultDataDir() + QStringLiteral("/watch_orders.json"));
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == "GET" && request.path == QStringLiteral("/api/anime/watch-orders")) {
      // The daemon reads the same tracking list from config.json.
      const bool tracked =
          Config::load().watchOrderTrackManga.contains(QStringLiteral("tt_track_side_anime"));
      return jsonResponse(
          QStringLiteral(R"json([{"anilist_id": 920, "watchlist_id": "tt_track_side_anime",
            "title": "Tracked Side Anime", "main_watchlist_id": "tt_track_side_anime",
            "items": [
              {"id": 921, "title_english": "Tracked Side Anime", "format": "TV",
               "section": "main", "start_date": "2018-01-01",
               "linked_watchlist_id": "tt_track_side_anime", "status_state": "watched",
               "status_text": "Watched", "season": 1, "display_order": 0},
              {"id": 922, "title_english": "Tracked Side Manga", "format": "MANGA",
               "section": "reading", "start_date": "2017-01-01", "status_state": "missing",
               "status_text": "Not added", "display_order": 1, "is_new_badge": %1}
            ]}])json")
              .arg(tracked ? QStringLiteral("true") : QStringLiteral("false"))
              .toUtf8());
    }
    return httpResponse(404, "Not Found", QByteArray());
  };
  WidgetHarness h([&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());
  h.clickButton("watchlistCategoryPill0");

  MediaItem anime = makeShow("tt_track_side_anime", "Tracked Side Anime", 1, 1);
  anime.tags = {"ANIME"};
  MediaItem manga = makeMediaItem("al:manga:913", QStringLiteral("manga"), "Unrelated Manga");

  WatchOrderRecord record;
  record.watchlistId = anime.id;
  record.title = anime.title;
  WatchOrderStoredEntry main{AniListAnimeNode{921, 0, QStringLiteral("Tracked Side Anime"),
                                              QString(), QString(), QStringLiteral("TV"), 12,
                                              QString(), QStringLiteral("2018-01-01"), QString()},
                             WatchOrderSection::Main, 0, false, anime.id};
  main.season = 1;
  main.statusState = QStringLiteral("watched");
  main.statusText = QStringLiteral("Watched");
  WatchOrderStoredEntry side{AniListAnimeNode{922, 0, QStringLiteral("Tracked Side Manga"),
                                              QString(), QString(), QStringLiteral("MANGA"), 0,
                                              QString(), QStringLiteral("2017-01-01"), QString()},
                             WatchOrderSection::Reading, 0, false, QString()};
  side.statusState = QStringLiteral("missing");
  side.statusText = QStringLiteral("Not added");
  record.entries = {main, side};
  seedOrderRecord(record);

  h.loadAndShowAndSelect({anime, manga}, anime.id);

  constexpr int kStatusColumn = 4;
  auto *check = h.control<QCheckBox>("watchlistTrackWatchOrderSide");
  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QVERIFY(check->isVisible());
  QVERIFY(!check->isChecked());
  QCOMPARE(check->text(), QStringLiteral("Track mangas"));

  QCOMPARE(table->rowCount(), 2);
  QCOMPARE(watchOrderStatusText(table, 1, kStatusColumn), QStringLiteral("Not added"));

  check->click();
  QVERIFY(check->isChecked());
  QTRY_COMPARE_WITH_TIMEOUT(watchOrderStatusText(table, 1, kStatusColumn),
                            QStringLiteral("NEW MANGA"), 5000);
  QVERIFY(Config::load().watchOrderTrackManga.contains(anime.id));

  h.selectId(manga.id);
  QVERIFY(check->isVisible());
  QCOMPARE(check->text(), QStringLiteral("Track animes"));
  QVERIFY(!check->isChecked());

  h.selectId(anime.id);
  QCOMPARE(check->text(), QStringLiteral("Track mangas"));
  QVERIFY(check->isChecked());
}

void WatchOrderTest::watchOrderHidesNewBadgeForReleasesBeforeWatchedMark() {
  QFile::remove(Config::defaultDataDir() + QStringLiteral("/watch_orders.json"));
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem anime = makeShow("tt_stale_new", "Stale New Anime", 1, 2);
  anime.tags = {"ANIME"};
  anime.updatedAt = QDateTime::fromString("2026-10-01T00:00:00Z", Qt::ISODate);

  WatchOrderRecord record;
  record.watchlistId = anime.id;
  record.title = anime.title;
  record.anilistId = 931;
  WatchOrderStoredEntry first{AniListAnimeNode{931, 0, QStringLiteral("Stale New Anime"), QString(),
                                               QString(), QStringLiteral("TV"), 12,
                                               QStringLiteral("FINISHED"),
                                               QStringLiteral("2012-01-01"), QString()},
                              WatchOrderSection::Main, 0, false, anime.id};
  first.season = 1;
  first.statusState = QStringLiteral("watched");
  first.statusText = QStringLiteral("Watched");
  WatchOrderStoredEntry second{AniListAnimeNode{932, 0, QStringLiteral("Stale New Anime Season 2"),
                                                QString(), QString(), QStringLiteral("TV"), 12,
                                                QStringLiteral("NOT_YET_RELEASED"),
                                                QStringLiteral("2027-01-01"), QString()},
                               WatchOrderSection::Main, 0, true, QString()};
  second.season = 2;
  second.statusState = QStringLiteral("not_started");
  second.statusText = QStringLiteral("Not started");
  record.entries = {first, second};
  seedOrderRecord(record);

  h.loadAndShowAndSelect({anime}, anime.id);

  constexpr int kStatusColumn = 4;
  auto *table = h.control<QTableWidget>("watchOrderInlineTable");
  QCOMPARE(table->rowCount(), 2);
  QCOMPARE(watchOrderStatusText(table, 0, kStatusColumn), QStringLiteral("Watched"));
  QCOMPARE(watchOrderStatusText(table, 1, kStatusColumn), QStringLiteral("NEW ANIME"));
}

QTEST_MAIN(WatchOrderTest)
#include "watch_order_test.moc"
