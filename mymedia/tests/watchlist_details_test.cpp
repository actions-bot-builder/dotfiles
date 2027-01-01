#include "catalogue/addshowdialog.h"
#include "catalogue/recommendationsdialog.h"
#include "catalogue/cataloguecontroller.h"
#include "catalogue/relatedtitlesdialog.h"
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
#include "watchlist/controller/itemdetailspresenter.h"
#include "watchlist/view/itemdetailswidget.h"
#include "seriesgraph/seriesgraphdialog.h"
#include "api/watchlistclient.h"
#include "watchlist/view/watchlistdelegate.h"
#include "watchlist/model/watchlistmodel.h"
#include "api/watchlistmodels.h"
#include "watchlist/controller/watchlistservices.h"
#include "watchlist/view/watchlistwidget.h"
#include "watchorder/watchordertable.h"
#include <QAction>
#include <QCheckBox>
#include <QContextMenuEvent>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QListWidget>
#include <QMenu>
#include <QMouseEvent>
#include <QSet>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QtTest>
#include <atomic>
#include <common-qt/color_utils.h>
#include <common-qt/file_lock.h>
#include <common-qt/json_store.h>
#include <common-qt/media_header_panel.h>
#include <common-qt/resizable_text_edit.h>
#include <common-qt/standard_list_item_delegate.h>
#include <common-qt/style_contract.h>
#include <common-qt/tag_chip_editor.h>
#include <common-qt/table_widget.h>
#include <common-qt/text_popover.h>
#include <common-qt/theme.h>
#include <common-qt/ui.h>
#include <common-qt/widgets.h>
#include <thread>

/// Details panel, add-show dialog and recommendation cards.
class WatchlistDetailsTest : public QObject, public TestEnvironment {
  Q_OBJECT

private slots:
  void initTestCase() { init(); }
  void addShowDialogPreferredIdSelection_data();
  void addShowDialogPreferredIdSelection();
  void enterKeyAddsSelectedSearchResult();
  void addShowDialogKeepsTheChosenResultMedium();
  void addShowDialogVideoSearchUsesPickerCallback();
  void playlistPanelSavesGenericMediaIdsAndSitsAfterActionColumn();
  void detailsStartupFetchesPlaylistsOnce();
  void detailsPresenterGuardsMissingClientAndDeletedState();
  void posterUsesFixedPortraitCropAcrossItems();
  void movieOverrideShowsImdbScoreInsteadOfTheSeriesGraph();
  void notesRefreshKeepsCaretAndSelectionFlushesToPreviousItem();
  void tagsUpdateOptimisticallyAndUnchangedSyncKeepsEditorHistory();
  void animeShowsBothProviderBadgesForItsSeason();
  void animeKeepsAniListWhenImdbHasNoScore();
  void animeKeepsImdbWhenAniListFails();
  void regularShowShowsOnlyTheImdbBadge();
  void animeWithoutAWatchOrderShowsAnUnknownSeason();
  void providerBadgesOpenTheirRatingSources();
  void anilistBadgePrefersTheWatchOrderSiteUrl();
  void detailsNameTheNextAiringEpisodeOfAnAnime();
  void animeRecommendationsButtonVisibilityAndRouting();
  void relatedButtonVisibilityForVideoTitles();
  void relatedTitlesCacheLoadsOffTheGuiCall();
  void relatedTitlesCacheReloadsAnEvictedSidecar();
  void relatedTitlesCacheRetriesTransientFailures();
  void relatedTitlesCacheMemoizesAnsweredFailures();
  void relatedTitlesCacheRejectsWrongShapedBodies();
  void relatedTitleCardsRouteAddAndOpen();
  void relatedAddButtonUsesSuccessStyleVariant();
  void relatedCardsShowIMDbScoreWithCompactVotes();
  void relatedTitlesDialogKeepsWindowHeightAndContentsCompact();
  void relatedTitlesDialogShowsAndFiltersRelations();
  void relatedTitlesDialogPaintsCachedResultsBeforeRefetching();
  void relatedTitlesDialogPanelFillsTheSpaceBelowTheFilters();
  void recommendationCoverMatchesUrlRegardlessOfCase();
  void recommendationCardsAreSortedWithAddedLast();
  void recommendationCardPinsButtonsToBottomAndShowsRating();
  void recommendationsDialogPaintsSeparateCardSurfaces();
  void recommendationsDialogButtonsKeepTheirStyleVariants();
  void recommendationCardDimsAlreadyAddedPanel();
  void fileLockSerializesWriters();
  void hoverHighlightClearsAfterLeavingTheStatusCell();
  void hoverOverlayLeavesNoColourBehind();
  void detailsUpToDateLabelDropsDuplicateSeasonInfo();
  void detailsUsesDaemonDerivedPriority();
  void addShowDialogRoutesAniListFormatToMatchingTab();
  void goToMainTitleButtonNavigatesToLinkedParent();
  void synopsisHoverTooltipDisplay();
  void movieSynopsisFetchedFromOmdb();
  void detailsPanelActionColumnAndFramePreview();
  void detailsBackgroundContextMenuUsesRowMenu();
  void frameHoverPopoverShowsThePlayedPath();
};

void WatchlistDetailsTest::tagsUpdateOptimisticallyAndUnchangedSyncKeepsEditorHistory() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const MediaItem show = makeShow("tt_tags_flicker", "Tag flicker show", 0, 1);
  h.loadAndShowAndSelect({show}, show.id);

  auto *editor = h.widget.findChild<CommonUi::TagChipEditor *>(QStringLiteral("watchlistTags"));
  QVERIFY(editor);
  QSignalSpy changed(editor, &CommonUi::TagChipEditor::tagsChanged);
  QVERIFY(editor->addTag(QStringLiteral("ANIME")));
  QCOMPARE(changed.count(), 1);
  QVERIFY(editor->canUndo());

  // The model takes the tag immediately, before any server round-trip, so a
  // refresh cannot briefly show the old tag list.
  const MediaItem *updated = h.model->showById(show.id);
  QVERIFY(updated);
  QCOMPARE(updated->tags, QStringList{QStringLiteral("ANIME")});

  QPointer<QWidget> chip;
  for (QWidget *child : editor->findChildren<QWidget *>()) {
    if (child->objectName() == QStringLiteral("tagChip")) {
      chip = child;
      break;
    }
  }
  QVERIFY(chip);
  editor->setTags({QStringLiteral("ANIME")});
  QVERIFY(chip);
  QVERIFY(editor->canUndo());
  QCOMPARE(changed.count(), 1);
  QCOMPARE(editor->tags(), QStringList{QStringLiteral("ANIME")});
}

void WatchlistDetailsTest::
    notesRefreshKeepsCaretAndSelectionFlushesToPreviousItem() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const MediaItem first =
      makeShow("tt_notes_refresh_first", "First notes show", 0, 1);
  MediaItem refreshedFirst = first;
  refreshedFirst.notes = QStringLiteral("Edited note for the first show");
  const MediaItem second =
      makeShow("tt_notes_refresh_second", "Second notes show", 0, 1);
  const QString secondNote = QStringLiteral("Second show's note");
  MediaItem secondWithNote = second;
  secondWithNote.notes = secondNote;

  h.loadAndShow({first, secondWithNote});
  h.selectId(first.id);

  auto *details = h.widget.findChild<ItemDetailsWidget *>();
  auto *notes = h.control<QPlainTextEdit>("watchlistNotes");
  QVERIFY(details);
  QCOMPARE(details->currentImdbId(), first.id);
  QCOMPARE(notes->toPlainText(), QString());

  notes->setPlainText(refreshedFirst.notes);
  QTextCursor cursor = notes->textCursor();
  cursor.setPosition(12);
  notes->setTextCursor(cursor);

  // The client reload flushes the edit before replacing its cached rows. The
  // same note then reaches the details pane while its cursor is inside the
  // text, exercising the unchanged-text guard with no pending save.
  TestSupport::emitShowsLoaded(*h.client, {refreshedFirst, secondWithNote});
  QApplication::processEvents();
  QCOMPARE(notes->toPlainText(), refreshedFirst.notes);
  QCOMPARE(notes->textCursor().position(), 12);

  cursor = notes->textCursor();
  cursor.insertText(QStringLiteral(" updated"));
  notes->setTextCursor(cursor);
  const QString finalFirstNote = notes->toPlainText();

  h.selectId(second.id);
  QCOMPARE(details->currentImdbId(), second.id);
  QCOMPARE(notes->toPlainText(), secondNote);
  const MediaItem *savedFirst = h.model->showById(first.id);
  const MediaItem *savedSecond = h.model->showById(second.id);
  QVERIFY(savedFirst);
  QVERIFY(savedSecond);
  QCOMPARE(savedFirst->notes, finalFirstNote);
  QCOMPARE(savedSecond->notes, secondNote);
}

void WatchlistDetailsTest::addShowDialogPreferredIdSelection_data() {
  QTest::addColumn<bool>("includePreferred");
  QTest::newRow("preferred-present") << true;
  QTest::newRow("preferred-missing") << false;
}

void WatchlistDetailsTest::addShowDialogPreferredIdSelection() {
  QFETCH(bool, includePreferred);

  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  AddShowDialog dlg(&catalogue, {});
  dlg.setPredefinedQuery("Crystal Lake (2026)", "tt23148340");

  auto *search = dlg.findChild<QLineEdit *>("addMediaSearchVideo");
  QVERIFY(search);
  QCOMPARE(search->text(), QStringLiteral("tt23148340"));

  ImdbSearchResult r1{
      "tt15219326", "Crystal Lake", QStringLiteral("movie"), 0, {}, {}, true};
  QList<ImdbSearchResult> results{r1};
  if (includePreferred) {
    ImdbSearchResult r2{"tt23148340", "Crystal Lake", "TV series", 0, {},
                        {},           false};
    results.append(r2);
  }
  emit api.searchCompleted(results);

  auto *list = dlg.findChild<QListWidget *>();
  QVERIFY(list);
  QCOMPARE(list->currentRow(), includePreferred ? 1 : -1);
  if (includePreferred) {
    QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(),
             QStringLiteral("tt23148340"));
    QVERIFY(!dlg.isMovie());
  }

  for (QPushButton *button : dlg.findChildren<QPushButton *>()) {
    if (button->text() == "Add to Watchlist") {
      button->click();
      break;
    }
  }
  if (includePreferred) {
    QCOMPARE(dlg.selectedImdbId(), QStringLiteral("tt23148340"));
    QCOMPARE(dlg.selectedTitle(), QStringLiteral("Crystal Lake"));
  } else {
    QCOMPARE(dlg.result(), 0);
  }
}

void WatchlistDetailsTest::enterKeyAddsSelectedSearchResult() {
  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  AddShowDialog dlg(&catalogue, {});

  ImdbSearchResult result;
  result.imdbId = "tt42424242";
  result.title = "Crystal Lake";
  result.type = QStringLiteral("TV series");
  emit api.searchCompleted({result});

  auto *list = dlg.findChild<QListWidget *>();
  QVERIFY(list);
  QCOMPARE(list->currentRow(), 0);

  dlg.show();
  QTest::keyClick(&dlg, Qt::Key_Return);

  QCOMPARE(dlg.result(), int(QDialog::Accepted));
  QCOMPARE(dlg.selectedImdbId(), QStringLiteral("tt42424242"));
  QCOMPARE(dlg.selectedTitle(), QStringLiteral("Crystal Lake"));
}

// A related title's Wikidata medium is only a hint: the IMDb result the user
// picks decides. Getting this wrong added films as series, which then pulled a
// different show's seasons and graphs into the details panel.
void WatchlistDetailsTest::addShowDialogKeepsTheChosenResultMedium() {
  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  AddShowDialog dlg(&catalogue, {});
  dlg.setPredefinedQuery(QStringLiteral("Villains"),
                         QStringLiteral("tt6378710"), QStringLiteral("movie"));

  QCheckBox *movieCheck = nullptr;
  for (QCheckBox *box : dlg.findChildren<QCheckBox *>()) {
    if (box->text().startsWith(QStringLiteral("Movie"))) {
      movieCheck = box;
      break;
    }
  }
  auto *list = dlg.findChild<QListWidget *>();
  QVERIFY(movieCheck);
  QVERIFY(list);
  if (movieCheck == nullptr || list == nullptr)
    return;
  QVERIFY2(movieCheck->isChecked(),
           "the caller's movie hint must seed the tick");

  ImdbSearchResult movie{
      "tt6378710", "Villains", QStringLiteral("movie"), 2019, {}, {}, true};
  emit api.searchCompleted({movie});
  QCOMPARE(list->currentRow(), 0);
  QVERIFY(dlg.isMovie());

  QPushButton *addButton = nullptr;
  for (QPushButton *button : dlg.findChildren<QPushButton *>()) {
    if (button->text() == QStringLiteral("Add to Watchlist")) {
      addButton = button;
      break;
    }
  }
  QVERIFY(addButton);
  if (addButton == nullptr)
    return;
  addButton->click();
  QCOMPARE(dlg.selectedImdbId(), QStringLiteral("tt6378710"));
  QCOMPARE(dlg.selectedItem().type, QStringLiteral("movie"));
}

