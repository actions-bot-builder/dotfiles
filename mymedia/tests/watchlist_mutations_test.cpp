// Regression tests for server-acknowledged watchlist changes, trash/restore
// semantics, and the visible state that follows a mutation.
#include "mock_http_server.h"
#include "test_environment.h"
#include "support/test_support.h"
#include "support/widget_harness.h"
#include "catalogue/addshowdialog.h"
#include "core/config.h"
#include "catalogue/imdbapi.h"
#include "watchlist/view/itemdetailswidget.h"
#include "core/models.h"
#include "api/watchlistclient.h"
#include "watchlist/view/watchlistdelegate.h"
#include "watchlist/model/watchlistmodel.h"
#include "watchlist/controller/watchlistservices.h"
#include "watchlist/view/watchlistwidget.h"
#include <common-qt/button_group.h>
#include <common-qt/small_button.h>
#include <common-qt/tag_chip_editor.h>
#include <common-qt/theme.h>
#include <common-qt/undo_toast.h>
#include <common-qt/widgets.h>
#include <QSignalSpy>
#include <QDialog>
#include <QListWidget>
#include <QSpinBox>
#include <QPushButton>
#include <QtTest>

namespace {

void installAddDialogAutoConfirm(ImdbApi &api, const QString &imdbId, const QString &title,
                                 const QString &type, bool isMovie, bool markConsumed = false) {
  QTimer::singleShot(0, [&api, imdbId, title, type, isMovie, markConsumed]() {
    AddShowDialog *dialog = nullptr;
    for (QWidget *topLevel : QApplication::topLevelWidgets()) {
      if ((dialog = qobject_cast<AddShowDialog *>(topLevel))) {
        break;
      }
    }
    if (!dialog) {
      return;
    }
    ImdbSearchResult result;
    result.imdbId = imdbId;
    result.title = title;
    result.type = type;
    result.isMovie = isMovie;
    emit api.searchCompleted({result});
    if (markConsumed) {
      for (QCheckBox *check : dialog->findChildren<QCheckBox *>()) {
        if (check->text() == "Watched") {
          check->setChecked(true);
          break;
        }
      }
    }
    for (QPushButton *button : dialog->findChildren<QPushButton *>()) {
      if (button->text() == "Add to Watchlist") {
        button->click();
        break;
      }
    }
    dialog->reject();
  });
}

void serveMockItems(MockHttpServer &server, const QList<MediaItem> &items) {
  server.responseHandler = [items](const MockHttpServer::Request &request) {
    if (request.method == "GET" && request.path.startsWith("/api/items")) {
      QJsonArray array;
      for (const MediaItem &item : items) {
        array.append(item.toJsonObject());
      }
      return jsonResponse(QJsonDocument(array).toJson(QJsonDocument::Compact));
    }
    return httpResponse(200, "OK", "{}");
  };
}

} // namespace

class WatchlistMutationsTest : public QObject, public TestEnvironment {
  Q_OBJECT

private slots:
  void initTestCase() { init(); }
  void ctrlNAddSelectsNewShowBeforeMarkingWatched();
  void addAsAlreadyConsumedStoresHistoricalWatchDate();
  void deletionImmediatelyUpdatesUIAndCanBeToggled();
  void undoToastRestoration();
  void undoWhileDeleteIsPendingRestoresAfterwards();
  void movieWatchedToggleDataIntegrity();
  void multiItemTrashDeduplicationAndOrdering();
  void rapidAddShowSelectsNewItemAndIgnoresStaleActions();
  void disabledActionsOnDeletedShowsAndMovies();
  void backlogToggleInUiAndPersistence();
  void trackNextSeasonToggleInUiAndPersistence();
  void detailsPanelSaysWatchingForEpisodePlayedMidSeason();
  void trackNextSeasonCheckboxHiddenForNonTv();
  void completedShowCanEnterBacklogForRewatch();
  void ignoredToggleInUiAndPersistence();
  void fullyIgnoreRemovesWatchlistJsonAndKeepsOnlyInIgnoredList();
  void personalNotesAutosaveOnFocusLossAndSelectionChange();
  void notesCursorSurvivesDebouncedAutosave();
  void editingNotesWhileListMutatesSavesToCorrectShow();
  void filteredMutationsTargetCorrectImdbIdAcrossAllOperations();
  void notesAutosaveFlushOnImmediateNavigationOrSelectionChange();
  void pendingEditsFlushWhenWatchlistIsDestroyed_data();
  void pendingEditsFlushWhenWatchlistIsDestroyed();
  void noteAndTitleAutosavesAreDebounced();
  void pendingDebouncedSavesFlushOnShutdownAndWaitForCompletion();
  void deletingFilteredItemDeletesCorrectShowNotRowIndex();
  void hiddenTrashedSelectionDoesNotPatchNotes();
  void restorePhantomTrashReconcilesWithServer();
  void deleteButtonActsOnTheTitleShownInDetails();
  void permanentDeleteRemovesTrashedEntryAndClearsIgnoredTombstone();
  void restoreRightAfterSoftDeleteSendsRequest();
  void restoreReportsOutcomeInStatusBar();
  void addShowWithIgnoredFlagGoesToBottom();
  void addShowWithIgnoredFlagRegistersIgnoredId();
  void ctrlNAddDialogStaysOpenResetsFieldsAndKeepsQuery();
};

void WatchlistMutationsTest::ctrlNAddDialogStaysOpenResetsFieldsAndKeepsQuery() {
  WidgetHarness h;
  auto &api = h.api;
  auto &widget = h.widget;
  QVERIFY(h.ready());
  QVERIFY(seedPosterCache("tt_dune_one"));
  QVERIFY(seedPosterCache("tt_dune_two"));

  h.loadAndShow({}, -1);
  auto *client = h.client;

  struct Observed {
    bool found = false;
    bool stayedOpenAfterFirst = false;
    bool queryKept = false;
    bool fieldsReset = false;
    bool stayedOpenAfterSecond = false;
  } observed;

  QTimer::singleShot(0, [&]() {
    AddShowDialog *dialog = nullptr;
    for (QWidget *topLevel : QApplication::topLevelWidgets()) {
      if ((dialog = qobject_cast<AddShowDialog *>(topLevel))) {
        break;
      }
    }
    if (!dialog) {
      return;
    }
    observed.found = true;
    auto *search = dialog->findChild<QLineEdit *>(QStringLiteral("addMediaSearchVideo"));
    auto *results = dialog->findChild<QListWidget *>();
    auto *notes = dialog->findChild<QLineEdit *>();
    for (QLineEdit *edit : dialog->findChildren<QLineEdit *>()) {
      if (edit->placeholderText().startsWith(QStringLiteral("Optional personal note"))) {
        notes = edit;
        break;
      }
    }
    auto *spin = dialog->findChild<QSpinBox *>();
    auto *tags = dialog->findChild<CommonUi::TagChipEditor *>();
    auto checkBox = [dialog](const QString &prefix) -> QCheckBox * {
      for (QCheckBox *box : dialog->findChildren<QCheckBox *>()) {
        if (box->text().startsWith(prefix)) {
          return box;
        }
      }
      return nullptr;
    };
    QCheckBox *watched = checkBox(QStringLiteral("Watched"));
    QCheckBox *backlog = checkBox(QStringLiteral("Backlog"));
    QCheckBox *ignore = checkBox(QStringLiteral("Ignore"));
    QCheckBox *movie = checkBox(QStringLiteral("Movie"));
    QPushButton *add = nullptr;
    for (QPushButton *button : dialog->findChildren<QPushButton *>()) {
      if (button->text() == QStringLiteral("Add to Watchlist")) {
        add = button;
        break;
      }
    }
    const bool controlsReady = search && results && notes && spin && tags && watched &&
                               backlog && ignore && movie && add;
    if (!controlsReady) {
      dialog->reject();
      return;
    }

    search->setText(QStringLiteral("Dune"));
    ImdbSearchResult duneOne;
    duneOne.imdbId = QStringLiteral("tt_dune_one");
    duneOne.title = QStringLiteral("Dune");
    duneOne.type = QStringLiteral("TV series");
    duneOne.isMovie = false;
    ImdbSearchResult duneTwo;
    duneTwo.imdbId = QStringLiteral("tt_dune_two");
    duneTwo.title = QStringLiteral("Dune: Part Two");
    duneTwo.type = QStringLiteral("movie");
    duneTwo.isMovie = true;
    emit api.searchCompleted({duneOne, duneTwo});
    QApplication::processEvents();

    watched->setChecked(true);
    backlog->setChecked(true);
    ignore->setChecked(true);
    spin->setValue(3);
    notes->setText(QStringLiteral("first note"));
    tags->addTag(QStringLiteral("FAV"));
    add->click();
    observed.stayedOpenAfterFirst = dialog->isVisible();
    observed.queryKept = search->text() == QStringLiteral("Dune");
    observed.fieldsReset = !watched->isChecked() && !backlog->isChecked() &&
                           !ignore->isChecked() && !movie->isChecked() &&
                           spin->value() == 0 && notes->text().isEmpty() &&
                           tags->tags().isEmpty();

    if (results->count() >= 2) {
      results->setCurrentRow(1);
      QApplication::processEvents();
      add->click();
    }
    observed.stayedOpenAfterSecond = dialog->isVisible();
    dialog->reject();
  });

  QTest::keyClick(&widget, Qt::Key_N, Qt::ControlModifier);
  QVERIFY(observed.found);
  QVERIFY(observed.stayedOpenAfterFirst);
  QVERIFY(observed.queryKept);
  QVERIFY(observed.fieldsReset);
  QVERIFY(observed.stayedOpenAfterSecond);

  const auto readItem = [client](const QString &id) {
    QJsonObject obj;
    if (!readShowFromClient(client, id, obj)) {
      return QJsonObject();
    }
    return obj;
  };
  QTRY_VERIFY_WITH_TIMEOUT(!readItem(QStringLiteral("tt_dune_one")).isEmpty(), 5000);
  QTRY_VERIFY_WITH_TIMEOUT(!readItem(QStringLiteral("tt_dune_two")).isEmpty(), 5000);
  const QJsonObject first = readItem(QStringLiteral("tt_dune_one"));
  QCOMPARE(first.value(QStringLiteral("notes")).toString(), QStringLiteral("first note"));
  QCOMPARE(first.value(QStringLiteral("tags")).toArray().size(), 1);
  QCOMPARE(first.value(QStringLiteral("is_backlog")).toBool(), true);
  QCOMPARE(first.value(QStringLiteral("is_ignored")).toBool(), true);
  QCOMPARE(first.value(QStringLiteral("progress")).toInt(), 3);
  QVERIFY(first.value(QStringLiteral("completed_at")).isString());

  const QJsonObject second = readItem(QStringLiteral("tt_dune_two"));
  QVERIFY(second.value(QStringLiteral("notes")).toString().isEmpty());
  QCOMPARE(second.value(QStringLiteral("tags")).toArray().size(), 0);
  QCOMPARE(second.value(QStringLiteral("is_backlog")).toBool(), false);
  QCOMPARE(second.value(QStringLiteral("is_ignored")).toBool(), false);
  QCOMPARE(second.value(QStringLiteral("completed_at")).isString(), false);
  QCOMPARE(second.value(QStringLiteral("type")).toString(), QStringLiteral("movie"));
}

