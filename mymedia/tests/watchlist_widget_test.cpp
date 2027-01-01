#include "catalogue/addshowdialog.h"
#include "core/config.h"
#include "catalogue/imdbapi.h"
#include "core/models.h"
#include "kindle/kindlelibrary.h"
#include "kindle/posterreviewdialog.h"
#include "media/tree/mediatreemodel.h"
#include "media/tree/mediatreepopup.h"
#include "media/tree/mediatreewidget.h"
#include "mock_http_server.h"
#include "support/test_support.h"
#include "support/widget_harness.h"
#include "test_environment.h"
#include "watchlist/view/itemdetailswidget.h"
#include "watchlist/related/relateditemsdelegate.h"
#include "watchlist/related/relateditemsmodel.h"
#include "watchlist/related/relatedpanelcontroller.h"
#include "watchlist/view/tvmazesyncdialog.h"
#include "watchlist/view/untrackedmediadialog.h"
#include "catalogue/cataloguecontroller.h"
#include "api/watchlistclient.h"
#include "watchlist/view/watchlistdelegate.h"
#include "watchlist/model/watchlistmodel.h"
#include "watchlist/controller/watchlistservices.h"
#include "watchlist/view/watchlistwidget.h"
#include <QImage>
#include <QItemSelectionModel>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QPainter>
#include <QSet>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QSplitter>
#include <QtTest/QTest>
#include <common-qt/button_group.h>
#include <common-qt/in_app_toast.h>
#include <common-qt/json_store.h>
#include <common-qt/resizable_text_edit.h>
#include <common-qt/search_bar.h>
#include <common-qt/small_button.h>
#include <common-qt/status_controller.h>
#include <common-qt/tag_popup.h>
#include <common-qt/theme.h>
#include <common-qt/widgets.h>

#include <algorithm>
#include <functional>
#include <memory>
#include <optional>

using CommonUi::TagPopupBox;

/// Widget tests for mymedia's watchlist interactions and history dropdown.
class WatchlistWidgetTest : public QObject, public TestEnvironment {
  Q_OBJECT

private slots:
  void initTestCase() { init(); }
  void tagReloadPreservesSelectionAndFocus();
  void toolbarArrowKeysEnterAndReturnFromList();
  void tagFilterAndPopupSearchUpdateLive();
  void tagOptionsUpdateWhileContractCheckHoldsWrites();
  void playlistsFilterComposesWithExistingFilters();
  void titleEditEscapeCancelsAndReturnCommits();
  void backgroundRefreshPreservesScrollPositionAndSelection();
  void exportsAllFilteredTitlesAndCopiesMultiSelection();
  void selectionPreservedAfterBackgroundRefresh();
  void lazyLoadsPostersAroundVisibleWindowAndPrunesOld();
  void titleEditWhileBackgroundReloadPreservesTargetShow();
  void widgetRefreshesOnSseStateChange();
  void selectionTracksImdbIdWhenPriorityChangesReordersModel();
  void openExternalWatchlistIdSelectsDetails();
  void openLocallyOpensMatchingFolder();
  void openLocallyOutsideMarkedRootsHidesTheButton();
  void deletedLocalHistoryPathDoesNotPassFilterOrShowOpenButton();
  void bareHistoryPathIsNotTreatedAsTheWorkingDirectory();
  void untrackedMediaChipCountsDaemonEntries();
  void maintenanceActionsSendIntents();
  void untrackedMediaDialogAddsAndIgnoresInPlace();
  void tvmazeScanDialogShowsTheDaemonPlan();
  void detailsExposeMediumSpecificActions();
  void detailsStreamButtonOffersSeasonsAndWatchOrderMovies();
  void persistedPremiereMarkerRendersStartedSeason();
  void upcomingPremiereYearOnlyUsesYearEndAndInYearLabel();
  void editingItemSoItNoLongerMatchesFilterRemovesIt();
  void categoryPillsDriveTheListFilter();
  void seasonWatchedPopupSpawnsAtCursorPosition();
  void markWatchedButtonOpensPopupOnFirstClickAtStartup();
  void markWatchedActsOnTheTitleShownInDetails();
  void latestWatchedPanelShowsNewestFirstAndIgnoresMainFilters();
  void booksPillTurnsTheLatestPanelIntoTheReadingLog();
  void relatedItemsPanelListsReleasedTitlesUnderTheLatestWatched();
  void relatedPanelControllerOwnsPanelState();
  void relatedPanelPremieresIgnoreUnrelatedModelChanges();
  void premieresPanelListsUpcomingAndRecentPremieres();
  void premieresPanelDelegateColorsAiredRows();
  void relatedItemsDownloadArtworkTheDaemonResolved();
  void relatedItemClickOpensTheOriginalTitle();
  void relatedItemsContextMenuOffersAddAndIgnore();
  void kindleImportAssignsAConfidentCoverAndFlagsTheRest();
  void kindleImportIgnoresOpenLibrarySubjects();
  void kindleImportSearchesEveryImportedBook();
  void kindleImportReportsCatalogueFailureWithoutFlagging();
  void kindleImportKeepsTheCompletionDateOfAFinishedBook();
  void kindleImportKeepsLocalBookFields();
  void kindleImportKeepsAHandPickedCover();
  void kindleImportDoesNotFlagABookThatHasACover();
  void collectionMenuFilesTheSelectedBooks();
  void playlistMenuEditsTheSelectedBooksAndShowsPartialCount();
  void posterReviewDialogListsOnlyFlaggedBooks();
  void posterReviewDialogIgnoresABookForGood();
  void rowMenuUnignoresAKindleImport();
  void latestWatchedPanelLoadsThumbnailsWhenScrolled();
  void latestWatchedPanelClickShowsDetailsAndClearsMainSelection();
  void latestWatchedPanelDoubleClickPlaysOnlyAvailableCards();
  void torrentResumeShowsLoadingToastAndIgnoresRepeatClicks();
  void latestWatchedPanelMiddleClickOpensMediaTree();
  void mediaTreeKeepsNumberedFilmsDistinct();
  void rowMenuShowsTheMediaTreeForATitleKeptOnlyOnAPeer();
  void rowMenuSkipsTheMediaTreeForAPathOutsideMarkedFolders();
  void detailsHistoryButtonListsTheNewestFiveAndPlaysWhatItCan();
  void detailsHistoryButtonOffersAPeersCopy();
  void statusRowOnlyAppearsForImportantMessages();
  void mouseBackForwardNavigatesSelectionHistory();
  void keyboardNavigationKeepsSelectedRowVisible();
  void searchAndNotesAcceptMouseFocusAndTyping();
  void searchBarExposesWatchlistGrammarWithoutHistory();
  void searchTermsReachTheListDelegatesAndOnlyLatestDimsUpToDate();
  void latestWatchedPanelDetailsActionsActOnOpenedCard();
  void titleEditCommitsWhenSelectionChangesToAnotherItem();
  void addingGameOnVideoTabSwitchesToGamesCategory();
  void selectedRowKeepsSelectionSurfaceWithoutWindowFocus();
  void openButtonIsVisibleWithoutHoverOrSelection();
  void watchingBadgeUsesTheSameBoldWeightAsOtherBadges();
  void badgeAndStripeUseConfiguredRuleColorIncludingWatching();
};

void WatchlistWidgetTest::selectedRowKeepsSelectionSurfaceWithoutWindowFocus() {
  WidgetHarness h;
  QVERIFY(h.ready());
  const MediaItem item = makeShow("tt_row_surface", "Row surface", 1, 1);
  h.loadAndShow({item}, -1);
  const QModelIndex index = h.model->index(0, 0);
  QVERIFY(index.isValid());

  WatchlistDelegate delegate(nullptr);
  QStyleOptionViewItem option;
  option.initFrom(h.list->viewport());
  option.font = h.list->font();
  option.widget = nullptr;
  option.rect = QRect(0, 0, 300, 52);
  option.state &= ~(QStyle::State_MouseOver | QStyle::State_HasFocus |
                    QStyle::State_Active);
  option.state |= QStyle::State_Selected;
  const auto paint = [&]() {
    QImage image(option.rect.size(), QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    delegate.paint(&painter, option, index);
    return image.pixelColor(285, 26);
  };

  delegate.setOpenedImdbId(item.id);
  const QColor unfocused = paint();
  QVERIFY(unfocused.isValid());
  option.state |= QStyle::State_HasFocus | QStyle::State_Active;
  const QColor focused = paint();
  QCOMPARE(focused, unfocused);

  option.state &= ~QStyle::State_Selected;
  const QColor opened = paint();
  QVERIFY(opened != unfocused);
}

void WatchlistWidgetTest::openButtonIsVisibleWithoutHoverOrSelection() {
  QStandardItemModel model(2, 1);
  const QModelIndex localIndex = model.index(0, 0);
  model.setData(localIndex, QStringLiteral("Local title"), WatchlistModel::TitleRole);
  model.setData(localIndex, QStringLiteral("/media/example"),
                 WatchlistModel::LocalFolderRole);
  const QModelIndex remoteIndex = model.index(1, 0);
  model.setData(remoteIndex, QStringLiteral("Remote title"), WatchlistModel::TitleRole);
  model.setData(remoteIndex, QStringLiteral("Available"),
                 WatchlistModel::RemoteAvailabilityRole);

  WatchlistDelegate delegate(nullptr);
  delegate.setShowNotes(false);
  delegate.setShowPosterAction(false);
  delegate.setButtonFocused(false);

  QStyleOptionViewItem option;
  option.font = QApplication::font();
  option.rect = QRect(0, 0, 340, 52);
  option.state &= ~(QStyle::State_MouseOver | QStyle::State_Selected |
                    QStyle::State_HasFocus | QStyle::State_Active);

  for (const QModelIndex &index : {localIndex, remoteIndex}) {
    const QVector<CommonUi::CardAction> areas = delegate.actionAreas(option, index);
    const auto it = std::find_if(areas.cbegin(), areas.cend(), [](const CommonUi::CardAction &a) {
      return a.actionId == WatchlistDelegate::HoverLocal;
    });
    QVERIFY2(it != areas.cend(),
             "a playable row must expose its Open button without hover or selection");
    QVERIFY(it->rect.isValid());
    QVERIFY(option.rect.contains(it->rect.center()));

    const auto render = [&]() {
      QImage image(option.rect.size(), QImage::Format_ARGB32_Premultiplied);
      image.fill(Qt::transparent);
      QPainter painter(&image);
      delegate.paint(&painter, option, index);
      return image;
    };
    const QImage withButton = render();
    delegate.setShowOpenButton(false);
    const QImage withoutButton = render();
    delegate.setShowOpenButton(true);
    QVERIFY2(withButton.copy(it->rect) != withoutButton.copy(it->rect),
             "the Open button must be painted when the row is neither hovered nor selected");
  }
}

void WatchlistWidgetTest::watchingBadgeUsesTheSameBoldWeightAsOtherBadges() {
  QStandardItemModel model(1, 1);
  const QModelIndex index = model.index(0, 0);
  model.setData(index, QStringLiteral("Example"), WatchlistModel::TitleRole);
  model.setData(index, QStringLiteral("WATCHING"), WatchlistModel::EvaluationBadgeRole);

  QStyleOptionViewItem option;
  option.font = QApplication::font();
  option.rect = QRect(0, 0, 340, 52);

  WatchlistDelegate delegate(nullptr);
  delegate.setShowNotes(false);
  delegate.setShowOpenButton(false);
  delegate.setShowPosterAction(false);

  QImage actual(option.rect.size(), QImage::Format_ARGB32_Premultiplied);
  actual.fill(Qt::transparent);
  {
    QPainter painter(&actual);
    delegate.paint(&painter, option, index);
  }

  QFont badgeFont = option.font;
  badgeFont.setPointSize(8);
  badgeFont.setBold(true);
  const QFontMetrics metrics(badgeFont);
  constexpr int badgeLeft = 49;
  const int badgeWidth = metrics.horizontalAdvance(QStringLiteral("WATCHING")) + 6;
  const QRect badgeRect(badgeLeft, 25, badgeWidth, 24);

  QImage expected(option.rect.size(), QImage::Format_ARGB32_Premultiplied);
  expected.fill(CommonUi::themeColor(CommonUi::ColorRole::Surface));
  {
    QPainter painter(&expected);
    painter.setFont(badgeFont);
    painter.setPen(CommonUi::themeColor(CommonUi::ColorRole::SecondaryText));
    painter.drawText(badgeRect, Qt::AlignLeft | Qt::AlignVCenter,
                     metrics.elidedText(QStringLiteral("WATCHING"), Qt::ElideRight,
                                        badgeRect.width()));
  }
  QCOMPARE(actual.copy(badgeRect), expected.copy(badgeRect));
}

void WatchlistWidgetTest::badgeAndStripeUseConfiguredRuleColorIncludingWatching() {
  const QColor configured(QStringLiteral("#00bcd4"));
  const QColor staleStripe(QStringLiteral("#ff0000"));

  QStandardItemModel model(1, 1);
  const QModelIndex index = model.index(0, 0);
  model.setData(index, QStringLiteral("Example"), WatchlistModel::TitleRole);
  model.setData(index, QStringLiteral("WATCHING"), WatchlistModel::EvaluationBadgeRole);
  model.setData(index, configured, WatchlistModel::EvaluationBadgeColorRole);
  model.setData(index, staleStripe, WatchlistModel::EvaluationStripeColorRole);

  QStyleOptionViewItem option;
  option.font = QApplication::font();
  option.rect = QRect(0, 0, 340, 52);

  WatchlistDelegate delegate(nullptr);
  delegate.setShowNotes(false);
  delegate.setShowOpenButton(false);
  delegate.setShowPosterAction(false);

  QImage actual(option.rect.size(), QImage::Format_ARGB32_Premultiplied);
  actual.fill(Qt::transparent);
  {
    QPainter painter(&actual);
    delegate.paint(&painter, option, index);
  }

  QCOMPARE(actual.pixelColor(4, 26), configured);

  QFont badgeFont = option.font;
  badgeFont.setPointSize(8);
  badgeFont.setBold(true);
  const QFontMetrics metrics(badgeFont);
  constexpr int badgeLeft = 49;
  const int badgeWidth = metrics.horizontalAdvance(QStringLiteral("WATCHING")) + 6;
  const QRect badgeRect(badgeLeft, 25, badgeWidth, 24);

  QImage expected(option.rect.size(), QImage::Format_ARGB32_Premultiplied);
  expected.fill(CommonUi::themeColor(CommonUi::ColorRole::Surface));
  {
    QPainter painter(&expected);
    painter.setFont(badgeFont);
    painter.setPen(configured);
    painter.drawText(badgeRect, Qt::AlignLeft | Qt::AlignVCenter,
                     metrics.elidedText(QStringLiteral("WATCHING"), Qt::ElideRight,
                                        badgeRect.width()));
  }
  QCOMPARE(actual.copy(badgeRect), expected.copy(badgeRect));
}

void WatchlistWidgetTest::searchAndNotesAcceptMouseFocusAndTyping() {
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem alpha = makeShow("tt_focus_alpha", "Alpha Focus", 1, 1);
  MediaItem beta = makeShow("tt_focus_beta", "Beta Focus", 1, 1);
  alpha.addedAt = QDateTime::fromMSecsSinceEpoch(2000, QTimeZone::UTC);
  beta.addedAt = QDateTime::fromMSecsSinceEpoch(1000, QTimeZone::UTC);
  h.loadAndShowAndSelect({alpha, beta}, alpha.id);

  auto *search = h.control<QLineEdit>("watchlistSearch");
  auto *notes = h.control<QPlainTextEdit>("watchlistNotes");
  QVERIFY(notes->isEnabled());

  const auto describeFocus = []() {
    QWidget *focus = QApplication::focusWidget();
    return focus ? QStringLiteral("%1/%2").arg(
                       QString::fromUtf8(focus->metaObject()->className()),
                       focus->objectName())
                 : QStringLiteral("<none>");
  };

  // The window system hit-tests before the click ever reaches the widget, so
  // the point a user aims at must resolve to the control itself.
  const auto hitTest = [](QWidget *target, const QPoint &point) {
    QWidget *window = target->window();
    QWidget *hit =
        window->childAt(window->mapFromGlobal(target->mapToGlobal(point)));
    return hit ? QStringLiteral("%1/%2").arg(
                     QString::fromUtf8(hit->metaObject()->className()),
                     hit->objectName())
               : QStringLiteral("<none>");
  };
  const auto hitIsTarget = [](QWidget *target, const QPoint &point) {
    QWidget *window = target->window();
    QWidget *hit =
        window->childAt(window->mapFromGlobal(target->mapToGlobal(point)));
    return hit && (hit == target || target->isAncestorOf(hit));
  };
  QVERIFY2(hitIsTarget(search, search->rect().center()),
           qPrintable(QStringLiteral("search hit: %1")
                          .arg(hitTest(search, search->rect().center()))));

  // A plain left click must put the caret in the search field, not just sail
  // past it because some other widget re-grabs focus on the press.
  QTest::mouseClick(search, Qt::LeftButton);
  QVERIFY2(search->hasFocus(),
           qPrintable(QStringLiteral("focus: %1").arg(describeFocus())));
  QTest::keyClicks(search, QStringLiteral("Beta"));
  QCOMPARE(search->text(), QStringLiteral("Beta"));
  QTRY_COMPARE(h.model->rowCount(), 1);

  search->clear();
  QTRY_COMPARE(h.model->rowCount(), 2);
  h.selectId(alpha.id);

  QVERIFY2(hitIsTarget(notes, notes->rect().center()),
           qPrintable(QStringLiteral("notes hit: %1")
                          .arg(hitTest(notes, notes->rect().center()))));

  QTest::mouseClick(notes->viewport(), Qt::LeftButton);
  QVERIFY2(notes->hasFocus(),
           qPrintable(QStringLiteral("focus: %1").arg(describeFocus())));
  notes->clear();
  QTest::keyClicks(notes, QStringLiteral("typed"));
  QCOMPARE(notes->toPlainText(), QStringLiteral("typed"));
}

void WatchlistWidgetTest::tagReloadPreservesSelectionAndFocus() {
  WidgetHarness h;
  QVERIFY(h.ready());
  QVERIFY(seedPosterCache("tt_widget_alpha"));
  QVERIFY(seedPosterCache("tt_widget_beta"));

  auto *client = h.client;
  auto *list = h.list;

  MediaItem alpha = makeShow("tt_widget_alpha", "Alpha", 1, 1);
  MediaItem beta = makeShow("tt_widget_beta", "Beta", 1, 1);
  alpha.addedAt = QDateTime::fromMSecsSinceEpoch(2000, QTimeZone::UTC);
  beta.addedAt = QDateTime::fromMSecsSinceEpoch(1000, QTimeZone::UTC);

  h.loadAndShow({alpha, beta}, -1);

  auto *model = h.model;
  QCOMPARE(model->rowCount(), 2);
  list->setCurrentIndex(model->index(1, 0));
  list->setFocus();
  QWidget *focusedWidget = QApplication::focusWidget();

  beta.tags = {"Drama"};
  TestSupport::emitShowsLoaded(*client, {alpha, beta});
  QCoreApplication::processEvents();

  QCOMPARE(currentId(*list), QStringLiteral("tt_widget_beta"));
  QCOMPARE(QApplication::focusWidget(), focusedWidget);
}

void WatchlistWidgetTest::toolbarArrowKeysEnterAndReturnFromList() {
  WidgetHarness h;
  auto &widget = h.widget;
  QVERIFY(h.ready());
  QVERIFY(seedPosterCache("tt_toolbar_alpha"));
  QVERIFY(seedPosterCache("tt_toolbar_beta"));

  auto *list = h.list;
  auto *model = h.model;

  MediaItem alpha = makeShow("tt_toolbar_alpha", "Alpha", 1, 1);
  MediaItem beta = makeShow("tt_toolbar_beta", "Beta", 1, 1);
  alpha.addedAt = QDateTime::fromMSecsSinceEpoch(2000, QTimeZone::UTC);
  beta.addedAt = QDateTime::fromMSecsSinceEpoch(1000, QTimeZone::UTC);
  h.loadAndShow({alpha, beta}, -1);

  const QStringList controlNames = {"watchlistSearch", "watchlistTagFilter",
                                    "watchlistImport", "watchlistAdd",
                                    "watchlistSync",   "watchlistMaintenance"};
  for (const QString &name : controlNames) {
    auto *control = widget.findChild<QWidget *>(name);
    QVERIFY2(control, qPrintable(name));

    list->setCurrentIndex(model->index(1, 0));
    control->setFocus();
    QTest::keyClick(control, Qt::Key_Down);
    QCOMPARE(list->currentIndex().row(), 0);
    QVERIFY(list->viewport()->hasFocus());

    QTest::keyClick(list->viewport(), Qt::Key_Up);
    QVERIFY(control->hasFocus());
  }
}

void WatchlistWidgetTest::tagFilterAndPopupSearchUpdateLive() {
  QVERIFY(seedPosterCache("tt_tag_filter"));

  WidgetHarness h([](Config &config) { config.availableTags = {"ANIME"}; });
  auto &config = h.config;
  auto &widget = h.widget;
  QVERIFY(h.ready());

  auto *list = h.list;
  auto *filterButton = h.control<QPushButton>("watchlistTagFilter");
  QCOMPARE(filterButton->text(), QStringLiteral("Filter tags"));

  MediaItem show = makeShow("tt_tag_filter", "Tagged title", 1, 1);
  show.tags = {"Anime", "Comedy", "Fantasy"};
  h.loadAndShow({show}, -1, false);

  // The widget shares the application config, so tags discovered on shows land
  // in the same config object the settings dialog later edits.
  QCOMPARE(config.availableTags.size(), 3);
  QVERIFY(config.availableTags.contains(QStringLiteral("ANIME")));
  QVERIFY(config.availableTags.contains(QStringLiteral("COMEDY")));
  QVERIFY(config.availableTags.contains(QStringLiteral("FANTASY")));
  const QJsonObject savedConfig =
      CommonUi::JsonStore::readObject(Config::configFilePath());
  const QJsonArray savedTags =
      savedConfig.value(QStringLiteral("available_tags")).toArray();
  QVERIFY(savedTags.contains(QJsonValue(QStringLiteral("ANIME"))));
  QVERIFY(savedTags.contains(QJsonValue(QStringLiteral("COMEDY"))));
  QVERIFY(savedTags.contains(QJsonValue(QStringLiteral("FANTASY"))));
  QCOMPARE(filterButton->text(), QStringLiteral("Filter tags"));

  Config updatedConfig = config;
  updatedConfig.availableTags.append("SCI-FI");
  updatedConfig.availableTags.append("COMEDY");
  updatedConfig.availableTags.append("FANTASY");
  updatedConfig.availableTags.append("DOCUMENTARY");
  widget.updateConfig(updatedConfig);

  auto *model = qobject_cast<WatchlistModel *>(list->model());
  QVERIFY(model);
  QCOMPARE(model->rowCount(), 1);

  widget.show();
  filterButton->click();
  auto *filterPopup = widget.findChild<TagPopupBox *>();
  QVERIFY(filterPopup);
  auto *popupSearch = filterPopup->findChild<QLineEdit *>("tagPopupSearch");
  QVERIFY(popupSearch);

  QStringList popupOrder;
  const auto popupButtons = filterPopup->findChildren<QPushButton *>();
  for (const QPushButton *btn : popupButtons) {
    if (btn->objectName() != QLatin1String("allTagsOption"))
      popupOrder.append(btn->text());
  }
  const QStringList expectedOrder = {"NO TAGS",     "ANIME",   "COMEDY",
                                     "DOCUMENTARY", "FANTASY", "SCI-FI"};
  QCOMPARE(popupOrder, expectedOrder);

  auto *comedy = filterPopup->findChild<QPushButton *>("COMEDY");
  auto *anime = filterPopup->findChild<QPushButton *>("ANIME");
  QVERIFY(comedy);
  QVERIFY(anime);
  QVERIFY(filterPopup->findChild<QPushButton *>("SCI-FI"));
  QVERIFY(filterPopup->findChild<QPushButton *>("DOCUMENTARY"));
  popupSearch->setText("med");
  QVERIFY(!comedy->isHidden());
  QVERIFY(anime->isHidden());
  QTest::mouseClick(comedy, Qt::LeftButton);
  QCOMPARE(filterButton->text(), QStringLiteral("Filter tags (1)"));
  QTRY_COMPARE(model->rowCount(), 1);
  QTRY_VERIFY(!h.api.cachedThumbnail("tt_tag_filter").isNull());

  TagPopupBox filterPopupForReset({"Comedy", "Anime"}, {"COMEDY"}, nullptr,
                                  false, "Filter by Tag", 0,
                                  /*showAllOption=*/true);
  QSignalSpy changedSpy(&filterPopupForReset, &TagPopupBox::tagsChanged);
  auto *allTagsOption =
      filterPopupForReset.findChild<QPushButton *>("allTagsOption");
  QVERIFY(allTagsOption);
  filterPopupForReset.show();
  QTest::mouseClick(allTagsOption, Qt::LeftButton);
  QCOMPARE(changedSpy.count(), 1);
  QVERIFY(changedSpy.takeFirst().at(0).toStringList().isEmpty());

  TagPopupBox popup({"Comedy", "Anime", "Fantasy"}, {}, nullptr, true,
                    "Filter by Tag");
  auto *secondPopupSearch = popup.findChild<QLineEdit *>("tagPopupSearch");
  QVERIFY(secondPopupSearch);
  secondPopupSearch->setText("med");
  QVERIFY(!popup.findChild<QPushButton *>("COMEDY")->isHidden());
  QVERIFY(popup.findChild<QPushButton *>("ANIME")->isHidden());
}

void WatchlistWidgetTest::tagOptionsUpdateWhileContractCheckHoldsWrites() {
  QVERIFY(seedPosterCache("tt_tag_deferred"));

  WidgetHarness h([](Config &config) { config.availableTags = {"ANIME"}; });
  QVERIFY(h.ready());
  h.client->setWriteGate(WatchlistGateway::WriteGate::Deferred);

  MediaItem show = makeShow("tt_tag_deferred", "Deferred tags", 1, 1);
  show.tags = {"Comedy", "Drama"};
  h.loadAndShow({show}, -1, false);

  QVERIFY(h.config.availableTags.contains(QStringLiteral("COMEDY")));
  QVERIFY(h.config.availableTags.contains(QStringLiteral("DRAMA")));
  const QJsonObject savedConfig =
      CommonUi::JsonStore::readObject(Config::configFilePath());
  const QJsonArray savedTags =
      savedConfig.value(QStringLiteral("available_tags")).toArray();
  QVERIFY(savedTags.contains(QJsonValue(QStringLiteral("COMEDY"))));
  QVERIFY(savedTags.contains(QJsonValue(QStringLiteral("DRAMA"))));
}

void WatchlistWidgetTest::playlistsFilterComposesWithExistingFilters() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  const QString alphaId = QStringLiteral("tt_playlist_alpha");
  const QString betaId = QStringLiteral("tt_playlist_beta");
  daemon.responseHandler = [alphaId,
                            betaId](const MockHttpServer::Request &request) {
    if (request.method == QStringLiteral("GET") &&
        request.path == QStringLiteral("/api/playlists")) {
      const QJsonArray playlists{
          QJsonObject{{QStringLiteral("name"), QStringLiteral("Movie Night")},
                      {QStringLiteral("item_ids"), QJsonArray{alphaId}}},
          QJsonObject{{QStringLiteral("name"), QStringLiteral("Series Club")},
                      {QStringLiteral("item_ids"), QJsonArray{betaId}}},
          QJsonObject{{QStringLiteral("name"), QStringLiteral("Empty Queue")},
                      {QStringLiteral("item_ids"), QJsonArray{}}}};
      return jsonResponse(
          QJsonDocument(QJsonObject{{QStringLiteral("playlists"), playlists}})
              .toJson(QJsonDocument::Compact));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h([&daemon](Config &config) {
    config.watchlistApiUrl = daemon.apiUrl();
    config.availableTags = {QStringLiteral("Anime")};
  });
  QVERIFY(h.ready());
  QVERIFY(seedPosterCache(alphaId));
  QVERIFY(seedPosterCache(betaId));
  QVERIFY(seedPosterCache(QStringLiteral("tt_playlist_outside")));
  MediaItem alpha = makeMovie(alphaId, QStringLiteral("Alpha movie"));
  alpha.tags = {QStringLiteral("Anime")};
  alpha.localPath = QStringLiteral("/media/alpha");
  MediaItem beta = makeShow(betaId, QStringLiteral("Beta show"), 1, 1);
  beta.tags = {QStringLiteral("Anime")};
  MediaItem outside = makeMovie(QStringLiteral("tt_playlist_outside"),
                                QStringLiteral("Outside movie"));
  outside.tags = {QStringLiteral("Anime")};
  outside.localPath = QStringLiteral("/media/outside");
  h.loadAndShow({alpha, beta, outside}, -1);
  QTRY_COMPARE(h.client->cachedPlaylists().size(), 3);

  auto *playlistsButton = h.control<QPushButton>("watchlistPlaylistsFilter");
  auto *tagsButton = h.control<QPushButton>("watchlistTagFilter");
  QVERIFY(playlistsButton->geometry().right() < tagsButton->geometry().left());
  QCOMPARE(playlistsButton->text(), QStringLiteral("Playlists"));
  QTest::mouseClick(playlistsButton, Qt::LeftButton);
  auto *playlistPopup = h.widget.findChild<CommonUi::SelectionPopupBox *>();
  QVERIFY(playlistPopup);
  auto *movieNight = playlistPopup->findChild<QPushButton *>("Movie Night");
  auto *seriesClub = playlistPopup->findChild<QPushButton *>("Series Club");
  QVERIFY(movieNight);
  QVERIFY(seriesClub);
  QTest::mouseClick(movieNight, Qt::LeftButton);
  QTRY_COMPARE(h.model->rowCount(), 1);
  QTest::mouseClick(seriesClub, Qt::LeftButton);
  QTRY_COMPARE(h.model->rowCount(), 2);
  QVERIFY(TestSupport::idsOf(*h.model).contains(alphaId));
  QVERIFY(TestSupport::idsOf(*h.model).contains(betaId));
  QVERIFY(!TestSupport::idsOf(*h.model).contains(outside.id));
  QCOMPARE(playlistsButton->text(), QStringLiteral("Playlists (2)"));
  playlistPopup->close();

  QTest::mouseClick(tagsButton, Qt::LeftButton);
  auto *tagPopup = h.widget.findChild<TagPopupBox *>();
  QVERIFY(tagPopup);
  auto *anime = tagPopup->findChild<QPushButton *>("ANIME");
  QVERIFY(anime);
  QTest::mouseClick(anime, Qt::LeftButton);
  QTRY_COMPARE(h.model->rowCount(), 2);

  auto *search = h.control<QLineEdit>("watchlistSearch");
  search->setText(QStringLiteral("Alpha"));
  QTRY_COMPARE(h.model->rowCount(), 1);
  search->clear();
  QTRY_COMPARE(h.model->rowCount(), 2);

  auto *localOnly = h.control<QAbstractButton>("watchlistShowLocalOnly");
  localOnly->setChecked(true);
  QTRY_COMPARE(h.model->rowCount(), 1);
  QVERIFY(TestSupport::idsOf(*h.model).contains(alphaId));
  localOnly->setChecked(false);
  QTRY_COMPARE(h.model->rowCount(), 2);

  QTest::mouseClick(playlistsButton, Qt::LeftButton);
  playlistPopup = h.widget.findChild<CommonUi::SelectionPopupBox *>();
  QVERIFY(playlistPopup);
  auto *allPlaylists = playlistPopup->findChild<QPushButton *>("allTagsOption");
  QVERIFY(allPlaylists);
  QCOMPARE(allPlaylists->text(), QStringLiteral("All Playlists"));
  QTest::mouseClick(allPlaylists, Qt::LeftButton);
  QTRY_COMPARE(h.model->rowCount(), 3);
  QCOMPARE(playlistsButton->text(), QStringLiteral("Playlists"));
  QTRY_VERIFY(!h.widget.findChild<CommonUi::SelectionPopupBox *>());

  QTest::mouseClick(playlistsButton, Qt::LeftButton);
  playlistPopup = h.widget.findChild<CommonUi::SelectionPopupBox *>();
  QVERIFY(playlistPopup);
  QTRY_VERIFY(playlistPopup->isVisible());
  auto *emptyQueue = playlistPopup->findChild<QPushButton *>("Empty Queue");
  QVERIFY(emptyQueue);
  QTest::mouseClick(emptyQueue, Qt::LeftButton);
  QTRY_COMPARE(h.model->rowCount(), 0);
  allPlaylists = playlistPopup->findChild<QPushButton *>("allTagsOption");
  QVERIFY(allPlaylists);
  QTest::mouseClick(allPlaylists, Qt::LeftButton);
  QTRY_COMPARE(h.model->rowCount(), 3);
}

void WatchlistWidgetTest::titleEditEscapeCancelsAndReturnCommits() {
  QVERIFY(seedPosterCache("tt_title_edit"));

  QWidget host;
  WidgetHarness h({}, &host);
  auto &widget = h.widget;
  QVERIFY(h.ready());
  QShortcut escapeShortcut(QKeySequence(Qt::Key_Escape), &host);
  escapeShortcut.setContext(Qt::WindowShortcut);
  int escapeShortcutActivations = 0;
  connect(&escapeShortcut, &QShortcut::activated, &host,
          [&escapeShortcutActivations]() { ++escapeShortcutActivations; });
  host.show();
  widget.show();

  auto *client = h.client;
  auto *title = h.control<QLabel>("watchlistTitle");
  auto *editor = h.control<QLineEdit>("watchlistTitleEdit");

  MediaItem show = makeShow("tt_title_edit", "Original title", 0, 1);
  QSignalSpy loadedSpy(client, &WatchlistClient::showsLoaded);
  client->cacheShows({show});
  h.loadAndShow({show}, -1);
  QCOMPARE(loadedSpy.count(), 1);

  QTest::mouseClick(title, Qt::LeftButton);
  QVERIFY(editor->isVisible());
  editor->setText("Edited title");
  QTest::keyClick(editor, Qt::Key_Escape);
  QVERIFY(!editor->isVisible());
  QVERIFY(widget.isVisible());
  QCOMPARE(escapeShortcutActivations, 0);
  QApplication::processEvents();
  QCOMPARE(title->text(), QStringLiteral("Original title"));

  QCOMPARE(client->cachedActiveShows().value(0).title,
           QStringLiteral("Original title"));

  QTest::mouseClick(title, Qt::LeftButton);
  QVERIFY(editor->isVisible());
  editor->setText("Return committed title");
  QTest::keyClick(editor, Qt::Key_Return);
  QTRY_VERIFY(!editor->isVisible());
  QTRY_COMPARE(title->text(), QStringLiteral("Return committed title"));

  QCOMPARE(client->cachedActiveShows().value(0).title,
           QStringLiteral("Return committed title"));

  QTest::mouseClick(title, Qt::LeftButton);
  QVERIFY(editor->isVisible());
  editor->setText("Poster committed title");
  QTest::mouseClick(h.widget.posterLabel(), Qt::LeftButton);
  QTRY_VERIFY(!editor->isVisible());
  QTRY_COMPARE(title->text(), QStringLiteral("Poster committed title"));
  QCOMPARE(client->cachedActiveShows().value(0).title,
           QStringLiteral("Poster committed title"));
}

void WatchlistWidgetTest::
    backgroundRefreshPreservesScrollPositionAndSelection() {
  Config config;
  ImdbApi api;
  WatchlistClient clientOwner(config);
  WatchlistServices services(&clientOwner, &api);
  api.setWatchlistClient(&clientOwner);
  WatchlistWidget widget(config, &services);
  widget.setSortByRecentlyWatched(false);
  widget.show();
  auto *client = &clientOwner;
  auto *list = widget.findChild<QListView *>("watchlistItems");
  QVERIFY(client);
  QVERIFY(list);
  auto *model = qobject_cast<WatchlistModel *>(list->model());
  QVERIFY(model);

  QList<MediaItem> shows;
  for (int index = 0; index < 200; ++index) {
    MediaItem show = makeShow(QString("tt_page_%1").arg(index),
                              QString("Page MediaItem %1").arg(index), 1, 1);
    show.addedAt = QDateTime::fromMSecsSinceEpoch(2000 - index, QTimeZone::UTC);
    shows.append(show);
  }
  TestSupport::emitShowsLoaded(*client, shows);
  QCoreApplication::processEvents();
  list->setCurrentIndex(model->index(0, 0));
  const QModelIndex deepIndex = model->index(180, 0);
  list->scrollTo(deepIndex, QAbstractItemView::PositionAtCenter);
  QTRY_VERIFY(list->visualRect(deepIndex).intersects(list->viewport()->rect()));
  const int scrollValue = list->verticalScrollBar()->value();
  QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                    list->visualRect(deepIndex).center());
  QApplication::processEvents();
  QCOMPARE(currentId(*list),
           deepIndex.data(WatchlistModel::ImdbIdRole).toString());
  QCOMPARE(list->verticalScrollBar()->value(), scrollValue);
  const QModelIndex upperIndex = model->index(15, 0);
  list->scrollTo(upperIndex, QAbstractItemView::PositionAtCenter);
  QTRY_VERIFY(
      list->visualRect(upperIndex).intersects(list->viewport()->rect()));
  const int upperScrollValue = list->verticalScrollBar()->value();
  QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                    list->visualRect(upperIndex).center());
  QApplication::processEvents();
  QCOMPARE(currentId(*list),
           upperIndex.data(WatchlistModel::ImdbIdRole).toString());
  QCOMPARE(list->verticalScrollBar()->value(), upperScrollValue);
  const QString clickedId =
      upperIndex.data(WatchlistModel::ImdbIdRole).toString();

  TestSupport::emitShowsLoaded(*client, shows);
  QCoreApplication::processEvents();

  QCOMPARE(currentId(*list), clickedId);
  QVERIFY(model->rowCount() > 180);
  QApplication::processEvents();
  QCOMPARE(list->verticalScrollBar()->value(), upperScrollValue);
}