void WatchlistDetailsTest::addShowDialogVideoSearchUsesPickerCallback() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  int searches = 0;
  daemon.responseHandler = [&searches](const MockHttpServer::Request &request) {
    if (request.method == QStringLiteral("GET") &&
        request.path.startsWith(QStringLiteral("/api/imdb/search"))) {
      ++searches;
      return jsonResponse(
          R"json([{"imdb_id":"tt23148340","title":"Crystal Lake","type":"TV series","year":2026,"cast":"A cast","is_movie":false}])json");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  Config config;
  config.watchlistApiUrl = daemon.apiUrl();
  config.watchlistDir = tempDir.filePath(QStringLiteral("watchlist"));
  WatchlistClient client(config);
  ImdbApi api;
  api.setWatchlistClient(&client);
  CatalogueController catalogue(&client, &api);
  AddShowDialog dialog(&catalogue, {});
  dialog.setPredefinedQuery(QStringLiteral("Crystal Lake"), QStringLiteral("tt23148340"));

  auto *list = dialog.findChild<QListWidget *>();
  QVERIFY(list);
  QTRY_COMPARE_WITH_TIMEOUT(list->count(), 1, 5000);
  QCOMPARE(searches, 1);
  QCOMPARE(list->currentItem()->data(Qt::UserRole).toString(),
           QStringLiteral("tt23148340"));
}

void WatchlistDetailsTest::
    playlistPanelSavesGenericMediaIdsAndSitsAfterActionColumn() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  QSet<QString> assigned;
  const auto playlistJson = [&assigned]() {
    QStringList ids = assigned.values();
    ids.sort();
    QJsonArray itemIds;
    for (const QString &id : ids) {
      itemIds.append(id);
    }
    return QJsonDocument(QJsonObject{{QStringLiteral("name"),
                                      QStringLiteral("Reading Club")},
                                     {QStringLiteral("item_ids"), itemIds}})
        .toJson(QJsonDocument::Compact);
  };
  daemon.responseHandler = [&assigned, &playlistJson](
                               const MockHttpServer::Request &request) {
    if (request.method == QStringLiteral("GET") &&
        request.path == QStringLiteral("/api/playlists")) {
      return jsonResponse(
          QJsonDocument(
              QJsonObject{
                  {QStringLiteral("playlists"),
                   QJsonArray{
                       QJsonDocument::fromJson(playlistJson()).object()}}})
              .toJson(QJsonDocument::Compact));
    }
    if (request.method == QStringLiteral("POST") &&
        request.path.endsWith("/items")) {
      const QJsonObject body = QJsonDocument::fromJson(request.body).object();
      const bool present = body.value(QStringLiteral("present")).toBool();
      const QJsonArray itemIds = body.value(QStringLiteral("item_ids")).toArray();
      for (const auto &value : itemIds) {
        const QString id = value.toString().toLower();
        if (present) {
          assigned.insert(id);
        } else {
          assigned.remove(id);
        }
      }
      return jsonResponse(playlistJson());
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h(
      [&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());
  const MediaItem book =
      makeMediaItem(QStringLiteral("ol:OL123W"), QStringLiteral("book"),
                    QStringLiteral("A Library Book"));
  h.loadAndShow({book}, -1);

  auto *details = h.widget.findChild<ItemDetailsWidget *>();
  QVERIFY(details);
  QPushButton *playlistsButton = details->playlistsButton();
  QWidget *posterActionsRow = h.widget.findChild<QWidget *>(
      QStringLiteral("watchlistPosterActionsRow"));
  QWidget *tagsEditor =
      h.widget.findChild<QWidget *>(QStringLiteral("watchlistTags"));
  QVERIFY(playlistsButton);
  QVERIFY(posterActionsRow);
  QVERIFY(tagsEditor);
  QCOMPARE(h.widget.findChild<QWidget *>(
               QStringLiteral("watchlistPlaylistsPanel")),
           nullptr);
  QCOMPARE(playlistsButton->parentWidget(), tagsEditor->parentWidget());
  QCOMPARE(playlistsButton->text(), QStringLiteral("Playlists"));

  h.clickButton("watchlistCategoryPill2");
  h.selectId(book.id);
  QTRY_COMPARE(h.client->cachedPlaylists().size(), 1);
  QVERIFY(playlistsButton->isEnabled());
  QTest::mouseClick(playlistsButton, Qt::LeftButton);
  auto *readingClub = details->findChild<QPushButton *>(
      QStringLiteral("Reading Club"));
  QVERIFY(readingClub);
  QTest::mouseClick(readingClub, Qt::LeftButton);
  const MockHttpServer::Request request = waitForRequest(
      daemon, QStringLiteral("/api/playlists/Reading%20Club/items"),
      QStringLiteral("POST"));
  const QJsonObject body = QJsonDocument::fromJson(request.body).object();
  QCOMPARE(body.value(QStringLiteral("present")).toBool(), true);
  const QJsonArray itemIds = body.value(QStringLiteral("item_ids")).toArray();
  QCOMPARE(itemIds.size(), 1);
  QCOMPARE(itemIds.first().toString(), book.id);
  QTRY_COMPARE(playlistsButton->text(), QStringLiteral("Playlists (1)"));
  QTRY_COMPARE(h.client->cachedPlaylists().size(), 1);
  QTRY_VERIFY(h.client->cachedPlaylists().first().contains(book.id));
  readingClub->window()->close();
}

void WatchlistDetailsTest::detailsPresenterGuardsMissingClientAndDeletedState() {
  WatchlistModel model;
  const MediaItem show =
      makeShow("tt_details_presenter", "Details presenter show", 0, 1);
  model.setShows({show});
  ItemDetailsPresenter presenter(&model, nullptr, nullptr, nullptr);
  QVERIFY(!presenter.hasClient());
  QVERIFY(!presenter.isItemDeleted(show));
  model.markSessionDeleted(show.id);
  QVERIFY(presenter.isItemDeleted(show));
  QVERIFY(presenter.mainWatchlistIdFor(show.id).isEmpty());
  QVERIFY(presenter.cachedWatchOrder(show.id).isEmpty());
  QCOMPARE(presenter.relatedTitlesCount(show.id), 0);
  QVERIFY(!presenter.listFetchPending());
  presenter.requestMissingWatchOrder(show.id);
  presenter.updateNotes(show.id, QStringLiteral("notes"));
  presenter.updateTitle(show.id, QStringLiteral("title"));
  presenter.updateTags(show.id, {QStringLiteral("tag")});
  presenter.setItemType(show.id, QStringLiteral("movie"));
}

void WatchlistDetailsTest::posterUsesFixedPortraitCropAcrossItems() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString wideId = QStringLiteral("tt1001001");
  const QString tallId = QStringLiteral("tt1001002");
  QImage wideImage(600, 300, QImage::Format_RGB32);
  wideImage.fill(QColor(30, 210, 50));
  QImage tallImage(300, 600, QImage::Format_RGB32);
  tallImage.fill(QColor(40, 60, 220));
  const QString posterRoot = ImdbApi::posterCacheRoot();
  QVERIFY(QDir().mkpath(posterRoot));
  QVERIFY(wideImage.save(QDir(posterRoot).filePath(wideId.toLower() + ".jpg")));
  QVERIFY(tallImage.save(QDir(posterRoot).filePath(tallId.toLower() + ".jpg")));

  const MediaItem wideMovie = makeMovie(wideId, QStringLiteral("Wide movie"));
  const MediaItem tallShow =
      makeShow(tallId, QStringLiteral("Tall show"), 1, 1);
  h.loadAndShow({wideMovie, tallShow});

  auto *poster = h.control<QLabel>("watchlistPoster");
  QTRY_VERIFY(!poster->pixmap(Qt::ReturnByValue).isNull());
  const QPixmap wideDisplay = poster->pixmap(Qt::ReturnByValue);
  const int posterWidth = poster->width();
  QVERIFY(qAbs(wideDisplay.width() * 3 - wideDisplay.height() * 2) <= 2);
  const QImage wideDisplayImage = wideDisplay.toImage();

  h.selectId(tallId);
  QTRY_VERIFY(!poster->pixmap(Qt::ReturnByValue).isNull());
  const QPixmap tallDisplay = poster->pixmap(Qt::ReturnByValue);
  QCOMPARE(poster->width(), posterWidth);
  QCOMPARE(tallDisplay.size(), wideDisplay.size());
  QVERIFY(qAbs(tallDisplay.width() * 3 - tallDisplay.height() * 2) <= 2);
  QVERIFY(tallDisplay.toImage() != wideDisplayImage);
}

// A film's details show its OMDb score where a series shows the episode graph.
void WatchlistDetailsTest::detailsStartupFetchesPlaylistsOnce() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  int playlistRequests = 0;
  daemon.responseHandler =
      [&playlistRequests](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == "GET" &&
        request.path == QStringLiteral("/api/playlists")) {
      ++playlistRequests;
      return jsonResponse(R"json({"playlists": []})json");
    }
    if (request.method == "GET" &&
        request.path.startsWith(QStringLiteral("/api/items"))) {
      return jsonResponse("[]");
    }
    if (request.method == "GET" &&
        request.path.startsWith(QStringLiteral("/api/anime/watch-orders"))) {
      return jsonResponse("[]");
    }
    if (request.method == "GET" &&
        request.path.startsWith(QStringLiteral("/api/custom-order"))) {
      return jsonResponse("[]");
    }
    if (request.method == "GET" &&
        request.path.startsWith(QStringLiteral("/api/related-items"))) {
      return jsonResponse("[]");
    }
    if (request.method == "GET" &&
        request.path.startsWith(QStringLiteral("/api/shows/overrides"))) {
      return jsonResponse("{}");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h(
      [&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());
  h.widget.initialize();
  QTRY_VERIFY_WITH_TIMEOUT(playlistRequests >= 1, 4000);
  QTest::qWait(200);
  QCOMPARE(playlistRequests, 1);
}

void WatchlistDetailsTest::
    movieOverrideShowsImdbScoreInsteadOfTheSeriesGraph() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler =
      [](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == "GET" &&
        request.path == QStringLiteral("/api/items/tt_series")) {
      return httpResponse(404, "Not Found", QByteArray());
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h(
      [&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());

  MediaItem movie =
      makeMovie(QStringLiteral("tt_villains"), QStringLiteral("Villains"));
  movie.imdbRating = 6.4f;
  movie.imdbVotes = 21318;
  MediaItem series =
      makeShow(QStringLiteral("tt_series"), QStringLiteral("A Series"), 1, 2);
  h.loadAndShowAndSelect({movie, series}, movie.id);

  QVERIFY(!h.widget.findChild<QCheckBox *>(
      QStringLiteral("watchlistMovieOverride")));
  auto *rating = h.control<QLabel>("providerScore_imdb");
  auto *graphPanel = h.control<QWidget>("watchlistSeriesGraphPanel");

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

  QMenu *movieMenu = rowMenuFor(movie.id);
  QAction *movieAction = actionWithText(movieMenu, QStringLiteral("Is movie"));
  QVERIFY(movieAction);
  QVERIFY2(!movieAction->icon().isNull(), "a movie row shows the checkmark");
  delete movieMenu;

  QVERIFY2(graphPanel->isHidden(), "a film has no episode graph");
  QCOMPARE(rating->text(), QStringLiteral("IMDB: 6.4 (21K)"));
  QVERIFY(rating->isVisible());

  h.selectId(series.id);
  QApplication::processEvents();
  // The series carries no score, so the label is hidden.
  QVERIFY(!rating->isVisible());
  QVERIFY(!graphPanel->isHidden());

  QMenu *seriesMenu = rowMenuFor(series.id);
  QAction *seriesMovieAction =
      actionWithText(seriesMenu, QStringLiteral("Is movie"));
  QVERIFY(seriesMovieAction);
  QVERIFY2(seriesMovieAction->icon().isNull(), "a series row has no checkmark");

  const auto storedType = [&daemon]() -> QString {
    for (const MockHttpServer::Request &request : daemon.receivedRequests) {
      if (request.method == "PATCH" &&
          request.path == QStringLiteral("/api/items/tt_series")) {
        return QJsonDocument::fromJson(request.body)
            .object()
            .value(QStringLiteral("type"))
            .toString();
      }
    }
    return QString();
  };
  // Choosing "Is movie" on a series stores the user's medium, so the graph
  // and its season data go away for good.
  seriesMovieAction->trigger();
  delete seriesMenu;
  QTRY_COMPARE_WITH_TIMEOUT(storedType(), QStringLiteral("movie"), 4000);
  // The optimistic cache update reaches the model asynchronously after the
  // refused PATCH triggers a cache-backed fetch; wait for the row to flip.
  QTRY_VERIFY_WITH_TIMEOUT(h.model->showById(series.id) &&
                               h.model->showById(series.id)->isMovie(),
                           4000);

  QMenu *convertedMenu = rowMenuFor(series.id);
  QAction *convertedAction =
      actionWithText(convertedMenu, QStringLiteral("Is movie"));
  QVERIFY(convertedAction);
  QVERIFY2(!convertedAction->icon().isNull(),
           "the converted movie row shows the checkmark");
  delete convertedMenu;

  h.list->setCurrentIndex(QModelIndex());
  QApplication::processEvents();
  QVERIFY(rating->isHidden());
}

namespace {

MediaItem rampartsAnime() {
  MediaItem anime = makeShow(QStringLiteral("tt_ramparts"),
                             QStringLiteral("Example Series A"), 2, 2);
  anime.tags = QStringList{QStringLiteral("ANIME")};
  anime.imdbRating = 6.9f;
  anime.imdbVotes = 6000;
  anime.anilistRating = 8.2f;
  anime.anilistVotes = 4000;
  anime.anilistId = 213805;
  anime.anilistSeason = 2;
  return anime;
}

} // namespace

// Scores ride along on the item, so both badges paint without a provider call.
void WatchlistDetailsTest::animeShowsBothProviderBadgesForItsSeason() {
  WatchlistCacheFileGuard cacheGuard;
  WidgetHarness h;
  QVERIFY(h.ready());

  h.loadAndShowAndSelect({rampartsAnime()}, QStringLiteral("tt_ramparts"));

  auto *imdbRating = h.control<QLabel>("providerScore_imdb");
  auto *aniListRating = h.control<QLabel>("providerScore_anilist");

  QTRY_COMPARE_WITH_TIMEOUT(imdbRating->text(),
                            QStringLiteral("IMDB: 6.9 (6K)"), 5000);
  QCOMPARE(aniListRating->text(), QStringLiteral("ANILIST: 8.2 S2 (4K)"));
  QVERIFY(imdbRating->isVisible());
  QVERIFY(aniListRating->isVisible());
}

void WatchlistDetailsTest::animeKeepsAniListWhenImdbHasNoScore() {
  WatchlistCacheFileGuard cacheGuard;
  WidgetHarness h;
  QVERIFY(h.ready());
  MediaItem anime = rampartsAnime();
  anime.imdbRating.reset();
  anime.imdbVotes.reset();

  h.loadAndShowAndSelect({anime}, anime.id);

  auto *imdbRating = h.control<QLabel>("providerScore_imdb");
  auto *aniListRating = h.control<QLabel>("providerScore_anilist");
  QCOMPARE(aniListRating->text(), QStringLiteral("ANILIST: 8.2 S2 (4K)"));
  QVERIFY(aniListRating->isVisible());
  QVERIFY(!imdbRating->isVisible());
}

void WatchlistDetailsTest::animeKeepsImdbWhenAniListFails() {
  WatchlistCacheFileGuard cacheGuard;
  WidgetHarness h;
  QVERIFY(h.ready());
  MediaItem anime = rampartsAnime();
  anime.anilistRating.reset();
  anime.anilistVotes.reset();
  anime.anilistSeason.reset();

  h.loadAndShowAndSelect({anime}, anime.id);

  auto *imdbRating = h.control<QLabel>("providerScore_imdb");
  auto *aniListRating = h.control<QLabel>("providerScore_anilist");
  QCOMPARE(imdbRating->text(), QStringLiteral("IMDB: 6.9 (6K)"));
  QVERIFY(imdbRating->isVisible());
  QVERIFY(!aniListRating->isVisible());
}

// Selecting another title hides the previous one's AniList badge: the badge is
// rendered from the selected item, never from a reply that arrived later.
void WatchlistDetailsTest::regularShowShowsOnlyTheImdbBadge() {
  WatchlistCacheFileGuard cacheGuard;
  WidgetHarness h;
  QVERIFY(h.ready());
  MediaItem regular = makeShow(QStringLiteral("tt_regular"),
                               QStringLiteral("A Regular Show"), 1, 1);
  regular.imdbRating = 7.8f;
  regular.imdbVotes = 21318;

  h.loadAndShowAndSelect({rampartsAnime(), regular},
                         QStringLiteral("tt_ramparts"));
  auto *aniListRating = h.control<QLabel>("providerScore_anilist");
  QVERIFY(aniListRating->isVisible());

  h.selectId(regular.id);
  auto *imdbRating = h.control<QLabel>("providerScore_imdb");
  QCOMPARE(imdbRating->text(), QStringLiteral("IMDB: 7.8 (21K)"));
  QVERIFY(imdbRating->isVisible());
  QVERIFY(!aniListRating->isVisible());
}

// Zero means the watch order could not name the season; the badge says so.
void WatchlistDetailsTest::animeWithoutAWatchOrderShowsAnUnknownSeason() {
  WatchlistCacheFileGuard cacheGuard;
  WidgetHarness h;
  QVERIFY(h.ready());
  MediaItem anime = rampartsAnime();
  anime.id = QStringLiteral("al:anime:777");
  anime.anilistSeason.reset();

  h.loadAndShowAndSelect({anime}, anime.id);

  auto *aniListRating = h.control<QLabel>("providerScore_anilist");
  QCOMPARE(aniListRating->text(), QStringLiteral("ANILIST: 8.2 S? (4K)"));
  QVERIFY(aniListRating->isVisible());
}

// Both pills link to where their score came from: the IMDb title page (its
// GraphQL answer needs a client-name header a browser link cannot send) and
// the rated season's AniList entry, built from the cached media id when no
// watch order carries an explicit site URL.
void WatchlistDetailsTest::providerBadgesOpenTheirRatingSources() {
  WatchlistCacheFileGuard cacheGuard;
  WidgetHarness h;
  QVERIFY(h.ready());
  MediaItem anime = rampartsAnime();

  h.loadAndShowAndSelect({anime}, anime.id);

  auto *imdbRating = h.control<QLabel>("providerScore_imdb");
  auto *aniListRating = h.control<QLabel>("providerScore_anilist");
  auto *details = h.widget.findChild<ItemDetailsWidget *>();
  QVERIFY(details);
  QSignalSpy clicked(details, &ItemDetailsWidget::providerRatingClicked);
  QVERIFY(imdbRating->isVisible());
  QVERIFY(aniListRating->isVisible());
  QCOMPARE(imdbRating->cursor().shape(), Qt::PointingHandCursor);
  QCOMPARE(aniListRating->cursor().shape(), Qt::PointingHandCursor);

  QTest::mouseClick(imdbRating, Qt::LeftButton);
  QCOMPARE(clicked.count(), 1);
  QCOMPARE(clicked.takeFirst().at(0).toString(),
           QStringLiteral("https://www.imdb.com/title/tt_ramparts/"));

  QTest::mouseClick(aniListRating, Qt::LeftButton);
  QCOMPARE(clicked.count(), 1);
  QCOMPARE(clicked.takeFirst().at(0).toString(),
           QStringLiteral("https://anilist.co/anime/213805"));
}

// The watch order knows the exact AniList page for an entry; the badge uses it
// rather than rebuilding a catalogue URL that could miss a season alias.
void WatchlistDetailsTest::anilistBadgePrefersTheWatchOrderSiteUrl() {
  WatchlistCacheFileGuard cacheGuard;
  WidgetHarness h;
  QVERIFY(h.ready());
  MediaItem anime = rampartsAnime();
  WatchOrderRecord record;
  record.anilistId = 213805;
  record.watchlistId = anime.id;
  record.title = anime.title;
  record.entries = {makeOrderEntry(
      213805, QStringLiteral("Example Series A Season 2"), QStringLiteral("TV"),
      QStringLiteral("2026-01-01"), WatchOrderSection::Main)};
  record.entries.first().node.siteUrl =
      QStringLiteral("https://anilist.co/anime/213805/season-2");
  seedOrderRecord(record);

  h.loadAndShowAndSelect({anime}, anime.id);

  auto *aniListRating = h.control<QLabel>("providerScore_anilist");
  auto *details = h.widget.findChild<ItemDetailsWidget *>();
  QVERIFY(details);
  QSignalSpy clicked(details, &ItemDetailsWidget::providerRatingClicked);
  QVERIFY(aniListRating->isVisible());

  QTest::mouseClick(aniListRating, Qt::LeftButton);

  QCOMPARE(clicked.count(), 1);
  QCOMPARE(clicked.first().at(0).toString(),
           QStringLiteral("https://anilist.co/anime/213805/season-2"));
}

void WatchlistDetailsTest::detailsNameTheNextAiringEpisodeOfAnAnime() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler =
      [](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == "GET" &&
        request.path.startsWith(QStringLiteral("/api/anime/airing"))) {
      return jsonResponse(R"json({
        "id": 213805,
        "title": "Example Series A Season 2",
        "status": "RELEASING",
        "episodes": null,
        "next": {"episode": 7, "airing_at": 1794495360, "time_until_airing": 154093},
        "upcoming": [{"episode": 7, "airing_at": 1794495360, "time_until_airing": 154093}]
      })json");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h(
      [&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());

  MediaItem anime =
      makeShow(QStringLiteral("tt_airing_anime"),
               QStringLiteral("Example Series A Original Season 2"), 0, 1);
  anime.tags = {QStringLiteral("ANIME")};
  MediaItem western = makeShow(QStringLiteral("tt_no_anime"),
                               QStringLiteral("Western Show"), 0, 1);
  h.loadAndShowAndSelect({anime, western}, anime.id);

  auto *label = h.control<QLabel>("watchlistSeasons");
  QTRY_VERIFY_WITH_TIMEOUT(label->text().contains(QStringLiteral("Next ep 7")),
                           5000);
  QVERIFY(label->text().contains(QStringLiteral("12 Nov 2026")));
  QVERIFY(label->text().contains(QStringLiteral("Not started yet")));

  const auto airingRequests = [&daemon]() {
    int count = 0;
    for (const MockHttpServer::Request &request : daemon.receivedRequests) {
      if (request.path.startsWith(QStringLiteral("/api/anime/airing"))) {
        ++count;
      }
    }
    return count;
  };
  QCOMPARE(airingRequests(), 1);
  QString airingQuery;
  for (const MockHttpServer::Request &request : daemon.receivedRequests) {
    if (request.path.startsWith(QStringLiteral("/api/anime/airing"))) {
      airingQuery = request.path;
    }
  }
  QVERIFY(airingQuery.contains(
      QStringLiteral("title=Example%20Series%20A%20Original%20Season%202")));

  h.selectId(western.id);
  QApplication::processEvents();
  QCOMPARE(airingRequests(), 1);
  QVERIFY(!label->text().contains(QStringLiteral("Next ep")));
}

void WatchlistDetailsTest::animeRecommendationsButtonVisibilityAndRouting() {
  WidgetHarness h;
  auto &widget = h.widget;
  QVERIFY(h.ready());

  MediaItem animeShow = makeShow("tt_anime_recs", "Example Series F", 1, 1);
  animeShow.tags = {"ANIME", "FANTASY"};
  animeShow.tvmazeId = 47864;
  MediaItem nonAnimeShow = makeShow("tt_live_action", "Example Series A", 1, 2);
  nonAnimeShow.tags = {"DRAMA", "SCI-FI"};

  MediaItem deletedAnimeShow =
      makeShow("tt_del_anime", "Example Series F", 1, 1);
  deletedAnimeShow.tags = {"ANIME"};
  deletedAnimeShow.isDeleted = true;

  widget.show();
  QApplication::processEvents();

  auto *list = h.list;
  auto *recsBtn = h.control<QPushButton>("watchlistAnimeRecs");
  auto *watchOrder = h.control<QCheckBox>("watchlistTrackWatchOrderSide");
  auto *model = h.model;

  h.loadAndShow({animeShow, nonAnimeShow, deletedAnimeShow}, -1);
  QCOMPARE(model->rowCount(), 3);

  h.selectId("tt_anime_recs");
  QCOMPARE(currentId(*list), QStringLiteral("tt_anime_recs"));
  QVERIFY(recsBtn->isVisible());
  QVERIFY(recsBtn->isEnabled());
  QVERIFY(watchOrder->isVisible());

  h.selectId("tt_live_action");
  QCOMPARE(currentId(*list), QStringLiteral("tt_live_action"));
  QVERIFY(!recsBtn->isVisible());
  QVERIFY(!recsBtn->isEnabled());
  QVERIFY(!watchOrder->isVisible());

  // The daemon resolves watchlist membership and the destination URL; the
  // card only paints the fields it receives.
  AniListRecommendation recMatch;
  recMatch.idMal = 47864;
  recMatch.titleRomaji = "Example Series F";
  recMatch.titleEnglish = "Example Series F";
  recMatch.siteUrl = "https://anilist.co/anime/154587";
  recMatch.inWatchlist = true;
  recMatch.targetUrl =
      QStringLiteral("https://www.imdb.com/title/tt_anime_recs/");
  RecommendationCard matchedCard(recMatch);
  QVERIFY(matchedCard.isAlreadyAdded());

  AniListRecommendation recMalOnly;
  recMalOnly.idMal = 12345;
  recMalOnly.titleRomaji = "Some Other Anime";
  recMalOnly.siteUrl = "https://anilist.co/anime/99999";
  recMalOnly.targetUrl = QStringLiteral("https://myanimelist.net/anime/12345");
  RecommendationCard malCard(recMalOnly);
  QVERIFY(!malCard.isAlreadyAdded());

  AniListRecommendation mangaRec;
  mangaRec.id = 42;
  mangaRec.titleEnglish = QStringLiteral("Recommendation Manga");
  mangaRec.format = QStringLiteral("MANGA");
  RecommendationCard card(mangaRec);
  QSignalSpy addSpy(&card, &RecommendationCard::addRequested);
  auto *addButton = card.findChild<QPushButton *>(QStringLiteral("recAddBtn"));
  QVERIFY(addButton);
  addButton->click();
  QCOMPARE(addSpy.count(), 1);
  QCOMPARE(addSpy.first().at(0).toString(),
           QStringLiteral("Recommendation Manga"));
  QCOMPARE(addSpy.first().at(1).toString(), QStringLiteral("MANGA"));
}

void WatchlistDetailsTest::recommendationCoverMatchesUrlRegardlessOfCase() {
  qRegisterMetaType<QList<AniListRecommendation>>();

  RecommendationsDialog dialog(QStringLiteral("Test"), nullptr);
  AniListRecommendation rec;
  rec.titleRomaji = QStringLiteral("Example Series R");
  rec.coverImageMediumUrl =
      QStringLiteral("https://127.0.0.1:9/anilistcdn/media/anime/cover/small/"
                     "bx16498-buvcRTBx4NSm.jpg");
  const QList<AniListRecommendation> recs{rec};
  QVERIFY(QMetaObject::invokeMethod(&dialog, "onRecommendationsReady",
                                    Qt::DirectConnection,
                                    Q_ARG(QList<AniListRecommendation>, recs)));

  const auto cards = dialog.findChildren<RecommendationCard *>();
  QCOMPARE(cards.size(), 1);
  QVERIFY(cards.first()->posterLabel()->pixmap().isNull());

  QPixmap poster(10, 10);
  poster.fill(Qt::red);
  QVERIFY(QMetaObject::invokeMethod(
      &dialog, "onCoverLoaded", Qt::DirectConnection,
      Q_ARG(QString,
            CommonUi::NetworkImageCache::normalizeKey(rec.coverImageMediumUrl)),
      Q_ARG(QPixmap, poster)));
  QVERIFY(!cards.first()->posterLabel()->pixmap().isNull());
}

void WatchlistDetailsTest::recommendationCardsAreSortedWithAddedLast() {
  qRegisterMetaType<QList<AniListRecommendation>>();

  AniListRecommendation byTitle;
  byTitle.titleEnglish = QStringLiteral("Tracked Show");
  byTitle.inWatchlist = true;
  AniListRecommendation fresh;
  fresh.id = 7;
  fresh.titleEnglish = QStringLiteral("Fresh Show");
  AniListRecommendation byWatchOrder;
  byWatchOrder.id = 501;
  byWatchOrder.titleRomaji = QStringLiteral("Tracked Show 2nd Season");
  byWatchOrder.inWatchlist = true;
  AniListRecommendation alsoFresh;
  alsoFresh.id = 8;
  alsoFresh.titleEnglish = QStringLiteral("Another Fresh Show");

  RecommendationsDialog dialog(QStringLiteral("Tracked Show"), nullptr);
  const QList<AniListRecommendation> recs{byTitle, fresh, byWatchOrder,
                                          alsoFresh};
  QVERIFY(QMetaObject::invokeMethod(&dialog, "onRecommendationsReady",
                                    Qt::DirectConnection,
                                    Q_ARG(QList<AniListRecommendation>, recs)));

  const QList<RecommendationCard *> cards = dialog.cards();
  QCOMPARE(cards.size(), 4);
  QCOMPARE(cards[0]->titlePopupText(), QStringLiteral("Fresh Show"));
  QCOMPARE(cards[1]->titlePopupText(), QStringLiteral("Another Fresh Show"));
  QCOMPARE(cards[2]->titlePopupText(), QStringLiteral("Tracked Show"));
  QCOMPARE(cards[3]->titlePopupText(),
           QStringLiteral("Tracked Show 2nd Season"));
  QVERIFY(!cards[0]->isAlreadyAdded());
  QVERIFY(!cards[1]->isAlreadyAdded());
  QVERIFY(cards[2]->isAlreadyAdded());
  QVERIFY(cards[3]->isAlreadyAdded());
}

void WatchlistDetailsTest::
    recommendationCardPinsButtonsToBottomAndShowsRating() {
  // The fill and the label ink are painted by the shared style, so the
  // application has to run with it before the button is grabbed.
  CommonUi::applyTheme(qApp);
  AniListRecommendation longRec;
  longRec.titleEnglish =
      QStringLiteral("A Very Long Recommendation Title That Wraps Across Many "
                     "Lines Because Anime Names Do That");
  longRec.averageScore = 87;
  longRec.genres = {QStringLiteral("Fantasy"), QStringLiteral("Adventure"),
                    QStringLiteral("Drama"), QStringLiteral("Action")};
  auto *longCard = new RecommendationCard(longRec);

  AniListRecommendation shortRec;
  shortRec.titleEnglish = QStringLiteral("Short");
  auto *shortCard = new RecommendationCard(shortRec);

  QWidget host;
  auto *grid = new QGridLayout(&host);
  grid->addWidget(longCard, 0, 0);
  grid->addWidget(shortCard, 0, 1);
  host.resize(700, 600);
  host.show();
  QVERIFY(QTest::qWaitForWindowExposed(&host));

  auto *longBtn =
      longCard->findChild<QPushButton *>(QStringLiteral("recAddBtn"));
  auto *shortBtn =
      shortCard->findChild<QPushButton *>(QStringLiteral("recAddBtn"));
  QVERIFY(longBtn);
  QVERIFY(shortBtn);
  auto *imdbBtn =
      longCard->findChild<QPushButton *>(QStringLiteral("recImdbBtn"));
  QVERIFY(imdbBtn);
  const int longBottom =
      longBtn->mapTo(longCard, QPoint(0, longBtn->height())).y();
  const int shortBottom =
      shortBtn->mapTo(shortCard, QPoint(0, shortBtn->height())).y();
  QCOMPARE(longBottom, shortBottom);
  QVERIFY(longCard->rect().bottom() - longBottom < 20);

  auto *score = longCard->findChild<QLabel *>(QStringLiteral("recScoreLabel"));
  QVERIFY(score);
  QCOMPARE(score->text(), QStringLiteral("★ 87%"));
  // The rating badge has both a fill and a readable ink.
  const QColor scoreInk = score->palette().color(QPalette::WindowText);
  const QColor scoreFill =
      score->property(CommonUi::StyleProperties::Fill).value<QColor>();
  QVERIFY(scoreInk.isValid());
  QVERIFY(scoreFill.isValid());
  QVERIFY(scoreInk != scoreFill);
  QVERIFY(score->mapTo(longCard, QPoint(0, 0)).y() <
          longBtn->mapTo(longCard, QPoint(0, 0)).y());
  QVERIFY(longCard->posterLabel()->findChildren<QLabel *>().isEmpty());
  auto *header = longCard->findChild<CommonUi::MediaHeaderPanel *>();
  QVERIFY(header);
  QCOMPARE(header->posterHeight(), 266);
  QCOMPARE(header->posterFixedWidth(), 188);
  QVERIFY(!header->isSynopsisVisible());
  QVERIFY(!longCard->isAlreadyAdded());

  QVERIFY(!longBtn->icon().isNull());
  QVERIFY(!longBtn->text().isEmpty());
  QVERIFY(!imdbBtn->text().isEmpty());
  QVERIFY(CommonUi::styleVariant(longBtn) == CommonUi::StyleVariant::DarkGreen);
  QVERIFY(CommonUi::styleVariant(imdbBtn) == CommonUi::StyleVariant::Muted);
}

// A stylesheet set on a container styles every card below it, and Qt then
// draws a button's label from that stylesheet colour instead of the variant's
// contrast ink: the light-filled Add/IMDb buttons read white-on-green. The
// dialog's own grid is what broke them, so this drives the real dialog.
void WatchlistDetailsTest::recommendationsDialogPaintsSeparateCardSurfaces() {
  CommonUi::applyTheme(qApp);
  RecommendationsDialog dialog(QStringLiteral("Test"), nullptr);
  AniListRecommendation first;
  first.titleRomaji = QStringLiteral("Example Series F");
  AniListRecommendation second;
  second.titleRomaji = QStringLiteral("Delicious in Dungeon");
  const QList<AniListRecommendation> recs{first, second};
  QVERIFY(QMetaObject::invokeMethod(&dialog, "onRecommendationsReady",
                                    Qt::DirectConnection,
                                    Q_ARG(QList<AniListRecommendation>, recs)));
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  const auto cards = dialog.cards();
  QCOMPARE(cards.size(), 2);
  const QPoint left = cards[0]->mapTo(&dialog, QPoint(0, 0));
  const QPoint right = cards[1]->mapTo(&dialog, QPoint(0, 0));
  const int leftEdge = left.x() + cards[0]->width();
  QVERIFY(right.x() > leftEdge);

  const QImage image = dialog.grab().toImage();
  const int y = left.y() + cards[0]->layout()->contentsMargins().top() / 2;
  const QColor gap = image.pixelColor((leftEdge + right.x()) / 2, y);
  QVERIFY(gap.isValid());
  for (const auto *card : cards) {
    const int center = card->mapTo(&dialog, QPoint(card->width() / 2, 0)).x();
    const QColor fill = image.pixelColor(center, y);
    QVERIFY(fill.isValid());
    QVERIFY(fill != gap);
  }
}

void WatchlistDetailsTest::recommendationsDialogButtonsKeepTheirStyleVariants() {
  CommonUi::applyTheme(qApp);
  RecommendationsDialog dialog(QStringLiteral("Test"), nullptr);
  AniListRecommendation rec;
  rec.titleRomaji = QStringLiteral("Example Series F");
  rec.averageScore = 91;
  const QList<AniListRecommendation> recs{rec};
  QVERIFY(QMetaObject::invokeMethod(&dialog, "onRecommendationsReady",
                                    Qt::DirectConnection,
                                    Q_ARG(QList<AniListRecommendation>, recs)));
  dialog.resize(1080, 1040);
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));
  QTRY_COMPARE_WITH_TIMEOUT(dialog.cards().size(), 1, 2000);
  RecommendationCard *card = dialog.cards().first();
  auto *addBtn = card->findChild<QPushButton *>(QStringLiteral("recAddBtn"));
  auto *imdbBtn = card->findChild<QPushButton *>(QStringLiteral("recImdbBtn"));
  QVERIFY(addBtn && imdbBtn);
  QVERIFY(addBtn->isEnabled());
  QVERIFY(!addBtn->text().isEmpty());
  QVERIFY(!addBtn->icon().isNull());
  QVERIFY(imdbBtn->isEnabled());
  QVERIFY(!imdbBtn->text().isEmpty());
  QVERIFY(CommonUi::styleVariant(addBtn) == CommonUi::StyleVariant::DarkGreen);
  QVERIFY(CommonUi::styleVariant(imdbBtn) == CommonUi::StyleVariant::Muted);
  QVERIFY(!addBtn->grab().toImage().isNull());
  QVERIFY(!imdbBtn->grab().toImage().isNull());
}

void WatchlistDetailsTest::recommendationCardDimsAlreadyAddedPanel() {
  AniListRecommendation rec;
  rec.titleEnglish = QStringLiteral("Example Series F");
  rec.averageScore = 90;
  rec.inWatchlist = true;
  RecommendationCard card(rec);
  card.show();
  QVERIFY(QTest::qWaitForWindowExposed(&card));

  QVERIFY(card.isAlreadyAdded());
  auto *overlay = card.dimOverlay();
  QVERIFY(overlay);
  QVERIFY(overlay->isVisible());
  QCOMPARE(overlay->geometry(), card.rect().adjusted(1, 1, -1, -1));

  auto *addButton = card.findChild<QPushButton *>(QStringLiteral("recAddBtn"));
  QVERIFY(addButton);
  QCOMPARE(addButton->text(), QStringLiteral("Already added"));
  QVERIFY(!addButton->isEnabled());

  auto *score = card.findChild<QLabel *>(QStringLiteral("recScoreLabel"));
  QVERIFY(score);
  QCOMPARE(score->text(), QStringLiteral("★ 90%"));
}

void WatchlistDetailsTest::fileLockSerializesWriters() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString path = tempDir.filePath(QStringLiteral("shared.lock"));

  CommonUi::FileLock first(path);
  QVERIFY(first.held());
  QVERIFY(QFile::exists(path));

  CommonUi::FileLock second(path, false);
  QVERIFY2(!second.held(),
           "a second holder must not get the lock while the first has it");

  std::atomic<bool> acquired{false};
  std::thread waiter([&path, &acquired]() {
    CommonUi::FileLock blocked(path);
    acquired = blocked.held();
  });
  // A blocked flock(2) has no completion signal: this bounded wait is the
  // only way to prove the second holder stays blocked until release().
  QTest::qWait(100);
  QVERIFY(!acquired.load());
  first.release();
  waiter.join();
  QVERIFY(acquired.load());
  QVERIFY(!first.held());

  CommonUi::FileLock third(path, false);
  QVERIFY(third.held());
}