void WatchlistMutationsTest::ctrlNAddSelectsNewShowBeforeMarkingWatched() {
  WidgetHarness h;
  auto &config = h.config;
  auto &api = h.api;
  auto &widget = h.widget;
  QVERIFY(h.ready());
  QVERIFY(seedPosterCache("tt_existing_movie"));

  const MediaItem existing = makeMovie("tt_existing_movie", "Existing movie", false);
  QVERIFY(writeShowToDir(config.watchlistDir, existing));

  auto *client = h.client;
  auto *list = h.list;
  auto *markWatched = h.control<QPushButton>("watchlistMarkWatched");

  h.loadAndShow({existing});
  QCOMPARE(currentId(*list), existing.id);

  installAddDialogAutoConfirm(api, "tt_newly_added_movie", "Newly added movie", "movie", true);

  QTest::keyClick(&widget, Qt::Key_N, Qt::ControlModifier);
  QTRY_COMPARE_WITH_TIMEOUT(currentId(*list), QStringLiteral("tt_newly_added_movie"), 5000);

  const QDateTime beforeWatch = QDateTime::currentDateTimeUtc();
  markWatched->click();
  const auto addedMovieIsWatched = [client]() {
    QJsonObject obj;
    if (!readShowFromClient(client, "tt_newly_added_movie", obj)) {
      return false;
    }
    return obj.value("completed_at").isString();
  };
  QTRY_VERIFY_WITH_TIMEOUT(addedMovieIsWatched(), 5000);

  QJsonObject addedObj;
  QVERIFY(readShowFromClient(client, "tt_newly_added_movie", addedObj));
  const QDateTime watchedAt =
      QDateTime::fromString(addedObj.value("completed_at").toString(), Qt::ISODate);
  QVERIFY2(watchedAt.isValid(), "Watch button must persist a valid watch date");
  QVERIFY2(watchedAt >= beforeWatch.addSecs(-1),
           "Watch button must use the current time, not a historical date");

  QJsonObject existingObj;
  QVERIFY(readShowFromClient(client, existing.id, existingObj));
  QVERIFY(!existingObj.value("completed_at").isString());
}

void WatchlistMutationsTest::addAsAlreadyConsumedStoresHistoricalWatchDate() {
  WidgetHarness h;
  auto &api = h.api;
  auto &widget = h.widget;
  QVERIFY(h.ready());
  QVERIFY(seedPosterCache("tt_old_show"));

  h.loadAndShow({}, -1);
  auto *client = h.client;

  installAddDialogAutoConfirm(api, "tt_old_show", "Old Show", "TV series", false, true);

  QTest::keyClick(&widget, Qt::Key_N, Qt::ControlModifier);
  const auto addedShowIsWatched = [client]() {
    QJsonObject obj;
    if (!readShowFromClient(client, "tt_old_show", obj)) {
      return false;
    }
    return obj.value("completed_at").isString();
  };
  QTRY_VERIFY_WITH_TIMEOUT(addedShowIsWatched(), 5000);

  QJsonObject addedObj;
  QVERIFY(readShowFromClient(client, "tt_old_show", addedObj));
  const QDateTime watchedAt =
      QDateTime::fromString(addedObj.value("completed_at").toString(), Qt::ISODate);
  QCOMPARE(watchedAt.toUTC().toString(Qt::ISODate), QStringLiteral("2000-01-01T00:00:00Z"));
}

void WatchlistMutationsTest::deletionImmediatelyUpdatesUIAndCanBeToggled() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());

  MediaItem s1 = makeShow("tt1", "To Delete", 1, 1);
  QVERIFY(writeShowToDir(config.watchlistDir, s1));

  auto *deleteBtn = h.control<QPushButton>("watchlistDelete");
  auto *permanentDeleteBtn = h.control<QPushButton>("watchlistPermanentDelete");
  auto *model = h.model;
  QVERIFY(!permanentDeleteBtn->isVisible());

  h.loadAndShow({s1});
  QCOMPARE(model->rowCount(), 1);

  deleteBtn->click();
  QCOMPARE(deleteBtn->text(), QStringLiteral("Confirm deletion"));
  deleteBtn->click();
  QCOMPARE(model->rowCount(), 1);
  QVERIFY(model->index(0, 0).data(WatchlistModel::IsDeletedRole).toBool());
  QTRY_COMPARE(deleteBtn->text(), QStringLiteral("↺ Restore"));
  QVERIFY(permanentDeleteBtn->isVisible());
  QVERIFY(permanentDeleteBtn->isEnabled());

  deleteBtn->click();
  QCOMPARE(deleteBtn->text(), QStringLiteral("✕ Remove"));
  QVERIFY(!model->index(0, 0).data(WatchlistModel::IsDeletedRole).toBool());
  QVERIFY(!permanentDeleteBtn->isVisible());

  deleteBtn->click();
  QCOMPARE(deleteBtn->text(), QStringLiteral("Confirm deletion"));
  deleteBtn->click();
  QTRY_COMPARE(deleteBtn->text(), QStringLiteral("↺ Restore"));
  QVERIFY(model->data(model->index(0, 0), WatchlistModel::IsDeletedRole).toBool());

  MediaItem sTrash = makeShow("tt_trash_startup", "Trash Startup", 1, 1);
  sTrash.isDeleted = true;
  h.loadAndShow({s1, sTrash}, -1, false);

  QCOMPARE(model->rowCount(), 2);
  QVERIFY(model->data(model->index(1, 0), WatchlistModel::IsDeletedRole).toBool());
}