void WatchlistWidgetTest::exportsAllFilteredTitlesAndCopiesMultiSelection() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  const QDateTime now = QDateTime::currentDateTime().toUTC();
  MediaItem s1 = makeMovie("tt_export_a", "Filtered Alpha");
  s1.addedAt = now;
  MediaItem s2 = makeMovie("tt_export_b", "Filtered Beta");
  s2.addedAt = now;
  MediaItem s3 = makeMovie("tt_other", "Another Title");
  s3.addedAt = now;
  const QList<MediaItem> shows = {s1, s2, s3};

  WatchlistModel pagedModel;
  pagedModel.setSortByRecentlyWatched(false);
  pagedModel.setShows(shows);

  pagedModel.setFilter("Filtered", QStringList{});
  QCOMPARE(pagedModel.rowCount(), 2);
  QCOMPARE(pagedModel.matchedTitles(),
           QStringList({"Filtered Alpha", "Filtered Beta"}));

  WidgetHarness h;
  auto &widget = h.widget;
  QVERIFY(h.ready());
  widget.resize(1100, 800);

  auto *model = h.model;
  auto *list = h.list;
  auto *search = h.control<QLineEdit>("watchlistSearch");
  auto *maintenanceButton = h.control<QPushButton>("watchlistMaintenance");
  QVERIFY(maintenanceButton && maintenanceButton->menu());
  QAction *exportAction = nullptr;
  for (QAction *action : maintenanceButton->menu()->actions()) {
    if (action->text() == QStringLiteral("Export filtered titles")) {
      exportAction = action;
      break;
    }
  }
  QVERIFY(exportAction);

  h.loadAndShow(shows, -1, false);
  search->setText("Filtered");
  QTRY_COMPARE(model->matchedCount(), 2);
  exportAction->trigger();
  QCOMPARE(QApplication::clipboard()->text(),
           QStringLiteral("Filtered Alpha\nFiltered Beta"));

  widget.show();
  search->clear();
  QTRY_COMPARE(model->matchedCount(), 3);
  QTRY_COMPARE(model->rowCount(), 3);
  const QModelIndex first = model->index(0, 0);
  const QModelIndex third = model->index(2, 0);
  const QModelIndex second = model->index(1, 0);
  QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::NoModifier,
                    list->visualRect(first).center());
  QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::ShiftModifier,
                    list->visualRect(third).center());
  QCOMPARE(list->selectionModel()->selectedRows().size(), 3);
  QTest::mouseClick(list->viewport(), Qt::LeftButton, Qt::ControlModifier,
                    list->visualRect(second).center());
  QCOMPARE(list->selectionModel()->selectedRows().size(), 2);

  QVERIFY(QMetaObject::invokeMethod(&widget, "copySelectedTitles",
                                    Qt::DirectConnection));
  QCOMPARE(QApplication::clipboard()->text(),
           QStringLiteral("Another Title\nFiltered Beta"));
}

void WatchlistWidgetTest::selectionPreservedAfterBackgroundRefresh() {
  Config config;
  ImdbApi api;
  WatchlistClient clientOwner(config);
  WatchlistServices services(&clientOwner, &api);
  api.setWatchlistClient(&clientOwner);
  WatchlistWidget widget(config, &services);
  widget.setSortByRecentlyWatched(false);
  auto *client = &clientOwner;
  auto *list = widget.findChild<QListView *>("watchlistItems");
  auto *model = qobject_cast<WatchlistModel *>(list->model());

  MediaItem s1 = makeShow("tt1", "A", 1, 1);
  MediaItem s2 = makeShow("tt2", "B", 1, 1);
  MediaItem s3 = makeShow("tt3", "C", 1, 1);
  s1.addedAt = QDateTime::fromMSecsSinceEpoch(3000, QTimeZone::UTC);
  s2.addedAt = QDateTime::fromMSecsSinceEpoch(2000, QTimeZone::UTC);
  s3.addedAt = QDateTime::fromMSecsSinceEpoch(1000, QTimeZone::UTC);
  TestSupport::emitShowsLoaded(*client, {s1, s2, s3});
  QCoreApplication::processEvents();

  list->setCurrentIndex(model->index(1, 0));
  QCOMPARE(currentId(*list), QStringLiteral("tt2"));

  MediaItem s0 = makeShow("tt0", "Top Priority", 0, 1);
  s0.addedAt = QDateTime::fromMSecsSinceEpoch(4000, QTimeZone::UTC);
  TestSupport::emitShowsLoaded(*client, {s0, s1, s2, s3});
  QCoreApplication::processEvents();

  QCOMPARE(currentId(*list), QStringLiteral("tt2"));
  QCOMPARE(list->currentIndex().row(), 2);
}

void WatchlistWidgetTest::lazyLoadsPostersAroundVisibleWindowAndPrunesOld() {
  WidgetHarness h;
  auto &api = h.api;
  auto &widget = h.widget;
  QVERIFY(h.ready());
  for (int i = 0; i < 60; ++i) {
    QVERIFY(seedPosterCache(QString("tt_lazy_%1").arg(i)));
  }

  auto *list = h.list;

  QList<MediaItem> shows;
  for (int i = 0; i < 60; ++i) {
    MediaItem s = makeShow(QString("tt_lazy_%1").arg(i),
                           QString("Lazy MediaItem %1").arg(i), 1, 1);
    s.addedAt =
        QDateTime::fromMSecsSinceEpoch(60000 - i * 1000, QTimeZone::UTC);
    shows.append(s);
  }

  h.loadAndShow(shows, -1);

  QVERIFY(api.isPosterOnDisk("tt_lazy_0"));
  QVERIFY(api.isPosterOnDisk("tt_lazy_15"));
  QVERIFY(api.isPosterInMemory("tt_lazy_0"));
  QVERIFY(!api.isPosterInMemory("tt_lazy_15"));
  QVERIFY(!api.isPosterInMemory("tt_lazy_55"));
  QTRY_VERIFY(!api.cachedThumbnail("tt_lazy_0").isNull());
  QCOMPARE(api.cachedThumbnail("tt_lazy_0").size(), QSize(64, 88));

  auto *model = h.model;
  list->setCurrentIndex(model->index(55, 0));
  list->scrollTo(model->index(55, 0), QAbstractItemView::PositionAtCenter);
  widget.updateLazyLoadedItems();
  QApplication::processEvents();

  QVERIFY(api.isPosterInMemory("tt_lazy_55"));
  QVERIFY(!api.isPosterInMemory("tt_lazy_0"));
  QTRY_VERIFY(!api.cachedThumbnail("tt_lazy_55").isNull());
}

void WatchlistWidgetTest::titleEditWhileBackgroundReloadPreservesTargetShow() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());

  MediaItem s1 = makeShow("tt1", "Original Alpha", 1, 1);
  MediaItem s2 = makeShow("tt2", "Original Beta", 1, 1);
  s1.addedAt = QDateTime::fromMSecsSinceEpoch(2000, QTimeZone::UTC);
  s2.addedAt = QDateTime::fromMSecsSinceEpoch(1000, QTimeZone::UTC);

  QVERIFY(writeShowToDir(config.watchlistDir, s1));
  QVERIFY(writeShowToDir(config.watchlistDir, s2));

  auto *client = h.client;
  auto *list = h.list;
  auto *titleLabel = h.control<QLabel>("watchlistTitle");
  auto *titleEdit = h.control<QLineEdit>("watchlistTitleEdit");
  auto *model = h.model;

  h.loadAndShowAndSelect({s1, s2}, "tt2");
  QCOMPARE(currentId(*list), QStringLiteral("tt2"));

  QTest::mouseClick(titleLabel, Qt::LeftButton);
  QVERIFY(titleEdit->isVisible());
  titleEdit->setText("Edited Beta");

  MediaItem s0 = makeShow("tt0", "Priority Zero", 0, 2);
  TestSupport::emitShowsLoaded(*client, {s0, s1, s2});
  QCoreApplication::processEvents();

  QTest::keyClick(titleEdit, Qt::Key_Return);
  QVERIFY(!titleEdit->isVisible());

  const int editedRow = rowOf(*model, "tt2");
  QVERIFY(editedRow >= 0);
  QCOMPARE(model->data(model->index(editedRow, 0), WatchlistModel::TitleRole)
               .toString(),
           QStringLiteral("Edited Beta"));
}

void WatchlistWidgetTest::widgetRefreshesOnSseStateChange() {
  MockHttpServer server;
  QVERIFY(server.listen());
  int showFetches = 0;
  server.responseHandler = [&showFetches](
                               const MockHttpServer::Request &request) {
    // Count only the collection fetch: item-scoped lookups the details pane
    // makes share the /api/items prefix, and counting them would report extra
    // "show fetches" for one refresh.
    if (request.method == "GET" &&
        request.path.startsWith(QStringLiteral("/api/items?"))) {
      MediaItem show = makeShow(
          "tt1234567", showFetches++ == 0 ? "Initial" : "Refreshed", 0, 1);
      QJsonArray response{show.toJsonObject()};
      const QByteArray body =
          QJsonDocument(response).toJson(QJsonDocument::Compact);
      const QByteArray revision = showFetches == 1 ? "r1" : "r2";
      return QByteArray("HTTP/1.1 200 OK\r\nContent-Type: "
                        "application/json\r\nX-Watchlist-Revision: ") +
             revision +
             "\r\nContent-Length: " + QByteArray::number(body.size()) +
             "\r\nConnection: close\r\n\r\n" + body;
    }
    if (request.method == "GET" && request.path == "/api/custom-order") {
      return QByteArray("[]");
    }
    if (request.method == "GET" && request.path == "/api/events") {
      const QByteArray body = "event: state\ndata: {\"revision\":\"r2\"}\n\n";
      return QByteArray("HTTP/1.1 200 OK\r\nContent-Type: "
                        "text/event-stream\r\nContent-Length: ") +
             QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" +
             body;
    }
    return QByteArray("[]");
  };

  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  auto &widget = h.widget;
  widget.setSortByRecentlyWatched(false);
  widget.show();
  // MainWindow owns this call in the app; the single SSE stream lives in the
  // client.
  h.client->enableEventStream();
  widget.initialize();

  auto *model = h.model;
  QTRY_COMPARE(model->rowCount(), 1);
  QTRY_COMPARE(
      model->data(model->index(0, 0), WatchlistModel::TitleRole).toString(),
      QStringLiteral("Refreshed"));
  QTRY_COMPARE(showFetches, 2);
}