void WatchlistDetailsTest::hoverHighlightClearsAfterLeavingTheStatusCell() {
  resetWatchOrders();
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem anime = makeShow(QStringLiteral("tt_hover_status"),
                             QStringLiteral("Hover Status"), 1, 2);
  anime.tags = {"ANIME"};
  WatchOrderStoredEntry first =
      makeOrderEntry(9910, QStringLiteral("Hover Status"), QStringLiteral("TV"),
                     QStringLiteral("2020-01-01"), WatchOrderSection::Main, 0,
                     anime.id, false, QStringLiteral("FINISHED"));
  first.statusState = QStringLiteral("not_started");
  first.statusText = QStringLiteral("Not started");
  WatchOrderStoredEntry second = makeOrderEntry(
      9911, QStringLiteral("Hover Status 2"), QStringLiteral("TV"),
      QStringLiteral("2021-01-01"), WatchOrderSection::Main, 0, QString(),
      false, QStringLiteral("FINISHED"));
  second.statusState = QStringLiteral("not_started");
  second.statusText = QStringLiteral("Not started");
  saveOrderRecord(anime.id, 9910, anime.title, {first, second});

  h.loadAndShowAndSelect({anime}, anime.id);
  auto *table = qobject_cast<CommonUi::TableWidget *>(
      h.showWatchOrderTable());
  QVERIFY(table);
  QVERIFY(table->hoverRowHighlight());

  constexpr int kStatusColumn = 4;
  constexpr int kActionsColumn = 5;
  const int row = 0;
  const QPoint statusCell =
      table->visualRect(table->model()->index(row, kStatusColumn)).center();
  auto *outside = h.control<QWidget>("watchlistTrackWatchOrderSide");

  // The Status cell is a plain delegate-painted cell now, exactly like Type, so
  // hovering it is a viewport move and leaving the table clears the band.
  sendPointerMove(table->viewport(), statusCell);
  QCOMPARE(table->hoveredRow(), row);
  sendPointerMove(outside, outside->rect().center());
  QEvent leave(QEvent::Leave);
  QCoreApplication::sendEvent(table->viewport(), &leave);
  QCOMPARE(table->hoveredRow(), -1);

  // Clicking the cell opens the shared dropdown editor; once its popup closes
  // the pointer is still on the cell, and leaving must clear the band again.
  QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier,
                    statusCell);
  QTRY_VERIFY_WITH_TIMEOUT(QApplication::focusWidget() != nullptr, 1000);
  if (auto *popup = QApplication::activePopupWidget()) {
    popup->hide();
  }
  QTRY_VERIFY_WITH_TIMEOUT(QApplication::activePopupWidget() == nullptr, 1000);
  QCoreApplication::processEvents();
  sendPointerMove(table->viewport(), statusCell);
  QTRY_COMPARE_WITH_TIMEOUT(table->hoveredRow(), row, 1000);
  QCoreApplication::sendEvent(table->viewport(), &leave);
  QCOMPARE(table->hoveredRow(), -1);

  // The action buttons are still cell widgets above the viewport: their own
  // enter tracks the row and their leave clears it.
  auto *actionsCell = table->cellWidget(row, kActionsColumn);
  QVERIFY(actionsCell);
  QEvent actionsEnter(QEvent::Enter);
  QCoreApplication::sendEvent(actionsCell, &actionsEnter);
  QCOMPARE(table->hoveredRow(), row);
  QCoreApplication::sendEvent(actionsCell, &leave);
  QCOMPARE(table->hoveredRow(), -1);

  // Choosing an action re-renders the row under the pointer; the band must not
  // outlive the pointer leaving the table afterwards.
  QVERIFY(activateWatchOrderStatus(table, row, kStatusColumn, 1));
  QCoreApplication::processEvents();
  QCoreApplication::sendEvent(table->viewport(), &leave);
  QTRY_COMPARE_WITH_TIMEOUT(table->hoveredRow(), -1, 1000);
}