void WatchlistMutationsTest::undoToastRestoration() {
  WidgetHarness h;
  auto &config = h.config;
  auto &widget = h.widget;
  QVERIFY(h.ready());

  MediaItem s1 = makeShow("tt1", "To Delete", 1, 1);
  QVERIFY(writeShowToDir(config.watchlistDir, s1));

  auto *deleteBtn = h.control<QPushButton>("watchlistDelete");
  auto *model = h.model;

  h.loadAndShow({s1});

  deleteBtn->click();
  QCOMPARE(deleteBtn->text(), QStringLiteral("Confirm deletion"));
  deleteBtn->click();
  QCOMPARE(model->rowCount(), 1);
  QVERIFY(model->data(model->index(0, 0), WatchlistModel::IsDeletedRole).toBool());

  QPushButton *undoBtn = nullptr;
  for (auto *btn : widget.findChildren<QPushButton *>()) {
    if (btn->text() == "Undo") {
      undoBtn = btn;
      break;
    }
  }
  QVERIFY(undoBtn);

  undoBtn->click();
  QTRY_VERIFY(!model->data(model->index(0, 0), WatchlistModel::IsDeletedRole).toBool());
  QCOMPARE(deleteBtn->text(), QStringLiteral("✕ Remove"));
}

void WatchlistMutationsTest::undoWhileDeleteIsPendingRestoresAfterwards() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());

  MediaItem s = makeShow("tt_pending", "Pending Delete", 1, 1);
  QVERIFY(writeShowToDir(config.watchlistDir, s));

  auto *client = h.client;
  auto *deleteBtn = h.control<QPushButton>("watchlistDelete");
  auto *model = h.model;

  h.loadAndShow({s});

  deleteBtn->click();
  deleteBtn->click();
  QVERIFY(model->data(model->index(0, 0), WatchlistModel::IsDeletedRole).toBool());

  deleteBtn->click();
  QTRY_VERIFY_WITH_TIMEOUT(!model->data(model->index(0, 0), WatchlistModel::IsDeletedRole).toBool(),
                           3000);

  QTRY_VERIFY_WITH_TIMEOUT(client->cachedTrash().isEmpty(), 5000);
  QVERIFY(!model->data(model->index(0, 0), WatchlistModel::IsDeletedRole).toBool());
  QCOMPARE(h.control<QPushButton>("watchlistDelete")->text(), QStringLiteral("✕ Remove"));
}

void WatchlistMutationsTest::movieWatchedToggleDataIntegrity() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());

  MediaItem movie = makeMovie("tt_mv", "Movie Title", false);
  QVERIFY(writeShowToDir(config.watchlistDir, movie));

  auto *markWatchedBtn = h.control<QPushButton>("watchlistMarkWatched");
  auto *model = h.model;

  h.loadAndShow({movie});

  QCOMPARE(markWatchedBtn->text(), QStringLiteral("Mark as watched"));
  QCOMPARE(model->data(model->index(0, 0), WatchlistModel::PriorityRole).toInt(), 3);

  markWatchedBtn->click();
  QTRY_COMPARE(markWatchedBtn->text(), QStringLiteral("Mark Unwatched"));
  QCOMPARE(model->data(model->index(0, 0), WatchlistModel::PriorityRole).toInt(), 4);
  const MediaItem *sWatched = model->showAt(0);
  QVERIFY(sWatched && sWatched->completedAt.isValid());

  markWatchedBtn->click();
  QTRY_COMPARE(markWatchedBtn->text(), QStringLiteral("Mark as watched"));
  QCOMPARE(model->data(model->index(0, 0), WatchlistModel::PriorityRole).toInt(), 3);
  const MediaItem *sUnwatched = model->showAt(0);
  QVERIFY(sUnwatched && !sUnwatched->completedAt.isValid());
}

void WatchlistMutationsTest::multiItemTrashDeduplicationAndOrdering() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) -> QByteArray {
    return httpResponse(500, "Internal Server Error", "ERROR", "Content-Type: text/plain\r\n");
  };

  QTemporaryDir tempDir;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");
  const QString trashPath = tempDir.filePath("watchlist_trash.json");
  qputenv("WATCHLIST_TRASH_FILE", trashPath.toUtf8());

  MediaItem s1 = makeShow("tt1", "MediaItem 1", 1, 1);
  MediaItem s2 = makeShow("tt2", "MediaItem 2", 1, 1);
  MediaItem s3 = makeShow("tt3", "MediaItem 3", 1, 1);

  QVERIFY(writeShowToDir(config.watchlistDir, s1));
  QVERIFY(writeShowToDir(config.watchlistDir, s2));
  QVERIFY(writeShowToDir(config.watchlistDir, s3));

  WatchlistClient client(config);
  QSignalSpy spy(&client, &WatchlistClient::showsLoaded);
  client.cacheShows({s1, s2, s3});

  client.deleteShow("tt1");
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 1, 3000);

  client.deleteShow("tt2");
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 2, 3000);

  client.deleteShow("tt3");
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 3, 3000);

  QCOMPARE(client.cachedTrash().size(), 3);

  client.restoreShow("tt2");
  QTRY_COMPARE_WITH_TIMEOUT(spy.count(), 4, 3000);

  const QList<MediaItem> trash = client.cachedTrash();
  QCOMPARE(trash.size(), 2);
  QStringList remainingInTrash;
  for (const MediaItem &show : trash)
    remainingInTrash.append(show.id);
  QVERIFY(remainingInTrash.contains("tt1"));
  QVERIFY(remainingInTrash.contains("tt3"));
  QVERIFY(!remainingInTrash.contains("tt2"));

  QJsonObject doc;
  QVERIFY(readShowFromClient(&client, "tt2", doc));
  QCOMPARE(doc.value("id").toString(), QStringLiteral("tt2"));

  qunsetenv("WATCHLIST_TRASH_FILE");
}

void WatchlistMutationsTest::rapidAddShowSelectsNewItemAndIgnoresStaleActions() {
  WidgetHarness h;
  auto &config = h.config;
  auto &api = h.api;
  auto &widget = h.widget;
  QVERIFY(h.ready());

  MediaItem s1 = makeShow("tt1", "Ancient MediaItem", 1, 1);
  QVERIFY(writeShowToDir(config.watchlistDir, s1));

  auto *search = h.control<QLineEdit>("watchlistSearch");
  auto *list = h.list;
  auto *titleLabel = h.control<QLabel>("watchlistTitle");

  h.loadAndShow({s1}, -1);

  search->setText("Ancient");
  QTRY_COMPARE(list->model()->rowCount(), 1);

  installAddDialogAutoConfirm(api, "tt_new_add", "New Added MediaItem", QString(), false);

  widget.openAddDialogForImdb("tt_new_add", "New Added MediaItem");
  QTRY_COMPARE(currentId(*list), QStringLiteral("tt_new_add"));
  QVERIFY(search->text().isEmpty());
  QCOMPARE(titleLabel->text(), QStringLiteral("New Added MediaItem"));
}

void WatchlistMutationsTest::disabledActionsOnDeletedShowsAndMovies() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());

  MediaItem sDeleted = makeShow("tt_del", "Deleted MediaItem", 1, 1);
  sDeleted.isDeleted = true;
  MediaItem sMovie = makeMovie("tt_mov", "Active Movie", false);
  MediaItem sSeries = makeShow("tt_ser", "Active Series", 1, 2);

  QDir().mkpath(config.watchlistDir);

  auto *list = h.list;
  auto *markWatchedBtn = h.control<QPushButton>("watchlistMarkWatched");
  auto *backlogBtn = h.control<QPushButton>("watchlistBacklog");
  auto *ignoreBtn = h.control<QPushButton>("watchlistIgnore");
  auto *deleteBtn = h.control<QPushButton>("watchlistDelete");
  auto *notesEdit = h.control<QPlainTextEdit>("watchlistNotes");
  auto *seriesGraphBtn = h.control<QPushButton>("watchlistSeriesGraph");
  auto *refreshDataBtn = h.control<QPushButton>("watchlistRefreshData");

  h.loadAndShow({sSeries, sMovie, sDeleted}, -1);

  struct StateCase {
    const char *id;
    bool watchedEnabled;
    bool seriesGraphEnabled;
    bool notesEnabled;
    QString deleteText;
  };
  const QList<StateCase> cases = {
      {"tt_del", false, false, false, QStringLiteral("↺ Restore")},
      {"tt_mov", true, false, true, QStringLiteral("✕ Remove")},
      {"tt_ser", true, true, true, QStringLiteral("✕ Remove")}};

  for (const auto &tc : cases) {
    selectId(list, tc.id);
    QApplication::processEvents();
    QCOMPARE(markWatchedBtn->isEnabled(), tc.watchedEnabled);
    QCOMPARE(backlogBtn->isEnabled(), tc.watchedEnabled);
    QCOMPARE(ignoreBtn->isEnabled(), tc.watchedEnabled);
    QCOMPARE(refreshDataBtn->isEnabled(), tc.watchedEnabled);
    QCOMPARE(seriesGraphBtn->isEnabled(), tc.seriesGraphEnabled);
    QCOMPARE(notesEdit->isEnabled(), tc.notesEnabled);
    QCOMPARE(deleteBtn->text(), tc.deleteText);
  }
}