void WatchlistWidgetTest::
    selectionTracksImdbIdWhenPriorityChangesReordersModel() {
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem s1 = makeShow("tt1", "MediaItem One", 1, 1);
  MediaItem s2 = makeShow("tt2", "MediaItem Two", 1, 2);

  auto *client = h.client;
  auto *list = h.list;
  auto *model = h.model;

  h.loadAndShow({s1, s2}, -1);
  QCOMPARE(idAt(*model, 0), QStringLiteral("tt2"));
  QCOMPARE(idAt(*model, 1), QStringLiteral("tt1"));

  h.selectId("tt1");
  QCOMPARE(currentId(*list), QStringLiteral("tt1"));

  s1.totalUnits = 2;
  s1.addedAt = QDateTime::fromMSecsSinceEpoch(5000, QTimeZone::UTC);
  s2.addedAt = QDateTime::fromMSecsSinceEpoch(1000, QTimeZone::UTC);

  TestSupport::emitShowsLoaded(*client, {s1, s2});
  QCoreApplication::processEvents();
  QCOMPARE(idAt(*model, 0), QStringLiteral("tt1"));

  QCOMPARE(currentId(*list), QStringLiteral("tt1"));
  QCOMPARE(list->currentIndex().row(), 0);
}

void WatchlistWidgetTest::openExternalWatchlistIdSelectsDetails() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const MediaItem first =
      makeShow(QStringLiteral("tt_open_first"), QStringLiteral("First"), 0, 1);
  const MediaItem target =
      makeMovie(QStringLiteral("tt_open_target"), QStringLiteral("Target"));
  h.loadAndShow({first, target}, 0);
  QCOMPARE(h.widget.detailsWidget()->currentImdbId(), first.id);

  h.widget.openItemById(target.id);

  QCOMPARE(currentId(*h.list), target.id);
  QCOMPARE(h.widget.detailsWidget()->currentImdbId(), target.id);

  const MediaItem loadedLater = makeShow(QStringLiteral("tt_open_later"),
                                         QStringLiteral("Loaded later"), 0, 1);
  h.widget.openItemById(loadedLater.id);
  TestSupport::emitShowsLoaded(*h.client, {first, target, loadedLater});

  QCOMPARE(currentId(*h.list), loadedLater.id);
  QCOMPARE(h.widget.detailsWidget()->currentImdbId(), loadedLater.id);
}

void WatchlistWidgetTest::openLocallyOpensMatchingFolder() {
  WidgetHarness h;
  auto &tempDir = h.tempDir;
  auto &widget = h.widget;
  QVERIFY(h.ready());
  QVERIFY(seedPosterCache("tt_local_open"));

  const QString matchingFolder = tempDir.filePath("torrents/Example MediaItem");
  QVERIFY(writeTestFile(matchingFolder + "/episode.mkv", "media"));

  MediaItem show = makeShow("tt_local_open", "Example MediaItem", 0, 1);
  show.localPath = matchingFolder;
  h.loadAndShow({show}, -1, false);
  widget.refreshLocalRoots({tempDir.filePath("torrents")});
  QCoreApplication::processEvents();
  h.selectId("tt_local_open");
  h.widget.show();
  QApplication::processEvents();

  h.list->scrollTo(h.list->currentIndex());
  QApplication::processEvents();
  QVERIFY(clickDelegateOpenButton(h.list));

  auto *popup = widget.mediaTreePopup();
  QVERIFY(popup);
  QVERIFY(popup->isVisible());
  QCOMPARE(popup->treeWidget()->currentPath(), matchingFolder);
}

void WatchlistWidgetTest::openLocallyOutsideMarkedRootsHidesTheButton() {
  WidgetHarness h;
  auto &tempDir = h.tempDir;
  auto &widget = h.widget;
  QVERIFY(h.ready());
  QVERIFY(seedPosterCache("tt_unmarked_open"));

  const QString markedRoot = tempDir.filePath("Media");
  QVERIFY(QDir().mkpath(markedRoot));
  const QString releaseDir =
      tempDir.filePath("torrents/[ExampleGroup] Example Series B (BD 1080p)/01 "
                       "- Example Series B");
  const QString episode =
      releaseDir + "/[ExampleGroup] Example Series B - 02v2 [A1B2C3D4].mkv";
  QVERIFY(writeTestFile(episode, "media"));

  MediaItem show = makeShow("tt_unmarked_open", "Example Series B", 0, 1);
  show.lastWatchedPath = episode;
  h.loadAndShow({show}, -1, false);
  widget.refreshLocalRoots({markedRoot});
  QCoreApplication::processEvents();
  h.selectId("tt_unmarked_open");
  h.widget.show();
  QApplication::processEvents();

  h.list->scrollTo(h.list->currentIndex());
  QApplication::processEvents();
  const MediaItem *loaded =
      h.model->showById(QStringLiteral("tt_unmarked_open"));
  QVERIFY(loaded);
  QCOMPARE(h.model->localFolderFor(*loaded), QString());
  QVERIFY(!clickDelegateOpenButton(h.list));
  QVERIFY(!widget.mediaTreePopup());
}

void WatchlistWidgetTest::
    deletedLocalHistoryPathDoesNotPassFilterOrShowOpenButton() {
  WidgetHarness h;
  auto &tempDir = h.tempDir;
  QVERIFY(h.ready());

  const QString markedRoot = tempDir.filePath("torrents");
  const QString releaseDir = markedRoot + "/The.Body.2026.S01.1080p.WEB-DL";
  const QString episode = releaseDir + "/The.Body.S01E08.mkv";
  QVERIFY(writeTestFile(episode, "episode"));
  QVERIFY(QDir(releaseDir).removeRecursively());
  QVERIFY(QDir(markedRoot).exists());
  QVERIFY(!QFileInfo::exists(episode));

  MediaItem show =
      makeShow("tt_deleted_local_history", "Example Series F", 1, 8);
  show.lastWatchedPath = episode;
  h.loadAndShow({show}, -1, false);
  h.widget.refreshLocalRoots({markedRoot});
  QCoreApplication::processEvents();
  h.selectId(show.id);
  h.widget.show();
  QApplication::processEvents();

  const MediaItem *loaded = h.model->showById(show.id);
  QVERIFY(loaded);
  QCOMPARE(h.model->localFolderFor(*loaded), QString());

  auto *localOnly = h.control<QAbstractButton>("watchlistShowLocalOnly");
  QVERIFY(localOnly);
  localOnly->setChecked(true);
  QCOMPARE(h.list->model()->rowCount(), 0);

  localOnly->setChecked(false);
  QCOMPARE(h.list->model()->rowCount(), 1);
  h.selectId(show.id);
  QVERIFY(!clickDelegateOpenButton(h.list));
  QVERIFY(!h.widget.mediaTreePopup());
}

void WatchlistWidgetTest::bareHistoryPathIsNotTreatedAsTheWorkingDirectory() {
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem show = makeShow("tt_bare_history", "Example Series B", 0, 1);
  show.lastWatchedPath = QStringLiteral("Example Series B");
  h.loadAndShow({show}, -1, false);
  QCoreApplication::processEvents();

  const MediaItem *loaded =
      h.model->showById(QStringLiteral("tt_bare_history"));
  QVERIFY(loaded);
  QCOMPARE(h.model->localFolderFor(*loaded), QString());
  QCOMPARE(h.model
               ->data(h.model->index(rowOf(*h.model, "tt_bare_history"), 0),
                      WatchlistModel::LocalFolderRole)
               .toString(),
           QString());
}

void WatchlistWidgetTest::untrackedMediaChipCountsDaemonEntries() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseDelayMs = 100;
  QByteArray entries = R"json([
    {"path":"/media/Fresh", "name":"Fresh", "root":"/media", "is_file":false}
  ])json";
  server.responseHandler = [&entries](const MockHttpServer::Request &request) {
    return request.path == "/api/media/untracked" ? entries
                                                  : QByteArrayLiteral("[]");
  };
  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());
  h.widget.show();

  // Even with a slow daemon request, the chip update is asynchronous.
  QCOMPARE(h.widget.untrackedMediaCount(), 0);
  QTRY_COMPARE(h.widget.untrackedMediaCount(), 1);
  QVERIFY(h.widget.untrackedButton()->isVisible());
  QCOMPARE(h.widget.untrackedButton()->text(),
           QStringLiteral("1 media item untracked"));

  entries = "[]";
  TestSupport::emitShowsLoaded(*h.client, {});
  QTRY_COMPARE(h.widget.untrackedMediaCount(), 0);
  QVERIFY(h.widget.untrackedButton()->isHidden());
}

void WatchlistWidgetTest::maintenanceActionsSendIntents() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.startsWith("/api/maintenance/")) {
      return QByteArrayLiteral(R"json({"status":"accepted"})json");
    }
    return QByteArrayLiteral("[]");
  };
  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());
  auto *button = h.control<QPushButton>("watchlistMaintenance");
  QVERIFY(button->menu());
  const auto actions = button->menu()->actions();
  const QStringList intents{"calendar", "tvmaze",  "anime",
                            "snapshot", "history", "related"};
  QVERIFY(actions.size() >= intents.size());
  for (int i = 0; i < intents.size(); ++i) {
    actions.at(i)->trigger();
    QTRY_COMPARE(
        server.requestCount("POST", QStringLiteral("/api/maintenance/") +
                                        intents.at(i)),
        1);
  }
}

void WatchlistWidgetTest::untrackedMediaDialogAddsAndIgnoresInPlace() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  bool showFresh = true;
  bool showMovie = true;
  server.responseHandler = [&](const MockHttpServer::Request &request) {
    QJsonArray entries;
    if (request.path == "/api/media/untracked") {
      if (showFresh) {
        entries.append(QJsonObject{{"name", "Fresh Show"},
                                   {"path", "/media/Fresh Show"},
                                   {"root", "/media"},
                                   {"is_file", false}});
      }
      if (showMovie) {
        entries.append(QJsonObject{{"name", "Stray Movie.mkv"},
                                   {"path", "/media/Stray Movie.mkv"},
                                   {"root", "/media"},
                                   {"is_file", true}});
      }
    }
    return QJsonDocument(entries).toJson(QJsonDocument::Compact);
  };
  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());
  UntrackedMediaDialog dialog(h.client, {}, &h.widget);
  connect(&dialog, &UntrackedMediaDialog::ignoredPathsChanged, this,
          [&showFresh](const QStringList &) { showFresh = false; });
  auto *list = dialog.listWidget();
  QVERIFY(list);
  // The dialog waits for the daemon response before displaying rows.
  QTRY_COMPARE(dialog.entryCount(), 2);
  QCOMPARE(dialog.currentEntry().name, QStringLiteral("Fresh Show"));

  QStringList queries;
  dialog.setAddHandler(
      [&queries](const QString &query) { queries.append(query); });
  auto *addButton =
      dialog.findChild<QPushButton *>(QStringLiteral("untrackedMediaAdd"));
  QVERIFY(addButton);
  QCOMPARE(addButton->text(), QStringLiteral("Add TV show/movie"));
  addButton->click();
  QCOMPARE(queries, QStringList{QStringLiteral("Fresh Show")});

  QSignalSpy ignoredSpy(&dialog, &UntrackedMediaDialog::ignoredPathsChanged);
  auto *ignoreButton =
      dialog.findChild<QPushButton *>(QStringLiteral("untrackedMediaIgnore"));
  QVERIFY(ignoreButton);
  ignoreButton->click();
  QCOMPARE(ignoredSpy.count(), 1);
  QTRY_COMPARE(dialog.entryCount(), 1);
  QCOMPARE(dialog.currentEntry().name, QStringLiteral("Stray Movie.mkv"));
  QCOMPARE(ignoreButton->text(), QStringLiteral("Ignore file"));

  showMovie = false;
  TestSupport::emitShowsLoaded(*h.client, {makeMovie("tt_dialog_stray", "Stray Movie")});
  QTRY_COMPARE(dialog.entryCount(), 0);
  QVERIFY(ignoreButton->isHidden() || !ignoreButton->isEnabled());
}

// The daemon plans the scan: the dialog must render its counts instead of
// filtering the show list with its own copy of the skip heuristics.
void WatchlistWidgetTest::tvmazeScanDialogShowsTheDaemonPlan() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &req) -> QByteArray {
    if (req.method == "GET" &&
        req.path.startsWith("/api/shows/batch-update/preview")) {
      // Force-all scans everything; the heuristic scan skips two series.
      const bool force = req.path.contains(QStringLiteral("force=true"));
      return force ? QByteArrayLiteral(
                         R"json({"tracked_count":3,"selected_count":3})json")
                   : QByteArrayLiteral(
                         R"json({"tracked_count":3,"selected_count":1})json");
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  QTemporaryDir tempDir;
  Config config;
  config.watchlistApiUrl = server.apiUrl();
  config.watchlistDir = tempDir.filePath("watchlist");
  WatchlistClient client(config);

  TvmazeSyncDialog dialog(&client);
  auto *info = dialog.findChild<QLabel *>(QStringLiteral("tvmazeScanInfo"));
  auto *start =
      dialog.findChild<QPushButton *>(QStringLiteral("tvmazeScanStart"));
  QVERIFY(info);
  QVERIFY(start);

  // Force-all is on by default, so the daemon plans every tracked series.
  QTRY_VERIFY_WITH_TIMEOUT(
      info->text().contains(QStringLiteral("Tracked series: 3")) &&
          info->text().contains(QStringLiteral("Selected to update: 3")),
      5000);
  QVERIFY(start->isEnabled());

  // Unchecking it re-asks the daemon, which now skips shows on its own rules.
  dialog.forceAllOption()->setChecked(false);
  QTRY_VERIFY_WITH_TIMEOUT(
      info->text().contains(QStringLiteral("Selected to update: 1")), 5000);
  QVERIFY(start->isEnabled());
}

void WatchlistWidgetTest::detailsExposeMediumSpecificActions() {
  WidgetHarness h;
  auto &config = h.config;
  auto &widget = h.widget;
  QVERIFY(h.ready());
  QDir().mkpath(config.watchlistDir);

  const auto item = [](const QString &id, const QString &type,
                       const QString &title) {
    MediaItem m;
    m.id = id;
    m.type = type;
    m.title = title;
    m.addedAt = QDateTime::currentDateTimeUtc();
    return m;
  };
  MediaItem book = item("ol:OL893415W", "book", "Example Novel C");
  book.creator = "Example Author A";
  book.progress = 120;
  book.totalUnits = 400;
  MediaItem game = item("igdb:990001", "game", "Example Game B");
  MediaItem series = makeShow("tt_series", "Active Series", 1, 2);

  widget.show();

  auto *list = h.list;
  auto *updateBtn = h.control<QPushButton>("watchlistUpdateProgress");
  auto *providerBtn = h.control<QPushButton>("watchlistOpenImdb");
  auto *streamBtn = h.control<QPushButton>("watchlistStream");

  h.loadAndShow({book, game, series}, -1);
  // The app opens on Video; this test walks every medium, so it starts from
  // All.
  h.clickButton("watchlistCategoryPill0");

  h.selectId(book.id);
  QVERIFY(updateBtn->isVisible());
  QCOMPARE(updateBtn->text(), QStringLiteral("Update progress"));
  QCOMPARE(providerBtn->text(), QStringLiteral("OpenLibrary"));
  QVERIFY(!streamBtn->isVisible());

  selectId(list, game.id);
  QApplication::processEvents();
  QVERIFY(updateBtn->isVisible());
  QCOMPARE(updateBtn->text(), QStringLiteral("Set status"));
  QCOMPARE(providerBtn->text(), QStringLiteral("IGDB"));
  QVERIFY(!streamBtn->isVisible());

  selectId(list, series.id);
  QApplication::processEvents();
  QVERIFY(!updateBtn->isVisible());
  QCOMPARE(providerBtn->text(), QStringLiteral("IMDb"));
  QVERIFY(streamBtn->isVisible());
  QVERIFY(streamBtn->isEnabled());
}

void WatchlistWidgetTest::
    detailsStreamButtonOffersSeasonsAndWatchOrderMovies() {
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem series = makeShow("tt_stream_button", "Example Series B", 1, 2);
  MediaItem movie = makeMovie("tt_stream_movie", "Example Series B Movie");
  MediaItem book = makeBook("ol:stream_button", "Example Novel C");
  h.loadAndShow({book, series, movie}, 0);
  h.clickButton("watchlistCategoryPill0");

  WatchOrderStoredEntry seriesEntry;
  seriesEntry.node.id = 54;
  seriesEntry.node.titleEnglish = series.title;
  seriesEntry.node.format = QStringLiteral("TV");
  WatchOrderStoredEntry movieEntry;
  movieEntry.node.id = 55;
  movieEntry.node.titleEnglish = QStringLiteral("Example Series B Movie");
  movieEntry.node.format = QStringLiteral("MOVIE");
  movieEntry.section = WatchOrderSection::SideStory;
  WatchOrderStoredEntry tvEntry;
  tvEntry.node.id = 56;
  tvEntry.node.titleEnglish = QStringLiteral("Second Season");
  tvEntry.node.format = QStringLiteral("TV");
  WatchOrderRecord record;
  record.watchlistId = series.id;
  record.anilistId = 999;
  record.title = series.title;
  record.entries = {seriesEntry, tvEntry, movieEntry};
  // Watch orders are daemon-owned; seed the client cache the widget reads.
  h.client->cacheWatchOrderRecord(record);

  QString capturedTitle;
  QString capturedId;
  QStringList capturedLabels;
  int emitted = 0;
  QObject::connect(&h.widget, &WatchlistWidget::streamAssignmentsRequested,
                   &h.widget,
                   [&](const QString &title, const QString &itemID,
                       const QList<StreamAssignmentTarget> &targets) {
                     ++emitted;
                     capturedTitle = title;
                     capturedId = itemID;
                     capturedLabels.clear();
                     for (const StreamAssignmentTarget &target : targets) {
                       capturedLabels.append(target.label);
                     }
                   });

  auto *streamBtn = h.control<QPushButton>("watchlistStream");
  h.selectId(series.id);
  streamBtn->click();
  QCOMPARE(emitted, 1);
  QCOMPARE(capturedTitle, series.title);
  QCOMPARE(capturedId, series.id);
  QCOMPARE(capturedLabels,
           QStringList({QStringLiteral("Season 1"), QStringLiteral("Season 2"),
                        QStringLiteral("Movie — Example Series B Movie")}));

  h.selectId(movie.id);
  streamBtn->click();
  QCOMPARE(emitted, 2);
  QCOMPARE(capturedId, movie.id);
  QCOMPARE(capturedLabels, QStringList({QStringLiteral("Movie")}));

  h.selectId(book.id);
  QVERIFY(!streamBtn->isVisible());
  streamBtn->click();
  QCOMPARE(emitted, 2);
}

void WatchlistWidgetTest::upcomingPremiereYearOnlyUsesYearEndAndInYearLabel() {
  const QDate today = CommonUi::Dates::today();
  MediaItem specificShow = makeShow("tt_prem_specific", "Specific Date Show", 1, 2);
  specificShow.nextReleaseDate = QStringLiteral("2028-04-15");
  specificShow.nextReleaseUnit = 2;

  MediaItem janFirstShow = makeShow("tt_prem_jan_first", "Jan First Show", 1, 2);
  janFirstShow.nextReleaseDate = QStringLiteral("2028-01-01");
  janFirstShow.nextReleaseUnit = 3;

  MediaItem decThirtyFirstShow = makeShow("tt_prem_dec_end", "Dec End Show", 1, 2);
  decThirtyFirstShow.nextReleaseDate = QStringLiteral("2028-12-31");
  decThirtyFirstShow.nextReleaseUnit = 4;

  const QList<PremiereEntry> entries = relatedPremiereEntries({janFirstShow, specificShow, decThirtyFirstShow}, today);
  QCOMPARE(entries.size(), 3);
  QCOMPARE(entries.at(0).id, specificShow.id);
  QCOMPARE(entries.at(0).date, QDate(2028, 4, 15));
  QCOMPARE(entries.at(1).date, QDate(2028, 12, 31));
  QCOMPARE(entries.at(2).date, QDate(2028, 12, 31));

  RelatedItemsModel model;
  model.setMode(RelatedItemsModel::Premieres);
  model.setPremieres(entries);

  const int specificDays = today.daysTo(QDate(2028, 4, 15));
  QCOMPARE(model.index(0, 0).data(RelatedItemsModel::PremiereLabelRole).toString(),
           QStringLiteral("S02 · in %1d").arg(specificDays));
  QCOMPARE(model.index(1, 0).data(RelatedItemsModel::PremiereLabelRole).toString(),
           QStringLiteral("S04 · In 2028"));
  QCOMPARE(model.index(2, 0).data(RelatedItemsModel::PremiereLabelRole).toString(),
           QStringLiteral("S03 · In 2028"));
  QCOMPARE(model.index(1, 0).data(Qt::ToolTipRole).toString(),
           QStringLiteral("Dec End Show · Premiere S04 In 2028"));
  QCOMPARE(model.index(2, 0).data(Qt::ToolTipRole).toString(),
           QStringLiteral("Jan First Show · Premiere S03 In 2028"));
}

void WatchlistWidgetTest::persistedPremiereMarkerRendersStartedSeason() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());

  const QString premiereDate =
      QDateTime::currentDateTimeUtc().date().addDays(-1).toString(Qt::ISODate);
  MediaItem show = makeShow("tt_started_client", "Started Premiere", 0, 1);
  show.progress.reset();
  show.premiereStartedSeason = 1;
  show.premiereStartedDate = premiereDate;
  const QJsonObject saved = show.toJsonObject();
  QCOMPARE(saved.value("premiere_started_season").toInt(), 1);
  QCOMPARE(saved.value("premiere_started_date").toString(), premiereDate);

  const MediaItem refreshed = MediaItem::fromJsonObject(saved);
  QCOMPARE(refreshed.priority(), 1);
  QVERIFY(refreshed.premiereHasStarted());
  QVERIFY(!refreshed.hasNewSeason());
  QCOMPARE(refreshed.premiereSeasonForDisplay(), 1u);

  auto *seasonsLabel = h.control<QLabel>("watchlistSeasons");
  h.loadAndShow({refreshed}, 0);
  QCOMPARE(seasonsLabel->text(),
           QStringLiteral("Season 1 started (Watched up to: S0)"));

  WatchlistClient client(config);
  client.cacheShows({refreshed});
  client.setWatchedSeason("tt_started_client", 1);
  QList<MediaItem> updated = client.cachedActiveShows();
  QCOMPARE(updated.size(), 1);
  QCOMPARE(updated.first().progress.value_or(0), 1u);
  QVERIFY(!updated.first().premiereStartedSeason.has_value());
  QVERIFY(updated.first().premiereStartedDate.isEmpty());

  MediaItem rearmed = updated.first();
  rearmed.premiereStartedSeason = 1;
  rearmed.premiereStartedDate = premiereDate;
  QVERIFY(client.updateCachedShow(rearmed));
  client.setWatchedSeason("tt_started_client", std::nullopt);
  updated = client.cachedActiveShows();
  QCOMPARE(updated.size(), 1);
  QVERIFY(!updated.first().progress.has_value());
  QVERIFY(!updated.first().premiereStartedSeason.has_value());
  QVERIFY(updated.first().premiereStartedDate.isEmpty());
}