// The hover band is painted by the table itself, so it must be gone from the
// pixels as soon as the pointer leaves the row.
void WatchlistDetailsTest::hoverOverlayLeavesNoColourBehind() {
  resetWatchOrders();
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem anime = makeShow(QStringLiteral("tt_hover_pixels"),
                             QStringLiteral("Hover Pixels"), 1, 2);
  anime.tags = {"ANIME"};
  WatchOrderStoredEntry first =
      makeOrderEntry(9920, QStringLiteral("Hover Pixels"), QStringLiteral("TV"),
                     QStringLiteral("2020-01-01"), WatchOrderSection::Main, 0,
                     anime.id, false, QStringLiteral("FINISHED"));
  first.statusState = QStringLiteral("not_started");
  first.statusText = QStringLiteral("Not started");
  WatchOrderStoredEntry second = makeOrderEntry(
      9921, QStringLiteral("Hover Pixels 2"), QStringLiteral("TV"),
      QStringLiteral("2021-01-01"), WatchOrderSection::Main, 0, QString(),
      false, QStringLiteral("FINISHED"));
  second.statusState = QStringLiteral("not_started");
  second.statusText = QStringLiteral("Not started");
  saveOrderRecord(anime.id, 9920, anime.title, {first, second});

  h.loadAndShowAndSelect({anime}, anime.id);
  auto *table = qobject_cast<CommonUi::TableWidget *>(
      h.showWatchOrderTable());
  QVERIFY(table);
  QVERIFY(table->hoverRowHighlight());

  constexpr int kStatusColumn = 4;
  constexpr int kActionsColumn = 5;
  const int row = 0;

  // A column without a cell widget, so the probe pixel is not covered.
  const QPoint probe(
      table->visualRect(table->model()->index(row, 0)).left() + 6,
      table->visualRect(table->model()->index(row, 0)).center().y());
  const auto pixels = [table](const QPoint &point) {
    return table->viewport()->grab().toImage().pixelColor(point);
  };

  const QColor plain = pixels(probe);
  sendPointerMove(
      table->viewport(),
      table->visualRect(table->model()->index(row, kStatusColumn)).center());
  QCOMPARE(table->hoveredRow(), row);
  QVERIFY2(pixels(probe) != plain, "the hover overlay was never painted");
  QEvent leave(QEvent::Leave);
  QCoreApplication::sendEvent(table->viewport(), &leave);
  QCOMPARE(pixels(probe), plain);

  // Same again with the pointer on the actions cell widget, which covers part
  // of the row from the viewport.
  auto *actionsCell = table->cellWidget(row, kActionsColumn);
  QVERIFY(actionsCell);
  QEvent actionsEnter(QEvent::Enter);
  QCoreApplication::sendEvent(actionsCell, &actionsEnter);
  QCOMPARE(table->hoveredRow(), row);
  QVERIFY2(pixels(probe) != plain,
           "the hover overlay was lost over a cell widget");
  QCoreApplication::sendEvent(actionsCell, &leave);
  QCOMPARE(table->hoveredRow(), -1);
  QCOMPARE(pixels(probe), plain);
}