void WatchlistMutationsTest::backlogToggleInUiAndPersistence() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());

  MediaItem s1 = makeNewSeasonShow("tt_bl_toggle", "Backlog Subject", 1, 2);
  QVERIFY(writeShowToDir(config.watchlistDir, s1));

  auto *client = h.client;
  auto *backlogBtn = h.control<QPushButton>("watchlistBacklog");
  auto *model = h.model;

  h.loadAndShow({s1});
  QCOMPARE(model->data(model->index(0, 0), WatchlistModel::PriorityRole).toInt(), 0);
  QCOMPARE(backlogBtn->text(), QStringLiteral("Backlog"));

  backlogBtn->click();
  QTRY_COMPARE(backlogBtn->text(), QStringLiteral("✓ Backlog"));
  QCOMPARE(model->data(model->index(0, 0), WatchlistModel::PriorityRole).toInt(), 2);
  QVERIFY(model->data(model->index(0, 0), WatchlistModel::IsBacklogRole).toBool());

  QJsonObject doc1;
  QVERIFY(readShowFromClient(client, "tt_bl_toggle", doc1));
  QCOMPARE(doc1.value("is_backlog").toBool(), true);

  backlogBtn->click();
  QTRY_COMPARE(backlogBtn->text(), QStringLiteral("Backlog"));
  QCOMPARE(model->data(model->index(0, 0), WatchlistModel::PriorityRole).toInt(), 0);
  QVERIFY(!model->data(model->index(0, 0), WatchlistModel::IsBacklogRole).toBool());

  QJsonObject doc2;
  QVERIFY(readShowFromClient(client, "tt_bl_toggle", doc2));
  QCOMPARE(doc2.value("is_backlog").toBool(), false);
}

void WatchlistMutationsTest::detailsPanelSaysWatchingForEpisodePlayedMidSeason() {
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem show = makeShow("tt_midseason", "Midseason Show", 0, 3);
  show.lastWatchedAt = QDateTime::currentDateTimeUtc().addDays(-1);
  show.lastWatchedPath =
      QStringLiteral("/media/Midseason Show/Season 1/Midseason Show - S01E04 - Some Episode.mkv");

  h.loadAndShow({show});

  auto *label = h.control<QLabel>("watchlistSeasons");
  QVERIFY2(label->text().startsWith(QStringLiteral("Watching (S01E04)")),
           qPrintable(label->text()));
  QVERIFY(!label->text().contains(QStringLiteral("Not started")));
}

void WatchlistMutationsTest::trackNextSeasonToggleInUiAndPersistence() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());

  MediaItem s1 = makeShow("tt_track_toggle", "Tracked Subject", 0, 5);
  s1.premiereStartedSeason = 5;
  s1.premiereStartedDate = QDateTime::currentDateTimeUtc().date().addDays(-1).toString(Qt::ISODate);
  QVERIFY(writeShowToDir(config.watchlistDir, s1));

  auto *client = h.client;
  auto *model = h.model;
  auto *check = h.control<QCheckBox>("watchlistTrackNextSeason");
  auto *seasonsLabel = h.control<QLabel>("watchlistSeasons");

  h.loadAndShow({s1});

  QVERIFY(check->isVisible());
  QVERIFY(!check->isChecked());
  QVERIFY(!model->data(model->index(0, 0), WatchlistModel::TrackNextSeasonRole).toBool());
  QCOMPARE(model->data(model->index(0, 0), WatchlistModel::PriorityRole).toInt(), 3);
  QVERIFY(seasonsLabel->text().startsWith(QStringLiteral("Not started yet")));

  QSignalSpy toggledSpy(check, &QCheckBox::toggled);
  check->click();
  QTRY_COMPARE(toggledSpy.count(), 1);

  QVERIFY(model->data(model->index(0, 0), WatchlistModel::TrackNextSeasonRole).toBool());
  QCOMPARE(model->data(model->index(0, 0), WatchlistModel::PriorityRole).toInt(), 0);
  QCOMPARE(model->data(model->index(0, 0), WatchlistModel::EvaluationBadgeRole).toString(),
           QStringLiteral("NEW SEASON"));
  QVERIFY(seasonsLabel->text().startsWith(QStringLiteral("NEW SEASON AVAILABLE: Season 5")));

  QJsonObject doc1;
  QVERIFY(readShowFromClient(client, "tt_track_toggle", doc1));
  QCOMPARE(doc1.value("track_next_season").toBool(), true);

  check->click();
  QTRY_COMPARE(toggledSpy.count(), 2);
  QVERIFY(!model->data(model->index(0, 0), WatchlistModel::TrackNextSeasonRole).toBool());
  QCOMPARE(model->data(model->index(0, 0), WatchlistModel::PriorityRole).toInt(), 3);

  QJsonObject doc2;
  QVERIFY(readShowFromClient(client, "tt_track_toggle", doc2));
  QCOMPARE(doc2.value("track_next_season").toBool(), false);
}

void WatchlistMutationsTest::trackNextSeasonCheckboxHiddenForNonTv() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());
  // The app opens on Video; the book only shows under All.
  h.clickButton("watchlistCategoryPill0");

  MediaItem movie = makeMovie("tt_track_movie", "Tracked Movie");
  MediaItem book = makeBook("tt_track_book", "Tracked Book");
  QVERIFY(writeShowToDir(config.watchlistDir, movie));
  QVERIFY(writeShowToDir(config.watchlistDir, book));

  auto *check = h.control<QCheckBox>("watchlistTrackNextSeason");
  h.loadAndShowAndSelect({movie, book}, "tt_track_movie");

  for (const QString id : {"tt_track_movie", "tt_track_book"}) {
    h.selectId(id);
    QVERIFY(!check->isVisible());
  }
}

void WatchlistMutationsTest::completedShowCanEnterBacklogForRewatch() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());

  MediaItem completed = makeShow("tt_rewatch", "Completed MediaItem", 3, 3);
  QVERIFY(writeShowToDir(config.watchlistDir, completed));

  auto *client = h.client;
  auto *backlogBtn = h.control<QPushButton>("watchlistBacklog");
  auto *seasonsLabel = h.control<QLabel>("watchlistSeasons");
  auto *model = h.model;

  h.loadAndShow({completed});
  QVERIFY(model->showAt(0)->isWatched());
  QVERIFY(backlogBtn->isEnabled());
  QCOMPARE(backlogBtn->text(), QStringLiteral("Backlog"));

  backlogBtn->click();

  QVERIFY(model->data(model->index(0, 0), WatchlistModel::IsBacklogRole).toBool());
  QCOMPARE(model->data(model->index(0, 0), WatchlistModel::PriorityRole).toInt(), 4);
  QCOMPARE(backlogBtn->text(), QStringLiteral("✓ Backlog"));
  QCOMPARE(seasonsLabel->text(), QStringLiteral("Backlog: REWATCH"));

  QJsonObject saved;
  QVERIFY(readShowFromClient(client, completed.id, saved));
  QCOMPARE(saved.value("is_backlog").toBool(), true);
}

void WatchlistMutationsTest::ignoredToggleInUiAndPersistence() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());

  MediaItem s1 = makeShow("tt_ign_toggle", "Ignore Subject", 1, 2);
  QVERIFY(writeShowToDir(config.watchlistDir, s1));

  auto *client = h.client;
  auto *ignoreBtn = h.control<QPushButton>("watchlistIgnore");
  auto *model = h.model;

  h.loadAndShow({s1});
  QCOMPARE(ignoreBtn->text(), QStringLiteral("Ignore"));
  QVERIFY(!model->data(model->index(0, 0), WatchlistModel::IsIgnoredRole).toBool());

  ignoreBtn->click();
  QTRY_COMPARE(ignoreBtn->text(), QStringLiteral("✓ Ignored"));
  QVERIFY(model->data(model->index(0, 0), WatchlistModel::IsIgnoredRole).toBool());

  QSet<QString> diskIgnored = client->cachedIgnoredIds();
  QVERIFY(diskIgnored.contains("tt_ign_toggle"));

  QJsonObject doc1;
  QVERIFY(readShowFromClient(client, "tt_ign_toggle", doc1));
  QCOMPARE(doc1.value("is_ignored").toBool(), true);

  ignoreBtn->click();
  QTRY_COMPARE(ignoreBtn->text(), QStringLiteral("Ignore"));
  QVERIFY(!model->data(model->index(0, 0), WatchlistModel::IsIgnoredRole).toBool());

  diskIgnored = client->cachedIgnoredIds();
  QVERIFY(!diskIgnored.contains("tt_ign_toggle"));

  QJsonObject doc2;
  QVERIFY(readShowFromClient(client, "tt_ign_toggle", doc2));
  QCOMPARE(doc2.value("is_ignored").toBool(), false);
}