void WatchlistWidgetTest::editingItemSoItNoLongerMatchesFilterRemovesIt() {
  WidgetHarness h;
  auto &config = h.config;
  QVERIFY(h.ready());

  MediaItem s1 = makeShow("tt1", "Example Series A", 1, 1);
  MediaItem s2 = makeShow("tt2", "Demo Series T", 1, 1);

  QVERIFY(writeShowToDir(config.watchlistDir, s1));
  QVERIFY(writeShowToDir(config.watchlistDir, s2));

  auto *search = h.control<QLineEdit>("watchlistSearch");
  auto *titleEdit = h.control<QLineEdit>("watchlistTitleEdit");
  auto *titleLabel = h.control<QLabel>("watchlistTitle");
  auto *model = h.model;

  h.loadAndShow({s1, s2}, -1);

  search->setText("Example Series A");
  QTRY_COMPARE(model->rowCount(), 1);
  h.selectId("tt1");

  QTest::mouseClick(titleLabel, Qt::LeftButton);
  QVERIFY(titleEdit->isVisible());
  titleEdit->setText("Unrelated");
  titleEdit->clearFocus();
  search->setFocus();

  QTRY_COMPARE(model->rowCount(), 0);
  QCOMPARE(titleLabel->text(), QStringLiteral("No title selected"));
}

void WatchlistWidgetTest::categoryPillsDriveTheListFilter() {
  WidgetHarness h;
  auto &config = h.config;
  auto &widget = h.widget;
  QVERIFY(h.ready());
  QDir().mkpath(config.watchlistDir);

  auto *model = h.model;
  installModelTester(model, &h.widget);

  MediaItem series = makeShow("tt_series", "Series", 1, 2);
  MediaItem book;
  book.id = "ol:OL893415W";
  book.type = "book";
  book.title = "Example Novel C";
  MediaItem game;
  game.id = "igdb:990001";
  game.type = "game";
  game.title = "Example Game B";
  h.loadAndShow({series, book, game}, -1);

  const auto pillChecked = [&widget](int category) {
    auto *pill = widget.findChild<QPushButton *>(
        QStringLiteral("watchlistCategoryPill%1").arg(category));
    return pill && pill->isChecked();
  };
  // The app opens on Video.
  QVERIFY(pillChecked(1));
  QCOMPARE(idsOf(*model), QStringList{QStringLiteral("tt_series")});

  const auto clickPill = [&widget](int category) {
    auto *pill = widget.findChild<QPushButton *>(
        QStringLiteral("watchlistCategoryPill%1").arg(category));
    QVERIFY(pill);
    pill->click();
    QApplication::processEvents();
  };
  const auto sortedIds = [model]() {
    QStringList ids = idsOf(*model);
    ids.sort();
    return ids;
  };

  clickPill(2); // pills: 0=All 1=Video 2=Books & Manga 3=Games
  QCOMPARE(sortedIds(), QStringList{QStringLiteral("ol:OL893415W")});
  clickPill(3);
  QCOMPARE(sortedIds(), QStringList{QStringLiteral("igdb:990001")});
  clickPill(1);
  QCOMPARE(sortedIds(), QStringList{QStringLiteral("tt_series")});
  clickPill(0);
  QCOMPARE(sortedIds().size(), 3);
}

void WatchlistWidgetTest::seasonWatchedPopupSpawnsAtCursorPosition() {
  WidgetHarness h;
  auto &widget = h.widget;
  QVERIFY(h.ready());

  MediaItem s = makeShow("tt_series_popup", "Series Popup Test", 1, 3);
  h.loadAndShow({s}, 0);

  const QPoint targetPos(350, 250);
  QCursor::setPos(targetPos);

  h.clickButton("watchlistMarkWatched");

  auto *popup =
      widget.findChild<CommonUi::SelectionPopupBox *>("watchlistSeasonPopup");
  QVERIFY(popup);
  QVERIFY(popup->isVisible());
  QCOMPARE(popup->pos(), targetPos);

  popup->close();
  QApplication::processEvents();
}

void WatchlistWidgetTest::markWatchedButtonOpensPopupOnFirstClickAtStartup() {
  WidgetHarness h;
  auto &widget = h.widget;
  QVERIFY(h.ready());
  QVERIFY(seedPosterCache("tt_first_click"));

  widget.show();
  QApplication::processEvents();

  MediaItem s = makeShow("tt_first_click", "First Click Show", 1, 3);
  h.loadAndShow({s}, -1);

  QVERIFY2(h.list->currentIndex().isValid(),
           "startup must establish a current row");

  h.clickButton("watchlistMarkWatched");

  auto *popup =
      widget.findChild<CommonUi::SelectionPopupBox *>("watchlistSeasonPopup");
  QVERIFY2(popup, "first click on Mark as watched must open the season popup");
  popup->close();
  QApplication::processEvents();
}

void WatchlistWidgetTest::markWatchedActsOnTheTitleShownInDetails() {
  WidgetHarness h;
  auto &widget = h.widget;
  QVERIFY(h.ready());

  const MediaItem shown = makeShow("tt_mark_panel", "Panel Shown Show", 1, 3);
  const MediaItem other = makeShow("tt_mark_other", "Other Show", 1, 2);
  widget.show();
  TestSupport::emitShowsLoaded(*h.client, {shown, other});
  QCoreApplication::processEvents();

  auto *details = widget.findChild<ItemDetailsWidget *>();
  QVERIFY(details);

  h.list->setCurrentIndex(QModelIndex());
  QApplication::processEvents();
  const int shownRow = rowOf(*h.model, QStringLiteral("tt_mark_panel"));
  QVERIFY(shownRow >= 0);
  details->setItem(h.model->index(shownRow, 0));
  QApplication::processEvents();

  QVERIFY(!h.list->currentIndex().isValid());

  h.clickButton("watchlistMarkWatched");

  auto *popup =
      widget.findChild<CommonUi::SelectionPopupBox *>("watchlistSeasonPopup");
  QVERIFY2(popup, "click must open the season popup for the panel title");
  popup->close();
  QApplication::processEvents();
}

void WatchlistWidgetTest::
    latestWatchedPanelShowsNewestFirstAndIgnoresMainFilters() {
  WidgetHarness h;
  auto &widget = h.widget;
  QVERIFY(h.ready());
  widget.resize(1400, 800);

  MediaItem older = makeShow("tt_latest_older", "Older Watched", 1, 2);
  older.lastWatchedAt = QDateTime::fromMSecsSinceEpoch(1000, QTimeZone::UTC);
  older.notes = QStringLiteral("a personal note");
  MediaItem newer = makeShow("tt_latest_newer", "Newer Watched", 1, 2);
  newer.lastWatchedAt = QDateTime::fromMSecsSinceEpoch(2000, QTimeZone::UTC);
  MediaItem never = makeShow("tt_latest_never", "Never Watched", 1, 2);

  auto *latest = h.control<QListView>("watchlistLatestWatched");
  installModelTester(h.model, &h.widget);
  installModelTester(latest->model(), &h.widget);
  h.loadAndShow({older, newer, never}, -1);

  auto *header = h.control<QLabel>("watchlistLatestWatchedHeader");
  QCOMPARE(header->text(), QStringLiteral("Latest watched shows:"));
  QCOMPARE(latest->model()->rowCount(), 2);
  QCOMPARE(
      latest->model()->index(0, 0).data(WatchlistModel::ImdbIdRole).toString(),
      QStringLiteral("tt_latest_newer"));
  QCOMPARE(
      latest->model()->index(1, 0).data(WatchlistModel::ImdbIdRole).toString(),
      QStringLiteral("tt_latest_older"));

  // The main pane's search and category filters do not narrow this view.
  auto *search = h.control<QLineEdit>("watchlistSearch");
  search->setText(QStringLiteral("Never"));
  QTRY_COMPARE(h.model->rowCount(), 1);
  QCOMPARE(latest->model()->rowCount(), 2);
  search->clear();
  QTRY_COMPARE(h.model->rowCount(), 3);

  // Playing a title moves it to the top without waiting for the next refresh.
  h.model->notePlayed(QStringLiteral("tt_latest_older"), QString());
  QTRY_COMPARE_WITH_TIMEOUT(
      latest->model()->index(0, 0).data(WatchlistModel::ImdbIdRole).toString(),
      QStringLiteral("tt_latest_older"), 2000);

  // The panel's card keeps every other role but drops the notes area.
  const auto hasNotesArea = [](QListView *view, const QModelIndex &index) {
    auto *delegate = qobject_cast<WatchlistDelegate *>(view->itemDelegate());
    if (!delegate) {
      return false;
    }
    QStyleOptionViewItem option;
    option.initFrom(view->viewport());
    option.font = view->font();
    option.widget = view->viewport();
    option.rect = QRect(0, 0, 600, 52);
    const auto actionAreas = delegate->actionAreas(option, index);
    for (const CommonUi::CardAction &area : actionAreas) {
      if (area.actionId == WatchlistDelegate::HoverNotes) {
        return true;
      }
    }
    return false;
  };
  const int olderRow = rowOf(*h.model, QStringLiteral("tt_latest_older"));
  QVERIFY(olderRow >= 0);
  QVERIFY(hasNotesArea(h.list, h.model->index(olderRow, 0)));
  QVERIFY(!hasNotesArea(latest, latest->model()->index(1, 0)));
}

void WatchlistWidgetTest::booksPillTurnsTheLatestPanelIntoTheReadingLog() {
  WidgetHarness h;
  QVERIFY(h.ready());
  h.widget.resize(1400, 800);

  const auto book = [](const QString &id, const QString &title) {
    MediaItem item;
    item.id = id;
    item.type = QStringLiteral("book");
    item.title = title;
    item.unitName = QStringLiteral("Page");
    item.progress = 40;
    item.totalUnits = 400;
    item.addedAt = QDateTime::currentDateTimeUtc();
    return item;
  };
  MediaItem older =
      book(QStringLiteral("kindle:latest_older"), QStringLiteral("Older Book"));
  MediaItem newer =
      book(QStringLiteral("kindle:latest_newer"), QStringLiteral("Newer Book"));
  MediaItem show = makeShow(QStringLiteral("tt_latest_video"),
                            QStringLiteral("A Show"), 1, 2);
  show.lastWatchedAt = QDateTime::fromMSecsSinceEpoch(9000, QTimeZone::UTC);

  older.lastRead = QStringLiteral("2020-01-02");
  newer.lastRead = QStringLiteral("2020-03-04");
  newer.collection = QStringLiteral("Example Series O");

  auto *latest = h.control<QListView>("watchlistLatestWatched");
  installModelTester(h.model, &h.widget);
  installModelTester(latest->model(), &h.widget);
  h.loadAndShow({older, newer, show}, -1);

  auto *header = h.control<QLabel>("watchlistLatestWatchedHeader");
  // Video is the default pill, so the panel is still playback history.
  QCOMPARE(header->text(), QStringLiteral("Latest watched shows:"));
  QCOMPARE(latest->model()->rowCount(), 1);

  h.clickButton("watchlistCategoryPill2");
  QTRY_COMPARE(header->text(), QStringLiteral("Latest read books:"));
  QCOMPARE(latest->model()->rowCount(), 2);
  QCOMPARE(
      latest->model()->index(0, 0).data(WatchlistModel::ImdbIdRole).toString(),
      QStringLiteral("kindle:latest_newer"));
  QCOMPARE(
      latest->model()->index(1, 0).data(WatchlistModel::ImdbIdRole).toString(),
      QStringLiteral("kindle:latest_older"));

  // The collection reaches the row the delegate paints the pill from.
  QCOMPARE(latest->model()
               ->index(0, 0)
               .data(WatchlistModel::CollectionRole)
               .toString(),
           QStringLiteral("Example Series O"));

  // A book KOReader never opened has no reading date, so it stays out.
  MediaItem unread =
      book(QStringLiteral("kindle:latest_unread"), QStringLiteral("Unread"));
  TestSupport::emitShowsLoaded(*h.client, {older, newer, show, unread});
  QCoreApplication::processEvents();
  QApplication::processEvents();
  QTRY_COMPARE(latest->model()->rowCount(), 2);

  // Back on Video the panel is playback history again.
  h.clickButton("watchlistCategoryPill1");
  QTRY_COMPARE(header->text(), QStringLiteral("Latest watched shows:"));
  QCOMPARE(latest->model()->rowCount(), 1);
}

void WatchlistWidgetTest::
    relatedItemsPanelListsReleasedTitlesUnderTheLatestWatched() {
  WidgetHarness h;
  QVERIFY(h.ready());
  h.widget.resize(1400, 900);

  MediaItem source = makeShow("tt_related_source", "Example Series B", 1, 5);
  MediaItem watched = makeShow("tt_related_watched", "Watched Show", 1, 5);
  watched.lastWatchedAt = QDateTime::fromMSecsSinceEpoch(9000, QTimeZone::UTC);
  const QString relatedNewId = QStringLiteral("tt_related_new");
  QVERIFY(seedPosterCache(source.id));
  QVERIFY(seedPosterCache(relatedNewId));
  h.loadAndShow({source, watched}, -1);

  auto *latest = h.control<QListView>("watchlistLatestWatched");
  auto *related = h.control<QListView>("watchlistRelatedItems");
  auto *modeGroup = h.control<CommonUi::ButtonGroup>("watchlistRelatedItemsMode");
  auto *relatedButton = h.control<QPushButton>("watchlistRelatedItemsRelated");
  auto *premieresButton = h.control<QPushButton>("watchlistRelatedItemsPremieres");
  QVERIFY(related->isVisible());
  // Premieres is the default tab; neither seeded show has a dated premiere.
  QCOMPARE(modeGroup->checkedId(), 1);
  QVERIFY(premieresButton->isChecked());
  QVERIFY(!relatedButton->isChecked());
  QCOMPARE(relatedButton->text(), QStringLiteral("Related (0)"));
  QCOMPARE(premieresButton->text(), QStringLiteral("Premieres (0)"));

  auto *model = qobject_cast<RelatedItemsModel *>(related->model());
  QVERIFY(model);
  installModelTester(model, &h.widget);
  model->setItems({
      RelatedItem{source.id, source.title, relatedNewId,
                  QStringLiteral("Example Series B Side Story"),
                  QStringLiteral("spinoff"), QStringLiteral("tv"), QString(),
                  QStringLiteral("2026-11-20"), QString()},
      RelatedItem{source.id, source.title, QStringLiteral("tt_related_old"),
                  QStringLiteral("El Camino"), QStringLiteral("sequel"),
                  QStringLiteral("movie"), QString(),
                  QStringLiteral("2019-10-11"), QString()},
  });
  QCOMPARE(relatedButton->text(), QStringLiteral("Related (2)"));
  relatedButton->click();
  QCOMPARE(modeGroup->checkedId(), 0);
  QCOMPARE(model->rowCount(), 2);
  QCOMPARE(model->index(0, 0).data(RelatedItemsModel::TitleRole).toString(),
           QStringLiteral("Example Series B Side Story"));
  QCOMPARE(model->index(0, 0).data(RelatedItemsModel::TypeRole).toString(),
           QStringLiteral("tv"));
  QCOMPARE(
      model->index(0, 0).data(RelatedItemsModel::SourceTitleRole).toString(),
      QStringLiteral("Example Series B"));
  QCOMPARE(
      model->index(1, 0).data(RelatedItemsModel::ReleaseDateRole).toString(),
      QStringLiteral("2019-10-11"));

  // The newest releases stay below the latest watched list, and a vertical
  // splitter starts them on an even split.
  QVERIFY(related->mapTo(&h.widget, QPoint(0, 0)).y() >
          latest->mapTo(&h.widget, QPoint(0, 0)).y());
  auto *splitter = h.control<QSplitter>("watchlistRelatedSplitter");
  QCOMPARE(splitter->orientation(), Qt::Vertical);
  QCOMPARE(splitter->count(), 2);
  QVERIFY(latest->parentWidget());
  QVERIFY(related->parentWidget());
  QVERIFY(qAbs(latest->parentWidget()->height() - related->parentWidget()->height()) <= 2);

  // Dragging the boundary gives the related list more room, which is the point
  // of the splitter: a show can have more releases than fits in half the pane.
  splitter->setSizes({150, 650});
  QTRY_VERIFY(related->height() > latest->height() + 50);

  // Both posters are fetched into the shared thumbnail cache: the tracked
  // title's and the related title's.
  QTRY_VERIFY(!h.api.cachedThumbnail(source.id).isNull());
  QTRY_VERIFY(!h.api.cachedThumbnail(relatedNewId).isNull());

  auto *delegate =
      qobject_cast<RelatedItemsDelegate *>(related->itemDelegate());
  QVERIFY(delegate);
  QStyleOptionViewItem option;
  option.initFrom(related->viewport());
  option.font = related->font();
  option.widget = related->viewport();
  option.rect = QRect(0, 0, 300, 52);
  QCOMPARE(delegate->sizeHint(option, model->index(0, 0)), QSize(220, 52));
  QCOMPARE(delegate->sizeHint(option, model->index(0, 0)).height(),
           latest->itemDelegate()->sizeHint(option, QModelIndex()).height());
  QImage image(300, 52, QImage::Format_ARGB32);
  image.fill(Qt::transparent);
  QPainter painter(&image);
  delegate->paint(&painter, option, model->index(0, 0));
  painter.end();
  // The two poster rects must be painted and the gap after them must not carry
  // the same poster pixels.
  const QColor backdrop = image.pixelColor(295, 26);
  QVERIFY(image.pixelColor(25, 26) != backdrop);
  QVERIFY(image.pixelColor(70, 26) != backdrop);
}

void WatchlistWidgetTest::relatedPanelControllerOwnsPanelState() {
  Config config;
  ImdbApi api;
  WatchlistClient client(config);
  WatchlistModel model;
  const QDate today = CommonUi::Dates::today();
  MediaItem show = makeShow("tt_controller_show", "Controller Show", 1, 2);
  show.nextReleaseDate = today.addDays(2).toString(Qt::ISODate);
  show.nextReleaseUnit = 2;
  model.setShows({show});

  CatalogueController catalogue(nullptr, &api);
  RelatedPanelController controller(&client, &model, &catalogue);
  auto *items = controller.itemsModel();
  QCOMPARE(items->mode(), RelatedItemsModel::Premieres);
  controller.refreshPremiereItems();
  QCOMPARE(controller.premieresTabLabel(), QStringLiteral("Premieres (1)"));
  QCOMPARE(controller.targetIdAt(0), show.id);

  controller.setMode(RelatedItemsModel::Related);
  items->setItems({RelatedItem{
      show.id, show.title, QStringLiteral("tt_controller_relation"),
      QStringLiteral("Controller Spin-off"), QStringLiteral("spinoff"),
      QStringLiteral("tv"), QString(), QStringLiteral("2026-11-20"), QString()}});
  QCOMPARE(controller.relatedTabLabel(), QStringLiteral("Related (1)"));
  QCOMPARE(controller.targetIdAt(0), show.id);
}

void WatchlistWidgetTest::relatedPanelPremieresIgnoreUnrelatedModelChanges() {
  Config config;
  ImdbApi api;
  WatchlistClient client(config);
  WatchlistModel model;
  MediaItem show = makeShow("tt_premiere_notes", "Premiere Notes", 1, 2);
  show.nextReleaseDate = CommonUi::Dates::today().addDays(2).toString(Qt::ISODate);
  show.nextReleaseUnit = 2;
  model.setShows({show});

  CatalogueController catalogue(nullptr, &api);
  RelatedPanelController controller(&client, &model, &catalogue);
  auto *items = controller.itemsModel();
  controller.refreshPremiereItems();
  QCOMPARE(items->premiereCount(), 1);

  QSignalSpy resetSpy(items, &QAbstractItemModel::modelReset);
  QSignalSpy countsSpy(items, &RelatedItemsModel::countsChanged);
  model.updateNotes(show.id, QStringLiteral("Remember to watch this"));
  QCOMPARE(resetSpy.count(), 0);
  QCOMPARE(countsSpy.count(), 0);

  const QList<PremiereEntry> sameEntries{*items->premiereAt(0)};
  items->setPremieres(sameEntries);
  QCOMPARE(resetSpy.count(), 0);
  QCOMPARE(countsSpy.count(), 0);

  model.setIgnored(show.id, true);
  QCOMPARE(items->premiereCount(), 0);
  QVERIFY(resetSpy.count() > 0);
}

void WatchlistWidgetTest::premieresPanelListsUpcomingAndRecentPremieres() {
  WidgetHarness h;
  QVERIFY(h.ready());
  h.widget.resize(1400, 900);

  const QDate today = CommonUi::Dates::today();
  const auto premiereShow = [](const QString &id, const QString &title,
                               const QString &nextDate = QString(),
                               std::optional<quint32> nextSeason = std::nullopt,
                               const QString &startedDate = QString(),
                               std::optional<quint32> startedSeason = std::nullopt) {
    MediaItem show = makeShow(id, title, 1, 2);
    show.nextReleaseDate = nextDate;
    show.nextReleaseUnit = nextSeason;
    show.premiereStartedDate = startedDate;
    show.premiereStartedSeason = startedSeason;
    return show;
  };
  MediaItem aired = premiereShow(
      QStringLiteral("tt_prem_aired"), QStringLiteral("Aired Show"), {},
      std::nullopt, today.addDays(-3).toString(Qt::ISODate), 1u);
  MediaItem recentNext = premiereShow(
      QStringLiteral("tt_prem_recent_next"), QStringLiteral("Recent Next"),
      today.addDays(-5).toString(Qt::ISODate), 3u);
  MediaItem upcomingNear = premiereShow(
      QStringLiteral("tt_prem_near"), QStringLiteral("Near Premiere"),
      today.addDays(4).toString(Qt::ISODate), 2u);
  MediaItem upcomingFar = premiereShow(
      QStringLiteral("tt_prem_far"), QStringLiteral("Far Premiere"),
      today.addDays(30).toString(Qt::ISODate), 0u);
  MediaItem oldAired = premiereShow(
      QStringLiteral("tt_prem_old_aired"), QStringLiteral("Old Aired"), {},
      std::nullopt, today.addMonths(-2).toString(Qt::ISODate), 1u);
  MediaItem oldNext = premiereShow(
      QStringLiteral("tt_prem_old_next"), QStringLiteral("Old Next"),
      today.addMonths(-2).toString(Qt::ISODate), 2u);
  MediaItem ignored = premiereShow(
      QStringLiteral("tt_prem_ignored"), QStringLiteral("Ignored Premiere"),
      today.addDays(2).toString(Qt::ISODate), 1u);
  ignored.isIgnored = true;
  MediaItem deleted = premiereShow(
      QStringLiteral("tt_prem_deleted"), QStringLiteral("Deleted Premiere"),
      today.addDays(2).toString(Qt::ISODate), 1u);
  deleted.isDeleted = true;
  h.loadAndShow({oldAired, upcomingFar, aired, ignored, recentNext,
                 deleted, upcomingNear, oldNext}, -1);

  auto *related = h.control<QListView>("watchlistRelatedItems");
  auto *modeGroup = h.control<CommonUi::ButtonGroup>("watchlistRelatedItemsMode");
  auto *relatedButton = h.control<QPushButton>("watchlistRelatedItemsRelated");
  auto *premieresButton = h.control<QPushButton>("watchlistRelatedItemsPremieres");
  auto *model = qobject_cast<RelatedItemsModel *>(related->model());
  QVERIFY(model);
  installModelTester(model, &h.widget);

  QCOMPARE(model->mode(), RelatedItemsModel::Premieres);
  QCOMPARE(modeGroup->checkedId(), 1);
  QVERIFY(premieresButton->isChecked());
  QVERIFY(!relatedButton->isChecked());
  QCOMPARE(relatedButton->text(), QStringLiteral("Related (0)"));
  QCOMPARE(premieresButton->text(), QStringLiteral("Premieres (4)"));
  QCOMPARE(model->rowCount(), 4);

  // Ascending by date: recently aired rows first, then upcoming premieres.
  QCOMPARE(model->index(0, 0).data(RelatedItemsModel::SourceIdRole).toString(),
           recentNext.id);
  QCOMPARE(model->index(0, 0).data(RelatedItemsModel::SourceTitleRole).toString(),
           QStringLiteral("Recent Next"));
  QCOMPARE(model->index(0, 0).data(RelatedItemsModel::PremiereLabelRole).toString(),
           QStringLiteral("Aired S03 · 5d ago"));
  QVERIFY(model->index(0, 0).data(RelatedItemsModel::PremiereAiredRole).toBool());
  QVERIFY(model->index(0, 0).data(RelatedItemsModel::IsPremiereRole).toBool());

  QCOMPARE(model->index(1, 0).data(RelatedItemsModel::SourceIdRole).toString(),
           aired.id);
  QCOMPARE(model->index(1, 0).data(RelatedItemsModel::PremiereLabelRole).toString(),
           QStringLiteral("Aired S01 · 3d ago"));
  QVERIFY(model->index(1, 0).data(RelatedItemsModel::PremiereAiredRole).toBool());

  QCOMPARE(model->index(2, 0).data(RelatedItemsModel::SourceIdRole).toString(),
           upcomingNear.id);
  QCOMPARE(model->index(2, 0).data(RelatedItemsModel::PremiereLabelRole).toString(),
           QStringLiteral("S02 · in 4d"));
  QVERIFY(!model->index(2, 0).data(RelatedItemsModel::PremiereAiredRole).toBool());

  QCOMPARE(model->index(3, 0).data(RelatedItemsModel::SourceIdRole).toString(),
           upcomingFar.id);
  QCOMPARE(model->index(3, 0).data(RelatedItemsModel::PremiereLabelRole).toString(),
           QStringLiteral("S?? · in 30d"));

  // A premiere row opens the tracked title's details.
  QTRY_VERIFY(related->visualRect(model->index(2, 0)).isValid());
  const QRect nearRect = related->visualRect(model->index(2, 0));
  QTest::mouseClick(related->viewport(), Qt::LeftButton, Qt::NoModifier,
                    nearRect.center());
  QTRY_COMPARE(currentId(*h.list), upcomingNear.id);

  // The Related tab still lists the daemon's released relations, unchanged.
  relatedButton->click();
  QCOMPARE(modeGroup->checkedId(), 0);
  QCOMPARE(model->mode(), RelatedItemsModel::Related);
  QCOMPARE(model->rowCount(), 0);
  model->setItems({RelatedItem{
      upcomingNear.id, upcomingNear.title, QStringLiteral("tt_prem_related"),
      QStringLiteral("Related Spin-off"), QStringLiteral("spinoff"),
      QStringLiteral("tv"), QString(), QStringLiteral("2026-11-20"), QString()}});
  QCOMPARE(relatedButton->text(), QStringLiteral("Related (1)"));
  QCOMPARE(model->rowCount(), 1);
  QCOMPARE(model->index(0, 0).data(RelatedItemsModel::TitleRole).toString(),
           QStringLiteral("Related Spin-off"));

  premieresButton->click();
  QCOMPARE(modeGroup->checkedId(), 1);
  QCOMPARE(model->mode(), RelatedItemsModel::Premieres);
  QCOMPARE(model->rowCount(), 4);
  QCOMPARE(relatedButton->text(), QStringLiteral("Related (1)"));
  QCOMPARE(premieresButton->text(), QStringLiteral("Premieres (4)"));
}