void WatchlistDetailsTest::detailsUpToDateLabelDropsDuplicateSeasonInfo() {
  WatchlistCacheFileGuard cacheGuard;
  const QDate nextDate = QDate::currentDate().addDays(6);
  const qint64 airingAt =
      QDateTime(nextDate, QTime(12, 0), QTimeZone::UTC).toSecsSinceEpoch();

  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler =
      [airingAt](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == "GET" &&
        request.path.startsWith(QStringLiteral("/api/anime/airing"))) {
      return jsonResponse(QStringLiteral(R"json({
        "id": 90251,
        "title": "Example Series A Season 2",
        "status": "RELEASING",
        "episodes": null,
        "next": {"episode": 8, "airing_at": %1, "time_until_airing": 154093}
      })json")
                              .arg(airingAt)
                              .toUtf8());
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h(
      [&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());

  MediaItem show = makeShow(QStringLiteral("tt39123061"),
                            QStringLiteral("Example Series A"), 2, 2);
  show.tags = {"DRAMA", "ANIME", "ROMANCE"};
  show.status = QStringLiteral("Airing");
  show.lastAirDate = QStringLiteral("2026-10-29");
  show.completedAt = QDateTime::fromString(
      QStringLiteral("2026-11-06T16:28:32Z"), Qt::ISODate);
  QCOMPARE(show.priority(), 4);

  h.loadAndShowAndSelect({show}, show.id);
  auto *label = h.control<QLabel>("watchlistSeasons");
  QTRY_VERIFY_WITH_TIMEOUT(label->text().contains(QStringLiteral("Next ep 8")),
                           5000);

  const QDate airDate =
      QDateTime::fromSecsSinceEpoch(airingAt).toLocalTime().date();
  const int days = QDate::currentDate().daysTo(airDate);
  QVERIFY(days > 1);
  QCOMPARE(
      label->text(),
      QStringLiteral("Up to date: Season 2 aired - Next ep 8: in %1 days (%2)")
          .arg(days)
          .arg(airDate.toString(QStringLiteral("d MMM yyyy"))));
  QVERIFY(!label->text().contains(QStringLiteral("of 2")));
  QVERIFY(!label->text().contains(QStringLiteral("Latest aired")));
}

void WatchlistDetailsTest::detailsUsesDaemonDerivedPriority() {
  WatchlistCacheFileGuard cacheGuard;
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem show = makeShow(QStringLiteral("tt_derived_priority"),
                            QStringLiteral("Derived Priority Show"), 0, 1);
  show.hasDerivedEvaluation = true;
  show.derivedRuleId = QStringLiteral("rule_unwatched_series");
  show.derivedPriority = 0;
  show.derivedSortRank = 9;
  show.derivedBadgeText = QStringLiteral("DERIVED");
  show.derivedSubtitle = QStringLiteral("daemon subtitle");
  QCOMPARE(show.priority(), 3);

  h.loadAndShowAndSelect({show}, show.id);
  QCOMPARE(h.model->priorityFor(show), 0);
  auto *label = h.control<QLabel>("watchlistSeasons");
  QTRY_VERIFY_WITH_TIMEOUT(
      label->text().startsWith(QStringLiteral("NEW SEASON AVAILABLE")), 3000);
}

void WatchlistDetailsTest::addShowDialogRoutesAniListFormatToMatchingTab() {
  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  AddShowDialog dlg(&catalogue, {});
  dlg.show();
  QApplication::processEvents();

  auto *tabs = dlg.findChild<QTabWidget *>(QStringLiteral("addMediaTabs"));
  QVERIFY(tabs);

  dlg.setPredefinedQuery(QStringLiteral("Example Novel X"), QString(),
                         QStringLiteral("MANGA"));
  QCOMPARE(tabs->currentIndex(), 2);
  auto *mangaSearch =
      dlg.findChild<QLineEdit *>(QStringLiteral("addMediaSearchManga"));
  QVERIFY(mangaSearch);
  QCOMPARE(mangaSearch->text(), QStringLiteral("Example Novel X"));
  QCOMPARE(dlg.focusWidget(), mangaSearch);

  dlg.setPredefinedQuery(QStringLiteral("Example Novel Y"), QString(),
                         QStringLiteral("NOVEL"));
  QCOMPARE(tabs->currentIndex(), 3);
  auto *novelSearch =
      dlg.findChild<QLineEdit *>(QStringLiteral("addMediaSearchNovel"));
  QVERIFY(novelSearch);
  QCOMPARE(novelSearch->text(), QStringLiteral("Example Novel Y"));
  QCOMPARE(dlg.focusWidget(), novelSearch);

  dlg.setPredefinedQuery(QStringLiteral("Example Series F"), QString(),
                         QStringLiteral("TV"));
  QCOMPARE(tabs->currentIndex(), 0);
}

void WatchlistDetailsTest::goToMainTitleButtonNavigatesToLinkedParent() {
  QFile::remove(Config::defaultDataDir() +
                QStringLiteral("/watch_orders.json"));
  WidgetHarness h;
  QVERIFY(h.ready());
  auto *list = h.list;

  MediaItem main = makeShow("tt_main_title", "Franchise", 1, 2);
  MediaItem movie = makeMovie("tt_linked_movie", "Franchise Movie");

  WatchOrderRecord record;
  record.watchlistId = main.id;
  record.anilistId = 701;
  record.title = main.title;
  record.entries = {
      WatchOrderStoredEntry{
          AniListAnimeNode{701, 0, QStringLiteral("Franchise"), QString(),
                           QString(), QStringLiteral("TV"), 12, QString(),
                           QStringLiteral("2018-01-01"), QString()},
          WatchOrderSection::Main, 0, false, main.id},
      WatchOrderStoredEntry{
          AniListAnimeNode{702, 0, QStringLiteral("Franchise Movie"), QString(),
                           QString(), QStringLiteral("MOVIE"), 1, QString(),
                           QStringLiteral("2020-01-01"), QString()},
          WatchOrderSection::Main, 0, false, movie.id}};
  seedOrderRecord(record);

  h.loadAndShowAndSelect({main, movie}, movie.id);

  auto *goToMain = h.control<QPushButton>("watchlistGoToMainTitle");
  QVERIFY(goToMain->isVisible());
  QVERIFY(goToMain->text().contains(QStringLiteral("Go to main title")));
  QVERIFY(!goToMain->icon().isNull());

  goToMain->click();
  QApplication::processEvents();
  QCOMPARE(list->currentIndex().data(WatchlistModel::ImdbIdRole).toString(),
           main.id);
  QVERIFY(!goToMain->isVisible());
}

void WatchlistDetailsTest::synopsisHoverTooltipDisplay() {
  WidgetHarness h;
  auto &config = h.config;
  auto &widget = h.widget;
  QVERIFY(h.ready());

  MediaItem s = makeShow("tt_synopsis_test", "Synopsis MediaItem", 1, 2);
  s.synopsis = "A compelling drama exploring human nature.";
  QVERIFY(writeShowToDir(config.watchlistDir, s));

  auto *list = h.list;
  auto *poster = h.control<QLabel>("watchlistPoster");

  h.loadAndShow({s}, 0);

  QCOMPARE(poster->toolTip(),
           QStringLiteral("A compelling drama exploring human nature."));

  QEvent enterEvent(QEvent::Enter);
  QApplication::sendEvent(poster, &enterEvent);
  QTRY_VERIFY_WITH_TIMEOUT(
      widget.synopsisPopover() && widget.synopsisPopover()->isVisible(), 3000);

  QEvent leaveEvent(QEvent::Leave);
  QApplication::sendEvent(poster, &leaveEvent);
  QVERIFY(!widget.synopsisPopover()->isVisible());

  list->selectionModel()->clearSelection();
  list->setCurrentIndex(QModelIndex());
  QApplication::processEvents();
  QVERIFY(poster->toolTip().isEmpty());
}

void WatchlistDetailsTest::movieSynopsisFetchedFromOmdb() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  QHash<QString, int> refreshCount;
  server.responseHandler =
      [&refreshCount](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == "POST" && request.path.endsWith("/refresh")) {
      const QString id = request.path.section('/', 3, 3);
      MediaItem refreshed =
          makeMovie(id, id == "tt_omdb_test" ? "Guardians of the Galaxy: Vol. 2"
                                             : "Widget Movie Test");
      const int count = refreshCount[id]++;
      refreshed.synopsis =
          id == "tt_omdb_test"
              ? "The Guardians struggle to keep together as a team."
              : (count == 0 ? "A movie synopsis displayed on widget."
                            : "Updated refreshed movie plot.");
      return QJsonDocument(refreshed.toJsonObject())
          .toJson(QJsonDocument::Compact);
    }
    if (request.method == "GET" && (request.path == "/api/ignored" ||
                                    request.path == "/api/custom-order" ||
                                    request.path.startsWith("/api/items"))) {
      return "[]";
    }
    return "{}";
  };

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");

  MediaItem movie =
      makeMovie("tt_omdb_test", "Guardians of the Galaxy: Vol. 2");
  WatchlistClient client(config);
  client.cacheShows({movie});
  QSignalSpy spy(&client, &WatchlistClient::synopsisLoaded);
  client.ensureMovieSynopsis("tt_omdb_test");
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 3000);
  QCOMPARE(spy.first().at(0).toString(), QStringLiteral("tt_omdb_test"));
  QCOMPARE(
      spy.first().at(1).toString(),
      QStringLiteral("The Guardians struggle to keep together as a team."));
  QJsonObject cachedMovie;
  QVERIFY(readShowFromClient(&client, "tt_omdb_test", cachedMovie));
  QCOMPARE(
      cachedMovie.value("synopsis").toString(),
      QStringLiteral("The Guardians struggle to keep together as a team."));

  ImdbApi api;
  WatchlistClient widgetClientOwner(config);
  api.setWatchlistClient(&widgetClientOwner);
  WatchlistServices services(&widgetClientOwner, &api);
  WatchlistWidget widget(config, &services);
  widget.show();
  QApplication::processEvents();
  auto *widgetClient = &widgetClientOwner;
  auto *list = widget.findChild<QListView *>("watchlistItems");
  auto *poster = widget.findChild<QLabel *>(QStringLiteral("watchlistPoster"));
  QVERIFY(widgetClient);
  QVERIFY(list);
  QVERIFY(poster);
  MediaItem widgetMovie = makeMovie("tt_omdb_widget", "Widget Movie Test");
  TestSupport::emitShowsLoaded(*widgetClient, {widgetMovie});
  QCoreApplication::processEvents();
  widget.setSortByRecentlyWatched(false);
  list->setCurrentIndex(list->model()->index(0, 0));
  widgetClient->ensureMovieSynopsis("tt_omdb_widget");
  QTRY_COMPARE_WITH_TIMEOUT(
      poster->toolTip(),
      QStringLiteral("A movie synopsis displayed on widget."), 3000);

  auto *refreshDataBtn =
      widget.findChild<QPushButton *>("watchlistRefreshData");
  QVERIFY(refreshDataBtn);
  QVERIFY(refreshDataBtn->isEnabled());
  refreshDataBtn->click();
  QTRY_COMPARE_WITH_TIMEOUT(
      poster->toolTip(), QStringLiteral("Updated refreshed movie plot."), 3000);
}