void WatchlistMutationsTest::fullyIgnoreRemovesWatchlistJsonAndKeepsOnlyInIgnoredList() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());

  MediaItem s1 = makeShow("tt_fully_ign", "Fully Ignore Subject", 1, 2);
  s1.isIgnored = true;
  QVERIFY(writeShowToDir(config.watchlistDir, s1));

  auto *client = h.client;
  auto *fullyIgnoreBtn = h.control<QPushButton>("watchlistFullyIgnore");
  auto *model = h.model;

  h.loadAndShow({s1});
  QVERIFY(fullyIgnoreBtn->isVisible());
  QVERIFY(fullyIgnoreBtn->isEnabled());

  fullyIgnoreBtn->click();
  QTRY_COMPARE(model->rowCount(), 0);

  QSet<QString> diskIgnored = client->cachedIgnoredIds();
  QVERIFY(diskIgnored.contains("tt_fully_ign"));
  QVERIFY(client->cachedActiveShows().isEmpty());

  QList<MediaItem> trash = client->cachedTrash();
  for (const auto &t : trash) {
    QVERIFY(t.id != "tt_fully_ign");
  }
}

void WatchlistMutationsTest::personalNotesAutosaveOnFocusLossAndSelectionChange() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());
  QVERIFY(seedPosterCache("tt_notes_first"));
  QVERIFY(seedPosterCache("tt_notes_second"));

  MediaItem first = makeShow("tt_notes_first", "First notes show", 0, 1);
  first.notes = "Original note";
  const MediaItem second = makeShow("tt_notes_second", "Second notes show", 0, 1);

  QVERIFY(writeShowToDir(config.watchlistDir, first));
  QVERIFY(writeShowToDir(config.watchlistDir, second));

  auto *client = h.client;
  auto *list = h.list;
  auto *notesEdit = h.control<QPlainTextEdit>("watchlistNotes");
  auto *model = h.model;

  h.loadAndShowAndSelect({first, second}, first.id);
  const int firstRow = rowOf(*model, first.id);
  const int secondRow = rowOf(*model, second.id);
  QVERIFY(firstRow >= 0);
  QVERIFY(secondRow >= 0);
  QCOMPARE(notesEdit->toPlainText(), QStringLiteral("Original note"));

  notesEdit->setFocus();
  QApplication::processEvents();
  notesEdit->setPlainText("Saved on focus loss");
  list->setFocus();
  QApplication::processEvents();

  QJsonObject savedFirst;
  QVERIFY(readShowFromClient(client, first.id, savedFirst));
  QCOMPARE(savedFirst.value("notes").toString(), QStringLiteral("Saved on focus loss"));

  list->setCurrentIndex(model->index(secondRow, 0));
  list->setCurrentIndex(model->index(firstRow, 0));
  QCOMPARE(notesEdit->toPlainText(), QStringLiteral("Saved on focus loss"));
}

namespace {

/// The panel debounces notes and title saves for three seconds. Tests that only
/// check what happens when the save finally fires shorten it; sleeping through
/// the production delay was most of this suite's run time.
ItemDetailsWidget *shortenSaveDebounce(WatchlistWidget &widget, int msec = 150) {
  auto *details = widget.findChild<ItemDetailsWidget *>();
  if (details) {
    details->setSaveDebounceInterval(msec);
  }
  return details;
}

} // namespace

void WatchlistMutationsTest::notesCursorSurvivesDebouncedAutosave() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) -> QByteArray { return "{}"; };

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  QVERIFY(seedPosterCache("tt_notes_cursor"));
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");

  ImdbApi api;
  WatchlistClient clientOwner(config);
  api.setWatchlistClient(&clientOwner);
  WatchlistServices services(&clientOwner, &api);
  WatchlistWidget widget(config, &services);
  widget.setSortByRecentlyWatched(false);
  widget.show();
  QApplication::processEvents();

  auto *client = &clientOwner;
  auto *list = widget.findChild<QListView *>("watchlistItems");
  auto *notes = widget.findChild<QPlainTextEdit *>("watchlistNotes");
  QVERIFY(client);
  QVERIFY(list);
  QVERIFY(notes);
  QVERIFY(shortenSaveDebounce(widget));

  MediaItem show = makeShow("tt_notes_cursor", "Cursor MediaItem", 1, 1);
  show.synopsis = "Known synopsis so no background refresh fires.";
  show.notes = "alpha beta gamma";
  TestSupport::emitShowsLoaded(*client, {show});
  QCoreApplication::processEvents();
  list->setCurrentIndex(list->model()->index(0, 0));
  QApplication::processEvents();
  QCOMPARE(notes->toPlainText(), QStringLiteral("alpha beta gamma"));

  // Type inside the note, leaving the cursor after the inserted text. The
  // autosave fires three seconds later; saving must not touch the caret.
  notes->setFocus();
  QTextCursor cursor = notes->textCursor();
  cursor.setPosition(5);
  notes->setTextCursor(cursor);
  notes->textCursor().insertText("zz");
  const QString typed = QStringLiteral("alphazz beta gamma");
  QCOMPARE(notes->toPlainText(), typed);
  const int cursorAfterTyping = notes->textCursor().position();
  QCOMPARE(cursorAfterTyping, 7);

  const auto notesPatchSent = [&server, &typed]() {
    for (const auto &request : server.receivedRequests) {
      if (request.method == "PATCH" && request.path == "/api/items/tt_notes_cursor" &&
          request.body.contains(typed.toUtf8())) {
        return true;
      }
    }
    return false;
  };
  QTRY_VERIFY_WITH_TIMEOUT(notesPatchSent(), 4000);
  QApplication::processEvents();

  QCOMPARE(notes->toPlainText(), typed);
  QCOMPARE(notes->textCursor().position(), cursorAfterTyping);

  MediaItem refreshed = show;
  refreshed.notes = typed;
  TestSupport::emitShowsLoaded(*client, {refreshed});
  QApplication::processEvents();
  QCOMPARE(notes->toPlainText(), typed);
  QCOMPARE(notes->textCursor().position(), cursorAfterTyping);
}

void WatchlistMutationsTest::editingNotesWhileListMutatesSavesToCorrectShow() {
  WidgetHarness h;
  QVERIFY(h.ready());

  auto *client = h.client;
  auto *list = h.list;
  auto *notes = h.control<QPlainTextEdit>("watchlistNotes");
  auto *model = h.model;

  MediaItem s1 = makeShow("tt1", "A", 1, 1);
  MediaItem s2 = makeShow("tt2", "B", 1, 1);
  s1.addedAt = QDateTime::fromMSecsSinceEpoch(2000, QTimeZone::UTC);
  s2.addedAt = QDateTime::fromMSecsSinceEpoch(1000, QTimeZone::UTC);
  h.loadAndShow({s1, s2});
  QCOMPARE(currentId(*list), QStringLiteral("tt1"));

  notes->setFocus();
  notes->setPlainText("New Note");

  MediaItem s0 = makeShow("tt0", "AA New Priority", 0, 1);
  TestSupport::emitShowsLoaded(*client, {s0, s1, s2});
  QCoreApplication::processEvents();

  list->setFocus();
  const int row = rowOf(*model, "tt1");
  QVERIFY(row >= 0);
  QTRY_COMPARE_WITH_TIMEOUT(model->index(row, 0).data(WatchlistModel::NotesRole).toString(),
                            QStringLiteral("New Note"), 2000);
}