void WatchlistWidgetTest::premieresPanelDelegateColorsAiredRows() {
  const QString airedId = QStringLiteral("tt_prem_color_aired");
  const QString upcomingId = QStringLiteral("tt_prem_color_upcoming");
  QVERIFY(seedPosterCache(airedId));
  QVERIFY(seedPosterCache(upcomingId));
  WidgetHarness h;
  QVERIFY(h.ready());
  h.widget.resize(1400, 900);

  const QDate today = CommonUi::Dates::today();
  MediaItem aired = makeShow(airedId, QStringLiteral("Color Aired"), 1, 2);
  aired.premiereStartedDate = today.addDays(-2).toString(Qt::ISODate);
  aired.premiereStartedSeason = 2;
  MediaItem upcoming =
      makeShow(upcomingId, QStringLiteral("Color Upcoming"), 1, 2);
  upcoming.nextReleaseDate = today.addDays(5).toString(Qt::ISODate);
  upcoming.nextReleaseUnit = 3;
  h.loadAndShow({aired, upcoming}, -1);

  auto *related = h.control<QListView>("watchlistRelatedItems");
  auto *model = qobject_cast<RelatedItemsModel *>(related->model());
  QVERIFY(model);
  QCOMPARE(model->rowCount(), 2);
  QCOMPARE(model->index(0, 0).data(RelatedItemsModel::PremiereLabelRole).toString(),
           QStringLiteral("Aired S02 · 2d ago"));
  QCOMPARE(model->index(1, 0).data(RelatedItemsModel::PremiereLabelRole).toString(),
           QStringLiteral("S03 · in 5d"));
  auto *delegate = qobject_cast<RelatedItemsDelegate *>(related->itemDelegate());
  QVERIFY(delegate);

  const QColor airedColor = RelatedItemsDelegate::premiereDetailColor(true);
  const QColor upcomingColor = RelatedItemsDelegate::premiereDetailColor(false);
  QVERIFY(airedColor.isValid());
  QVERIFY(upcomingColor.isValid());
  QVERIFY(airedColor != upcomingColor);

  QTRY_VERIFY_WITH_TIMEOUT(!h.api.cachedThumbnail(airedId).isNull(), 5000);
  QTRY_VERIFY_WITH_TIMEOUT(!h.api.cachedThumbnail(upcomingId).isNull(), 5000);

  const auto paintRow = [&](const QModelIndex &index) {
    QImage image(300, 52, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    QStyleOptionViewItem option;
    option.initFrom(related->viewport());
    option.font = related->font();
    option.widget = related->viewport();
    option.rect = QRect(0, 0, 300, 52);
    delegate->paint(&painter, option, index);
    painter.end();
    return image;
  };
  const QImage airedImage = paintRow(model->index(0, 0));
  const QImage upcomingImage = paintRow(model->index(1, 0));
  // Premiere rows show one poster (the tracked title's), not the related pair.
  QVERIFY(airedImage.pixelColor(25, 26) != airedImage.pixelColor(72, 26));

  const QRect detailRect(50, 26, 240, 16);
  const auto hasContent = [](const QImage &image, const QRect &rect,
                             const QColor &backdrop) {
    for (int y = rect.top(); y <= rect.bottom(); ++y) {
      for (int x = rect.left(); x <= rect.right(); ++x) {
        if (image.pixelColor(x, y) != backdrop) {
          return true;
        }
      }
    }
    return false;
  };
  QVERIFY(hasContent(airedImage, detailRect, airedImage.pixelColor(295, 26)));
  QVERIFY(hasContent(upcomingImage, detailRect,
                     upcomingImage.pixelColor(295, 26)));
}

void WatchlistWidgetTest::relatedItemClickOpensTheOriginalTitle() {
  WidgetHarness h;
  QVERIFY(h.ready());
  h.widget.resize(1400, 900);

  MediaItem source = makeShow("tt_related_click_source", "Source Show", 1, 3);
  MediaItem tracked =
      makeShow("tt_related_click_tracked", "Tracked Spin-off", 1, 2);
  MediaItem other = makeShow("tt_related_click_other", "Other Show", 1, 1);
  h.loadAndShow({source, tracked, other}, -1);

  auto *related = h.control<QListView>("watchlistRelatedItems");
  auto *model = qobject_cast<RelatedItemsModel *>(related->model());
  QVERIFY(model);
  h.control<QPushButton>("watchlistRelatedItemsRelated")->click();
  model->setItems({
      RelatedItem{source.id, source.title, tracked.id, tracked.title,
                  QStringLiteral("sequel"), QStringLiteral("tv"), QString(),
                  QStringLiteral("2026-01-01"), QString()},
      RelatedItem{
          source.id, source.title, QStringLiteral("tt_related_click_untracked"),
          QStringLiteral("Untracked Spin-off"), QStringLiteral("spinoff"),
          QStringLiteral("tv"), QString(), QStringLiteral("2026-02-01"),
          QString()},
  });

  const auto addDialogOpen = []() {
    for (QWidget *topLevel : QApplication::topLevelWidgets()) {
      if (qobject_cast<AddShowDialog *>(topLevel)) {
        return true;
      }
    }
    return false;
  };

  // The row names the original title it was found under: a click opens that
  // title's details, not the relation (adding it is a menu action).
  const QRect trackedRect = related->visualRect(model->index(0, 0));
  QVERIFY(trackedRect.isValid());
  QTest::mouseClick(related->viewport(), Qt::LeftButton, Qt::NoModifier,
                    trackedRect.center());
  QTRY_COMPARE(currentId(*h.list), source.id);
  QCOMPARE(h.widget.currentlyOpenedImdbId(), source.id);

  // An untracked relation used to open the add dialog; a click must no longer
  // do that, and the original title stays the one on screen.
  const QRect untrackedRect = related->visualRect(model->index(1, 0));
  QVERIFY(untrackedRect.isValid());
  QTest::mouseClick(related->viewport(), Qt::LeftButton, Qt::NoModifier,
                    untrackedRect.center());
  QCoreApplication::processEvents();
  QCOMPARE(currentId(*h.list), source.id);
  QVERIFY(!addDialogOpen());
}

void WatchlistWidgetTest::relatedItemsContextMenuOffersAddAndIgnore() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  const QString sourceId = QStringLiteral("tt_related_menu_source");
  const QString trackedId = QStringLiteral("tt_related_menu_tracked");
  const QString untrackedId = QStringLiteral("tt_related_menu_untracked");
  const MediaItem source = makeShow(sourceId, "Menu Source", 1, 3);
  const MediaItem tracked = makeShow(trackedId, "Menu Tracked Spin-off", 1, 2);
  const QJsonArray items{source.toJsonObject(), tracked.toJsonObject()};
  QStringList hiddenRequests;
  server.responseHandler = [&](const MockHttpServer::Request &request) {
    if (request.method == QStringLiteral("GET") &&
        request.path.startsWith(QStringLiteral("/api/items"))) {
      return CommonQtTest::jsonResponse(
          QJsonDocument(items).toJson(QJsonDocument::Compact));
    }
    if (request.method == QStringLiteral("POST") &&
        request.path.startsWith(QStringLiteral("/api/related-items/hidden/"))) {
      hiddenRequests.append(request.path.mid(
          QStringLiteral("/api/related-items/hidden/").size()));
      return CommonQtTest::httpResponse(200, "OK", "{}");
    }
    if (request.path.startsWith(QStringLiteral("/api/related-items"))) {
      QJsonArray rows;
      // The untracked relation is listed twice, once under each source: hiding
      // it hides the title, not just the row that was right-clicked.
      const QList<QPair<QString, QString>> feed = {
          {trackedId, sourceId},
          {untrackedId, sourceId},
          {untrackedId, QStringLiteral("tt_related_menu_other_source")},
      };
      for (const auto &[id, rowSource] : feed) {
        if (hiddenRequests.contains(id)) {
          continue;
        }
        rows.append(QJsonObject{
            {"source_id", rowSource},
            {"source_title", rowSource == sourceId
                                 ? QStringLiteral("Menu Source")
                                 : QStringLiteral("Other Source")},
            {"id", id},
            {"title", id == trackedId ? QStringLiteral("Tracked Relation")
                                      : QStringLiteral("Untracked Relation")},
            {"relation", QStringLiteral("sequel")},
            {"type", QStringLiteral("tv")},
            {"release_date", QStringLiteral("2026-11-20")}});
      }
      return CommonQtTest::jsonResponse(
          QJsonDocument(rows).toJson(QJsonDocument::Compact));
    }
    return CommonQtTest::jsonResponse("[]");
  };

  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());
  h.loadAndShow({source, tracked}, -1);
  h.widget.initialize();

  auto *related = h.control<QListView>("watchlistRelatedItems");
  auto *model = qobject_cast<RelatedItemsModel *>(related->model());
  QVERIFY(model);
  h.control<QPushButton>("watchlistRelatedItemsRelated")->click();
  QTRY_COMPARE_WITH_TIMEOUT(model->rowCount(), 3, 5000);
  QCOMPARE(related->contextMenuPolicy(), Qt::CustomContextMenu);

  const auto actionWithText = [](QMenu *menu, const QString &text) {
    for (QAction *action : menu->actions()) {
      if (action->text() == text) {
        return action;
      }
    }
    return static_cast<QAction *>(nullptr);
  };
  // The menu runs its own event loop, so the choice is made from a poller while
  // it is open. The poller and the pending choice are test-local, so nothing
  // outlives the test. The watchdog closes a menu our lookup never saw, so a
  // missing entry fails the assertion instead of hanging the suite.
  struct MenuChoice {
    std::function<QAction *(QMenu *)> choose;
    std::function<void(QMenu *)> inspect;
  };
  std::optional<MenuChoice> pendingChoice;
  QTimer menuPoller;
  menuPoller.setInterval(20);
  QObject::connect(&menuPoller, &QTimer::timeout, &menuPoller, [&] {
    QMenu *menu = nullptr;
    for (QWidget *widget : QApplication::topLevelWidgets()) {
      if (auto *candidate = qobject_cast<QMenu *>(widget);
          candidate && candidate->isVisible()) {
        menu = candidate;
        break;
      }
    }
    if (!menu || !pendingChoice) {
      return;
    }
    MenuChoice choice = std::move(*pendingChoice);
    pendingChoice.reset();
    menuPoller.stop();
    if (choice.inspect) {
      choice.inspect(menu);
    }
    if (QAction *action = choice.choose(menu)) {
      action->trigger();
    } else {
      menu->close();
    }
  });
  const auto armMenuChoice = [&](std::function<QAction *(QMenu *)> choose,
                                 std::function<void(QMenu *)> inspect) {
    QTimer::singleShot(5000, qApp, [] {
      for (QWidget *widget : QApplication::topLevelWidgets()) {
        if (auto *menu = qobject_cast<QMenu *>(widget);
            menu && menu->isVisible()) {
          menu->close();
        }
      }
    });
    pendingChoice = MenuChoice{std::move(choose), std::move(inspect)};
    menuPoller.start();
  };

  // Add to watchlist for a tracked relation opens its details.
  const QRect trackedRect = related->visualRect(model->index(0, 0));
  QStringList menuTexts;
  bool addFound = false;
  armMenuChoice(
      [&](QMenu *menu) -> QAction * {
        QAction *add = actionWithText(menu, QStringLiteral("Add to watchlist"));
        addFound = add != nullptr;
        return add;
      },
      [&](QMenu *menu) {
        for (QAction *action : menu->actions()) {
          menuTexts.append(action->text());
        }
      });
  emit related->customContextMenuRequested(trackedRect.center());
  QTRY_VERIFY(addFound);
  QCOMPARE(menuTexts, QStringList({QStringLiteral("Open in IMDb"),
                                   QStringLiteral("Add to watchlist"),
                                   QStringLiteral("Ignore")}));
  QTRY_COMPARE(currentId(*h.list), trackedId);

  // Ignore hides the title through the daemon and drops its row here.
  const QRect untrackedRect = related->visualRect(model->index(1, 0));
  bool ignoreFound = false;
  armMenuChoice(
      [&](QMenu *menu) -> QAction * {
        QAction *ignore = actionWithText(menu, QStringLiteral("Ignore"));
        ignoreFound = ignore != nullptr;
        return ignore;
      },
      {});
  emit related->customContextMenuRequested(untrackedRect.center());
  QTRY_VERIFY(ignoreFound);
  QTRY_COMPARE(server.requestCount(
                   QStringLiteral("POST"),
                   QStringLiteral("/api/related-items/hidden/") + untrackedId),
               1);
  QTRY_COMPARE(model->rowCount(), 1);
  QCOMPARE(model->index(0, 0).data(RelatedItemsModel::RelatedIdRole).toString(),
           trackedId);
}

/// The machine-local fields the daemon reports for an item; the client only
/// displays them, so this is what the UI has to reflect.
QString posterStatusOf(const WatchlistModel *model, const QString &id) {
  const MediaItem *item = model ? model->showById(id) : nullptr;
  return item ? item->posterStatus : QString();
}

namespace {

QMenu *submenuWithTitle(QMenu *menu, const QString &title) {
  for (QAction *action : menu->actions()) {
    if (action->menu() && action->text() == title) {
      return action->menu();
    }
  }
  return nullptr;
}

QAction *actionWithText(QMenu *menu, const QString &text) {
  for (QAction *action : menu->actions()) {
    if (action->text() == text) {
      return action;
    }
  }
  return nullptr;
}

QByteArray testJpeg() {
  QImage image(8, 12, QImage::Format_RGB32);
  image.fill(QColor(180, 40, 40));
  QByteArray data;
  QBuffer buffer(&data);
  buffer.open(QIODevice::WriteOnly);
  image.save(&buffer, "JPEG");
  return data;
}

/// One /api/books/search entry: the daemon has already mapped the OpenLibrary
/// document, so a stubbed daemon answers in this shape.
QByteArray bookSearchJson(const QString &title, const QString &author,
                          const QString &coverUrl) {
  QJsonObject book{{"id", QStringLiteral("ol:OL%1W").arg(qHash(title))},
                   {"title", title},
                   {"author", author},
                   {"page_count", 412}};
  if (!coverUrl.isEmpty()) {
    book.insert(QStringLiteral("cover_url"), coverUrl);
  }
  return CommonQtTest::jsonResponse(
      QJsonDocument(QJsonArray{book}).toJson(QJsonDocument::Compact));
}

/// The least daemon the Kindle import needs: the import writes through the
/// daemon and then refetches the list, so a stub that forgot the write would
/// clear the very item under test.
class MockItemStore {
public:
  QByteArray handle(const MockHttpServer::Request &request) {
    if (request.method == QStringLiteral("POST") &&
        request.path == QStringLiteral("/api/items")) {
      // Create is an upsert: an item that already exists keeps the fields the
      // create payload does not carry (added_at, this host's flags).
      store(QJsonDocument::fromJson(request.body).object());
      return CommonQtTest::httpResponse(201, "Created", "{}");
    }
    if (request.method == QStringLiteral("PATCH") &&
        request.path.startsWith(QStringLiteral("/api/items/"))) {
      QJsonObject patch = QJsonDocument::fromJson(request.body).object();
      patch.insert(
          QStringLiteral("id"),
          QUrl::fromPercentEncoding(
              request.path.mid(QStringLiteral("/api/items/").size()).toUtf8()));
      return CommonQtTest::jsonResponse(
          QJsonDocument(store(patch)).toJson(QJsonDocument::Compact));
    }
    if (request.method == QStringLiteral("GET") &&
        request.path.startsWith(QStringLiteral("/api/items"))) {
      return CommonQtTest::jsonResponse(
          QJsonDocument(m_items).toJson(QJsonDocument::Compact));
    }
    return CommonQtTest::jsonResponse("[]");
  }

  /// What the daemon's storage already held before this test started.
  void seed(const QList<MediaItem> &items) {
    for (const MediaItem &item : items) {
      store(item.toJsonObject());
    }
  }

private:
  QJsonObject store(const QJsonObject &update) {
    const QString id = update.value(QStringLiteral("id")).toString();
    for (qsizetype i = 0; i < m_items.size(); ++i) {
      if (m_items.at(i).toObject().value(QStringLiteral("id")).toString() ==
          id) {
        QJsonObject merged = m_items.at(i).toObject();
        for (auto it = update.begin(); it != update.end(); ++it) {
          merged.insert(it.key(), it.value());
        }
        m_items.replace(i, merged);
        return merged;
      }
    }
    m_items.append(update);
    return update;
  }

  QJsonArray m_items;
};

} // namespace

/// The daemon answers with poster URLs for both posters of a row, so the panel
/// downloads them and never runs a poster lookup of its own.
void WatchlistWidgetTest::relatedItemsDownloadArtworkTheDaemonResolved() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  const QByteArray jpeg = testJpeg();
  const QString base =
      QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
  const QString sourceId = QStringLiteral("tt_related_api_source");
  const QString relatedId = QStringLiteral("tt_related_api_new");
  MockItemStore store;
  store.seed({makeShow(sourceId, "API Source", 1, 3)});
  int relatedLookups = 0;
  server.responseHandler = [jpeg, base, sourceId, relatedId, &relatedLookups,
                            &store](const MockHttpServer::Request &request) {
    if (request.path.startsWith(QStringLiteral("/api/related-items"))) {
      QJsonObject row{
          {"source_id", sourceId},
          {"source_title", QStringLiteral("API Source")},
          {"id", relatedId},
          {"title", QStringLiteral("New Spin-off")},
          {"relation", QStringLiteral("spinoff")},
          {"type", QStringLiteral("tv")},
          {"release_date", QStringLiteral("2026-11-20")},
          {"poster_url", base + QStringLiteral("/artwork/related.jpg")},
          {"source_poster_url", base + QStringLiteral("/artwork/source.jpg")}};
      return CommonQtTest::jsonResponse(
          QJsonDocument(QJsonArray{row}).toJson(QJsonDocument::Compact));
    }
    if (request.path.startsWith(QStringLiteral("/api/imdb/poster"))) {
      if (request.path.contains(relatedId)) {
        ++relatedLookups;
      }
      return CommonQtTest::jsonResponse("{}");
    }
    if (request.path.startsWith(QStringLiteral("/artwork/"))) {
      return CommonQtTest::httpResponse(200, "OK", jpeg,
                                        "Content-Type: image/jpeg\r\n");
    }
    return store.handle(request);
  };

  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());
  h.loadAndShow({makeShow(sourceId, "API Source", 1, 3)}, -1);
  // The harness builds the widget bare; a window would bring it to life.
  h.widget.initialize();
  h.control<QPushButton>("watchlistRelatedItemsRelated")->click();

  QTRY_VERIFY_WITH_TIMEOUT(!h.api.cachedThumbnail(sourceId).isNull(), 5000);
  QTRY_VERIFY_WITH_TIMEOUT(!h.api.cachedThumbnail(relatedId).isNull(), 5000);
  QCOMPARE(relatedLookups, 0);
  QCOMPARE(server.requestCount(QStringLiteral("GET"),
                               QStringLiteral("/artwork/source.jpg")),
           1);
  QCOMPARE(server.requestCount(QStringLiteral("GET"),
                               QStringLiteral("/artwork/related.jpg")),
           1);
}