void WatchlistDetailsTest::detailsBackgroundContextMenuUsesRowMenu() {
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem show = makeShow("tt_details_menu", "Details Menu Show", 1, 1);
  h.loadAndShowAndSelect({show}, show.id);
  auto *details = h.widget.findChild<ItemDetailsWidget *>();
  QVERIFY(details);
  QCOMPARE(details->currentImdbId(), show.id);

  const QModelIndex index =
      h.list->model()->index(TestSupport::rowOf(*h.list->model(), show.id), 0);
  QMenu *listMenu = h.widget.buildRowMenu(h.list, index, true);
  QMenu *detailsMenu = h.widget.buildRowMenuForItem(show.id, true);
  QStringList listActions;
  QStringList detailActions;
  for (QAction *action : listMenu->actions()) {
    listActions.append(action->text());
  }
  for (QAction *action : detailsMenu->actions()) {
    detailActions.append(action->text());
  }
  QCOMPARE(detailActions, listActions);
  delete listMenu;
  delete detailsMenu;

  // Right-clicking the empty area of the details pane asks for the row menu
  // of the title on display. Disconnect the real menu popup so the test does
  // not enter its nested event loop.
  QObject::disconnect(details, &ItemDetailsWidget::itemContextMenuRequested, nullptr,
                      nullptr);
  QSignalSpy requested(details, &ItemDetailsWidget::itemContextMenuRequested);
  auto *blankArea = h.control<QWidget>("watchlistActionColumn");
  QContextMenuEvent event(QContextMenuEvent::Mouse, QPoint(4, 4), QPoint(500, 600));
  QApplication::sendEvent(blankArea, &event);
  QCOMPARE(requested.count(), 1);
  QCOMPARE(requested.first().at(0).toString(), show.id);
  QCOMPARE(requested.first().at(1).toPoint(), QPoint(500, 600));
}