void WatchlistMutationsTest::filteredMutationsTargetCorrectImdbIdAcrossAllOperations() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());

  MediaItem s1 = makeShow("tt1", "Alpha Action", 1, 1);
  s1.tags = {"ACTION"};
  MediaItem s2 = makeShow("tt2", "Beta Drama", 1, 2);
  s2.tags = {"DRAMA"};
  s2.notes = "Original Drama Note";
  MediaItem s3 = makeShow("tt3", "Gamma Action", 1, 1);
  s3.tags = {"ACTION"};

  s1.addedAt = QDateTime::fromMSecsSinceEpoch(3000, QTimeZone::UTC);
  s2.addedAt = QDateTime::fromMSecsSinceEpoch(2000, QTimeZone::UTC);
  s3.addedAt = QDateTime::fromMSecsSinceEpoch(1000, QTimeZone::UTC);

  QVERIFY(writeShowToDir(config.watchlistDir, s1));
  QVERIFY(writeShowToDir(config.watchlistDir, s2));
  QVERIFY(writeShowToDir(config.watchlistDir, s3));

  auto *search = h.control<QLineEdit>("watchlistSearch");
  auto *list = h.list;
  auto *notes = h.control<QPlainTextEdit>("watchlistNotes");
  auto *model = h.model;

  h.loadAndShow({s1, s2, s3}, -1);

  search->setText("Drama");
  QTRY_COMPARE(model->rowCount(), 1);
  list->setCurrentIndex(model->index(0, 0));
  QCOMPARE(currentId(*list), QStringLiteral("tt2"));

  notes->setFocus();
  notes->setPlainText("Drama Specific Note");
  list->setFocus();

  search->clear();
  QTRY_COMPARE(model->rowCount(), 3);

  const int s1Row = rowOf(*model, "tt1");
  const int s2Row = rowOf(*model, "tt2");
  const int s3Row = rowOf(*model, "tt3");
  QVERIFY(s1Row >= 0 && s2Row >= 0 && s3Row >= 0);
  QCOMPARE(model->showAt(s1Row)->notes, QString());
  QTRY_COMPARE(model->showAt(s2Row)->notes, QStringLiteral("Drama Specific Note"));
  QCOMPARE(model->showAt(s3Row)->notes, QString());
}

void WatchlistMutationsTest::notesAutosaveFlushOnImmediateNavigationOrSelectionChange() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());

  MediaItem s1 = makeShow("tt1", "MediaItem One", 1, 1);
  s1.notes = "Initial Note One";
  MediaItem s2 = makeShow("tt2", "MediaItem Two", 1, 1);
  s2.notes = "Initial Note Two";
  s1.addedAt = QDateTime::fromMSecsSinceEpoch(2000, QTimeZone::UTC);
  s2.addedAt = QDateTime::fromMSecsSinceEpoch(1000, QTimeZone::UTC);

  QVERIFY(writeShowToDir(config.watchlistDir, s1));
  QVERIFY(writeShowToDir(config.watchlistDir, s2));

  auto *client = h.client;
  auto *list = h.list;
  auto *notes = h.control<QPlainTextEdit>("watchlistNotes");
  auto *model = h.model;

  h.loadAndShow({s1, s2});
  QCOMPARE(notes->toPlainText(), QStringLiteral("Initial Note One"));

  notes->setFocus();
  notes->setPlainText("Brand New Note One");

  list->setCurrentIndex(model->index(1, 0));
  QApplication::processEvents();

  QCOMPARE(notes->toPlainText(), QStringLiteral("Initial Note Two"));

  QJsonObject disk1;
  QJsonObject disk2;
  QVERIFY(readShowFromClient(client, "tt1", disk1));
  QVERIFY(readShowFromClient(client, "tt2", disk2));
  QCOMPARE(disk1.value("notes").toString(), QStringLiteral("Brand New Note One"));
  QCOMPARE(disk2.value("notes").toString(), QStringLiteral("Initial Note Two"));
}

void WatchlistMutationsTest::pendingEditsFlushWhenWatchlistIsDestroyed_data() {
  QTest::addColumn<bool>("editTitle");
  QTest::addColumn<QString>("imdbId");
  QTest::addColumn<QString>("savedText");
  QTest::newRow("notes") << false << "tt_exit_notes" << "Saved during shutdown";
  QTest::newRow("title") << true << "tt_title_exit" << "Saved during title shutdown";
}

void WatchlistMutationsTest::pendingEditsFlushWhenWatchlistIsDestroyed() {
  QFETCH(bool, editTitle);
  QFETCH(QString, imdbId);
  QFETCH(QString, savedText);

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  if (editTitle) {
    QVERIFY(seedPosterCache(imdbId));
  }
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) { return QByteArray("{}"); };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");
  ImdbApi api;
  WatchlistClient clientOwner(config);
  api.setWatchlistClient(&clientOwner);
  auto *services = new WatchlistServices(&clientOwner, &api);
  auto *widget = new WatchlistWidget(config, services);
  services->setParent(widget);
  widget->setSortByRecentlyWatched(false);
  if (editTitle) {
    widget->show();
    QApplication::processEvents();
  }

  auto *client = &clientOwner;
  auto *list = widget->findChild<QListView *>("watchlistItems");
  QVERIFY(client && list);
  TestSupport::emitShowsLoaded(*client, {makeShow(imdbId, "Exit Subject", 1, 1)});
  QCoreApplication::processEvents();
  list->setCurrentIndex(list->model()->index(0, 0));
  QApplication::processEvents();

  if (editTitle) {
    auto *titleLabel = widget->findChild<QLabel *>("watchlistTitle");
    auto *titleEdit = widget->findChild<QLineEdit *>("watchlistTitleEdit");
    QVERIFY(titleLabel && titleEdit);
    QTest::mouseClick(titleLabel, Qt::LeftButton);
    QVERIFY(titleEdit->isVisible());
    titleEdit->setText(savedText);
  } else {
    auto *notes = widget->findChild<QPlainTextEdit *>("watchlistNotes");
    QVERIFY(notes);
    notes->setPlainText(savedText);
  }
  delete widget;

  const QString expectedPath = QStringLiteral("/api/items/") + imdbId;
  const QByteArray expectedBody = savedText.toUtf8();
  QTRY_VERIFY(std::any_of(server.receivedRequests.cbegin(), server.receivedRequests.cend(),
                          [&](const MockHttpServer::Request &request) {
                            return request.method == "PATCH" && request.path == expectedPath &&
                                   request.body.contains(expectedBody);
                          }));
}

void WatchlistMutationsTest::noteAndTitleAutosavesAreDebounced() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) -> QByteArray { return "{}"; };

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  QVERIFY(seedPosterCache("tt_debounce"));
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");

  ImdbApi api;
  WatchlistClient clientOwner(config);
  api.setWatchlistClient(&clientOwner);
  WatchlistServices services(&clientOwner, &api);
  WatchlistWidget widget(config, &services);
  widget.setSortByRecentlyWatched(false);
  widget.show();
  QApplication::processEvents();

  auto *client = &clientOwner;
  auto *list = widget.findChild<QListView *>("watchlistItems");
  auto *notes = widget.findChild<QPlainTextEdit *>("watchlistNotes");
  auto *titleLabel = widget.findChild<QLabel *>("watchlistTitle");
  auto *titleEdit = widget.findChild<QLineEdit *>("watchlistTitleEdit");
  QVERIFY(client);
  QVERIFY(list);
  QVERIFY(notes);
  QVERIFY(titleLabel);
  QVERIFY(titleEdit);

  auto *details = widget.findChild<ItemDetailsWidget *>();
  QVERIFY(details);
  // The app's debounce stays three seconds; only the wait is shortened here.
  QCOMPARE(details->saveDebounceInterval(), 3000);
  QVERIFY(shortenSaveDebounce(widget));

  const auto requestCount = [&server](const QString &method, const QString &path) {
    int count = 0;
    for (const auto &request : server.receivedRequests) {
      if (request.method == method && request.path == path) {
        ++count;
      }
    }
    return count;
  };

  MediaItem show = makeShow("tt_debounce", "Debounce MediaItem", 1, 1);
  show.synopsis = "Known synopsis so no background refresh fires.";
  TestSupport::emitShowsLoaded(*client, {show});
  QCoreApplication::processEvents();
  list->setCurrentIndex(list->model()->index(0, 0));
  QApplication::processEvents();

  notes->setPlainText("debounced note");
  QCOMPARE(requestCount("PATCH", "/api/items/tt_debounce"), 0);
  QTRY_VERIFY_WITH_TIMEOUT(requestCount("PATCH", "/api/items/tt_debounce") == 1, 4000);

  QTest::mouseClick(titleLabel, Qt::LeftButton);
  QVERIFY(titleEdit->isVisible());
  titleEdit->setText("Debounced Title");
  const auto titlePatchSent = [&server]() {
    for (const auto &request : server.receivedRequests) {
      if (request.method == "PATCH" && request.path == "/api/items/tt_debounce" &&
          request.body.contains("Debounced Title")) {
        return true;
      }
    }
    return false;
  };
  QTRY_VERIFY_WITH_TIMEOUT(titlePatchSent(), 4000);

  QJsonObject titlePatch;
  for (const auto &request : server.receivedRequests) {
    if (request.method == "PATCH" && request.path == "/api/items/tt_debounce") {
      titlePatch = QJsonDocument::fromJson(request.body).object();
    }
  }
  QCOMPARE(titlePatch.value("title").toString(), QStringLiteral("Debounced Title"));
}