void WatchlistWidgetTest::kindleImportAssignsAConfidentCoverAndFlagsTheRest() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  const QByteArray jpeg = testJpeg();
  const QString coversBase =
      QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
  int searches = 0;
  MockItemStore store;
  server.responseHandler = [jpeg, coversBase, &searches,
                            &store](const MockHttpServer::Request &request) {
    if (request.path.contains(QStringLiteral("/api/books/search"))) {
      ++searches;
      return bookSearchJson(QStringLiteral("Example Novel C"),
                            QStringLiteral("Example Author A"),
                            coversBase + QStringLiteral("/b/id/42-L.jpg"));
    }
    if (request.path.contains(QStringLiteral("-L.jpg"))) {
      return CommonQtTest::httpResponse(200, "OK", jpeg,
                                        "Content-Type: image/jpeg\r\n");
    }
    return store.handle(request);
  };

  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());

  const auto book = [](const QString &title, const QString &creator) {
    KindleBook entry;
    entry.fileName = title + QStringLiteral(".epub");
    entry.title = title;
    entry.creator = creator;
    entry.pages = 412;
    entry.progress = 100;
    entry.percent = 0.24;
    entry.hasProgress = true;
    entry.lastRead = QStringLiteral("2020-08-14");
    entry.id = KindleLibrary::bookIdFor(entry.fileName);
    return entry;
  };
  const KindleBook exampleBook = book(QStringLiteral("Example Novel C"),
                                      QStringLiteral("Example Author A"));
  const KindleBook mountainMan = book(QStringLiteral("Example Series O"),
                                      QStringLiteral("Example Author C"));

  h.widget.importKindleBook(exampleBook);
  QTRY_VERIFY_WITH_TIMEOUT(h.model->showById(exampleBook.id) != nullptr, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(h.model->showById(exampleBook.id)->coverUrl,
                            coversBase + QStringLiteral("/b/id/42-L.jpg"),
                            5000);
  // The cover was downloaded into the poster cache, so the row paints at once.
  QTRY_VERIFY_WITH_TIMEOUT(h.api.isPosterOnDisk(exampleBook.id), 5000);
  // The status is written after the file lands, so it arrives on its own beat.
  QTRY_COMPARE_WITH_TIMEOUT(posterStatusOf(h.model, exampleBook.id),
                            QStringLiteral("auto"), 5000);
  QCOMPARE(h.model->showById(exampleBook.id)->lastReadAt().date(),
           QDate(2020, 8, 14));

  // Nothing on the page names the second book, so it imports without artwork
  // and lands in the review list instead of showing the wrong cover.
  h.widget.importKindleBook(mountainMan);
  QTRY_VERIFY_WITH_TIMEOUT(h.model->showById(mountainMan.id) != nullptr, 5000);
  // Nothing pushes the daemon's stored state back in a test, so ask for the
  // list the way the event stream would.
  h.client->fetchShows();
  QTRY_COMPARE_WITH_TIMEOUT(posterStatusOf(h.model, mountainMan.id),
                            QStringLiteral("review"), 5000);
  QVERIFY(h.model->showById(mountainMan.id));
  QVERIFY(h.model->showById(mountainMan.id)->coverUrl.isEmpty());
  QTRY_VERIFY(!h.control<QPushButton>("watchlistReviewPosters")->isHidden());
  QCOMPARE(h.control<QPushButton>("watchlistReviewPosters")->text(),
           QStringLiteral("Review 1 book import"));

  // Re-importing the same book searches again, which is what makes the button a
  // fix for a cover that was missing: the catalogue now knows the book.
  const int searchesBefore = searches;
  server.responseHandler = [jpeg, coversBase, &searches,
                            &store](const MockHttpServer::Request &request) {
    if (request.path.contains(QStringLiteral("/api/books/search"))) {
      ++searches;
      return bookSearchJson(QStringLiteral("Example Series O"),
                            QStringLiteral("Example Author C"),
                            coversBase + QStringLiteral("/b/id/43-L.jpg"));
    }
    if (request.path.contains(QStringLiteral("-L.jpg"))) {
      return CommonQtTest::httpResponse(200, "OK", jpeg,
                                        "Content-Type: image/jpeg\r\n");
    }
    return store.handle(request);
  };
  h.widget.importKindleBook(mountainMan);
  QTRY_COMPARE_WITH_TIMEOUT(posterStatusOf(h.model, mountainMan.id),
                            QStringLiteral("auto"), 5000);
  QTRY_COMPARE_WITH_TIMEOUT(h.model->showById(mountainMan.id)->coverUrl,
                            coversBase + QStringLiteral("/b/id/43-L.jpg"),
                            5000);
  QCOMPARE(searches, searchesBefore + 1);
  QVERIFY(posterStatusOf(h.model, mountainMan.id) != QStringLiteral("review"));
  QVERIFY(h.control<QPushButton>("watchlistReviewPosters")->isHidden());
}

namespace {

KindleBook finishedExampleBook() {
  KindleBook book;
  book.fileName = QStringLiteral("Example Novel C.epub");
  book.title = QStringLiteral("Example Novel C");
  book.creator = QStringLiteral("Example Author A");
  book.id = KindleLibrary::bookIdFor(book.fileName);
  book.pages = 412;
  book.progress = 412;
  book.percent = 1.0;
  book.finished = true;
  book.hasProgress = true;
  book.lastRead = QStringLiteral("2020-01-05");
  return book;
}

MediaItem storedBook(const KindleBook &book, const QString &coverUrl) {
  MediaItem item;
  item.id = book.id;
  item.type = QStringLiteral("book");
  item.title = book.title;
  item.creator = book.creator;
  item.coverUrl = coverUrl;
  item.totalUnits = book.pages;
  item.progress = 100;
  item.addedAt = QDateTime::fromString(QStringLiteral("2020-01-01T00:00:00Z"),
                                       Qt::ISODate);
  return item;
}

} // namespace

/// Re-importing a book finished on the device keeps KOReader's completion date
/// instead of leaving the item completed with no date.
void WatchlistWidgetTest::kindleImportKeepsTheCompletionDateOfAFinishedBook() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  MockItemStore store;
  server.responseHandler = [&store](const MockHttpServer::Request &request) {
    // The catalogue knows nothing about this book; the reading state is what
    // these tests are about.
    if (request.path.contains(QStringLiteral("/api/books/search"))) {
      return CommonQtTest::jsonResponse("[]");
    }
    return store.handle(request);
  };

  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());

  const KindleBook exampleBook = finishedExampleBook();
  store.seed({storedBook(exampleBook, QString())});
  h.loadAndShow({storedBook(exampleBook, QString())}, -1);

  h.widget.importKindleBook(exampleBook);
  QTRY_VERIFY_WITH_TIMEOUT(h.model->showById(exampleBook.id) != nullptr, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(
      h.model->showById(exampleBook.id)->progress.value_or(0), 412u, 5000);

  const MediaItem *item = h.model->showById(exampleBook.id);
  QVERIFY(item->isCompleted());
  QVERIFY(item->completedAt.isValid());
  QCOMPARE(item->completedAt.toLocalTime().date(), QDate(2020, 1, 5));
  // The library's added date survives the import.
  QCOMPARE(item->addedAt.date(), QDate(2020, 1, 1));
}

/// Notes, tags and flags belong to the library, not the device: a re-import
/// updates the reading state and leaves them alone.
void WatchlistWidgetTest::kindleImportKeepsLocalBookFields() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  MockItemStore store;
  server.responseHandler = [&store](const MockHttpServer::Request &request) {
    // The catalogue knows nothing about this book; the reading state is what
    // these tests are about.
    if (request.path.contains(QStringLiteral("/api/books/search"))) {
      return CommonQtTest::jsonResponse("[]");
    }
    return store.handle(request);
  };

  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());

  KindleBook exampleBook = finishedExampleBook();
  exampleBook.pages = 412;
  exampleBook.progress = 200;
  exampleBook.percent = 200.0 / 412.0;
  exampleBook.finished = false;
  MediaItem stored = storedBook(exampleBook, QString());
  stored.notes = QStringLiteral("signed copy");
  stored.tags = QStringList{QStringLiteral("owned")};
  stored.isBacklog = true;
  store.seed({stored});
  h.loadAndShow({stored}, -1);

  h.widget.importKindleBook(exampleBook);
  QTRY_VERIFY_WITH_TIMEOUT(h.model->showById(exampleBook.id) != nullptr, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(
      h.model->showById(exampleBook.id)->progress.value_or(0), 200u, 5000);

  const MediaItem *item = h.model->showById(exampleBook.id);
  QCOMPARE(item->notes, QStringLiteral("signed copy"));
  // Tags are stored normalized (uppercase), like everywhere else.
  QCOMPARE(item->tags, QStringList{QStringLiteral("OWNED")});
  QVERIFY(item->isBacklog);
  QCOMPARE(item->creator, QStringLiteral("Example Author A"));
  QCOMPARE(item->addedAt.date(), QDate(2020, 1, 1));
}

/// OpenLibrary is used only for cover art; its subjects never become user
/// metadata.
void WatchlistWidgetTest::kindleImportIgnoresOpenLibrarySubjects() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  const QByteArray jpeg = testJpeg();
  const QString coversBase =
      QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
  MockItemStore store;
  server.responseHandler = [jpeg, coversBase,
                            &store](const MockHttpServer::Request &request) {
    if (request.path.contains(QStringLiteral("/api/books/search"))) {
      return bookSearchJson(QStringLiteral("Example Novel C"),
                            QStringLiteral("Example Author A"),
                            coversBase + QStringLiteral("/b/id/42-L.jpg"));
    }
    if (request.path.contains(QStringLiteral("-L.jpg"))) {
      return CommonQtTest::httpResponse(200, "OK", jpeg,
                                        "Content-Type: image/jpeg\r\n");
    }
    return store.handle(request);
  };

  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());

  const KindleBook exampleBook = finishedExampleBook();
  h.widget.importKindleBook(exampleBook);
  QTRY_VERIFY_WITH_TIMEOUT(h.model->showById(exampleBook.id) != nullptr, 5000);
  QTRY_VERIFY_WITH_TIMEOUT(
      !h.model->showById(exampleBook.id)->coverUrl.isEmpty(), 5000);
  QVERIFY(h.model->showById(exampleBook.id)->tags.isEmpty());
  QVERIFY(h.model->showById(exampleBook.id)->genres.isEmpty());
  QTRY_COMPARE_WITH_TIMEOUT(posterStatusOf(h.model, exampleBook.id),
                            QStringLiteral("auto"), 5000);
}

/// A cover the user picked by hand outranks the automatic catalogue search.
void WatchlistWidgetTest::kindleImportKeepsAHandPickedCover() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  const QByteArray jpeg = testJpeg();
  const QString coversBase =
      QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
  MockItemStore store;
  int searches = 0;
  server.responseHandler = [jpeg, coversBase, &searches,
                            &store](const MockHttpServer::Request &request) {
    if (request.path.contains(QStringLiteral("/api/books/search"))) {
      ++searches;
      return bookSearchJson(QStringLiteral("Example Novel C"),
                            QStringLiteral("Example Author A"),
                            coversBase + QStringLiteral("/b/id/42-L.jpg"));
    }
    if (request.path.contains(QStringLiteral("-L.jpg"))) {
      return CommonQtTest::httpResponse(200, "OK", jpeg,
                                        "Content-Type: image/jpeg\r\n");
    }
    return store.handle(request);
  };

  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());

  const KindleBook exampleBook = finishedExampleBook();
  const QString manualCover =
      QStringLiteral("http://127.0.0.1:%1/manual.jpg").arg(server.serverPort());
  MediaItem stored = storedBook(exampleBook, manualCover);
  stored.posterStatus = QStringLiteral("manual");
  store.seed({stored});
  h.loadAndShow({stored}, -1);

  h.widget.importKindleBook(exampleBook);
  QTRY_VERIFY_WITH_TIMEOUT(h.model->showById(exampleBook.id) != nullptr, 5000);
  QTest::qWait(200);

  QCOMPARE(searches, 0);
  QCOMPARE(h.model->showById(exampleBook.id)->coverUrl, manualCover);
  QTRY_COMPARE_WITH_TIMEOUT(posterStatusOf(h.model, exampleBook.id),
                            QStringLiteral("manual"), 5000);
}

/// Artwork the book already has keeps it out of the review list: there is
/// nothing for the user to fix just because a later search was unsure.
void WatchlistWidgetTest::kindleImportDoesNotFlagABookThatHasACover() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  int searches = 0;
  MockItemStore store;
  server.responseHandler = [&searches,
                            &store](const MockHttpServer::Request &request) {
    if (!request.path.contains(QStringLiteral("/api/books/search"))) {
      return store.handle(request);
    }
    ++searches;
    return bookSearchJson(QStringLiteral("Something Else"),
                          QStringLiteral("Other Person"),
                          QStringLiteral("https://covers.test/b/id/99-L.jpg"));
  };

  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());

  const KindleBook exampleBook = finishedExampleBook();
  const QString existingCover =
      QStringLiteral("http://127.0.0.1:%1/keep.jpg").arg(server.serverPort());
  h.loadAndShow({storedBook(exampleBook, existingCover)}, -1);

  h.widget.importKindleBook(exampleBook);
  QTRY_VERIFY_WITH_TIMEOUT(searches >= 1, 5000);
  QTest::qWait(200);

  QCOMPARE(h.model->showById(exampleBook.id)->coverUrl, existingCover);
  QVERIFY(posterStatusOf(h.model, exampleBook.id) != QStringLiteral("review"));
  QVERIFY(h.control<QPushButton>("watchlistReviewPosters")->isHidden());
}

void WatchlistWidgetTest::kindleImportSearchesEveryImportedBook() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  const QByteArray jpeg = testJpeg();
  const QString coversBase =
      QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
  const QHash<QString, int> coverIds{{QStringLiteral("Example Novel C"), 61},
                                     {QStringLiteral("Example Series O"), 62},
                                     {QStringLiteral("Example Novel D"), 63},
                                     {QStringLiteral("Neuromancer"), 64},
                                     {QStringLiteral("Snow Crash"), 65}};
  QHash<QString, int> searches;
  MockItemStore store;
  server.responseHandler = [jpeg, coversBase, coverIds, &searches,
                            &store](const MockHttpServer::Request &request) {
    if (request.path.contains(QStringLiteral("/api/books/search"))) {
      const QUrl url(QStringLiteral("http://127.0.0.1") + request.path);
      const QString query = QUrlQuery(url).queryItemValue(QStringLiteral("q"),
                                                          QUrl::FullyDecoded);
      searches[query] += 1;
      QString title;
      for (auto it = coverIds.cbegin(); it != coverIds.cend(); ++it) {
        if (query.startsWith(it.key().toLower() + QLatin1Char(' '))) {
          title = it.key();
          break;
        }
      }
      const QString author = query.mid(title.size()).trimmed();
      const int coverId = coverIds.value(title, 0);
      return bookSearchJson(title, author,
                            coversBase +
                                QStringLiteral("/b/id/%1-L.jpg").arg(coverId));
    }
    if (request.path.contains(QStringLiteral("-L.jpg"))) {
      return CommonQtTest::httpResponse(200, "OK", jpeg,
                                        "Content-Type: image/jpeg\r\n");
    }
    return store.handle(request);
  };

  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());

  QList<KindleBook> books;
  for (auto it = coverIds.cbegin(); it != coverIds.cend(); ++it) {
    KindleBook entry;
    entry.fileName = it.key() + QStringLiteral(".epub");
    entry.title = it.key();
    entry.creator = QStringLiteral("An Author");
    entry.hasProgress = true;
    entry.progress = 100;
    entry.pages = 400;
    entry.percent = 0.5;
    entry.id = KindleLibrary::bookIdFor(entry.fileName);
    books.append(entry);
  }

  // "Import selected" with every book ticked: each import asks for a cover
  // before any of the lookups can have answered. They must be queued, because a
  // newest-wins search would silently keep only the last answer and leave the
  // rest of the import without posters.
  for (const KindleBook &book : books) {
    h.widget.importKindleBook(book);
  }
  QTRY_COMPARE_WITH_TIMEOUT(searches.size(), books.size(), 15000);
  // Nothing pushes the daemon's stored state back in a test, so ask for the
  // list the way the event stream would.
  h.client->fetchShows();

  for (const KindleBook &book : books) {
    const QString id = book.id;
    const int coverId = coverIds.value(book.title);
    QTRY_VERIFY2_WITH_TIMEOUT(
        posterStatusOf(h.model, id) == QStringLiteral("auto"),
        qPrintable(QStringLiteral("%1 got no cover").arg(book.title)), 10000);
    const QString expectedCover =
        coversBase + QStringLiteral("/b/id/%1-L.jpg").arg(coverId);
    const auto hasCover = [&h, id, &expectedCover]() {
      const MediaItem *item = h.model->showById(id);
      return item && item->coverUrl == expectedCover;
    };
    QTRY_VERIFY2_WITH_TIMEOUT(
        hasCover(),
        qPrintable(QStringLiteral("%1 kept %2")
                       .arg(book.title, h.model->showById(id)
                                            ? h.model->showById(id)->coverUrl
                                            : QStringLiteral("<no item>"))),
        10000);
    QTRY_VERIFY_WITH_TIMEOUT(h.api.isPosterOnDisk(id), 10000);
    QCOMPARE(
        searches.value(book.title.toLower() + QStringLiteral(" an author")), 1);
  }
  QCOMPARE(searches.size(), books.size());
  for (const KindleBook &book : books) {
    QVERIFY2(posterStatusOf(h.model, book.id) != QStringLiteral("review"),
             qPrintable(book.title));
  }
}

void WatchlistWidgetTest::kindleImportReportsCatalogueFailureWithoutFlagging() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  int searches = 0;
  MockItemStore store;
  server.responseHandler = [&searches,
                            &store](const MockHttpServer::Request &request) {
    if (!request.path.contains(QStringLiteral("/api/books/search"))) {
      return store.handle(request);
    }
    ++searches;
    // What the daemon answers when OpenLibrary itself is down.
    return CommonQtTest::httpResponse(
        502, "Bad Gateway",
        QByteArrayLiteral(
            R"({"code":"OPENLIBRARY_ERROR","message":"catalogue maintenance"})"),
        "Content-Type: application/json\r\n");
  };

  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());

  KindleBook exampleBook;
  exampleBook.fileName = QStringLiteral("Example Novel C.epub");
  exampleBook.title = QStringLiteral("Example Novel C");
  exampleBook.creator = QStringLiteral("Example Author A");
  exampleBook.id = KindleLibrary::bookIdFor(exampleBook.fileName);

  h.widget.importKindleBook(exampleBook);
  QTRY_COMPARE_WITH_TIMEOUT(searches, 1, 10000);

  // The book is imported; only its cover is unknown, and a lookup that never
  // reached the catalogue must not masquerade as an uncertain match.
  QTRY_VERIFY_WITH_TIMEOUT(h.model->showById(exampleBook.id) != nullptr, 5000);
  QVERIFY(h.model->showById(exampleBook.id)->coverUrl.isEmpty());
  QVERIFY(posterStatusOf(h.model, exampleBook.id) != QStringLiteral("review"));
  QVERIFY(h.control<QPushButton>("watchlistReviewPosters")->isHidden());

  // The reason is reported instead of a bare "search failed".
  auto *statusText = h.control<QLabel>("watchlistStatusText");
  QTRY_VERIFY_WITH_TIMEOUT(
      statusText->text().contains(QStringLiteral("could not be looked up")),
      5000);
  QVERIFY(statusText->text().contains(QStringLiteral("catalogue maintenance")));
}

void WatchlistWidgetTest::collectionMenuFilesTheSelectedBooks() {
  WidgetHarness h;
  QVERIFY(h.ready());
  h.widget.resize(1200, 800);

  const auto item = [](const QString &id, const QString &type,
                       const QString &title) {
    MediaItem value;
    value.id = id;
    value.type = type;
    value.title = title;
    value.addedAt = QDateTime::currentDateTimeUtc();
    return value;
  };
  MediaItem first = item(QStringLiteral("kindle:a"), QStringLiteral("book"),
                         QStringLiteral("First Book"));
  MediaItem second = item(QStringLiteral("kindle:b"), QStringLiteral("manga"),
                          QStringLiteral("Second Book"));
  const MediaItem show = item(QStringLiteral("tt_video"), QStringLiteral("tv"),
                              QStringLiteral("A Show"));

  h.loadAndShow({first, second, show}, -1);
  h.clickButton("watchlistCategoryPill2");
  QCOMPARE(h.model->rowCount(), 2);

  // Both books selected: the menu acts on the selection, not just the clicked
  // row.
  QItemSelectionModel *selection = h.list->selectionModel();
  QVERIFY(selection);
  for (const QString &id : {first.id, second.id}) {
    const QModelIndex index =
        h.model->index(TestSupport::rowOf(*h.model, id), 0);
    selection->select(index,
                      QItemSelectionModel::Select | QItemSelectionModel::Rows);
  }
  const QModelIndex clicked =
      h.model->index(TestSupport::rowOf(*h.model, second.id), 0);

  h.widget.setCollectionNamePrompt(
      []() { return QStringLiteral("Example Series O"); });
  QMenu *menu = h.widget.buildRowMenu(h.list, clicked, true);
  QMenu *collectionMenu = submenuWithTitle(menu, QStringLiteral("Collection"));
  QVERIFY(collectionMenu);
  QAction *create =
      actionWithText(collectionMenu, QStringLiteral("Create collection…"));
  QVERIFY(create);
  create->trigger();
  delete menu;

  QCOMPARE(h.model->showById(first.id)->collection,
           QStringLiteral("Example Series O"));
  QCOMPARE(h.model->showById(second.id)->collection,
           QStringLiteral("Example Series O"));
  // The rows the delegate paints the pill from see it too.
  for (const QString &id : {first.id, second.id}) {
    const QModelIndex index =
        h.model->index(TestSupport::rowOf(*h.model, id), 0);
    QCOMPARE(index.data(WatchlistModel::CollectionRole).toString(),
             QStringLiteral("Example Series O"));
  }

  // Filing another book through the Add-to submenu moves it into the
  // collection.
  const MediaItem third =
      item(QStringLiteral("kindle:c"), QStringLiteral("book"),
           QStringLiteral("Third Book"));
  // A refresh echoes the daemon's copy, collection included.
  first.collection = QStringLiteral("Example Series O");
  second.collection = QStringLiteral("Example Series O");
  TestSupport::emitShowsLoaded(*h.client, {first, second, third, show});
  QCoreApplication::processEvents();
  QApplication::processEvents();
  const QModelIndex thirdIndex =
      h.model->index(TestSupport::rowOf(*h.model, third.id), 0);
  QMenu *thirdMenu = h.widget.buildRowMenu(h.list, thirdIndex, true);
  QMenu *addTo = submenuWithTitle(
      submenuWithTitle(thirdMenu, QStringLiteral("Collection")),
      QStringLiteral("Add to collection"));
  QVERIFY(addTo);
  QAction *target = actionWithText(addTo, QStringLiteral("Example Series O"));
  QVERIFY(target);
  target->trigger();
  delete thirdMenu;
  QCOMPARE(h.model->showById(third.id)->collection,
           QStringLiteral("Example Series O"));

  // A video row has no collection menu at all.
  h.clickButton("watchlistCategoryPill1");
  const QModelIndex videoIndex =
      h.model->index(TestSupport::rowOf(*h.model, show.id), 0);
  QMenu *videoMenu = h.widget.buildRowMenu(h.list, videoIndex, true);
  QVERIFY(!submenuWithTitle(videoMenu, QStringLiteral("Collection")));
  delete videoMenu;
}

void WatchlistWidgetTest::
    playlistMenuEditsTheSelectedBooksAndShowsPartialCount() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  QSet<QString> members{QStringLiteral("kindle:book_a")};
  daemon.responseHandler =
      [&members](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == QStringLiteral("GET") &&
        request.path == QStringLiteral("/api/playlists")) {
      QStringList ids = members.values();
      ids.sort();
      QJsonArray itemIds;
      for (const QString &id : ids) {
        itemIds.append(id);
      }
      const QJsonObject playlist{
          {QStringLiteral("name"), QStringLiteral("Book Club")},
          {QStringLiteral("item_ids"), itemIds}};
      const QJsonObject response{
          {QStringLiteral("playlists"), QJsonArray{playlist}}};
      return jsonResponse(
          QJsonDocument(response).toJson(QJsonDocument::Compact));
    }
    if (request.method == QStringLiteral("POST") &&
        request.path.endsWith("/items")) {
      const QJsonObject body = QJsonDocument::fromJson(request.body).object();
      const bool present = body.value(QStringLiteral("present")).toBool();
      const QJsonArray requestedItemIds =
          body.value(QStringLiteral("item_ids")).toArray();
      for (const auto &value : requestedItemIds) {
        const QString id = value.toString();
        if (present) {
          members.insert(id);
        } else {
          members.remove(id);
        }
      }
      QStringList ids = members.values();
      ids.sort();
      QJsonArray itemIds;
      for (const QString &id : ids) {
        itemIds.append(id);
      }
      const QJsonObject response{
          {QStringLiteral("name"), QStringLiteral("Book Club")},
          {QStringLiteral("item_ids"), itemIds}};
      return jsonResponse(
          QJsonDocument(response).toJson(QJsonDocument::Compact));
    }
    return httpResponse(404, "Not Found", QByteArray());
  };

  WidgetHarness h(
      [&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());
  const MediaItem first =
      makeMediaItem(QStringLiteral("kindle:book_a"), QStringLiteral("book"),
                    QStringLiteral("Book A"));
  const MediaItem second =
      makeMediaItem(QStringLiteral("kindle:book_b"), QStringLiteral("book"),
                    QStringLiteral("Book B"));
  h.loadAndShow({first, second}, -1);
  h.clickButton("watchlistCategoryPill2");
  QTRY_COMPARE(h.client->cachedPlaylists().size(), 1);

  for (const QString &id : {first.id, second.id}) {
    const QModelIndex index =
        h.model->index(TestSupport::rowOf(*h.model, id), 0);
    QVERIFY(index.isValid());
    h.list->selectionModel()->select(index, QItemSelectionModel::Select |
                                                QItemSelectionModel::Rows);
  }
  const QModelIndex secondIndex =
      h.model->index(TestSupport::rowOf(*h.model, second.id), 0);

  QMenu *menu = h.widget.buildRowMenu(h.list, secondIndex, true);
  QMenu *playlists = submenuWithTitle(menu, QStringLiteral("Playlists"));
  QVERIFY(playlists);
  QAction *bookClub =
      actionWithText(playlists, QStringLiteral("Book Club  (1 of 2)"));
  QVERIFY(bookClub);
  QVERIFY(bookClub->isCheckable());
  QVERIFY(bookClub->isChecked());

  bookClub->trigger();
  const MockHttpServer::Request remove =
      waitForRequest(daemon, QStringLiteral("/api/playlists/Book%20Club/items"),
                     QStringLiteral("POST"));
  const QJsonObject removeBody = QJsonDocument::fromJson(remove.body).object();
  QCOMPARE(removeBody.value(QStringLiteral("present")).toBool(), false);
  QCOMPARE(removeBody.value(QStringLiteral("item_ids")).toArray().size(), 2);
  QTRY_COMPARE(bookClub->text(), QStringLiteral("Book Club"));
  QTRY_COMPARE(h.client->cachedPlaylists().first().itemIds.size(), 0);
  QVERIFY(!bookClub->isChecked());
  delete menu;

  menu = h.widget.buildRowMenu(h.list, secondIndex, true);
  playlists = submenuWithTitle(menu, QStringLiteral("Playlists"));
  QVERIFY(playlists);
  bookClub = actionWithText(playlists, QStringLiteral("Book Club"));
  QVERIFY(bookClub);
  QVERIFY(!bookClub->isChecked());
  bookClub->trigger();
  const MockHttpServer::Request add =
      waitForRequest(daemon, QStringLiteral("/api/playlists/Book%20Club/items"),
                     QStringLiteral("POST"));
  const QJsonObject addBody = QJsonDocument::fromJson(add.body).object();
  QCOMPARE(addBody.value(QStringLiteral("present")).toBool(), true);
  QCOMPARE(addBody.value(QStringLiteral("item_ids")).toArray().size(), 2);
  QTRY_COMPARE(h.client->cachedPlaylists().first().itemIds.size(), 2);
  QVERIFY(bookClub->isChecked());
  delete menu;
}