void WatchlistDetailsTest::detailsPanelActionColumnAndFramePreview() {
  WidgetHarness h;
  QVERIFY(h.ready());

  auto *markWatched = h.control<QPushButton>("watchlistMarkWatched");
  auto *stream = h.control<QPushButton>("watchlistStream");
  auto *imdb = h.control<QPushButton>("watchlistOpenImdb");
  auto *seriesGraph = h.control<QPushButton>("watchlistSeriesGraph");
  auto *remove = h.control<QPushButton>("watchlistDelete");
  auto *poster = h.control<QLabel>("watchlistPoster");
  auto *frame = h.control<QLabel>("watchlistLastFrame");
  auto *notes = h.control<QPlainTextEdit>("watchlistNotes");

  QWidget *column = markWatched->parentWidget();
  for (QPushButton *button : {stream, imdb, remove}) {
    QCOMPARE(button->parentWidget(), column);
  }
  // Primary "Mark as watched" and accent "Stream" lead the column; neutral
  // actions follow.
  auto *columnLayout = qobject_cast<QVBoxLayout *>(column->layout());
  QVERIFY(columnLayout);
  QCOMPARE(columnLayout->indexOf(stream), columnLayout->indexOf(markWatched) + 1);
  // The SeriesGraph button opens the dialog from inside the panel that hosts
  // the heatmap, so it is not part of the action column.
  QWidget *seriesGraphPanel =
      h.widget.findChild<QWidget *>("watchlistSeriesGraphPanel");
  QVERIFY(seriesGraphPanel);
  QCOMPARE(seriesGraph->parentWidget(), seriesGraphPanel);
  QCOMPARE(notes->lineWrapMode(), QPlainTextEdit::WidgetWidth);
  QVERIFY(!h.widget.findChild<QLineEdit *>("watchlistHistoryPath"));
  QVERIFY(!h.widget.findChild<QPushButton *>("watchlistPlayHistoryPath"));

  QFile historyFile(h.tempDir.filePath("last-played.mkv"));
  QVERIFY(historyFile.open(QIODevice::WriteOnly));
  historyFile.write("placeholder");
  historyFile.close();

  MediaItem unplayed = makeShow("tt1001003", "No History Show", 1, 2);
  MediaItem played = makeShow("tt1001004", "Played Show", 1, 2);
  played.lastWatchedPath = historyFile.fileName();
  played.lastWatchedPosition = 42.5;
  QImage posterArt(120, 240, QImage::Format_RGB32);
  posterArt.fill(Qt::black);
  const auto savePoster = [&](const QString &id) {
    const QString path =
        ImdbApi::posterCacheRoot() + "/" + id.toLower() + ".jpg";
    return QDir().mkpath(QFileInfo(path).absolutePath()) &&
           posterArt.save(path);
  };
  QVERIFY(savePoster(unplayed.id));
  QVERIFY(savePoster(played.id));
  h.loadAndShowAndSelect({unplayed, played}, unplayed.id);
  h.widget.refreshLocalRoots({h.tempDir.path()});
  QVERIFY(frame->isHidden());
  QVERIFY(!poster->pixmap().isNull());

  h.selectId(played.id);
  QWidget *frameAndNotes =
      h.widget.findChild<QWidget *>("watchlistFrameAndNotes");
  QVERIFY(seriesGraphPanel);
  QVERIFY(frameAndNotes);
  QCOMPARE(poster->height(), frameAndNotes->height());
  const int seriesGraphHeight = seriesGraphPanel->height();

  // The artwork keeps the fixed portrait crop and stays inside the label's
  // framed content area.
  const auto artworkUsesPortraitRatio = [poster]() {
    const QPixmap pixmap = poster->pixmap();
    if (pixmap.isNull()) {
      return false;
    }
    const QRect room = poster->contentsRect();
    return qAbs(pixmap.width() * 3 - pixmap.height() * 2) <= 2 &&
           pixmap.width() <= room.width() && pixmap.height() <= room.height();
  };

  const int windowWidth = h.widget.width();
  const int initialPosterWidth = poster->width();
  // The crop width follows the row height; widening the details pane alone
  // leaves that fixed 2:3 size alone.
  h.widget.resize(windowWidth + 480, h.widget.height());
  QApplication::processEvents();
  QCOMPARE(poster->width(), initialPosterWidth);
  QVERIFY(artworkUsesPortraitRatio());
  // Re-wrapping the synopsis hands the frame/notes column a different leftover
  // height; the poster fills whatever the column ends up with.
  const int widenedColumnHeight = frameAndNotes->height();
  QCOMPARE(poster->height(), widenedColumnHeight);

  h.widget.resize(h.widget.width(), h.widget.height() + 160);
  QApplication::processEvents();
  QCOMPARE(poster->height(), widenedColumnHeight);
  QCOMPARE(frameAndNotes->height(), widenedColumnHeight);
  QVERIFY(artworkUsesPortraitRatio());
  QVERIFY(seriesGraphPanel->height() >= seriesGraphHeight);

  auto *grip = frameAndNotes->findChild<CommonUi::ResizeGripHandle *>();
  QVERIFY(grip);
  const int windowHeight = h.widget.height();
  const int posterWidth = poster->width();
  const int artworkHeightBeforeDrag = poster->pixmap().height();
  const int notesHeightBeforeDrag = notes->height();
  const int columnHeightBeforeDrag = frameAndNotes->height();
  const QPoint dragStart =
      grip->mapToGlobal(QPoint(grip->width() / 2, grip->height() / 2));
  QMouseEvent dragPress(
      QEvent::MouseButtonPress, QPointF(grip->mapFromGlobal(dragStart)),
      QPointF(dragStart), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(grip, &dragPress);
  for (const int offset : {12, 28}) {
    const QPoint global = dragStart + QPoint(0, offset);
    QMouseEvent move(QEvent::MouseMove, QPointF(grip->mapFromGlobal(global)),
                     QPointF(global), Qt::NoButton, Qt::LeftButton,
                     Qt::NoModifier);
    QApplication::sendEvent(grip, &move);
  }
  // The grip raises the notes' minimum height, so the notes and the poster
  // column they sit in both grow by the drag delta once the layout settles.
  // The window only follows when it is already at its minimum size.
  QTRY_COMPARE_WITH_TIMEOUT(notes->height(), notesHeightBeforeDrag + 28, 2000);
  QTRY_COMPARE_WITH_TIMEOUT(frameAndNotes->height(),
                            columnHeightBeforeDrag + 28, 2000);
  QCOMPARE(poster->height(), frameAndNotes->height());
  QVERIFY(poster->width() > posterWidth);
  QVERIFY(artworkUsesPortraitRatio());
  QVERIFY(poster->pixmap().height() > artworkHeightBeforeDrag);
  QVERIFY(h.widget.height() >= windowHeight);
  QVERIFY(h.widget.height() <= windowHeight + 28);
  const QPoint growEnd = dragStart + QPoint(0, 28);
  QMouseEvent dragRelease(
      QEvent::MouseButtonRelease, QPointF(grip->mapFromGlobal(growEnd)),
      QPointF(growEnd), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(grip, &dragRelease);

  const QPoint shrinkStart =
      grip->mapToGlobal(QPoint(grip->width() / 2, grip->height() / 2));
  QMouseEvent shrinkPress(
      QEvent::MouseButtonPress, QPointF(grip->mapFromGlobal(shrinkStart)),
      QPointF(shrinkStart), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(grip, &shrinkPress);
  const QPoint shrinkEnd = shrinkStart + QPoint(0, -28);
  QMouseEvent shrinkMove(
      QEvent::MouseMove, QPointF(grip->mapFromGlobal(shrinkEnd)),
      QPointF(shrinkEnd), Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(grip, &shrinkMove);
  QTRY_COMPARE_WITH_TIMEOUT(notes->height(), notesHeightBeforeDrag, 2000);
  QTRY_COMPARE_WITH_TIMEOUT(frameAndNotes->height(), columnHeightBeforeDrag,
                            2000);
  QCOMPARE(poster->height(), columnHeightBeforeDrag);
  QCOMPARE(poster->width(), initialPosterWidth);
  QVERIFY(artworkUsesPortraitRatio());
  QVERIFY(h.widget.height() >= windowHeight);
  QMouseEvent shrinkRelease(
      QEvent::MouseButtonRelease, QPointF(grip->mapFromGlobal(shrinkEnd)),
      QPointF(shrinkEnd), Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
  QApplication::sendEvent(grip, &shrinkRelease);

  QTRY_VERIFY_WITH_TIMEOUT(frame->isVisible(), 5000);
  QVERIFY(frame->toolTip().isEmpty());
  QCOMPARE(frame->cursor().shape(), Qt::PointingHandCursor);
  QCOMPARE(notes->width(), frame->width());

  const QPoint posterPos = poster->mapTo(&h.widget, QPoint(0, 0));
  const QPoint columnPos = column->mapTo(&h.widget, QPoint(0, 0));
  const QPoint framePos = frame->mapTo(&h.widget, QPoint(0, 0));
  const QPoint notesPos = notes->mapTo(&h.widget, QPoint(0, 0));
  QVERIFY(posterPos.x() < framePos.x());
  QVERIFY(framePos.x() < columnPos.x());
  const int frameBottom = framePos.y() + frame->height();
  QVERIFY(notesPos.y() >= frameBottom);

  QTRY_COMPARE_WITH_TIMEOUT(frame->text(),
                            QFileInfo(historyFile.fileName()).fileName(), 5000);
  QVERIFY(!frame->wordWrap());
  QVERIFY(frame->fontMetrics().horizontalAdvance(frame->text()) <=
          frame->contentsRect().width());

  QSignalSpy playSpy(&h.widget, &WatchlistWidget::playLocalFileRequested);
  QVERIFY(playSpy.isValid());
  QTest::mouseClick(frame, Qt::LeftButton);
  QCOMPARE(playSpy.count(), 1);
  QCOMPARE(playSpy.first().at(0).toString(), historyFile.fileName());
  QCOMPARE(playSpy.first().at(1).toString(), played.id);
  QVERIFY(!h.widget.isMediaTreePopupVisible());
}

void WatchlistDetailsTest::frameHoverPopoverShowsThePlayedPath() {
  WidgetHarness h;
  QVERIFY(h.ready());
  auto *details = h.widget.findChild<ItemDetailsWidget *>();
  QVERIFY(details);
  QVERIFY(details->framePathPopover());
  auto *frame = h.control<QLabel>("watchlistLastFrame");
  const QString played = h.tempDir.filePath("Hover Played.mkv");
  QVERIFY(writeTestFile(played));
  MediaItem local = makeShow("tt_frame_hover_local", "Hover Local", 1, 1);
  local.lastWatchedAt = QDateTime::currentDateTimeUtc();
  local.lastWatchedPath = played;
  MediaItem torrent = makeShow("tt_frame_hover_stream", "Hover Stream", 1, 1);
  torrent.torrentLastWatchedAt = QDateTime::currentDateTimeUtc().addSecs(60);
  torrent.torrentLastWatchedPath =
      QStringLiteral("Show/Season 1/Hover Stream S01E02.mkv");
  torrent.torrentLastWatchedHash = QString(40, QLatin1Char('a'));
  torrent.torrentLastWatchedSource = QStringLiteral("magnet:?xt=urn:btih:%1")
                                         .arg(torrent.torrentLastWatchedHash);
  torrent.torrentLastWatchedFileID = 2;
  h.loadAndShowAndSelect({local, torrent}, local.id);
  QTRY_VERIFY_WITH_TIMEOUT(frame->isVisible(), 5000);
  QVERIFY(!details->framePathPopover()->isVisible());
  QEvent enter(QEvent::Enter);
  QApplication::sendEvent(frame, &enter);
  QTRY_VERIFY_WITH_TIMEOUT(details->framePathPopover()->isVisible(), 3000);
  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(frame, &leave);
  QVERIFY(!details->framePathPopover()->isVisible());
  h.selectId(torrent.id);
  QTRY_VERIFY_WITH_TIMEOUT(frame->isVisible(), 5000);
  QVERIFY(!details->framePathPopover()->isVisible());
  QApplication::sendEvent(frame, &enter);
  QTRY_VERIFY_WITH_TIMEOUT(details->framePathPopover()->isVisible(), 3000);
  QApplication::sendEvent(frame, &leave);
  QVERIFY(!details->framePathPopover()->isVisible());
}

void WatchlistDetailsTest::relatedButtonVisibilityForVideoTitles() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == "GET" &&
        request.path == QStringLiteral("/api/titles/tt_related_show/related?cache_only=true")) {
      return jsonResponse(QByteArrayLiteral(
          R"json([{"id":"tt_related_old","title":"Old Relation","relation":"sequel","year":2019,"type":"movie","release_date":"2019-10-11"},{"id":"tt_related_future","title":"Upcoming Relation","relation":"spinoff","year":2099,"type":"tv","release_date":"2099-12-31"}])json"));
    }
    if (request.method == "GET" && request.path.endsWith(QStringLiteral("/related"))) {
      return jsonResponse("[]");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };
  WidgetHarness h(
      [&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  auto &widget = h.widget;
  QVERIFY(h.ready());

  MediaItem show = makeShow("tt_related_show", "Example Series A", 1, 2);
  MediaItem movie = makeMovie("tt_related_movie", "Example Novel C");
  MediaItem animeShow = makeShow("tt_related_anime", "Example Series F", 1, 1);
  animeShow.tags = {"ANIME"};
  MediaItem book = makeBook("ol:OL1W", "Example Novel C");
  MediaItem game = makeGame("igdb:1", "Example Novel C");

  widget.show();
  QApplication::processEvents();

  auto *relatedBtn = h.control<QPushButton>("watchlistRelated");
  auto *recsBtn = h.control<QPushButton>("watchlistAnimeRecs");

  h.loadAndShow({show, movie, animeShow, book, game}, -1);

  // Drive the details pane by id: the list's category filter hides books and
  // games, and the visibility rule is what this test covers.
  auto *details = h.widget.findChild<ItemDetailsWidget *>();
  QVERIFY(details);

  details->setItemById(show.id);
  QTRY_VERIFY_WITH_TIMEOUT(relatedBtn->text() == QStringLiteral("Related (2)"), 3000);
  QVERIFY(relatedBtn->isVisible());
  QVERIFY(relatedBtn->isEnabled());
  // The button uses the daemon's full related-title list, including future
  // releases that the separate "Related items:" feed will not admit.
  QVERIFY(!recsBtn->isVisible());
  QCOMPARE(daemon.requestCount("GET", "/api/titles/tt_related_show/related?cache_only=true"),
           1);
  details->setItemById(movie.id);
  QApplication::processEvents();
  QVERIFY(relatedBtn->isVisible());
  QVERIFY(!relatedBtn->isEnabled());
  QCOMPARE(relatedBtn->text(), QStringLiteral("Related"));

  details->setItemById(animeShow.id);
  QApplication::processEvents();
  QVERIFY(!relatedBtn->isVisible());
  QVERIFY(!relatedBtn->isEnabled());
  QVERIFY(recsBtn->isVisible());

  details->setItemById(book.id);
  QApplication::processEvents();
  QVERIFY(!relatedBtn->isVisible());

  details->setItemById(game.id);
  QApplication::processEvents();
  QVERIFY(!relatedBtn->isVisible());
}

void WatchlistDetailsTest::relatedTitlesCacheLoadsOffTheGuiCall() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == "GET" &&
        request.path ==
            QStringLiteral("/api/titles/tt_async_related/related?cache_only=true")) {
      return jsonResponse(QByteArrayLiteral(
          R"json([{"id":"tt_async_one","title":"One","relation":"sequel","year":2020,"type":"movie"},{"id":"tt_async_two","title":"Two","relation":"prequel","year":2019,"type":"movie"}])json"));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  Config config;
  config.watchlistApiUrl = daemon.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");
  WatchlistClient client(config);
  CatalogueController catalogue(&client);

  // The synchronous accessor only reports memory; loading asks the daemon and
  // announces the result on the client.
  QVERIFY(catalogue.cachedRelatedTitles(QStringLiteral("tt_async_related")).isEmpty());
  QSignalSpy loaded(&catalogue, &CatalogueController::relatedTitlesCacheLoaded);
  QVERIFY(loaded.isValid());
  catalogue.loadCachedRelatedTitles(QStringLiteral("tt_async_related"));
  QTRY_COMPARE_WITH_TIMEOUT(
      catalogue.cachedRelatedTitles(QStringLiteral("tt_async_related")).size(), 2, 3000);
  QCOMPARE(loaded.size(), 1);
  QCOMPARE(catalogue.cachedRelatedTitles(QStringLiteral("tt_async_related")).first().id,
           QStringLiteral("tt_async_one"));
  const int requests = daemon.requestCount(
      "GET", "/api/titles/tt_async_related/related?cache_only=true");
  QCOMPARE(requests, 1);
  // A second request for the same loaded id does not re-emit or refetch.
  catalogue.loadCachedRelatedTitles(QStringLiteral("tt_async_related"));
  QTest::qWait(50);
  QCOMPARE(loaded.size(), 1);
  QCOMPARE(daemon.requestCount("GET",
                               "/api/titles/tt_async_related/related?cache_only=true"),
           requests);
}

void WatchlistDetailsTest::relatedTitlesCacheReloadsAnEvictedSidecar() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  const QString targetId = QStringLiteral("tt_evict_target");
  daemon.responseHandler =
      [targetId](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == QStringLiteral("GET") &&
        request.path ==
            QStringLiteral("/api/titles/%1/related?cache_only=true").arg(targetId)) {
      return jsonResponse(QByteArrayLiteral(
          R"json([{"id":"tt_evict_one","title":"One","relation":"sequel","year":2020,"type":"movie"}])json"));
    }
    if (request.method == QStringLiteral("GET") &&
        request.path.contains(QStringLiteral("/related"))) {
      return jsonResponse("[]");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  Config config;
  config.watchlistApiUrl = daemon.apiUrl();
  config.watchlistDir = tempDir.filePath(QStringLiteral("watchlist"));
  WatchlistClient client(config);
  CatalogueController catalogue(&client);

  QSignalSpy loaded(&catalogue, &CatalogueController::relatedTitlesCacheLoaded);
  catalogue.loadCachedRelatedTitles(targetId);
  QTRY_COMPARE_WITH_TIMEOUT(catalogue.cachedRelatedTitles(targetId).size(), 1, 3000);
  QCOMPARE(loaded.size(), 1);

  // Fill the 64-entry LRU with other titles so the cached entry is evicted;
  // its negative-lookup memo must not hide it from a later load.
  for (int i = 0; i < 64; ++i) {
    bool finished = false;
    bool succeeded = false;
    catalogue.fetchRelatedTitles(
        QStringLiteral("tt_evict_%1").arg(i),
        [&finished, &succeeded](bool ok, const QList<RelatedTitle> &,
                                const CommonUi::ApiErrorInfo &) {
          succeeded = ok;
          finished = true;
        });
    QTRY_VERIFY_WITH_TIMEOUT(finished, 3000);
    QVERIFY(succeeded);
  }
  QVERIFY(catalogue.cachedRelatedTitles(targetId).isEmpty());

  catalogue.loadCachedRelatedTitles(targetId);
  QTRY_COMPARE_WITH_TIMEOUT(catalogue.cachedRelatedTitles(targetId).size(), 1, 3000);
  QCOMPARE(loaded.size(), 2);
}

void WatchlistDetailsTest::relatedTitlesCacheRetriesTransientFailures() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  const QString targetId = QStringLiteral("tt_retry_related");
  int requests = 0;
  daemon.responseHandler =
      [targetId, &requests](const MockHttpServer::Request &request) -> QByteArray {
        if (request.method == QStringLiteral("GET") &&
            request.path ==
                QStringLiteral("/api/titles/%1/related?cache_only=true").arg(targetId)) {
          ++requests;
          if (requests == 1) {
            return httpResponse(503, "Service Unavailable", QByteArray());
          }
          return jsonResponse(QByteArrayLiteral(
              R"json([{"id":"tt_retry_one","title":"One","relation":"sequel","year":2020,"type":"movie"}])json"));
        }
        return httpResponse(404, "Not Found", QByteArray());
      };

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  Config config;
  config.watchlistApiUrl = daemon.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");
  WatchlistClient client(config);
  CatalogueController catalogue(&client);
  QSignalSpy loaded(&catalogue, &CatalogueController::relatedTitlesCacheLoaded);

  catalogue.loadCachedRelatedTitles(targetId);
  QTRY_COMPARE_WITH_TIMEOUT(requests, 1, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(!client.hasCachedRelatedTitles(targetId), 3000);
  QCOMPARE(loaded.size(), 0);
  QVERIFY(catalogue.cachedRelatedTitles(targetId).isEmpty());

  // A 5xx answer is transient, so scrolling again retries the load.
  catalogue.loadCachedRelatedTitles(targetId);
  QTRY_COMPARE_WITH_TIMEOUT(catalogue.cachedRelatedTitles(targetId).size(), 1, 3000);
  QCOMPARE(requests, 2);
  QCOMPARE(loaded.size(), 1);
}

void WatchlistDetailsTest::relatedTitlesCacheMemoizesAnsweredFailures() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  const QString targetId = QStringLiteral("tt_answered_related");
  int requests = 0;
  daemon.responseHandler =
      [targetId, &requests](const MockHttpServer::Request &request) -> QByteArray {
        if (request.method == QStringLiteral("GET") &&
            request.path ==
                QStringLiteral("/api/titles/%1/related?cache_only=true").arg(targetId)) {
          ++requests;
          return httpResponse(400, "Bad Request", QByteArray());
        }
        return httpResponse(404, "Not Found", QByteArray());
      };

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  Config config;
  config.watchlistApiUrl = daemon.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");
  WatchlistClient client(config);
  CatalogueController catalogue(&client);
  QSignalSpy loaded(&catalogue, &CatalogueController::relatedTitlesCacheLoaded);

  catalogue.loadCachedRelatedTitles(targetId);
  QTRY_COMPARE_WITH_TIMEOUT(requests, 1, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(!client.hasCachedRelatedTitles(targetId), 3000);
  QCOMPARE(loaded.size(), 0);

  // A definitive 4xx answer is memoized: no repeated request per scroll.
  catalogue.loadCachedRelatedTitles(targetId);
  QTest::qWait(100);
  QCOMPARE(requests, 1);
  QCOMPARE(loaded.size(), 0);
}

void WatchlistDetailsTest::relatedTitlesCacheRejectsWrongShapedBodies() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  const QString targetId = QStringLiteral("tt_shape_related");
  int requests = 0;
  daemon.responseHandler =
      [targetId, &requests](const MockHttpServer::Request &request) -> QByteArray {
        if (request.method == QStringLiteral("GET") &&
            request.path ==
                QStringLiteral("/api/titles/%1/related?cache_only=true").arg(targetId)) {
          ++requests;
          return jsonResponse(QByteArrayLiteral(R"json({"not":"an array"})json"));
        }
        return httpResponse(404, "Not Found", QByteArray());
      };

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  Config config;
  config.watchlistApiUrl = daemon.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");
  WatchlistClient client(config);
  CatalogueController catalogue(&client);
  QSignalSpy loaded(&catalogue, &CatalogueController::relatedTitlesCacheLoaded);

  catalogue.loadCachedRelatedTitles(targetId);
  QTRY_COMPARE_WITH_TIMEOUT(requests, 1, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(!client.hasCachedRelatedTitles(targetId), 3000);
  QCOMPARE(loaded.size(), 0);
  QVERIFY(catalogue.cachedRelatedTitles(targetId).isEmpty());
}

void WatchlistDetailsTest::relatedTitleCardsRouteAddAndOpen() {
  RelatedTitle sequel{"tt9243946", "El Camino", "sequel", 2019,
                      "movie",     QString(),   QString()};
  RelatedTitleCard untrackedCard(sequel, nullptr);
  QCOMPARE(untrackedCard.isInWatchlist(), false);
  QCOMPARE(untrackedCard.relationLabel()->text(), QStringLiteral("SEQUEL"));
  QCOMPARE(untrackedCard.primaryButton()->objectName(),
           QStringLiteral("relatedAddBtn"));

  bool addRequested = false;
  QString addedId;
  QObject::connect(&untrackedCard, &RelatedTitleCard::addRequested,
                   [&](const RelatedTitle &title) {
                     addRequested = true;
                     addedId = title.id;
                   });
  untrackedCard.primaryButton()->click();
  QVERIFY(addRequested);
  QCOMPARE(addedId, QStringLiteral("tt9243946"));

  MediaItem tracked = makeMovie("tt9243946", "El Camino", /*watched=*/true);
  RelatedTitleCard trackedCard(sequel, &tracked);
  QCOMPARE(trackedCard.isInWatchlist(), true);
  QVERIFY(trackedCard.statusLabel());
  QCOMPARE(trackedCard.statusLabel()->text(), QStringLiteral("Watched"));
  QCOMPARE(trackedCard.primaryButton()->objectName(),
           QStringLiteral("relatedGoBtn"));

  bool openRequested = false;
  QString openedId;
  QObject::connect(&trackedCard, &RelatedTitleCard::openRequested,
                   [&](const QString &id) {
                     openRequested = true;
                     openedId = id;
                   });
  trackedCard.primaryButton()->click();
  QVERIFY(openRequested);
  QCOMPARE(openedId, QStringLiteral("tt9243946"));
}

void WatchlistDetailsTest::relatedAddButtonUsesSuccessStyleVariant() {
  // The fill comes from the shared style, so the application has to run with it
  // before the button is painted.
  CommonUi::applyTheme(qApp);
  RelatedTitle sequel{"tt9243946", "El Camino", "sequel", 2019,
                      "movie",     QString(),   QString()};
  MediaItem source = makeMovie("tt1160419", "Example Novel C");
  RelatedTitlesDialog dialog(source, {}, nullptr);
  dialog.setRelatedTitles({sequel});
  dialog.resize(1080, 700);
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));
  QTRY_COMPARE_WITH_TIMEOUT(dialog.cards().size(), 1, 2000);

  auto *button = dialog.cards().first()->primaryButton();
  QVERIFY(button);
  QVERIFY(button->isEnabled());
  QVERIFY(!button->text().isEmpty());
  QVERIFY(!button->icon().isNull());
  QVERIFY(CommonUi::styleVariant(button) == CommonUi::StyleVariant::Success);
  QVERIFY(!button->grab().toImage().isNull());
}

void WatchlistDetailsTest::relatedCardsShowIMDbScoreWithCompactVotes() {
  const auto metaText = [](const RelatedTitle &title) {
    RelatedTitleCard card(title, nullptr);
    auto *label = card.findChild<QLabel *>(QStringLiteral("relatedMetaLabel"));
    return label ? label->text() : QString();
  };
  const auto scoreText = [](const RelatedTitle &title) {
    RelatedTitleCard card(title, nullptr);
    auto *badge = card.findChild<QLabel *>(QStringLiteral("relatedScoreLabel"));
    return badge ? badge->text() : QString();
  };

  RelatedTitle thousands{"tt9243946", "El Camino", "sequel", 2019, "movie",
                         QString(),   QString(),   9.3,      13011};
  QCOMPARE(metaText(thousands), QStringLiteral("2019  •  Movie"));
  QCOMPARE(scoreText(thousands), QStringLiteral("9.3 (13K)"));

  RelatedTitle millions{"tt1000001", "A Big One", "prequel", 2020,   "tv",
                        QString(),   QString(),   5.0,       1234567};
  QCOMPARE(metaText(millions), QStringLiteral("2020  •  TV"));
  QCOMPARE(scoreText(millions), QStringLiteral("5.0 (1M)"));

  RelatedTitle game{"tt1000004", "A Game",  "sequel", 2023,
                    "game",      QString(), QString()};
  QCOMPARE(metaText(game), QStringLiteral("2023  •  Game"));
  QVERIFY(scoreText(game).isEmpty());

  RelatedTitle shortFilm{"tt1000005", "A Short", "prequel", 2022,
                         "short",     QString(), QString()};
  QCOMPARE(metaText(shortFilm), QStringLiteral("2022  •  Short"));

  RelatedTitle video{"tt1000007", "A Video", "franchise", 2001,
                     "video",     QString(), QString()};
  QCOMPARE(metaText(video), QStringLiteral("2001  •  Video"));

  RelatedTitle hundreds{"tt1000002", "A Small One", "franchise", 1999, "movie",
                        QString(),   QString(),     4.4,         945};
  QCOMPARE(metaText(hundreds), QStringLiteral("1999  •  Movie"));
  QCOMPARE(scoreText(hundreds), QStringLiteral("4.4 (945)"));

  // OMDb has no score: the row stays year and type only.
  RelatedTitle unscored{"tt1000003", "Unscored", "franchise", 1999,
                        "movie",     QString(),  QString()};
  QCOMPARE(metaText(unscored), QStringLiteral("1999  •  Movie"));
  QVERIFY(scoreText(unscored).isEmpty());

  RelatedTitle unknown{"tt1000006", "Unknown", "franchise", 1998,
                       "podcast",   QString(), QString()};
  QCOMPARE(metaText(unknown), QStringLiteral("1998"));

  // The score sits in the shared score palette, inked to stay readable on it.
  RelatedTitleCard scored(thousands, nullptr);
  scored.show();
  QVERIFY(QTest::qWaitForWindowExposed(&scored));
  auto *badge = scored.findChild<QLabel *>(QStringLiteral("relatedScoreLabel"));
  QVERIFY(badge);
  const QColor ink = badge->palette().color(QPalette::WindowText);
  const QColor fill =
      badge->property(CommonUi::StyleProperties::Fill).value<QColor>();
  QVERIFY(ink.isValid());
  QVERIFY(fill.isValid());
  QVERIFY(ink != fill);
}

void WatchlistDetailsTest::
    relatedTitlesDialogKeepsWindowHeightAndContentsCompact() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseDelayMs = 1000;
  daemon.responseHandler = [](const MockHttpServer::Request &) {
    return jsonResponse("[]");
  };

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  Config config;
  config.watchlistApiUrl = daemon.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");
  WatchlistClient client(config);
  CatalogueController catalogue(&client);
  MediaItem source = makeMovie("tt1160419", "Example Novel C");
  QWidget mainWindow;
  mainWindow.resize(1200, 900);
  RelatedTitlesDialog dialog(source, {}, &catalogue, &mainWindow);
  dialog.show();

  QCOMPARE(dialog.height(), 720);
  QTRY_VERIFY_WITH_TIMEOUT(
      daemon.requestCount("GET", "/api/titles/tt1160419/related") > 0, 1000);
  QTRY_VERIFY_WITH_TIMEOUT(dialog.emptyState()->isVisible(), 2500);
  QCOMPARE(dialog.height(), 720);

  // The empty state fills the space the cards would own, so the answer never
  // collapses the panel to its own content height.
  QPushButton *closeButton = nullptr;
  for (QPushButton *button : dialog.findChildren<QPushButton *>()) {
    if (button->text() == QStringLiteral("Close")) {
      closeButton = button;
      break;
    }
  }
  QVERIFY(closeButton);
  const int emptyBottom =
      dialog.emptyState()
          ->mapTo(&dialog, QPoint(0, dialog.emptyState()->height()))
          .y();
  const int closeTop = closeButton->mapTo(&dialog, QPoint(0, 0)).y();
  const int gap = closeTop - emptyBottom;
  QVERIFY2(
      gap >= 0 && gap <= 40,
      qPrintable(QStringLiteral("Empty state left %1px below it").arg(gap)));
}

void WatchlistDetailsTest::relatedTitlesDialogShowsAndFiltersRelations() {
  MediaItem source = makeMovie("tt1160419", "Example Novel C");
  MediaItem tracked = makeMovie("tt9243946", "El Camino", /*watched=*/true);

  RelatedTitlesDialog dialog(source, {tracked}, nullptr);
  dialog.setRelatedTitles({
      {"tt9243946", "El Camino", "sequel", 2019, "movie", QString(), QString()},
      {"tt9000002", "Example Series B Side Story", "spinoff", 0, "tv",
       QString(), QString()},
      {"tt999", "Franchise Entry", "franchise", 2000, "movie", QString(),
       QString()},
  });

  const auto cards = dialog.cards();
  QCOMPARE(cards.size(), 3);
  QVERIFY(cards[0]->isInWatchlist());
  auto *header = cards[0]->findChild<CommonUi::MediaHeaderPanel *>();
  QVERIFY(header);
  QCOMPARE(header->posterHeight(), 266);
  QCOMPARE(header->posterFixedWidth(), 188);
  QVERIFY(!header->isSynopsisVisible());
  QCOMPARE(cards[0]->primaryButton()->objectName(),
           QStringLiteral("relatedGoBtn"));
  QCOMPARE(cards[1]->primaryButton()->objectName(),
           QStringLiteral("relatedAddBtn"));
  QVERIFY(dialog.emptyState()->isHidden());

  auto *story =
      dialog.findChild<QPushButton *>(QStringLiteral("relatedFilterStory"));
  QVERIFY(story);
  story->click();
  const auto storyCards = dialog.cards();
  QCOMPARE(storyCards.size(), 1);
  QCOMPARE(storyCards[0]->relatedTitle().id, QStringLiteral("tt9243946"));

  auto *universe =
      dialog.findChild<QPushButton *>(QStringLiteral("relatedFilterUniverse"));
  QVERIFY(universe);
  universe->click();
  const auto universeCards = dialog.cards();
  QCOMPARE(universeCards.size(), 1);
  QCOMPARE(universeCards[0]->relatedTitle().id, QStringLiteral("tt999"));
}

void WatchlistDetailsTest::
    relatedTitlesDialogPaintsCachedResultsBeforeRefetching() {
  WatchlistCacheFileGuard cacheGuard;
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  daemon.responseHandler = [](const MockHttpServer::Request &) {
    return jsonResponse(QByteArrayLiteral(
        R"json([{"id":"tt9243946","title":"El Camino","relation":"sequel","year":2019,"type":"movie"}])json"));
  };
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  Config config;
  config.watchlistApiUrl = daemon.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");
  WatchlistClient client(config);
  CatalogueController catalogue(&client);
  MediaItem source = makeMovie("tt1160419", "Example Novel C");

  RelatedTitlesDialog first(source, {}, &catalogue, nullptr);
  QTRY_COMPARE_WITH_TIMEOUT(first.cards().size(), 1, 3000);

  // A reopened dialog paints the answer this session already has, before the
  // now-slowed daemon answers the refresh it still sends.
  daemon.responseDelayMs = 2000;
  RelatedTitlesDialog second(source, {}, &catalogue, nullptr);
  const auto cachedCards = second.cards();
  QCOMPARE(cachedCards.size(), 1);
  QCOMPARE(cachedCards[0]->relatedTitle().id, QStringLiteral("tt9243946"));
  auto *status =
      second.findChild<QLabel *>(QStringLiteral("relatedDialogStatus"));
  QVERIFY(status);
  QVERIFY(status->isHidden());
  QTRY_VERIFY_WITH_TIMEOUT(
      daemon.requestCount("GET", "/api/titles/tt1160419/related") >= 2, 3000);
}

void WatchlistDetailsTest::
    relatedTitlesDialogPanelFillsTheSpaceBelowTheFilters() {
  MediaItem source = makeMovie("tt1160419", "Example Novel C");
  RelatedTitlesDialog dialog(source, {}, nullptr);
  dialog.setRelatedTitles({
      {"tt9243946", "El Camino", "sequel", 2019, "movie", QString(), QString()},
      {"tt9000002", "Example Series B Side Story", "spinoff", 0, "tv",
       QString(), QString()},
      {"tt1856101", "Blade Runner 2049", "franchise", 2017, "movie", QString(),
       QString()},
      {"tt999", "Franchise Entry", "franchise", 2000, "movie", QString(),
       QString()},
  });
  dialog.show();
  QApplication::processEvents();

  auto *scroll =
      dialog.findChild<QScrollArea *>(QStringLiteral("relatedTitlesScroll"));
  QVERIFY(scroll && scroll->isVisible());
  QPushButton *closeButton = nullptr;
  for (QPushButton *button : dialog.findChildren<QPushButton *>()) {
    if (button->text() == QStringLiteral("Close")) {
      closeButton = button;
      break;
    }
  }
  QVERIFY(closeButton);

  const int scrollBottom =
      scroll->mapTo(&dialog, QPoint(0, scroll->height())).y();
  const int closeTop = closeButton->mapTo(&dialog, QPoint(0, 0)).y();
  const int gap = closeTop - scrollBottom;
  QVERIFY2(
      gap >= 0 && gap <= 40,
      qPrintable(QStringLiteral("Cards panel left %1px below it").arg(gap)));
  QVERIFY2(scroll->height() > dialog.height() / 2,
           qPrintable(QStringLiteral("Cards panel height was %1 of %2")
                          .arg(scroll->height())
                          .arg(dialog.height())));
}

QTEST_MAIN(WatchlistDetailsTest)
#include "watchlist_details_test.moc"