void WatchlistMutationsTest::pendingDebouncedSavesFlushOnShutdownAndWaitForCompletion() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseDelayMs = 250;
  server.responseHandler = [](const MockHttpServer::Request &) -> QByteArray { return "{}"; };

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  QVERIFY(seedPosterCache("tt_shutdown"));
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");

  ImdbApi api;
  WatchlistClient clientOwner(config);
  api.setWatchlistClient(&clientOwner);
  auto *services = new WatchlistServices(&clientOwner, &api);
  auto *widget = new WatchlistWidget(config, services);
  services->setParent(widget);
  widget->setSortByRecentlyWatched(false);
  widget->show();
  QApplication::processEvents();

  auto *client = &clientOwner;
  auto *list = widget->findChild<QListView *>("watchlistItems");
  auto *notes = widget->findChild<QPlainTextEdit *>("watchlistNotes");
  auto *titleLabel = widget->findChild<QLabel *>("watchlistTitle");
  auto *titleEdit = widget->findChild<QLineEdit *>("watchlistTitleEdit");
  QVERIFY(client);
  QVERIFY(list);
  QVERIFY(notes);
  QVERIFY(titleLabel);
  QVERIFY(titleEdit);

  const auto requestCount = [&server](const QString &method, const QString &path) {
    int count = 0;
    for (const auto &request : server.receivedRequests) {
      if (request.method == method && request.path == path) {
        ++count;
      }
    }
    return count;
  };

  MediaItem show = makeShow("tt_shutdown", "Shutdown MediaItem", 1, 1);
  show.synopsis = "Known synopsis so no background refresh fires.";
  TestSupport::emitShowsLoaded(*client, {show});
  QCoreApplication::processEvents();
  list->setCurrentIndex(list->model()->index(0, 0));
  QApplication::processEvents();

  notes->setPlainText("flushed on shutdown");
  QCOMPARE(requestCount("PATCH", "/api/items/tt_shutdown"), 0);
  const QString notesPath = "PATCH /api/items/tt_shutdown";
  const int responsesBeforeNotes = server.responsesSentByPath.value(notesPath);
  widget->prepareForShutdown();
  QCOMPARE(requestCount("PATCH", "/api/items/tt_shutdown"), 1);
  QCOMPARE(server.responsesSentByPath.value(notesPath), responsesBeforeNotes + 1);

  QTest::mouseClick(titleLabel, Qt::LeftButton);
  QVERIFY(titleEdit->isVisible());
  titleEdit->setText("Flushed Title");
  QCOMPARE(requestCount("PATCH", "/api/items/tt_shutdown"), 1);
  widget->prepareForShutdown();
  QCOMPARE(requestCount("PATCH", "/api/items/tt_shutdown"), 2);
  QVERIFY(std::any_of(server.receivedRequests.cbegin(), server.receivedRequests.cend(),
                      [](const MockHttpServer::Request &request) {
                        return request.method == "PATCH" &&
                               request.path == "/api/items/tt_shutdown" &&
                               request.body.contains("Flushed Title");
                      }));

  delete widget;
}

void WatchlistMutationsTest::deletingFilteredItemDeletesCorrectShowNotRowIndex() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());

  MediaItem s1 = makeShow("tt1", "Alpha Action", 1, 1);
  MediaItem s2 = makeShow("tt2", "Beta", 1, 1);
  MediaItem s3 = makeShow("tt3", "Gamma", 1, 1);
  s1.addedAt = QDateTime::fromMSecsSinceEpoch(3000, QTimeZone::UTC);
  s2.addedAt = QDateTime::fromMSecsSinceEpoch(2000, QTimeZone::UTC);
  s3.addedAt = QDateTime::fromMSecsSinceEpoch(1000, QTimeZone::UTC);

  QVERIFY(writeShowToDir(config.watchlistDir, s1));
  QVERIFY(writeShowToDir(config.watchlistDir, s2));
  QVERIFY(writeShowToDir(config.watchlistDir, s3));

  auto *search = h.control<QLineEdit>("watchlistSearch");
  auto *list = h.list;
  auto *deleteBtn = h.control<QPushButton>("watchlistDelete");
  auto *model = h.model;

  h.loadAndShow({s1, s2, s3}, -1);
  QCOMPARE(model->rowCount(), 3);

  search->setText("Beta");
  QTRY_COMPARE(model->rowCount(), 1);
  list->setCurrentIndex(model->index(0, 0));
  QCOMPARE(currentId(*list), QStringLiteral("tt2"));

  deleteBtn->click();
  QCOMPARE(deleteBtn->text(), QStringLiteral("Confirm deletion"));
  deleteBtn->click();

  search->clear();
  QTRY_COMPARE(model->rowCount(), 3);
  QCOMPARE(idAt(*model, 0), QStringLiteral("tt1"));
  QVERIFY(!model->data(model->index(0, 0), WatchlistModel::IsDeletedRole).toBool());
  QCOMPARE(idAt(*model, 1), QStringLiteral("tt3"));
  QVERIFY(!model->data(model->index(1, 0), WatchlistModel::IsDeletedRole).toBool());
  QCOMPARE(idAt(*model, 2), QStringLiteral("tt2"));
  QVERIFY(model->data(model->index(2, 0), WatchlistModel::IsDeletedRole).toBool());
}

void WatchlistMutationsTest::hiddenTrashedSelectionDoesNotPatchNotes() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));

  MediaItem active = makeShow("tt_hidden_active", "Active Show", 0, 1);
  MediaItem trashed = makeShow("tt_hidden_trashed", "Trashed Show", 0, 1);
  trashed.isDeleted = true;
  const QList<MediaItem> items{active, trashed};
  serveMockItems(server, items);

  WidgetHarness h([&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());

  auto *client = h.client;
  auto *list = h.list;
  auto *model = h.model;

  h.loadAndShow(items, -1);

  QTRY_COMPARE_WITH_TIMEOUT(model->rowCount(), 2, 2000);
  h.selectId("tt_hidden_trashed");
  QCOMPARE(currentId(*list), QStringLiteral("tt_hidden_trashed"));
  QApplication::processEvents();

  server.receivedRequests.clear();

  TestSupport::emitShowsLoaded(*client, {active});
  QTRY_COMPARE_WITH_TIMEOUT(model->rowCount(), 1, 2000);
  QCoreApplication::processEvents();

  QCOMPARE(server.requestCount("PATCH", "/api/items/tt_hidden_trashed"), 0);
}