void WatchlistWidgetTest::posterReviewDialogListsOnlyFlaggedBooks() {
  // The caller passes exactly the items the daemon flagged for review.
  PosterReviewDialog dialog(
      {{QStringLiteral("kindle:review_a"), QStringLiteral("Book A")},
       {QStringLiteral("kindle:review_b"), QStringLiteral("Book B")}},
      {});
  auto *list =
      dialog.findChild<QListWidget *>(QStringLiteral("posterReviewList"));
  auto *search =
      dialog.findChild<QPushButton *>(QStringLiteral("posterReviewSearch"));
  QVERIFY(list);
  QVERIFY(search);
  QCOMPARE(list->count(), 2);
  QCOMPARE(list->item(0)->text(), QStringLiteral("Book A"));
  QCOMPARE(list->item(1)->text(), QStringLiteral("Book B"));

  // Choosing a cover for a book clears its flag, so the row goes away.
  QSignalSpy spy(&dialog, &PosterReviewDialog::searchRequested);
  search->click();
  QCOMPARE(spy.count(), 1);
  QCOMPARE(spy.at(0).at(0).toString(), QStringLiteral("kindle:review_a"));
  QCOMPARE(list->count(), 1);
  QCOMPARE(list->item(0)->text(), QStringLiteral("Book B"));
}

/// Ignoring is keyed by the item id: the book leaves the review list and every
/// later Kindle import skips it, while the other flagged books stay reviewable.
void WatchlistWidgetTest::posterReviewDialogIgnoresABookForGood() {
  QSet<QString> ignored;
  PosterReviewDialog dialog(
      {{QStringLiteral("kindle:review_a"), QStringLiteral("Book A")},
       {QStringLiteral("kindle:review_b"), QStringLiteral("Book B")}},
      [&ignored](const QString &id) { ignored.insert(id); });
  auto *list =
      dialog.findChild<QListWidget *>(QStringLiteral("posterReviewList"));
  auto *ignore =
      dialog.findChild<QPushButton *>(QStringLiteral("posterReviewIgnore"));
  QVERIFY(list);
  QVERIFY(ignore);
  QCOMPARE(list->count(), 2);
  QCOMPARE(list->item(0)->data(Qt::UserRole).toString(),
           QStringLiteral("kindle:review_a"));
  QVERIFY(ignore->isEnabled());

  ignore->click();

  QCOMPARE(ignored, QSet<QString>{QStringLiteral("kindle:review_a")});
  QCOMPARE(list->count(), 1);
  QCOMPARE(list->item(0)->data(Qt::UserRole).toString(),
           QStringLiteral("kindle:review_b"));

  // Ignored is permanent for the import path as well, not just this dialog.
  KindleBook exampleBook = finishedExampleBook();
  exampleBook.id = QStringLiteral("kindle:review_a");
  MediaItem known;
  known.id = exampleBook.id;
  known.type = QStringLiteral("book");
  known.title = QStringLiteral("Book A");
  known.kindleIgnored = true;
  WidgetHarness h;
  QVERIFY(h.ready());
  h.loadAndShow({known}, -1);
  h.widget.importKindleBook(exampleBook);
  QApplication::processEvents();
  QCOMPARE(h.model->showById(exampleBook.id)->title, QStringLiteral("Book A"));
}

/// The main row menu is the second way back from an ignored Kindle import;
/// the Kindle dialog's own list is the other.
void WatchlistWidgetTest::rowMenuUnignoresAKindleImport() {
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem book;
  book.id = QStringLiteral("kindle:ignored_book");
  book.kindleIgnored = true;
  book.type = QStringLiteral("book");
  book.title = QStringLiteral("Ignored Book");
  book.unitName = QStringLiteral("Page");
  book.addedAt = QDateTime::fromMSecsSinceEpoch(1000, QTimeZone::UTC);
  h.loadAndShow({book}, -1);
  // The default category hides books; the row has to be in the list the menu is
  // built for.
  h.clickButton("watchlistCategoryPill2");
  QTRY_COMPARE(h.model->rowCount(), 1);

  const QModelIndex index =
      h.model->index(TestSupport::rowOf(*h.model, book.id), 0);
  QVERIFY(index.isValid());
  QMenu *menu = h.widget.buildRowMenu(h.list, index, true);
  QAction *unignore =
      actionWithText(menu, QStringLiteral("Unignore Kindle import"));
  QVERIFY(unignore);
  unignore->trigger();
  delete menu;

  QVERIFY(!h.model->showById(book.id)->kindleIgnored);
}

void WatchlistWidgetTest::latestWatchedPanelLoadsThumbnailsWhenScrolled() {
  WidgetHarness h;
  QVERIFY(h.ready());

  QList<MediaItem> shows;
  for (int i = 0; i < 52; ++i) {
    const QString id = QStringLiteral("tt_latest_scroll_%1").arg(i);
    QVERIFY(seedPosterCache(id));
    MediaItem show =
        makeShow(id, QStringLiteral("Scrolled show %1").arg(i), 1, 1);
    const QDateTime stamp =
        QDateTime::fromMSecsSinceEpoch(52000 - i * 1000, QTimeZone::UTC);
    show.addedAt = stamp;
    show.lastWatchedAt = stamp;
    shows.append(show);
  }

  h.loadAndShow(shows, -1);
  auto *latest = h.control<QListView>("watchlistLatestWatched");
  QCOMPARE(latest->model()->rowCount(), 52);

  const QString laterId = QStringLiteral("tt_latest_scroll_48");
  QVERIFY(h.api.cachedThumbnail(laterId).isNull());
  latest->scrollTo(latest->model()->index(48, 0),
                   QAbstractItemView::PositionAtCenter);
  QTRY_VERIFY(latest->verticalScrollBar()->value() > 0);
  QTRY_VERIFY(!h.api.cachedThumbnail(laterId).isNull());
}

void WatchlistWidgetTest::
    latestWatchedPanelClickShowsDetailsAndClearsMainSelection() {
  WidgetHarness h;
  auto &widget = h.widget;
  QVERIFY(h.ready());
  widget.resize(1400, 800);

  MediaItem card = makeShow("tt_latest_click", "Latest Click", 1, 2);
  card.lastWatchedAt = QDateTime::fromMSecsSinceEpoch(3000, QTimeZone::UTC);
  MediaItem middle = makeShow("tt_latest_middle", "Middle Show", 1, 1);
  h.loadAndShow({card, middle});

  QVERIFY(h.list->currentIndex().isValid());
  auto *latest = h.control<QListView>("watchlistLatestWatched");
  auto *details = widget.findChild<ItemDetailsWidget *>();
  QVERIFY(details);
  QCOMPARE(latest->model()->rowCount(), 1);

  const QRect cardRect = latest->visualRect(latest->model()->index(0, 0));
  QVERIFY(cardRect.isValid());
  QTest::mouseClick(latest->viewport(), Qt::LeftButton, Qt::NoModifier,
                    cardRect.center());
  QApplication::processEvents();

  QVERIFY2(!h.list->currentIndex().isValid(),
           "the middle list must give up its row when a latest card is opened");
  QVERIFY(h.list->selectionModel()->selectedIndexes().isEmpty());
  QCOMPARE(details->currentImdbId(), QStringLiteral("tt_latest_click"));

  // A background refresh must not hand the details back to the middle list.
  TestSupport::emitShowsLoaded(*h.client, {card, middle});
  QCoreApplication::processEvents();
  QApplication::processEvents();
  QVERIFY(!h.list->currentIndex().isValid());
  QCOMPARE(details->currentImdbId(), QStringLiteral("tt_latest_click"));
}

void WatchlistWidgetTest::
    latestWatchedPanelDoubleClickPlaysOnlyAvailableCards() {
  WidgetHarness h;
  auto &widget = h.widget;
  auto &tempDir = h.tempDir;
  QVERIFY(h.ready());
  widget.resize(1400, 800);

  const QString mediaDir = tempDir.filePath("Media");
  const QString episode = mediaDir + "/Latest Play S01E01.mkv";
  QVERIFY(writeTestFile(episode, "episode"));

  MediaItem playable = makeShow("tt_latest_play", "Latest Play", 1, 1);
  playable.lastWatchedAt = QDateTime::fromMSecsSinceEpoch(2000, QTimeZone::UTC);
  playable.localPath = mediaDir;
  playable.lastWatchedPath = episode;
  MediaItem unavailable =
      makeShow("tt_latest_unavailable", "Latest Unavailable", 1, 1);
  unavailable.lastWatchedAt =
      QDateTime::fromMSecsSinceEpoch(1000, QTimeZone::UTC);

  h.loadAndShow({playable, unavailable}, -1);

  auto *latest = h.control<QListView>("watchlistLatestWatched");
  QCOMPARE(latest->model()->rowCount(), 2);
  QCOMPARE(
      latest->model()->index(0, 0).data(WatchlistModel::ImdbIdRole).toString(),
      QStringLiteral("tt_latest_play"));

  QSignalSpy playSpy(&widget, &WatchlistWidget::playLocalFileRequested);
  QVERIFY(playSpy.isValid());

  QTest::mouseDClick(latest->viewport(), Qt::LeftButton, Qt::NoModifier,
                     latest->visualRect(latest->model()->index(1, 0)).center());
  QCOMPARE(playSpy.count(), 0);

  QTest::mouseDClick(latest->viewport(), Qt::LeftButton, Qt::NoModifier,
                     latest->visualRect(latest->model()->index(0, 0)).center());
  QTRY_COMPARE_WITH_TIMEOUT(playSpy.count(), 1, 3000);
  QCOMPARE(playSpy.first().at(1).toString(), QStringLiteral("tt_latest_play"));
}

void WatchlistWidgetTest::
    torrentResumeShowsLoadingToastAndIgnoresRepeatClicks() {
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem show = makeShow("tt_torrent_click", "Torrent Click", 0, 1);
  show.torrentLastWatchedAt = QDateTime::currentDateTimeUtc();
  show.torrentLastWatchedPath =
      QStringLiteral("Season 1/Torrent Click S01E02.mkv");
  show.torrentLastWatchedHash = QString(40, QLatin1Char('a'));
  show.torrentLastWatchedSource =
      QStringLiteral("magnet:?xt=urn:btih:%1").arg(show.torrentLastWatchedHash);
  show.torrentLastWatchedFileID = 2;
  h.loadAndShowAndSelect({show}, show.id);

  QSignalSpy resumes(&h.widget, &WatchlistWidget::resumeTorrentRequested);
  QVERIFY(QMetaObject::invokeMethod(&h.widget, "playHistoryPath"));
  QCOMPARE(resumes.count(), 1);

  auto *toast = h.widget.findChild<CommonUi::InAppToast *>(
      QStringLiteral("commonUiInAppToast"));
  QVERIFY(toast);
  QCOMPARE(toast->titleText(), QStringLiteral("Loading stream S01E02"));

  // The metadata probe is still running: a second click must not spawn mpv.
  QVERIFY(QMetaObject::invokeMethod(&h.widget, "playHistoryPath"));
  QCOMPARE(resumes.count(), 1);

  // The first resume finished (mpv exited), so a new click may resume again.
  h.widget.torrentResumeFinished(show.id);
  QVERIFY(QMetaObject::invokeMethod(&h.widget, "playHistoryPath"));
  QCOMPARE(resumes.count(), 2);
}

void WatchlistWidgetTest::latestWatchedPanelMiddleClickOpensMediaTree() {
  WidgetHarness h;
  auto &widget = h.widget;
  auto &tempDir = h.tempDir;
  QVERIFY(h.ready());
  widget.resize(1400, 800);

  const QString mediaDir = tempDir.filePath("Middle Media");
  const QString episode = mediaDir + "/Middle Media S01E03.mkv";
  QVERIFY(writeTestFile(episode, "episode"));

  MediaItem card = makeShow("tt_middle_tree", "Middle Tree", 1, 1);
  card.lastWatchedAt = QDateTime::fromMSecsSinceEpoch(4000, QTimeZone::UTC);
  card.localPath = mediaDir;
  card.lastWatchedPath = episode;
  h.loadAndShow({card}, -1);
  // The tree popup only shows paths under a marked root.
  widget.refreshLocalRoots({mediaDir});
  QCoreApplication::processEvents();
  QCoreApplication::processEvents();

  auto *latest = h.control<QListView>("watchlistLatestWatched");
  QCOMPARE(latest->model()->rowCount(), 1);
  QVERIFY(!widget.isMediaTreePopupVisible());

  // The middle button is the card's shortcut for the context menu's "Show in
  // media tree": the same popup, focused on the episode that was last played.
  QTest::mouseClick(latest->viewport(), Qt::MiddleButton, Qt::NoModifier,
                    latest->visualRect(latest->model()->index(0, 0)).center());
  QTRY_VERIFY_WITH_TIMEOUT(widget.isMediaTreePopupVisible(), 3000);
  auto *popup = widget.mediaTreePopup();
  QVERIFY(popup);
  QCOMPARE(popup->treeWidget()->currentPath(), episode);
}

// Two numbered films under one marked root used to share their base title, so
// both release folders were labelled "Example Novel C" and the sequel was
// indistinguishable from the 2021 film. A movie "Part Two" is its own entry
// ("Example Novel C 2").
void WatchlistWidgetTest::mediaTreeKeepsNumberedFilmsDistinct() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString mediaDir = h.tempDir.filePath(QStringLiteral("Movies"));
  const QString first =
      mediaDir + QStringLiteral("/Example Novel C (2021) [2160p] [4K] [WEB]");
  const QString sequel =
      mediaDir +
      QStringLiteral("/Example Novel C Part Two (2024) [2160p] [4K] [WEB]");
  const QString firstFile =
      first + QStringLiteral("/Example Novel C.2021.2160p.4K.WEB.x265.mkv");
  const QString sequelFile =
      sequel +
      QStringLiteral("/Example Novel C.Part.Two.2024.2160p.4K.WEB.x265.mkv");
  QVERIFY(writeTestFile(firstFile, "film"));
  QVERIFY(writeTestFile(sequelFile, "film"));

  MediaItem exampleBook = makeMovie("tt_example novel_2021", "Example Novel C");
  exampleBook.localPath = first;
  exampleBook.lastWatchedAt =
      QDateTime::fromMSecsSinceEpoch(4000, QTimeZone::UTC);
  exampleBook.lastWatchedPath = firstFile;
  MediaItem partTwo =
      makeMovie("tt_example novel_part_two", "Example Novel C: Part Two");
  partTwo.localPath = sequel;
  h.loadAndShow({exampleBook, partTwo}, -1);
  h.widget.refreshLocalRoots({mediaDir});
  QCoreApplication::processEvents();

  // The latest-watched card's middle click opens the tree for its recorded
  // file.
  auto *latest = h.control<QListView>("watchlistLatestWatched");
  QCOMPARE(latest->model()->rowCount(), 1);
  QTest::mouseClick(latest->viewport(), Qt::MiddleButton, Qt::NoModifier,
                    latest->visualRect(latest->model()->index(0, 0)).center());
  QTRY_VERIFY_WITH_TIMEOUT(h.widget.isMediaTreePopupVisible(), 3000);
  auto *popup = h.widget.mediaTreePopup();
  QVERIFY(popup);
  auto *model = popup->treeWidget()->model();
  QCOMPARE(model->indexForPath(first).data(Qt::DisplayRole).toString(),
           QStringLiteral("Example Novel C"));
  QCOMPARE(model->indexForPath(sequel).data(Qt::DisplayRole).toString(),
           QStringLiteral("Example Novel C: Part Two"));
}

// "Show media tree" cannot depend on a local folder: a title kept on a peer is
// exactly the case where the tree is needed to see where the file went.
void WatchlistWidgetTest::rowMenuShowsTheMediaTreeForATitleKeptOnlyOnAPeer() {
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem remote = makeShow("tt_remote_tree", "Remote Tree", 1, 1);
  remote.remoteHosts = {QStringLiteral("remote-box")};
  remote.lastWatchedPath = QStringLiteral(
      "/mount/media/Remote Tree/Season 1/Remote Tree S01E07.mkv");
  h.loadAndShow({remote}, -1);

  const QModelIndex index =
      h.model->index(TestSupport::rowOf(*h.model, remote.id), 0);
  QMenu *menu = h.widget.buildRowMenu(h.list, index, true);
  QAction *action = actionWithText(menu, QStringLiteral("Show media tree"));
  QVERIFY(action);
  QVERIFY(action->isEnabled());
  delete menu;

  // A play recorded this session lands in the model before the daemon's
  // snapshot carries it, and the menu must not wait for that reply.
  MediaItem fresh = makeShow("tt_remote_tree_fresh", "Fresh Remote", 1, 1);
  fresh.remoteHosts = {QStringLiteral("remote-box")};
  h.loadAndShow({remote, fresh}, -1);
  h.model->notePlayed(
      fresh.id,
      QStringLiteral("/mount/media/Fresh Remote/Season 1/FR S01E01.mkv"));
  QMenu *freshMenu = h.widget.buildRowMenu(
      h.list, h.model->index(TestSupport::rowOf(*h.model, fresh.id), 0), true);
  QVERIFY(actionWithText(freshMenu, QStringLiteral("Show media tree")));
  delete freshMenu;
}

// The tree holds only marked folders. A path outside them would open an empty
// overlay, and walking its ancestors can block on a peer's or a stale mount.
void WatchlistWidgetTest::
    rowMenuSkipsTheMediaTreeForAPathOutsideMarkedFolders() {
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem outside = makeShow("tt_outside_tree", "Outside Tree", 1, 1);
  outside.localPath =
      QDir::tempPath() + QStringLiteral("/Elsewhere/Outside Tree");
  outside.lastWatchedPath =
      outside.localPath + QStringLiteral("/Outside Tree S01E01.mkv");
  h.loadAndShow({outside}, -1);

  QMenu *menu = h.widget.buildRowMenu(
      h.list, h.model->index(TestSupport::rowOf(*h.model, outside.id), 0),
      true);
  QAction *action = actionWithText(menu, QStringLiteral("Show media tree"));
  QVERIFY(action);
  action->trigger();
  QCoreApplication::processEvents();
  QVERIFY(!h.widget.mediaTreePopup());
  delete menu;
}

// The daemon stores every play; the details button lists the newest five and
// greys out the ones this machine cannot open, because the file may be on the
// host that played it last.
void WatchlistWidgetTest::
    detailsHistoryButtonListsTheNewestFiveAndPlaysWhatItCan() {
  WidgetHarness h;
  QVERIFY(h.ready());
  const QString mediaDir = h.tempDir.filePath(QStringLiteral("History Show"));
  const QString episodeOne =
      mediaDir + QStringLiteral("/History Show S01E01.mkv");
  const QString episodeTwo =
      mediaDir + QStringLiteral("/History Show S01E02.mkv");
  QVERIFY(writeTestFile(episodeOne, "one"));
  QVERIFY(writeTestFile(episodeTwo, "two"));

  const auto historyEntry = [](const QString &path, int minute,
                               const QString &kind) {
    ViewHistoryEntry entry;
    entry.path = path;
    entry.at = QDateTime(QDate(2026, 1, 1), QTime(0, minute), QTimeZone::UTC);
    entry.kind = kind;
    return entry;
  };

  MediaItem show = makeShow("tt_history_menu", "History Show", 1, 6);
  show.localPath = mediaDir;
  ViewHistoryEntry newest =
      historyEntry(episodeTwo, 6, QStringLiteral("local"));
  newest.position = 90.0;
  ViewHistoryEntry streamed = historyEntry(
      QStringLiteral("History Show S01E05.mkv"), 5, QStringLiteral("torrent"));
  streamed.source = QStringLiteral("magnet:?xt=urn:btih:abcdef");
  streamed.hash = QStringLiteral("abcdef");
  streamed.fileId = 7;
  streamed.position = 12.0;
  ViewHistoryEntry first = historyEntry(episodeOne, 4, QStringLiteral("local"));
  ViewHistoryEntry unindexedStream = historyEntry(
      QStringLiteral("History Show S01E06.mkv"), 3, QStringLiteral("torrent"));
  unindexedStream.hash = QStringLiteral("abcdef");
  ViewHistoryEntry missing =
      historyEntry(mediaDir + QStringLiteral("/History Show S01E09.mkv"), 2,
                   QStringLiteral("local"));
  ViewHistoryEntry older =
      historyEntry(mediaDir + QStringLiteral("/History Show S01E10.mkv"), 1,
                   QStringLiteral("local"));
  show.viewHistory = {newest, streamed, first, unindexedStream, missing, older};
  h.loadAndShow({show}, -1);
  h.widget.refreshLocalRoots({mediaDir});
  QCoreApplication::processEvents();

  h.list->setCurrentIndex(
      h.model->index(TestSupport::rowOf(*h.model, show.id), 0));
  QApplication::processEvents();
  auto *details = h.widget.findChild<ItemDetailsWidget *>();
  QVERIFY(details);
  auto *historyButton = details->watchHistoryButton();
  QVERIFY(historyButton);
  QVERIFY(!historyButton->isHidden());

  QTest::mouseClick(historyButton, Qt::LeftButton);
  QApplication::processEvents();
  QMenu *history = details->watchHistoryMenu();
  QVERIFY(history);
  // A greyed row's tooltip is the only thing that says why it is greyed.
  QVERIFY(history->toolTipsVisible());
  const QList<QAction *> rows = history->actions();
  QCOMPARE(rows.size(), kMenuHistoryEntries);
  QCOMPARE(rows.at(0)->text(), QStringLiteral("History Show S01E02.mkv"));
  QCOMPARE(rows.at(1)->text(), QStringLiteral("History Show S01E05.mkv"));
  QCOMPARE(rows.at(2)->text(), QStringLiteral("History Show S01E01.mkv"));
  QCOMPARE(rows.at(3)->text(), QStringLiteral("History Show S01E06.mkv"));
  QCOMPARE(rows.at(4)->text(), QStringLiteral("History Show S01E09.mkv"));
  // The sixth, oldest play lies beyond the menu's five.
  for (const QAction *row : rows) {
    QVERIFY(row->text() != QStringLiteral("History Show S01E10.mkv"));
  }

  QVERIFY(rows.at(0)->isEnabled());
  QVERIFY(rows.at(1)->isEnabled());
  QVERIFY(rows.at(2)->isEnabled());
  // A torrent without its file index cannot reopen the episode, and a file that
  // is gone has no peer here to serve it.
  QVERIFY(!rows.at(3)->isEnabled());
  QVERIFY(!rows.at(4)->isEnabled());
  QVERIFY(rows.at(4)->toolTip().contains(QStringLiteral("another host")));
  // Local plays get the play glyph; the stream gets qBittorrent's.
  QVERIFY(!rows.at(0)->icon().isNull());
  QVERIFY(!rows.at(1)->icon().isNull());

  QSignalSpy localPlays(&h.widget, &WatchlistWidget::playLocalFileRequested);
  rows.at(0)->trigger();
  QCOMPARE(localPlays.size(), 1);
  QCOMPARE(localPlays.at(0).at(0).toString(), episodeTwo);
  QCOMPARE(localPlays.at(0).at(1).toString(), show.id);
  QCOMPARE(localPlays.at(0).at(2).toDouble(), 90.0);
  // Reopening an old play is a play now: the panel and the filters see it.
  QCOMPARE(h.model->lastWatchedPath(show.id), episodeTwo);

  QSignalSpy torrentPlays(&h.widget, &WatchlistWidget::resumeTorrentRequested);
  rows.at(1)->trigger();
  QCOMPARE(torrentPlays.size(), 1);
  QCOMPARE(torrentPlays.at(0).at(1).toString(), show.id);
  QCOMPARE(torrentPlays.at(0).at(3).toString(),
           QStringLiteral("magnet:?xt=urn:btih:abcdef"));
  QCOMPARE(torrentPlays.at(0).at(4).toString(), QStringLiteral("abcdef"));
  QCOMPARE(torrentPlays.at(0).at(5).toLongLong(), qint64(7));
  QCOMPARE(torrentPlays.at(0).at(6).toString(),
           QStringLiteral("History Show S01E05.mkv"));
  QCOMPARE(torrentPlays.at(0).at(7).toDouble(), 12.0);
  history->close();
}

// A play recorded on the machine that owns the file is unreachable here, but
// the title's peer can still serve its copy: the row stays clickable and the
// click resolves the peer. Without a peer, the same row is greyed out.
void WatchlistWidgetTest::detailsHistoryButtonOffersAPeersCopy() {
  WidgetHarness h;
  QVERIFY(h.ready());
  const QString peerPath =
      QStringLiteral("/home/peer/media/Shared Show/Shared Show S01E04.mkv");
  const auto historyEntry = [&peerPath]() {
    ViewHistoryEntry entry;
    entry.path = peerPath;
    entry.at = QDateTime(QDate(2026, 1, 1), QTime(0, 30), QTimeZone::UTC);
    entry.kind = QStringLiteral("local");
    entry.hostname = QStringLiteral("host-a");
    return entry;
  };

  MediaItem onPeer = makeShow("tt_history_peer", "Shared Show", 1, 4);
  onPeer.remoteHosts = {QStringLiteral("peer-box")};
  onPeer.viewHistory = {historyEntry()};
  MediaItem nowhere = makeShow("tt_history_nowhere", "Nowhere Show", 1, 4);
  nowhere.viewHistory = {historyEntry()};
  MediaItem noHistory = makeShow("tt_history_none", "No History", 0, 1);
  h.loadAndShow({onPeer, nowhere, noHistory}, -1);

  auto *details = h.widget.findChild<ItemDetailsWidget *>();
  QVERIFY(details);
  auto *historyButton = details->watchHistoryButton();
  QVERIFY(historyButton);

  const auto select = [&](const QString &imdbId) {
    h.list->setCurrentIndex(
        h.model->index(TestSupport::rowOf(*h.model, imdbId), 0));
    QApplication::processEvents();
  };
  const auto openHistory = [&]() {
    QTest::mouseClick(historyButton, Qt::LeftButton);
    QApplication::processEvents();
    return details->watchHistoryMenu();
  };

  select(onPeer.id);
  QVERIFY(!historyButton->isHidden());
  QMenu *peerHistory = openHistory();
  QVERIFY(peerHistory);
  QCOMPARE(peerHistory->actions().size(), 1);
  const auto peerActions = peerHistory->actions();
  QCOMPARE(peerActions.first()->text(),
           QStringLiteral("Shared Show S01E04.mkv"));
  QVERIFY(peerActions.first()->isEnabled());
  QVERIFY(peerActions.first()->toolTip().contains(
      QStringLiteral("Played on host-a")));
  peerHistory->close();

  select(nowhere.id);
  QVERIFY(!historyButton->isHidden());
  QMenu *nowhereHistory = openHistory();
  QVERIFY(nowhereHistory);
  QCOMPARE(nowhereHistory->actions().size(), 1);
  const auto nowhereActions = nowhereHistory->actions();
  QVERIFY(!nowhereActions.first()->isEnabled());
  nowhereHistory->close();

  select(noHistory.id);
  QVERIFY(historyButton->isHidden());
}

void WatchlistWidgetTest::statusRowOnlyAppearsForImportantMessages() {
  WidgetHarness h;
  QVERIFY(h.ready());
  h.loadAndShow({makeShow("tt_status_row", "Status Row Show", 1, 1)}, -1);

  auto *row = h.control<QWidget>("watchlistStatusRow");
  auto *label = h.control<QLabel>("watchlistStatusText");
  auto *dismiss = h.control<QWidget>("watchlistStatusDismiss");
  auto *issueButton = h.control<QWidget>("watchlistIssueButton");
  auto *controller = h.widget.findChild<CommonUi::StatusController *>();
  QVERIFY(controller);

  // There is no idle "Showing N of N" text any more. The row itself may still
  // carry the issue chip of the offline test server.
  QVERIFY(label->isHidden());
  QCOMPARE(row->isHidden(), issueButton->isHidden());

  controller->showSuccess(QStringLiteral("Saved"));
  QApplication::processEvents();
  QVERIFY(label->isHidden());
  QCOMPARE(row->isHidden(), issueButton->isHidden());

  controller->showWarning(QStringLiteral("Server unreachable"));
  QApplication::processEvents();
  QVERIFY(!row->isHidden());
  QVERIFY(!label->isHidden());
  QCOMPARE(label->text(), QStringLiteral("Server unreachable"));
  QVERIFY(!dismiss->isHidden());

  QTest::mouseClick(dismiss, Qt::LeftButton);
  QApplication::processEvents();
  QVERIFY(label->isHidden());
  QVERIFY(dismiss->isHidden());
  QCOMPARE(row->isHidden(), issueButton->isHidden());
}

void WatchlistWidgetTest::mouseBackForwardNavigatesSelectionHistory() {
  WidgetHarness h;
  auto &widget = h.widget;
  QVERIFY(h.ready());

  MediaItem s1 = makeShow("tt_nav_1", "Show One", 1, 1);
  MediaItem s2 = makeShow("tt_nav_2", "Show Two", 1, 1);
  MediaItem s3 = makeShow("tt_nav_3", "Show Three", 1, 1);
  h.loadAndShow({s1, s2, s3}, 0);

  QCOMPARE(currentId(*h.list), QStringLiteral("tt_nav_1"));

  h.selectId("tt_nav_2");
  QCOMPARE(currentId(*h.list), QStringLiteral("tt_nav_2"));

  h.selectId("tt_nav_3");
  QCOMPARE(currentId(*h.list), QStringLiteral("tt_nav_3"));

  auto *nav = widget.navigationHistory();
  QVERIFY(nav);
  QCOMPARE(nav->history(), QStringList({"tt_nav_1", "tt_nav_2", "tt_nav_3"}));
  QVERIFY(widget.canNavigateBack());
  QVERIFY(!widget.canNavigateForward());

  QMouseEvent backPress(QEvent::MouseButtonPress, QPointF(10, 10),
                        QPointF(10, 10), Qt::BackButton, Qt::BackButton,
                        Qt::NoModifier);
  QApplication::sendEvent(h.list->viewport(), &backPress);
  QApplication::processEvents();

  QCOMPARE(currentId(*h.list), QStringLiteral("tt_nav_2"));
  QVERIFY(widget.canNavigateBack());
  QVERIFY(widget.canNavigateForward());

  QVERIFY(widget.navigateBack());
  QCOMPARE(currentId(*h.list), QStringLiteral("tt_nav_1"));
  QVERIFY(!widget.canNavigateBack());
  QVERIFY(widget.canNavigateForward());

  QMouseEvent fwdPress(QEvent::MouseButtonPress, QPointF(10, 10),
                       QPointF(10, 10), Qt::ForwardButton, Qt::ForwardButton,
                       Qt::NoModifier);
  QApplication::sendEvent(widget.findChild<QWidget *>("watchlistTitle"),
                          &fwdPress);
  QApplication::processEvents();

  QCOMPARE(currentId(*h.list), QStringLiteral("tt_nav_2"));
  QVERIFY(widget.canNavigateBack());
  QVERIFY(widget.canNavigateForward());

  QVERIFY(widget.navigateForward());
  QCOMPARE(currentId(*h.list), QStringLiteral("tt_nav_3"));
  QVERIFY(!widget.canNavigateForward());
}

void WatchlistWidgetTest::keyboardNavigationKeepsSelectedRowVisible() {
  WidgetHarness h;
  QVERIFY(h.ready());
  auto *list = h.list;

  QList<MediaItem> shows;
  for (int i = 0; i < 120; ++i) {
    MediaItem show = makeShow(QStringLiteral("tt_kb_%1").arg(i),
                              QStringLiteral("Keyboard Row %1").arg(i), 1, 1);
    show.addedAt =
        QDateTime::fromMSecsSinceEpoch(120000 - i * 1000, QTimeZone::UTC);
    shows.append(show);
  }
  h.loadAndShow(shows, 0);
  QCOMPARE(list->currentIndex().row(), 0);
  list->setFocus();
  QApplication::processEvents();

  QVERIFY2(list->verticalScrollBar()->maximum() > 0,
           "the list must be long enough to scroll");
  // The splitter can make the list narrower than a card, so only the vertical
  // extent is what keyboard navigation has to keep on screen.
  const auto rowIsVisible = [list](const QModelIndex &index) {
    const QRect row = list->visualRect(index);
    const QRect viewport = list->viewport()->rect();
    return row.isValid() && row.top() >= viewport.top() &&
           row.bottom() <= viewport.bottom();
  };

  // Arrow keys move the current row; the row must follow it into view exactly
  // like the back/forward navigation does, instead of leaving it off-screen.
  for (int step = 1; step <= 40; ++step) {
    QTest::keyClick(list->viewport(), Qt::Key_Down);
    QApplication::processEvents();
    QCOMPARE(list->currentIndex().row(), step);
    const QRect row = list->visualRect(list->currentIndex());
    const QRect viewport = list->viewport()->rect();
    QVERIFY2(rowIsVisible(list->currentIndex()),
             qPrintable(QStringLiteral(
                            "row %1 at (%2,%3) is not fully visible in %4x%5 "
                            "(scroll %6)")
                            .arg(step)
                            .arg(row.x())
                            .arg(row.y())
                            .arg(viewport.width())
                            .arg(viewport.height())
                            .arg(list->verticalScrollBar()->value())));
  }

  // Navigating back up keeps the row visible too.
  for (int step = 39; step >= 0; --step) {
    QTest::keyClick(list->viewport(), Qt::Key_Up);
    QApplication::processEvents();
    QCOMPARE(list->currentIndex().row(), step);
    QVERIFY2(rowIsVisible(list->currentIndex()),
             qPrintable(QStringLiteral("row %1 is not visible").arg(step)));
  }
}

// The watchlist search opts into the shared bar's field filters and help, but
// not into history suggestions (that is an everything-search feature).
void WatchlistWidgetTest::searchBarExposesWatchlistGrammarWithoutHistory() {
  WidgetHarness h;
  QVERIFY(h.ready());

  auto *search = qobject_cast<CommonUi::SearchBar *>(
      h.control<QLineEdit>("watchlistSearch"));
  QVERIFY(search);
  QCOMPARE(search->grammarPrefixes(),
           (QStringList{QStringLiteral("title:"), QStringLiteral("notes:"),
                        QStringLiteral("all:"), QStringLiteral("related:")}));
  QVERIFY(search->helpVisible());
  QVERIFY(!search->historyCompletionEnabled());

  search->setText(QStringLiteral("title:suba notes:later"));
  QCOMPARE(search->highlightStringSpans().size(), 2);
}

void WatchlistWidgetTest::
    searchTermsReachTheListDelegatesAndOnlyLatestDimsUpToDate() {
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem alpha = makeShow("tt_hl_alpha", "Example Series N", 1, 1);
  alpha.lastWatchedAt = QDateTime::fromMSecsSinceEpoch(2000, QTimeZone::UTC);
  alpha.notes = QStringLiteral("later rewatch");
  MediaItem beta = makeShow("tt_hl_beta", "Demo Series O", 1, 3);
  h.loadAndShow({alpha, beta}, -1);

  auto *mainDelegate =
      qobject_cast<WatchlistDelegate *>(h.list->itemDelegate());
  auto *latest = h.control<QListView>("watchlistLatestWatched");
  auto *latestDelegate =
      qobject_cast<WatchlistDelegate *>(latest->itemDelegate());
  QVERIFY(mainDelegate);
  QVERIFY(latestDelegate);

  // Only the history panel de-emphasises its up-to-date cards, and only the
  // item the rule engine calls "Up to date" carries the role.
  QVERIFY(!mainDelegate->dimUpToDate());
  QVERIFY(latestDelegate->dimUpToDate());
  QVERIFY(mainDelegate->titleHighlightTerms().isEmpty());
  QVERIFY(mainDelegate->notesHighlightTerms().isEmpty());
  QCOMPARE(latest->model()->rowCount(), 1);
  const QModelIndex upToDate = latest->model()->index(0, 0);
  QCOMPARE(upToDate.data(WatchlistModel::ImdbIdRole).toString(), alpha.id);
  QVERIFY(upToDate.data(WatchlistModel::UpToDateRole).toBool());
  QCOMPARE(h.model->index(rowOf(*h.model, beta.id), 0)
               .data(WatchlistModel::UpToDateRole)
               .toBool(),
           false);

  // The dim flag actually changes the painted card, not just role data.
  const auto paintCard = [&](WatchlistDelegate *delegate) {
    QImage image(300, 52, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    QStyleOptionViewItem option;
    option.initFrom(latest->viewport());
    option.font = latest->font();
    option.widget = latest->viewport();
    option.rect = QRect(0, 0, 300, 52);
    delegate->paint(&painter, option, upToDate);
    return image;
  };
  WatchlistDelegate plainDelegate(nullptr);
  plainDelegate.setShowNotes(false);
  plainDelegate.setShowOpenButton(false);
  plainDelegate.setShowPosterAction(false);
  QVERIFY(paintCard(latestDelegate) != paintCard(&plainDelegate));

  auto *search = h.control<QLineEdit>("watchlistSearch");
  search->setText(QStringLiteral("title:example"));
  QTRY_COMPARE(h.model->rowCount(), 1);
  const QStringList titles{QStringLiteral("example")};
  QCOMPARE(mainDelegate->titleHighlightTerms(), titles);
  QVERIFY(mainDelegate->notesHighlightTerms().isEmpty());
  QCOMPARE(latestDelegate->titleHighlightTerms(), titles);

  // Field terms stay on their own line: notes: never paints the title and
  // title: never paints the notes. related: reads watch-order rows and is
  // dropped because the card paints none of them.
  search->setText(
      QStringLiteral("title:example notes:later related:series related:b"));
  QTRY_VERIFY(mainDelegate->titleHighlightTerms() ==
              QStringList{QStringLiteral("example")});
  QCOMPARE(mainDelegate->notesHighlightTerms(),
           QStringList{QStringLiteral("later")});
  QCOMPARE(latestDelegate->titleHighlightTerms(),
           QStringList{QStringLiteral("example")});
  QCOMPARE(latestDelegate->notesHighlightTerms(),
           QStringList{QStringLiteral("later")});

  // all: reaches both painted fields, while the plain word stays on the title.
  search->setText(QStringLiteral("all:example series"));
  const QStringList allTitleTerms{QStringLiteral("example"),
                                  QStringLiteral("series")};
  const QStringList allNotesTerms{QStringLiteral("example")};
  QTRY_VERIFY(mainDelegate->titleHighlightTerms() == allTitleTerms);
  QCOMPARE(mainDelegate->notesHighlightTerms(), allNotesTerms);
  QCOMPARE(latestDelegate->titleHighlightTerms(), allTitleTerms);
  QCOMPARE(latestDelegate->notesHighlightTerms(), allNotesTerms);

  search->clear();
  QTRY_VERIFY(mainDelegate->titleHighlightTerms().isEmpty());
  QVERIFY(mainDelegate->notesHighlightTerms().isEmpty());
  QVERIFY(latestDelegate->titleHighlightTerms().isEmpty());
  QVERIFY(latestDelegate->notesHighlightTerms().isEmpty());
}

void WatchlistWidgetTest::latestWatchedPanelDetailsActionsActOnOpenedCard() {
  WidgetHarness h;
  QVERIFY(h.ready());
  h.widget.resize(1400, 800);

  MediaItem card = makeShow("tt_lw_actions", "Latest Actions", 0, 2);
  card.tags = {QStringLiteral("ANIME")};
  card.lastWatchedAt = QDateTime::fromMSecsSinceEpoch(3000, QTimeZone::UTC);
  MediaItem other = makeShow("tt_lw_other", "Other Show", 0, 1);
  h.loadAndShow({card, other});
  h.selectId(other.id);

  auto *latest = h.control<QListView>("watchlistLatestWatched");
  QCOMPARE(latest->model()->rowCount(), 1);
  const QRect cardRect = latest->visualRect(latest->model()->index(0, 0));
  QVERIFY(cardRect.isValid());
  QTest::mouseClick(latest->viewport(), Qt::LeftButton, Qt::NoModifier,
                    cardRect.center());
  QApplication::processEvents();

  QVERIFY(!h.list->currentIndex().isValid());
  QCOMPARE(h.widget.currentlyOpenedImdbId(), card.id);

  h.clickButton("watchlistBacklog");
  QVERIFY(h.model->showById(card.id)->isBacklog);
  QVERIFY(!h.list->currentIndex().isValid());

  h.control<QCheckBox>("watchlistTrackNextSeason")->click();
  QApplication::processEvents();
  QVERIFY(h.model->showById(card.id)->trackNextSeason);
  QVERIFY(!h.list->currentIndex().isValid());

  auto *deleteBtn = h.control<QPushButton>("watchlistDelete");
  h.clickButton("watchlistDelete");
  QCOMPARE(deleteBtn->text(), QStringLiteral("Confirm deletion"));

  h.clickButton("watchlistIgnore");
  QVERIFY(h.model->showById(card.id)->isIgnored);
  QVERIFY(!h.list->currentIndex().isValid());

  h.clickButton("watchlistFullyIgnore");
  QTRY_VERIFY(!h.model->showById(card.id));
  QCOMPARE(h.widget.currentlyOpenedImdbId(), other.id);
}

void WatchlistWidgetTest::titleEditCommitsWhenSelectionChangesToAnotherItem() {
  WidgetHarness h;
  QVERIFY(h.ready());
  QVERIFY(seedPosterCache("tt_te_alpha"));
  QVERIFY(seedPosterCache("tt_te_beta"));

  MediaItem alpha = makeShow("tt_te_alpha", "Alpha", 1, 1);
  MediaItem beta = makeShow("tt_te_beta", "Beta", 1, 1);
  alpha.addedAt = QDateTime::fromMSecsSinceEpoch(2000, QTimeZone::UTC);
  beta.addedAt = QDateTime::fromMSecsSinceEpoch(1000, QTimeZone::UTC);
  h.loadAndShowAndSelect({alpha, beta}, alpha.id);

  auto *details = h.widget.findChild<ItemDetailsWidget *>();
  auto *titleLabel = h.control<QLabel>("watchlistTitle");
  auto *titleEdit = h.control<QLineEdit>("watchlistTitleEdit");
  QVERIFY(details);

  QTest::mouseClick(titleLabel, Qt::LeftButton);
  QVERIFY(titleEdit->isVisible());
  titleEdit->setText(QStringLiteral("Alpha Renamed"));

  details->setItemById(beta.id);
  QApplication::processEvents();

  QVERIFY(!titleEdit->isVisible());
  QCOMPARE(titleLabel->text(), QStringLiteral("Beta"));
  const MediaItem *savedAlpha = h.model->showById(alpha.id);
  QVERIFY(savedAlpha);
  QCOMPARE(savedAlpha->title, QStringLiteral("Alpha Renamed"));
}

void WatchlistWidgetTest::addingGameOnVideoTabSwitchesToGamesCategory() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  QList<MediaItem> items{makeShow("tt_video_item", "Video Show", 1, 1)};
  server.responseHandler =
      [&items](const MockHttpServer::Request &request) -> QByteArray {
    if (request.method == QStringLiteral("GET") &&
        request.path.startsWith(QStringLiteral("/api/games/search"))) {
      return jsonResponse(QByteArrayLiteral(
          R"json([{"id":"igdb:9901","title":"Example Game A","creator":"Example Studio"}])json"));
    }
    if (request.method == QStringLiteral("POST") &&
        request.path == QStringLiteral("/api/items")) {
      const QJsonObject body = QJsonDocument::fromJson(request.body).object();
      items.append(MediaItem::fromJsonObject(body));
      return httpResponse(201, "Created", "{}");
    }
    if (request.method == QStringLiteral("GET") &&
        request.path.startsWith(QStringLiteral("/api/items"))) {
      QJsonArray arr;
      for (const MediaItem &item : items) {
        arr.append(item.toJsonObject());
      }
      return jsonResponse(QJsonDocument(arr).toJson(QJsonDocument::Compact));
    }
    return httpResponse(200, "OK", "{}");
  };

  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());
  h.loadAndShow(items, 0);
  QCOMPARE(h.widget.categoryFilter(), 1);

  QTimer::singleShot(0, [&]() {
    AddShowDialog *dialog = nullptr;
    for (QWidget *topLevel : QApplication::topLevelWidgets()) {
      if (auto *candidate = qobject_cast<AddShowDialog *>(topLevel)) {
        dialog = candidate;
        break;
      }
    }
    if (!dialog) {
      return;
    }
    auto *tabs =
        dialog->findChild<QTabWidget *>(QStringLiteral("addMediaTabs"));
    auto *gameSearch =
        dialog->findChild<QLineEdit *>(QStringLiteral("addMediaSearchGame"));
    auto *results = dialog->findChild<QListWidget *>();
    if (!tabs || !gameSearch || !results) {
      dialog->reject();
      return;
    }
    tabs->setCurrentIndex(4);
    gameSearch->setText(QStringLiteral("Example Game A"));
    QTest::keyClick(gameSearch, Qt::Key_Return);
    QTRY_COMPARE_WITH_TIMEOUT(results->count(), 1, 3000);
    for (QPushButton *button : dialog->findChildren<QPushButton *>()) {
      if (button->text() == QStringLiteral("Add to Watchlist")) {
        button->click();
        break;
      }
    }
    dialog->accept();
  });

  QTest::keyClick(&h.widget, Qt::Key_N, Qt::ControlModifier);
  QTRY_COMPARE_WITH_TIMEOUT(h.widget.categoryFilter(), 3, 5000);
  QTRY_COMPARE_WITH_TIMEOUT(currentId(*h.list), QStringLiteral("igdb:9901"),
                            5000);
}

QTEST_MAIN(WatchlistWidgetTest)
#include "watchlist_widget_test.moc"