void WatchlistMutationsTest::restorePhantomTrashReconcilesWithServer() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));

  MediaItem active = makeShow("tt_phantom", "Phantom Show", 0, 1);
  serveMockItems(server, {active});

  WidgetHarness h([&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());

  auto *model = h.model;
  auto *deleteBtn = h.control<QPushButton>("watchlistDelete");

  MediaItem phantom = active;
  phantom.isDeleted = true;
  h.loadAndShow({phantom}, -1);

  QTRY_COMPARE_WITH_TIMEOUT(model->rowCount(), 1, 2000);
  h.selectId("tt_phantom");
  QApplication::processEvents();
  QTRY_COMPARE(deleteBtn->text(), QStringLiteral("↺ Restore"));

  server.receivedRequests.clear();
  deleteBtn->click();

  QTRY_COMPARE_WITH_TIMEOUT(server.requestCount("POST", "/api/items/tt_phantom/restore"), 1, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(model->rowCount() == 1 &&
                               !model->index(0, 0).data(WatchlistModel::IsDeletedRole).toBool(),
                           3000);

  QTRY_COMPARE_WITH_TIMEOUT(model->rowCount(), 1, 2000);
  QCOMPARE(idAt(*model, 0), QStringLiteral("tt_phantom"));
}

void WatchlistMutationsTest::deleteButtonActsOnTheTitleShownInDetails() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));

  MediaItem trashed = makeShow("tt_panel_trashed", "Example Series G", 0, 5);
  trashed.isDeleted = true;
  const MediaItem other = makeShow("tt_panel_other", "Other Show", 0, 1);
  const QList<MediaItem> items{trashed, other};
  serveMockItems(server, items);

  WidgetHarness h([&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  auto &widget = h.widget;
  QVERIFY(h.ready());

  auto *list = h.list;
  auto *model = h.model;
  auto *details = widget.findChild<ItemDetailsWidget *>();
  auto *deleteBtn = h.control<QPushButton>("watchlistDelete");
  QVERIFY(details);

  h.loadAndShow(items, -1);
  QTRY_COMPARE_WITH_TIMEOUT(model->rowCount(), 2, 2000);

  h.selectId("tt_panel_other");
  QApplication::processEvents();
  int trashedRow = -1;
  for (int row = 0; row < model->rowCount(); ++row) {
    if (model->index(row, 0).data(WatchlistModel::ImdbIdRole).toString() ==
        QStringLiteral("tt_panel_trashed")) {
      trashedRow = row;
      break;
    }
  }
  QVERIFY(trashedRow >= 0);
  // Exercise the details action before a queued selection/network update can
  // deliberately resynchronize the panel with the list.
  details->setItem(model->index(trashedRow, 0));
  QCOMPARE(deleteBtn->text(), QStringLiteral("↺ Restore"));
  QCOMPARE(currentId(*list), QStringLiteral("tt_panel_other"));

  server.receivedRequests.clear();
  deleteBtn->click();

  QTRY_COMPARE_WITH_TIMEOUT(server.requestCount("POST", "/api/items/tt_panel_trashed/restore"), 1,
                            3000);
  QCOMPARE(server.requestCount("POST", "/api/items/tt_panel_other/restore"), 0);
}

void WatchlistMutationsTest::permanentDeleteRemovesTrashedEntryAndClearsIgnoredTombstone() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));

  MediaItem show = makeShow("tt_perma", "Permanent Show", 0, 1);
  show.isDeleted = true;
  bool trashed = true;
  server.responseHandler = [show, &trashed](const MockHttpServer::Request &request) {
    if (request.method == "GET" && request.path.startsWith("/api/items")) {
      if (!trashed) {
        return jsonResponse("[]");
      }
      return jsonResponse(
          QJsonDocument(QJsonArray{show.toJsonObject()}).toJson(QJsonDocument::Compact));
    }
    if (request.method == "POST" && request.path == "/api/items/tt_perma/fully-ignore") {
      trashed = false;
      return httpResponse(200, "OK", "{}");
    }
    if (request.method == "DELETE" && request.path == "/api/ignored/tt_perma") {
      return httpResponse(204, "No Content", "");
    }
    return httpResponse(200, "OK", "{}");
  };

  WidgetHarness h([&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());

  auto *client = h.client;
  auto *model = h.model;
  auto *permanentDeleteBtn = h.control<QPushButton>("watchlistPermanentDelete");
  auto *statusLabel = h.control<QLabel>("watchlistStatusText");

  h.loadAndShow({show}, -1);
  QTRY_COMPARE_WITH_TIMEOUT(model->rowCount(), 1, 2000);
  h.selectId("tt_perma");
  QApplication::processEvents();
  QVERIFY(permanentDeleteBtn->isVisible());

  QTimer acceptDialogs;
  int accepted = 0;
  connect(&acceptDialogs, &QTimer::timeout, this, [&accepted]() {
    auto *modal = qobject_cast<QDialog *>(QApplication::activeModalWidget());
    if (!modal) {
      return;
    }
    const QString expectedText = accepted == 0 ? QStringLiteral("Delete permanently")
                                               : QStringLiteral("Erase forever");
    for (QPushButton *button : modal->findChildren<QPushButton *>()) {
      if (button->text() == expectedText) {
        ++accepted;
        button->click();
        return;
      }
    }
  });
  acceptDialogs.start(5);

  permanentDeleteBtn->click();
  acceptDialogs.stop();
  QCOMPARE(accepted, 2);
  QTRY_COMPARE_WITH_TIMEOUT(server.requestCount("POST", "/api/items/tt_perma/fully-ignore"), 1,
                            3000);
  QTRY_COMPARE_WITH_TIMEOUT(server.requestCount("DELETE", "/api/ignored/tt_perma"), 1, 3000);
  QTRY_COMPARE_WITH_TIMEOUT(model->rowCount(), 0, 3000);
  QVERIFY(!client->cachedIgnoredIds().contains(QStringLiteral("tt_perma")));
  QTRY_VERIFY_WITH_TIMEOUT(
      statusLabel->text().contains(QStringLiteral("Permanently deleted Permanent Show")), 3000);
}

void WatchlistMutationsTest::restoreRightAfterSoftDeleteSendsRequest() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));

  const MediaItem show = makeShow("tt_softdel", "Soft Deleted Show", 0, 1);
  bool deleted = false;
  server.responseHandler = [show, &deleted](const MockHttpServer::Request &request) {
    if (request.method == "GET" && request.path.startsWith("/api/items")) {
      MediaItem copy = show;
      copy.isDeleted = deleted;
      QJsonArray array{copy.toJsonObject()};
      return jsonResponse(QJsonDocument(array).toJson(QJsonDocument::Compact));
    }
    if (request.method == "DELETE" && request.path == "/api/items/tt_softdel") {
      deleted = true;
      return httpResponse(200, "OK", "{}");
    }
    if (request.method == "POST" && request.path == "/api/items/tt_softdel/restore") {
      deleted = false;
      return httpResponse(200, "OK", "{}");
    }
    return httpResponse(200, "OK", "{}");
  };

  WidgetHarness h([&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());

  auto *model = h.model;
  auto *deleteBtn = h.control<QPushButton>("watchlistDelete");
  auto *statusLabel = h.control<QLabel>("watchlistStatusText");

  h.loadAndShow({show}, -1);
  QTRY_COMPARE_WITH_TIMEOUT(model->rowCount(), 1, 2000);
  h.selectId("tt_softdel");
  QApplication::processEvents();

  deleteBtn->click();
  deleteBtn->click();
  QTRY_COMPARE_WITH_TIMEOUT(server.requestCount("DELETE", "/api/items/tt_softdel"), 1, 3000);
  QTRY_COMPARE(deleteBtn->text(), QStringLiteral("↺ Restore"));

  deleteBtn->click();

  QTRY_COMPARE_WITH_TIMEOUT(server.requestCount("POST", "/api/items/tt_softdel/restore"), 1, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(
      statusLabel->text().contains(QStringLiteral("Restored Soft Deleted Show")), 3000);
}

void WatchlistMutationsTest::restoreReportsOutcomeInStatusBar() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));

  MediaItem trashed = makeShow("tt_restore_report", "Reported Show", 0, 1);
  trashed.isDeleted = true;
  serveMockItems(server, {trashed});

  WidgetHarness h([&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());

  auto *model = h.model;
  auto *deleteBtn = h.control<QPushButton>("watchlistDelete");
  auto *statusLabel = h.control<QLabel>("watchlistStatusText");

  h.loadAndShow({trashed}, -1);

  QTRY_COMPARE_WITH_TIMEOUT(model->rowCount(), 1, 2000);
  h.selectId("tt_restore_report");
  QApplication::processEvents();
  QTRY_COMPARE(deleteBtn->text(), QStringLiteral("↺ Restore"));

  deleteBtn->click();

  QTRY_VERIFY_WITH_TIMEOUT(statusLabel->text().contains(QStringLiteral("Restored Reported Show")),
                           3000);
  QVERIFY(statusLabel->text().contains(QStringLiteral("Restored Reported Show")));
}

void WatchlistMutationsTest::addShowWithIgnoredFlagGoesToBottom() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());

  MediaItem s1 = makeShow("tt_high_priority", "High Priority MediaItem", 1, 2);
  QVERIFY(writeShowToDir(config.watchlistDir, s1));

  auto *client = h.client;
  auto *model = h.model;

  h.loadAndShow({s1}, -1);
  QCOMPARE(model->rowCount(), 1);

  client->addShow("tt_add_ign", "Newly Added Ignored MediaItem", 1, false, false, "", {}, false,
                  true);
  QTRY_COMPARE(model->rowCount(), 2);

  QSet<QString> diskIgnored = client->cachedIgnoredIds();
  QVERIFY(diskIgnored.contains("tt_add_ign"));

  QCOMPARE(idAt(*model, 0), QStringLiteral("tt_high_priority"));
  QCOMPARE(idAt(*model, 1), QStringLiteral("tt_add_ign"));
  QVERIFY(model->data(model->index(1, 0), WatchlistModel::IsIgnoredRole).toBool());
}

void WatchlistMutationsTest::addShowWithIgnoredFlagRegistersIgnoredId() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == "GET" && request.path.startsWith("/api/items")) {
      return jsonResponse("[]");
    }
    return jsonResponse("{}");
  };
  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());

  h.client->addShow("tt_add_ign_request", "Newly Added Ignored MediaItem", 1, false,
                    false, "", {}, false, true);
  QTRY_COMPARE_WITH_TIMEOUT(
      server.requestCount("POST", "/api/ignored/tt_add_ign_request"), 1, 3000);
  QVERIFY(h.client->cachedIgnoredIds().contains("tt_add_ign_request"));
}

QTEST_MAIN(WatchlistMutationsTest)
#include "watchlist_mutations_test.moc"
