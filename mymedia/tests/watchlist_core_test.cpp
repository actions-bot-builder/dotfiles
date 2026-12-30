#include "catalogue/addshowdialog.h"
#include "catalogue/cataloguecontroller.h"
#include "core/config.h"
#include "catalogue/imdbapi.h"
#include "core/models.h"
#include "media/playback/foldermanager.h"
#include "media/tree/mediatreemodel.h"
#include "media/tree/mediatreepopup.h"
#include "media/tree/mediatreewidget.h"
#include "media/playback/playbackresolver.h"
#include "mock_http_server.h"
#include "support/test_support.h"
#include "support/widget_harness.h"
#include "test_environment.h"
#include "watchlist/view/itemdetailswidget.h"
#include "watchlist/model/watchhistory.h"
#include "api/watchlistapicall.h"
#include "api/watchlistclient.h"
#include "api/watchlistclientinternal.h"
#include "watchlist/controller/watchlistdaemonstatus.h"
#include "watchlist/view/watchlistdelegate.h"
#include "api/watchlistgateway.h"
#include "watchlist/model/watchlistmodel.h"
#include "api/watchlistmodels.h"
#include "api/watchlistpoller.h"
#include "api/watchlistrevisionstream.h"
#include "rules/watchlistrule.h"
#include "watchlist/view/watchlistwidget.h"
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QLayout>
#include <QMenu>
#include <QNetworkReply>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QToolTip>
#include <QtTest>
#include <common-qt/footer_panel.h>
#include <common-qt/inset_panel.h>
#include <common-qt/proxy_style.h>
#include <common-qt/issue_log.h>
#include <common-qt/issues_dialog.h>
#include <common-qt/style_contract.h>
#include <common-qt/theme.h>
#include <common-qt/thumbnail_manager.h>
#include <common-qt/widgets.h>

#include <algorithm>

namespace {

QAction *actionNamed(QMenu *menu, const QString &text) {
  for (QAction *action : menu->actions()) {
    if (action->text() == text) {
      return action;
    }
  }
  return nullptr;
}

MediaItem withPlayback(MediaItem item, const QString &watchedAt,
                       const QString &path,
                       std::optional<double> position = std::nullopt) {
  item.lastWatchedAt = QDateTime::fromString(watchedAt, Qt::ISODate);
  item.lastWatchedPath = path;
  item.lastWatchedPosition = position;
  return item;
}

/// A file ffmpeg decodes, under the episode's own name. A text file fails frame
/// extraction asynchronously, which turns a click on the frame into a reveal
/// instead of a play, so the outcome would depend on the timing.
bool writeDecodableEpisode(const QString &path) {
  static const QByteArray kOnePixelPng = QByteArray::fromBase64(
      "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+"
      "M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==");
  return writeTestFile(path, kOnePixelPng);
}

QString seedShowWithPlayedEpisode(
    WidgetHarness &h, const QString &imdbId,
    const QString &title = QStringLiteral("Example Series D")) {
  const QString mediaDir = h.tempDir.filePath("Media");
  const QString showDir = mediaDir + "/" + title;
  const QString played = showDir + "/" + title + " S01E02.mkv";
  if (!writeTestFile(played, "episode")) {
    return QString();
  }
  MediaItem show = withPlayback(makeShow(imdbId, title, 1, 2),
                                "2020-10-24T10:00:00Z", played);
  show.localPath = showDir;
  TestSupport::emitShowsLoaded(*h.client, {show});
  QCoreApplication::processEvents();
  h.widget.refreshLocalRoots({mediaDir});
  QCoreApplication::processEvents();
  if (h.list->model()->rowCount() != 1) {
    return QString();
  }
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  h.widget.show();
  QApplication::processEvents();
  return played;
}

} // namespace

/// Core tests for mymedia's watchlist models, playback state and serialization.
class WatchlistCoreTest : public QObject, public TestEnvironment {
  Q_OBJECT

private slots:
  void initTestCase() { init(); }
  void gatewayEmitsStructuredHttpErrors();
  void gatewayWriteGateDropsDeferredWritesWhenBlocked();
  void gatewayWriteGateFlushesDeferredWritesWhenAllowed();
  void gatewaySendsContractRevisionHeader();
  void contractRevisionExcludesRefusals();
  void watchlistRevisionStreamParsesRevisionAndReconnects();
  void watchlistRevisionStreamChangesEndpointWhileRunning();
  void watchlistRevisionStreamStopsWhileConnecting();
  void configSavePreservesExternalPluginKeys();
  void issueIndicatorShowsWarningsAndErrors();
  void sortsShowsByRulePriority();
  void sortsLocallyAvailableShowsFirstWithinTier();
  void filtersCaseInsensitively_data();
  void filtersCaseInsensitively();
  void searchesSingleFieldWithPrefixes();
  void relatedFilterMatchesWatchOrderTitles();
  void showsAllPriorityTiersWithoutPendingFilter();
  void categoryFilterPillsSplitMediums_data();
  void categoryFilterPillsSplitMediums();
  void showSerializationDeserializationFidelity();
  void torrentPlaybackNamesEpisodeWithoutOverridingLocalPath();
  void apiTorrentPlaybackFieldsMapIntoMediaItem();
  void identitylessTorrentRecordDoesNotShadowLocalPlayback();
  void trackNextSeasonRoleAndRefreshDiff();
  void initialWatchDateUsesLastAirDateOrSentinel();
  void ignoredShowsAlwaysGoToBottom();
  void sortsByAddedDateOption();
  void sortsByModifiedDateOption();
  void sortShortcutOpensComboAndLocalShortcutFilters();
  void sortComboUsesCompactControlHeight();
  void filterLocallyAvailableOption();
  void filterLocallyAvailableExcludesPlayedFileOutsideRoots();
  void filterAvailableAnywhereOption();
  void lanRemoteAvailabilityReflectsPeerState();
  void lanAvailabilityLocalPrecedence();
  void lanRemoteOpenWithoutServingPeerShowsHint();
  void lanRemoteOpenMatchesTheHostThatServesIt();
  void lanServeDefaultsOffAndBuildsWebdavUrl();
  void lanRemoteTitlePreviewsAndPlaysThePeerFile();
  void lanRemoteTitleAdvancesToTheNextEpisodeAtCredits();
  void lanRemoteTitlePlaysThePeersEpisodeWhenTheRecordedOneIsGone();
  void lanRemotePlaybackProbeDoesNotBlockGuiThread();
  void lanRemoteHistoryEntryPlaysAtPeerCopy();
  void lanShowMediaTreeBrowsesThePeersFolder();
  void lanPeersIndicatorReflectsDiscoveredPeers();
  void lanServeToggleAsksPeersAndRevertsOnFailure();
  void daemonHealthPollRunsOffTheGuiThread();
  void filterAndSortByRecentlyWatchedOption();
  void dragAndDropReordersWithinCategory();
  void reorderShowToFirstKeepsCategoryBoundaries();
  void customOrderPersistenceAndCategoryPrecedence();
  void caseInsensitiveSessionDeletionAndNotesUpdate();
  void modelSetShowsDeduplicatesIdenticalImdbIds();
  void unindexedTvSeriesWithZeroSeasonsIsNotMovie();
  void unseasonedSeriesDoesNotRenderAsMovie();
  void seasonGapWithoutMarkerIsAvailableNotStarted();
  void openedItemMatchesRightPanelAcrossFocusChangesAndNavigation();
  void seasonEpisodeCodeExtraction_data();
  void seasonEpisodeCodeExtraction();
  void lastWatchedPathComesFromDaemon();
  void serverRefreshReplacesPlaybackPath();
  void notePlayedReordersRecentlyWatchedImmediately();
  void watchHistoryMenuTakesTheNewestFive();
  void watchHistoryTargetResolution_data();
  void watchHistoryTargetResolution();
  void storedPositionOnlyDescribesItsOwnPath();
  void playbackHistoryFeedsWatchRules();
  void openButtonFocusesMediaTreeTarget_data();
  void openButtonFocusesMediaTreeTarget();
  void historyFrameIsLinkOnlyInsideMarkedFolder();
  void historyResolutionRunsOffTheGuiThread();
  void historyFrameIgnoresAnotherShowsSameEpisode();
  void detailsPanelShowsViewHistoryAndFrameActions();
  void nextEpisodeButtonPlaysSiblingAndHidesWhenUnavailable();
  void detailsPanelPlaysRelocatedHistoryPath();
  void enterPlaysResolvedEpisode_data();
  void enterPlaysResolvedEpisode();
  void historyFrameLinkOpensTreeAtStartup();
  void historyFrameFallbackSurvivesModelRowRebuild();
  void historyFrameClickPlaysAFileWhoseFrameFailed();
  void historyFramePreviewRetriesWhenTheResumePositionIsEmpty();
  void framePreviewShowsTimestampBadge_data();
  void framePreviewShowsTimestampBadge();
  void deleteKeyInTreeKeepsWatchlistItem();
  void mediaTreePopupUsesShowTitlesForReleaseFolders();
  void escapeClosesMediaTreePopup();
  void playingFromMediaTreeClosesPopup();
};

void WatchlistCoreTest::gatewayEmitsStructuredHttpErrors() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  const QByteArray body =
      R"({"code":"SCHEMA_VALIDATION_FAILED","message":"invalid title"})";
  server.responseHandler = [body](const MockHttpServer::Request &) {
    return httpResponse(400, "Bad Request", body,
                        "Content-Type: application/json\r\n");
  };

  WatchlistGateway gateway(QUrl(server.apiUrl()));
  QSignalSpy errors(&gateway, &WatchlistGateway::requestFailed);
  QVERIFY(errors.isValid());
  bool failed = false;
  WatchlistApiCall::call(
      &gateway, gateway, WatchlistApi::listItems(std::nullopt, std::nullopt),
      [](const ApiCallResult &) {}, [&failed](const ApiCallResult &) { failed = true; });

  QTRY_VERIFY_WITH_TIMEOUT(failed, 3000);
  QCOMPARE(errors.size(), 1);
  const ApiErrorInfo error =
      qvariant_cast<ApiErrorInfo>(errors.takeFirst().at(0));
  QCOMPARE(error.httpStatus, 400);
  QCOMPARE(error.endpoint, QString("listItems"));
  QCOMPARE(error.errorCode, QString("SCHEMA_VALIDATION_FAILED"));
  QCOMPARE(error.message, QString("invalid title"));
  QCOMPARE(error.rawResponse, body);

  QByteArray largeBody(64 * 1024, 'x');
  server.responseHandler = [largeBody](const MockHttpServer::Request &) {
    return httpResponse(400, "Bad Request", largeBody,
                        "Content-Type: text/plain\r\n");
  };
  bool largeFailed = false;
  WatchlistApiCall::call(
      &gateway, gateway, WatchlistApi::listItems(std::nullopt, std::nullopt),
      [](const ApiCallResult &) {}, [&largeFailed](const ApiCallResult &) { largeFailed = true; });
  QTRY_VERIFY_WITH_TIMEOUT(largeFailed, 3000);
  QVERIFY(errors.size() >= 1);
  const ApiErrorInfo largeError =
      qvariant_cast<ApiErrorInfo>(errors.takeLast().at(0));
  QCOMPARE(largeError.rawResponse.size(), 16 * 1024);
}

void WatchlistCoreTest::gatewayWriteGateDropsDeferredWritesWhenBlocked() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return httpResponse(200, "OK", "{}", "Content-Type: application/json\r\n");
  };

  WatchlistGateway gateway(QUrl(server.apiUrl()));
  gateway.setWriteGate(WatchlistGateway::WriteGate::Deferred);
  QObject context;
  int completed = 0;
  bool succeeded = false;
  bool localWriteBlocked = false;
  WatchlistApiCall::call(
      &context, gateway, WatchlistApi::addIgnored(QStringLiteral("tt9100001")),
      [&succeeded](const ApiCallResult &) { succeeded = true; },
      [&completed, &localWriteBlocked](const ApiCallResult &result) {
        ++completed;
        localWriteBlocked = result.localWriteBlocked;
      });
  QTest::qWait(150);
  QCOMPARE(server.receivedRequests.size(), 0);
  QCOMPARE(completed, 0);
  QCOMPARE(gateway.pendingCalls(), 0);

  gateway.setWriteGate(WatchlistGateway::WriteGate::Blocked, QStringLiteral("outdated"));
  QCOMPARE(completed, 1);
  QVERIFY(localWriteBlocked);
  QVERIFY(!succeeded);
  QCOMPARE(gateway.pendingCalls(), 0);
  QCOMPARE(gateway.pendingWrites(), 0);
  gateway.setWriteGate(WatchlistGateway::WriteGate::Allowed);
  QTest::qWait(150);
  QCOMPARE(server.receivedRequests.size(), 0);
}

void WatchlistCoreTest::gatewayWriteGateFlushesDeferredWritesWhenAllowed() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return httpResponse(200, "OK", "{}", "Content-Type: application/json\r\n");
  };

  WatchlistGateway gateway(QUrl(server.apiUrl()));
  gateway.setWriteGate(WatchlistGateway::WriteGate::Deferred);
  QObject context;
  bool finished = false;
  bool succeeded = false;
  WatchlistApiCall::call(
      &context, gateway, WatchlistApi::addIgnored(QStringLiteral("tt9100002")),
      [&finished, &succeeded](const ApiCallResult &) {
        finished = true;
        succeeded = true;
      },
      [&finished](const ApiCallResult &) { finished = true; });
  QTest::qWait(100);
  QCOMPARE(server.receivedRequests.size(), 0);
  QCOMPARE(gateway.pendingCalls(), 0);

  gateway.setWriteGate(WatchlistGateway::WriteGate::Allowed);
  QTRY_VERIFY_WITH_TIMEOUT(finished, 3000);
  QVERIFY(succeeded);
  QCOMPARE(server.receivedRequests.size(), 1);
  QCOMPARE(server.receivedRequests.first().method, QStringLiteral("POST"));
  QCOMPARE(gateway.pendingCalls(), 0);
  QCOMPARE(gateway.pendingWrites(), 0);
}

void WatchlistCoreTest::gatewaySendsContractRevisionHeader() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return httpResponse(200, "OK", "{}", "Content-Type: application/json\r\n");
  };

  WatchlistGateway gateway(QUrl(server.apiUrl()));
  gateway.setContractRevision(QStringLiteral("sha256:client-build"));
  QObject context;
  bool finished = false;
  WatchlistApiCall::call(
      &context, gateway, WatchlistApi::addIgnored(QStringLiteral("tt9100003")),
      [&finished](const ApiCallResult &) { finished = true; },
      [&finished](const ApiCallResult &) { finished = true; });
  QTRY_VERIFY_WITH_TIMEOUT(finished, 3000);
  QCOMPARE(server.receivedRequests.size(), 1);
  QCOMPARE(server.receivedRequests.first().headers.value("x-contract-revision"),
           QByteArray("sha256:client-build"));

  gateway.setContractRevision(QStringLiteral("unknown"));
  finished = false;
  WatchlistApiCall::call(
      &context, gateway, WatchlistApi::addIgnored(QStringLiteral("tt9100004")),
      [&finished](const ApiCallResult &) { finished = true; },
      [&finished](const ApiCallResult &) { finished = true; });
  QTRY_VERIFY_WITH_TIMEOUT(finished, 3000);
  QCOMPARE(server.receivedRequests.size(), 2);
  QVERIFY(!server.receivedRequests.at(1).headers.contains("x-contract-revision"));
}

void WatchlistCoreTest::contractRevisionExcludesRefusals() {
  QVERIFY(!WatchlistClientInternal::isRefusalStatus(426));
  QVERIFY(!WatchlistClientInternal::isRefusalStatus(408));
  QVERIFY(!WatchlistClientInternal::isRefusalStatus(429));
  QVERIFY(WatchlistClientInternal::isRefusalStatus(400));
  QVERIFY(WatchlistClientInternal::isRefusalStatus(422));
}

void WatchlistCoreTest::watchlistRevisionStreamParsesRevisionAndReconnects() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  int eventNumber = 0;
  server.responseHandler = [&eventNumber](const MockHttpServer::Request &) {
    const QByteArray body = "event: state\ndata: {\"revision\":\"rev-" +
                            QByteArray::number(++eventNumber) + "\"}\n\n";
    return sseResponse(body);
  };

  WatchlistRevisionStream listener(QUrl(server.apiUrl() + "/events"));
  QSignalSpy revisions(&listener, &WatchlistRevisionStream::revisionChanged);
  QVERIFY(revisions.isValid());
  listener.start();
  QTRY_COMPARE_WITH_TIMEOUT(revisions.size(), 2, 5000);
  QCOMPARE(revisions.at(0).at(0).toString(), QString("rev-1"));
  QCOMPARE(revisions.at(1).at(0).toString(), QString("rev-2"));
  listener.stop();
}

void WatchlistCoreTest::watchlistRevisionStreamStopsWhileConnecting() {
  QTcpServer silentServer;
  QVERIFY(silentServer.listen(QHostAddress::LocalHost, 0));
  WatchlistRevisionStream listener(
      QUrl(QString("http://127.0.0.1:%1/api/events")
               .arg(silentServer.serverPort())));
  QSignalSpy statusSpy(&listener,
                       &WatchlistRevisionStream::connectionStatusChanged);
  QVERIFY(statusSpy.isValid());

  listener.start();
  listener.stop();
  QApplication::processEvents();

  QVERIFY(!statusSpy.isEmpty());
  QCOMPARE(statusSpy.last().at(0).toBool(), false);
}

void WatchlistCoreTest::watchlistRevisionStreamChangesEndpointWhileRunning() {
  MockHttpServer first;
  MockHttpServer second;
  QVERIFY(first.listen(QHostAddress::LocalHost, 0));
  QVERIFY(second.listen(QHostAddress::LocalHost, 0));
  first.responseHandler = [](const MockHttpServer::Request &) {
    return sseResponse("event: state\ndata: {\"revision\":\"first\"}\n\n");
  };
  second.responseHandler = [](const MockHttpServer::Request &) {
    return sseResponse("event: state\ndata: {\"revision\":\"second\"}\n\n");
  };

  WatchlistRevisionStream listener(QUrl(first.apiUrl() + "/events"));
  QSignalSpy revisions(&listener, &WatchlistRevisionStream::revisionChanged);
  QVERIFY(revisions.isValid());
  listener.start();
  QTRY_COMPARE_WITH_TIMEOUT(revisions.size(), 1, 3000);

  listener.setStreamUrl(QUrl(second.apiUrl() + "/events"));
  QTRY_COMPARE_WITH_TIMEOUT(revisions.size(), 2, 3000);
  QCOMPARE(revisions.at(1).at(0).toString(), QStringLiteral("second"));
  listener.stop();
}

void WatchlistCoreTest::configSavePreservesExternalPluginKeys() {
  const QString path = Config::configFilePath();
  QVERIFY(QDir().mkpath(QFileInfo(path).absolutePath()));

  QFile seed(path);
  QVERIFY(seed.open(QIODevice::WriteOnly | QIODevice::Truncate));
  seed.write(R"json({
    "storage_version": 7,
    "external_flag": true,
    "bookmarks_path": "/tmp/seed-bookmarks"
  })json");
  seed.close();

  Config cfg = Config::load();
  QCOMPARE(cfg.bookmarksPath, QStringLiteral("/tmp/seed-bookmarks"));
  cfg.browserCommand = QStringLiteral("my-browser");
  cfg.save();

  QFile saved(path);
  QVERIFY(saved.open(QIODevice::ReadOnly));
  const QJsonObject root = QJsonDocument::fromJson(saved.readAll()).object();
  saved.close();
  QCOMPARE(root.value("storage_version").toInt(), 7);
  QCOMPARE(root.value("external_flag").toBool(), true);
  QCOMPARE(root.value("bookmarks_path").toString(),
           QStringLiteral("/tmp/seed-bookmarks"));
  QCOMPARE(root.value("browser_command").toString(),
           QStringLiteral("my-browser"));
  QFile::remove(path);
}

void WatchlistCoreTest::issueIndicatorShowsWarningsAndErrors() {
  WidgetHarness h;
  auto &widget = h.widget;
  QVERIFY(h.ready());
  auto *button = h.control<QToolButton>("watchlistIssueButton");
  auto *client = h.client;
  // Health and job status have one source: the poller's off-thread health poll.
  auto *poller = widget.findChild<WatchlistPoller *>();
  QVERIFY(poller);
  QVERIFY(widget.issueLog());
  QVERIFY(button->isHidden());

  const ApiErrorInfo warning =
      apiError(409, "PATCH", "/api/items/tt1234567", "conflict");
  emit client->requestFailed(warning);
  QVERIFY(!button->isHidden());
  QCOMPARE(widget.issueLog()->warningCount(), 1);
  QVERIFY(widget.issueLog()->issues().first().summary.contains("HTTP 409"));
  QVERIFY(!button->icon().isNull());
  QVERIFY(button->toolTip().contains("warning"));

  const ApiErrorInfo error = apiError(502, "GET", "/api/items", "bad gateway");
  emit client->requestFailed(error);
  QCOMPARE(widget.issueLog()->errorCount(), 1);
  QVERIFY(button->toolTip().contains("error"));
  QVERIFY(button->toolTip().contains("warning"));

  emit client->requestFailed(error);
  QCOMPARE(widget.issueLog()->totalCount(), 2);
  QCOMPARE(widget.issueLog()->issues().last().count, 2);

  bool dialogOpened = false;
  QTimer::singleShot(0, this, [&dialogOpened]() {
    auto *dialog = qobject_cast<CommonUi::IssuesDialog *>(
        QApplication::activeModalWidget());
    if (!dialog) {
      for (QWidget *topLevel : QApplication::topLevelWidgets()) {
        if ((dialog = qobject_cast<CommonUi::IssuesDialog *>(topLevel))) {
          break;
        }
      }
    }
    if (dialog) {
      dialogOpened = true;
      dialog->reject();
    }
  });
  button->click();
  QVERIFY(dialogOpened);
  QVERIFY(!widget.issueLog()->isEmpty());
  QVERIFY(!button->isHidden());

  widget.issueLog()->clear();
  QVERIFY(button->isHidden());

  emit poller->healthReceived(3, QStringLiteral("degraded"), {});
  QCOMPARE(widget.issueLog()->warningCount(), 1);
  QVERIFY(!button->isHidden());
  QVERIFY(widget.issueLog()->issues().first().summary.contains("3"));

  emit poller->healthReceived(0, QStringLiteral("ok"), {});
  QVERIFY(widget.issueLog()->isEmpty());
  QVERIFY(button->isHidden());

  WatchlistJobHealth failing;
  failing.name = QStringLiteral("tvmaze");
  failing.status = QStringLiteral("failing");
  failing.message = QStringLiteral("TVmaze request failed: HTTP 503");
  failing.consecutiveFailures = 3;
  failing.failingSince = QDateTime::currentDateTimeUtc().addSecs(-3600);
  WatchlistJobHealth retrying;
  retrying.name = QStringLiteral("anilist");
  retrying.status = QStringLiteral("retrying");
  retrying.consecutiveFailures = 1;

  emit poller->healthReceived(0, QStringLiteral("degraded"),
                              {failing, retrying});
  QCOMPARE(widget.issueLog()->totalCount(), 1);
  const CommonUi::IssueEntry jobIssue = widget.issueLog()->issues().first();
  QVERIFY(jobIssue.summary.contains("TVmaze"));
  QVERIFY(jobIssue.summary.contains("3"));
  QVERIFY(jobIssue.detail.contains("HTTP 503"));
  QVERIFY(jobIssue.detail.contains("Failing since"));
  QVERIFY(jobIssue.severity == CommonUi::IssueSeverity::Warning);
  QVERIFY(!button->isHidden());

  emit poller->healthReceived(0, QStringLiteral("degraded"), {retrying});
  QVERIFY(widget.issueLog()->isEmpty());
  QVERIFY(button->isHidden());

  emit poller->healthReceived(0, QStringLiteral("degraded"), {failing});
  QCOMPARE(widget.issueLog()->totalCount(), 1);
  emit poller->healthReceived(0, QStringLiteral("ok"), {});
  QVERIFY(widget.issueLog()->isEmpty());
  QVERIFY(button->isHidden());

  WatchlistJobHealth localAvailability;
  localAvailability.name = QStringLiteral("local-availability");
  localAvailability.status = QStringLiteral("failing");
  localAvailability.message = QStringLiteral(
      "marked media folder \"/media/Books\" is not available: 23 published "
      "item(s) would disappear from this host snapshot");
  localAvailability.consecutiveFailures = 1;
  emit poller->healthReceived(0, QStringLiteral("degraded"),
                              {localAvailability});
  QVERIFY(!button->isHidden());
  QCOMPARE(widget.issueLog()->warningCount(), 1);
  QVERIFY(widget.issueLog()->issues().first().summary.contains(
      QStringLiteral("Local media availability export")));
  QVERIFY(widget.issueLog()->issues().value(0).detail.contains(
      QStringLiteral("23 published item(s)")));
  QVERIFY(widget.currentMediaIssues().isEmpty());
  QVERIFY(!widget.footerPanel()->isHidden());

  emit poller->healthReceived(0, QStringLiteral("ok"), {});
  QVERIFY(widget.issueLog()->isEmpty());
  QVERIFY(button->isHidden());
}

void WatchlistCoreTest::sortsShowsByRulePriority() {
  RuleEngine::instance().resetToDefaults();
  MediaItem newSeason =
      makeNewSeasonShow("tt_newseason", "Example Series A", 1, 2);
  MediaItem premiere =
      makeShow("tt_premiere", "The Diplomat", 3, 3,
               CommonUi::Dates::today().addDays(30).toString(Qt::ISODate));
  MediaItem backlog = makeShow("tt_backlog", "Slow Horses", 1, 2);
  backlog.isBacklog = true;
  MediaItem unwatched =
      makeShow("tt_unwatched", "Example Novel C: Prophecy", 0, 1);
  MediaItem upToDate = makeShow("tt_uptodate", "Example Series D", 1, 1);

  WatchlistModel model;
  installModelTester(&model);
  model.setShows({upToDate, unwatched, backlog, premiere, newSeason});

  model.setSortByRecentlyWatched(false);

  QCOMPARE(idsOf(model),
           QStringList({"tt_newseason", "tt_premiere", "tt_backlog",
                        "tt_unwatched", "tt_uptodate"}));
}

void WatchlistCoreTest::sortsLocallyAvailableShowsFirstWithinTier() {
  MediaItem upToDateNoLocal = makeShow("tt_nolocal", "Example Series N", 3, 3);
  MediaItem upToDateWithLocal =
      makeShow("tt_withlocal", "Example Series D", 1, 1);
  upToDateWithLocal.localPath = QStringLiteral("/media/Example Series D");
  QCOMPARE(upToDateNoLocal.priority(), 4);
  QCOMPARE(upToDateWithLocal.priority(), 4);

  WatchlistModel model;
  model.setShows({upToDateNoLocal, upToDateWithLocal});

  model.setSortByRecentlyWatched(false);

  QCOMPARE(idsOf(model), QStringList({"tt_withlocal", "tt_nolocal"}));
}

void WatchlistCoreTest::filtersCaseInsensitively_data() {
  QTest::addColumn<QString>("query");
  QTest::addColumn<QStringList>("expectedIds");

  QTest::newRow("title") << "SERIES G" << QStringList{"tt100"};
  QTest::newRow("plain-does-not-match-id") << "tt200" << QStringList{};
  QTest::newRow("all-prefix-id") << "all:tt200" << QStringList{"tt200"};
  QTest::newRow("notes-prefix") << "notes:must" << QStringList{"tt300"};
  QTest::newRow("plain-does-not-match-notes") << "must watch" << QStringList{};
  QTest::newRow("all-prefix-notes") << "all:must" << QStringList{"tt300"};
  QTest::newRow("notes-prefix-case") << "notes:MUST" << QStringList{"tt300"};
  QTest::newRow("plain-title-case") << "SERIES H" << QStringList{"tt300"};
  QTest::newRow("multiple-tokens")
      << "example series h" << QStringList{"tt300"};
  QTest::newRow("no-match") << "missing" << QStringList{};
}

void WatchlistCoreTest::filtersCaseInsensitively() {
  QFETCH(QString, query);
  QFETCH(QStringList, expectedIds);

  WatchlistModel model;
  installModelTester(&model);
  // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks): QObject parent owns tester.
  model.setShows({makeShow("tt100", "Example Series G", 1, 2),
                  makeShow("tt200", "Example Series A", 1, 1),
                  makeMovie("tt300", "Example Series H", false, "Must watch")});

  model.setSortByRecentlyWatched(false);

  model.setFilter(query, QString());
  QCOMPARE(idsOf(model), expectedIds);
}

void WatchlistCoreTest::searchesSingleFieldWithPrefixes() {
  MediaItem exampleSeriesO = makeShow("tt300", "Demo Series O", 1, 1);
  exampleSeriesO.creator = QStringLiteral("Demo Studio");
  WatchlistModel model;
  model.setShows({makeShow("tt100", "Example Series N", 1, 2),
                  makeMovie("tt200", "Example Series A", false,
                            "Example Series N mention"),
                  exampleSeriesO});

  model.setSortByRecentlyWatched(false);

  model.setFilter("title:series n", QString());
  QCOMPARE(idsOf(model), QStringList{"tt100"});

  model.setFilter("notes:example", QString());
  QCOMPARE(idsOf(model), QStringList{"tt200"});

  model.setFilter("title:series n notes:mention", QString());
  QCOMPARE(idsOf(model), QStringList{});

  model.setFilter("series n", QString());
  QCOMPARE(idsOf(model), QStringList{"tt100"});
  model.setFilter("mention", QString());
  QCOMPARE(idsOf(model), QStringList{});
  model.setFilter("notes:mention", QString());
  QCOMPARE(idsOf(model), QStringList{"tt200"});
  model.setFilter("all:mention", QString());
  QCOMPARE(idsOf(model), QStringList{"tt200"});
  model.setFilter("all:example", QString());
  QCOMPARE(idsOf(model), QStringList({"tt200", "tt100"}));
  model.setFilter("all:tt200", QString());
  QCOMPARE(idsOf(model), QStringList{"tt200"});

  model.setFilter("example studio", QString());
  QCOMPARE(idsOf(model), QStringList{});
  model.setFilter("all:demo all:studio", QString());
  QCOMPARE(idsOf(model), QStringList{"tt300"});

  model.setFilter("title:", QString());
  QCOMPARE(model.rowCount(), 3);
}

void WatchlistCoreTest::relatedFilterMatchesWatchOrderTitles() {
  AniListAnimeNode bake;
  bake.id = 1;
  bake.titleRomaji = QStringLiteral("Example Series B");
  bake.titleEnglish = QStringLiteral("Example Series B");
  bake.format = QStringLiteral("TV");
  bake.startDate = QStringLiteral("2009-07-03");
  AniListAnimeNode nise;
  nise.id = 2;
  nise.titleRomaji = QStringLiteral("Example Series B Part 2");
  nise.titleEnglish = QStringLiteral("Example Series B Part 2");
  nise.format = QStringLiteral("TV");
  nise.startDate = QStringLiteral("2012-01-07");

  WatchOrderRecord record;
  record.watchlistId = QStringLiteral("tt9900101");
  record.title = QStringLiteral("Example Series B");
  record.entries = {
      WatchOrderStoredEntry{bake, WatchOrderSection::Main, 0, false, QString()},
      WatchOrderStoredEntry{nise, WatchOrderSection::Main, 0, false,
                            QString()}};
  WatchlistModel model;
  model.setShows({makeShow("tt9900101", "Example Series B", 1, 3),
                  makeShow("tt9900102", "Example Series B Part 2", 1, 1),
                  makeShow("tt9900103", "Example Series N", 1, 2)});
  model.setWatchOrderRecords({record});

  model.setSortByRecentlyWatched(false);

  model.setFilter("related:series related:b", QString());
  QCOMPARE(idsOf(model), QStringList{"tt9900101"});

  model.setFilter("related:part", QString());
  QCOMPARE(idsOf(model), QStringList{"tt9900101"});

  model.setFilter("related:example related:series related:g", QString());
  QCOMPARE(idsOf(model), QStringList{});
}

void WatchlistCoreTest::showsAllPriorityTiersWithoutPendingFilter() {
  WatchlistModel model;
  MediaItem premiere =
      makeShow("tt4", "Has upcoming premiere", 3, 3,
               CommonUi::Dates::today().addDays(30).toString(Qt::ISODate));
  premiere.tags = {"Premiere Drama"};
  model.setShows({makeShow("tt1", "Up to date", 2, 2),
                  makeNewSeasonShow("tt2", "Needs season 2", 1, 2),
                  makeMovie("tt3", "Pending movie", false), premiere});

  model.setSortByRecentlyWatched(false);

  QCOMPARE(model.pendingCount(), 3);

  model.setFilter("", QString());
  QCOMPARE(model.rowCount(), 4);
  QCOMPARE(idsOf(model), QStringList({"tt2", "tt4", "tt3", "tt1"}));

  model.setFilter("", "prem");
  QCOMPARE(idsOf(model), QStringList({"tt4"}));
}

void WatchlistCoreTest::categoryFilterPillsSplitMediums_data() {
  QTest::addColumn<int>("category");
  QTest::addColumn<QStringList>("expectedIds");

  QTest::newRow("all")
      << 0 << QStringList{"igdb:990001",     "ol:OL893415W", "al:manga:9930013",
                          "al:novel:900001", "tt100",        "tt200"};
  QTest::newRow("video") << 1 << QStringList{"tt100", "tt200"};
  QTest::newRow("books") << 2
                         << QStringList{"ol:OL893415W", "al:manga:9930013",
                                        "al:novel:900001"};
  QTest::newRow("games") << 3 << QStringList{"igdb:990001"};
}

void WatchlistCoreTest::categoryFilterPillsSplitMediums() {
  QFETCH(int, category);
  QFETCH(QStringList, expectedIds);

  MediaItem manga =
      makeMediaItem("al:manga:9930013", "manga", "Example Novel X");
  manga.unitName = "Chapter";
  MediaItem novel =
      makeMediaItem("al:novel:900001", "novel", "Example Novel A");
  novel.unitName = "Volume";
  MediaItem book =
      makeBook("ol:OL893415W", "Example Novel C", "Example Author A");
  book.progress = 120;
  book.totalUnits = 400;

  WatchlistModel model;
  model.setShows({makeShow("tt100", "Example Series A", 1, 2),
                  makeMovie("tt200", "Example Novel C"), book, manga, novel,
                  makeGame("igdb:990001", "Elden Ring")});

  model.setSortByRecentlyWatched(false);
  QCOMPARE(model.rowCount(), 6);

  model.setCategoryFilter(category);
  QStringList ids = idsOf(model);
  ids.sort();
  expectedIds.sort();
  QCOMPARE(ids, expectedIds);
}

void WatchlistCoreTest::showSerializationDeserializationFidelity() {
  QJsonObject raw;
  raw["id"] = "tt9999999";
  raw["title"] = "Serialization Test Show";
  raw["added_at"] = "2020-05-10T14:30:00Z";
  raw["tvmaze_id"] = 12345.0;
  raw["progress"] = 3;
  raw["total_units"] = 4;
  raw["next_release_date"] = "2020-12-01";
  raw["last_air_date"] = "2020-04-01";
  raw["status"] = "Running";
  raw["notes"] = "Test note line 1\nline 2";
  raw["anilist_rating"] = 8.2;
  raw["anilist_votes"] = 4000;
  raw["anilist_id"] = 213805;
  raw["anilist_season"] = 2;
  raw["type"] = false;
  raw["is_backlog"] = true;
  raw["is_deleted"] = true;
  raw["track_next_season"] = true;
  raw["last_watched_path"] =
      "/media/Example Series D/Example Series D S01E02.mkv";
  raw["last_watched_position"] = 1433.62;
  raw["torrent_last_watched_at"] = "2020-11-20T15:24:56Z";
  raw["torrent_last_watched_path"] =
      "[ExampleGroup] Example Series D - 01v2 [346DABB1].mkv";
  raw["torrent_last_watched_position"] = 374.916;
  raw["torrent_last_watched_source"] = "magnet:?xt=urn:btih:abc123";
  raw["torrent_last_watched_hash"] = "abc123";
  raw["torrent_last_watched_file_id"] = 7;
  raw["view_history"] = QJsonArray{
      QJsonObject{
          {"path", "/media/Example Series D/Example Series D S01E02.mkv"},
          {"at", "2020-11-20T15:24:56Z"},
          {"position", 1433.62},
          {"kind", "local"},
          {"hostname", "host-a"}},
      QJsonObject{
          {"path",
           "Season 1/[ExampleGroup] Example Series D - 01v2 [346DABB1].mkv"},
          {"at", "2020-11-19T15:24:56Z"},
          {"kind", "torrent"},
          {"source", "magnet:?xt=urn:btih:abc123"},
          {"hash", "abc123"},
          {"file_id", 7}}};
  raw["tags"] = QJsonArray{"anime", "Sci-Fi", "ANIME", "  "};

  MediaItem show = MediaItem::fromJsonObject(raw);
  QCOMPARE(show.id, QStringLiteral("tt9999999"));
  QCOMPARE(show.title, QStringLiteral("Serialization Test Show"));
  QCOMPARE(show.tvmazeId.value_or(0), 12345ULL);
  QCOMPARE(show.progress.value_or(0), 3u);
  QCOMPARE(show.totalUnits.value_or(0), 4u);
  QVERIFY(show.trackNextSeason);
  QCOMPARE(show.nextReleaseDate, QStringLiteral("2020-12-01"));
  QCOMPARE(show.lastAirDate, QStringLiteral("2020-04-01"));
  QCOMPARE(show.status, QStringLiteral("Running"));
  QCOMPARE(show.notes, QStringLiteral("Test note line 1\nline 2"));
  QCOMPARE(show.isMovie(), false);
  QCOMPARE(show.isBacklog, true);
  QVERIFY(show.isDeleted);
  QCOMPARE(show.tags, QStringList({"ANIME", "SCI-FI"}));
  QCOMPARE(show.lastWatchedPosition.value_or(-1.0), 1433.62);
  QCOMPARE(
      show.lastPlayedPath(),
      QStringLiteral("/media/Example Series D/Example Series D S01E02.mkv"));
  QCOMPARE(show.torrentLastWatchedPosition.value_or(-1.0), 374.916);
  QCOMPARE(show.torrentLastWatchedSource,
           QStringLiteral("magnet:?xt=urn:btih:abc123"));
  QCOMPARE(show.torrentLastWatchedHash, QStringLiteral("abc123"));
  QCOMPARE(show.torrentLastWatchedFileID.value_or(0), 7);
  QCOMPARE(show.viewHistory.size(), 2);
  QCOMPARE(
      show.viewHistory.at(0).path,
      QStringLiteral("/media/Example Series D/Example Series D S01E02.mkv"));
  QCOMPARE(show.viewHistory.at(0).position.value_or(-1.0), 1433.62);
  QCOMPARE(show.viewHistory.at(0).kind, QStringLiteral("local"));
  QCOMPARE(show.viewHistory.at(0).hostname, QStringLiteral("host-a"));
  QVERIFY(!show.viewHistory.at(0).isTorrentStream());
  QVERIFY(show.viewHistory.at(1).isTorrentStream());
  QCOMPARE(show.viewHistory.at(1).fileId.value_or(0), qint64(7));
  QCOMPARE(show.anilistRating.value_or(0.0f), 8.2f);
  QCOMPARE(show.anilistVotes.value_or(0), 4000);
  QCOMPARE(show.anilistId.value_or(0), 213805);
  QCOMPARE(show.anilistSeason.value_or(0), 2);
  QVERIFY(show.lastPlayedIsTorrent());

  const QJsonObject out = show.toJsonObject();
  QCOMPARE(out.value("id").toString(), QStringLiteral("tt9999999"));
  // Provider data is overlaid on read; a write never carries it back.
  for (const char *key :
       {"anilist_rating", "anilist_votes", "anilist_id", "anilist_season"}) {
    QVERIFY2(!out.contains(QLatin1String(key)), key);
  }
  QCOMPARE(out.value("tvmaze_id").toDouble(), 12345.0);
  QCOMPARE(out.value("progress").toInt(), 3);
  QCOMPARE(out.value("total_units").toInt(), 4);
  QCOMPARE(out.value("is_backlog").toBool(), true);
  QCOMPARE(out.value("is_deleted").toBool(), true);
  QCOMPARE(out.value("track_next_season").toBool(), true);
  QCOMPARE(out.value("tags").toArray(), QJsonArray({"ANIME", "SCI-FI"}));
  QCOMPARE(
      out.value("torrent_last_watched_path").toString(),
      QStringLiteral("[ExampleGroup] Example Series D - 01v2 [346DABB1].mkv"));
  QCOMPARE(out.value("torrent_last_watched_position").toDouble(), 374.916);
  QCOMPARE(out.value("torrent_last_watched_source").toString(),
           QStringLiteral("magnet:?xt=urn:btih:abc123"));
  QCOMPARE(out.value("torrent_last_watched_hash").toString(),
           QStringLiteral("abc123"));
  QCOMPARE(out.value("torrent_last_watched_file_id").toDouble(), 7.0);
  QCOMPARE(out.value("last_watched_position").toDouble(), 1433.62);
  // The cache and the raw-data view keep the plays; only a write to the daemon
  // leaves them out (the daemon owns them).
  const QJsonArray historyOut = out.value("view_history").toArray();
  QCOMPARE(historyOut.size(), 2);
  QCOMPARE(
      historyOut.at(0).toObject().value("path").toString(),
      QStringLiteral("/media/Example Series D/Example Series D S01E02.mkv"));
  QCOMPARE(historyOut.at(0).toObject().value("hostname").toString(),
           QStringLiteral("host-a"));
  QCOMPARE(historyOut.at(1).toObject().value("hash").toString(),
           QStringLiteral("abc123"));
  QCOMPARE(historyOut.at(1).toObject().value("file_id").toDouble(), 7.0);
  QCOMPARE(show.synopsis, QString());
}

void WatchlistCoreTest::
    torrentPlaybackNamesEpisodeWithoutOverridingLocalPath() {
  MediaItem item;
  item.id = QStringLiteral("tt_torrent_naming");
  item.type = QStringLiteral("tv");
  item.title = QStringLiteral("Example Series B");
  item.torrentLastWatchedPath =
      QStringLiteral("[ExampleGroup] Example Series B S01E02 [A1B2C3D4].mkv");
  QCOMPARE(item.lastPlayedPath(), item.torrentLastWatchedPath);
  QCOMPARE(item.lastPlayedSeason(), 1u);

  item.lastWatchedPath =
      QStringLiteral("/media/Example Series B/Example Series B S02E04.mkv");
  QCOMPARE(item.lastPlayedPath(), item.lastWatchedPath);
  QCOMPARE(item.lastPlayedSeason(), 2u);
}

void WatchlistCoreTest::apiTorrentPlaybackFieldsMapIntoMediaItem() {
  const QJsonObject api{
      {QStringLiteral("id"), QStringLiteral("tt_torrent_api")},
      {QStringLiteral("type"), QStringLiteral("tv")},
      {QStringLiteral("title"), QStringLiteral("Example Series B")},
      {QStringLiteral("last_watched_path"),
       QStringLiteral("/mnt/example-volume/torrents/[ExampleGroup] Example "
                      "Series B - 02v2.mkv")},
      {QStringLiteral("torrent_last_watched_at"), QStringLiteral("2020-11-20T15:24:56Z")},
      {QStringLiteral("torrent_last_watched_path"),
       QStringLiteral("[ExampleGroup] Example Series B - 01v2 [346DABB1].mkv")},
      {QStringLiteral("torrent_last_watched_position"), 374.916},
      {QStringLiteral("torrent_last_watched_source"),
       QStringLiteral("magnet:?xt=urn:btih:abc123")},
      {QStringLiteral("torrent_last_watched_hash"), QStringLiteral("abc123")},
      {QStringLiteral("torrent_last_watched_file_id"), 7}};

  const MediaItem item = mediaItemFromApi(api);
  QCOMPARE(item.lastPlayedPath(),
           QStringLiteral("/mnt/example-volume/torrents/[ExampleGroup] Example "
                          "Series B - 02v2.mkv"));
  QCOMPARE(
      item.torrentLastWatchedPath,
      QStringLiteral("[ExampleGroup] Example Series B - 01v2 [346DABB1].mkv"));
  QVERIFY(item.torrentLastWatchedAt.isValid());
  QCOMPARE(item.torrentLastWatchedPosition.value_or(-1.0), 374.916);
  QCOMPARE(item.torrentLastWatchedSource,
           QStringLiteral("magnet:?xt=urn:btih:abc123"));
  QCOMPARE(item.torrentLastWatchedHash, QStringLiteral("abc123"));
  QCOMPARE(item.torrentLastWatchedFileID.value_or(0), 7);
  QVERIFY(item.lastPlayedIsTorrent());
}

// A LAN play an older build misfiled as a torrent: the daemon saw only the
// stream URL, so the record names no release the torrent player could reopen.
void WatchlistCoreTest::identitylessTorrentRecordDoesNotShadowLocalPlayback() {
  MediaItem poisoned = makeShow(QStringLiteral("tt_poison"),
                                QStringLiteral("Example Series C"), 1, 1);
  poisoned.lastWatchedAt = QDateTime::currentDateTimeUtc().addSecs(-3600);
  poisoned.lastWatchedPath =
      QStringLiteral("/media/Example Series C S01E03.mkv");
  poisoned.torrentLastWatchedAt = poisoned.lastWatchedAt.addSecs(2);
  poisoned.torrentLastWatchedPath =
      QStringLiteral("Example Series C S01E03.mkv");

  WatchlistModel model;
  model.setShows({poisoned});
  QVERIFY(!model.lastPlaybackIsTorrent(poisoned.id));
  QCOMPARE(model.lastWatchedPath(poisoned.id), poisoned.lastWatchedPath);

  // The hash/magnet and file id are what let the stream be reopened; with them
  // the newer torrent record wins as before.
  MediaItem torrent = poisoned;
  torrent.id = QStringLiteral("tt_torrent");
  torrent.torrentLastWatchedHash = QString(40, QLatin1Char('a'));
  torrent.torrentLastWatchedSource = QStringLiteral("magnet:?xt=urn:btih:%1")
                                         .arg(torrent.torrentLastWatchedHash);
  torrent.torrentLastWatchedFileID = 3;

  model.setShows({torrent});
  QVERIFY(model.lastPlaybackIsTorrent(torrent.id));
  QCOMPARE(model.lastTorrentPath(torrent.id), torrent.torrentLastWatchedPath);
}

void WatchlistCoreTest::trackNextSeasonRoleAndRefreshDiff() {
  RuleEngine::instance().resetToDefaults();

  MediaItem show = makeShow("tt_track_role", "Tracked Role Show", 0, 5);
  show.premiereStartedSeason = 5;

  WatchlistModel model;
  model.setSortByRecentlyWatched(false);
  model.setShows({show});

  const QModelIndex index = model.index(rowOf(model, "tt_track_role"), 0);
  QVERIFY(index.isValid());
  QCOMPARE(model.data(index, WatchlistModel::TrackNextSeasonRole).toBool(),
           false);
  QCOMPARE(model.data(index, WatchlistModel::PriorityRole).toInt(), 3);
  QCOMPARE(model.data(index, WatchlistModel::EvaluationBadgeRole).toString(),
           QString());

  MediaItem tracked = show;
  tracked.trackNextSeason = true;
  model.setShows({tracked});

  const QModelIndex trackedIndex =
      model.index(rowOf(model, "tt_track_role"), 0);
  QVERIFY(
      model.data(trackedIndex, WatchlistModel::TrackNextSeasonRole).toBool());
  QCOMPARE(model.data(trackedIndex, WatchlistModel::PriorityRole).toInt(), 0);
  QCOMPARE(
      model.data(trackedIndex, WatchlistModel::EvaluationBadgeRole).toString(),
      QStringLiteral("NEW SEASON"));
}

void WatchlistCoreTest::initialWatchDateUsesLastAirDateOrSentinel() {
  MediaItem show = makeShow("tt_initial_date", "Initial Date", 1, 1);
  show.lastAirDate = QStringLiteral("2019-05-19");
  QCOMPARE(initialWatchedAt(show).toString(Qt::ISODate),
           QStringLiteral("2019-05-19T00:00:00Z"));

  const QDateTime fallback = QDateTime::fromString(
      QStringLiteral("2020-10-01T12:00:00Z"), Qt::ISODate);
  QCOMPARE(initialWatchedAt(show, fallback).toString(Qt::ISODate),
           QStringLiteral("2019-05-19T00:00:00Z"));

  MediaItem unknown = makeShow("tt_unknown_date", "Unknown Date", 1, 1);
  QVERIFY(unknown.lastAirDate.isEmpty());
  QCOMPARE(initialWatchedAt(unknown).toString(Qt::ISODate),
           QStringLiteral("2000-01-01T00:00:00Z"));
  QCOMPARE(initialWatchedAt(unknown, fallback).toString(Qt::ISODate),
           QStringLiteral("2020-10-01T12:00:00Z"));

  MediaItem invalid = makeShow("tt_invalid_date", "Invalid Date", 1, 1);
  invalid.lastAirDate = QStringLiteral("not-a-date");
  QCOMPARE(initialWatchedAt(invalid).toString(Qt::ISODate),
           QStringLiteral("2000-01-01T00:00:00Z"));
}

void WatchlistCoreTest::ignoredShowsAlwaysGoToBottom() {
  RuleEngine::instance().resetToDefaults();
  MediaItem newSeason = makeNewSeasonShow("tt_ns", "New Season", 1, 2);
  MediaItem premiere =
      makeShow("tt_prem", "Upcoming Premiere", 2, 2,
               CommonUi::Dates::today().addDays(30).toString(Qt::ISODate));
  MediaItem unwatched = makeShow("tt_unw", "Unwatched Show", 0, 1);
  MediaItem upToDate = makeShow("tt_done", "Completed Show", 2, 2);

  MediaItem ignoredNewSeason =
      makeNewSeasonShow("tt_ign_ns", "Ignored High Priority", 1, 2);
  ignoredNewSeason.isIgnored = true;
  MediaItem ignoredUnwatched =
      makeShow("tt_ign_unw", "Ignored Unwatched", 0, 1);
  ignoredUnwatched.isIgnored = true;
  MediaItem deleted = makeShow("tt_del", "Deleted Show", 1, 1);
  deleted.isDeleted = true;

  WatchlistModel model;
  model.setShows({deleted, ignoredUnwatched, upToDate, ignoredNewSeason,
                  unwatched, premiere, newSeason});

  model.setSortByRecentlyWatched(false);

  QCOMPARE(idsOf(model), QStringList({"tt_ns", "tt_prem", "tt_unw", "tt_done",
                                      "tt_ign_ns", "tt_ign_unw", "tt_del"}));

  newSeason.addedAt = QDateTime::currentDateTime().addDays(-5);
  upToDate.addedAt = QDateTime::currentDateTime().addDays(-1);
  ignoredNewSeason.addedAt = QDateTime::currentDateTime().addDays(-10);
  ignoredUnwatched.addedAt = QDateTime::currentDateTime().addDays(-2);

  model.setShows({deleted, ignoredUnwatched, upToDate, ignoredNewSeason,
                  unwatched, premiere, newSeason});

  model.setSortByAddedDate(true);

  for (int row = 0; row < 4; ++row) {
    QVERIFY(!model.data(model.index(row, 0), WatchlistModel::IsIgnoredRole)
                 .toBool());
  }
  QVERIFY(
      model.data(model.index(4, 0), WatchlistModel::IsIgnoredRole).toBool());
  QCOMPARE(idAt(model, 4), QStringLiteral("tt_ign_unw"));
  QVERIFY(
      model.data(model.index(5, 0), WatchlistModel::IsIgnoredRole).toBool());
  QCOMPARE(idAt(model, 5), QStringLiteral("tt_ign_ns"));
  QCOMPARE(idAt(model, 6), QStringLiteral("tt_del"));
}

void WatchlistCoreTest::sortsByAddedDateOption() {
  MediaItem oldHighPriority = makeShow("tt_old_hp", "Old High Priority", 1, 2);
  oldHighPriority.addedAt = QDateTime::currentDateTime().addDays(-10);
  MediaItem newLowPriority = makeShow("tt_new_lp", "New Low Priority", 1, 1);
  newLowPriority.addedAt = QDateTime::currentDateTime().addDays(-1);

  WatchlistModel model;
  model.setShows({oldHighPriority, newLowPriority});

  model.setSortByRecentlyWatched(false);
  QCOMPARE(idsOf(model), QStringList({"tt_old_hp", "tt_new_lp"}));

  model.setSortByAddedDate(true);
  QCOMPARE(idsOf(model), QStringList({"tt_new_lp", "tt_old_hp"}));

  model.setSortByAddedDate(false);
  QCOMPARE(idsOf(model), QStringList({"tt_old_hp", "tt_new_lp"}));

  WidgetHarness h;
  QVERIFY(h.ready());
  auto *sortCombo = h.control<QComboBox>("watchlistSort");
  QVERIFY(sortCombo);
  h.loadAndShow({oldHighPriority, newLowPriority}, -1);
  h.widget.setSortByRecentlyWatched(false);
  QCOMPARE(idAt(*h.model, 0), QStringLiteral("tt_old_hp"));

  sortCombo->setCurrentText(QStringLiteral("Added date"));
  QCOMPARE(idAt(*h.model, 0), QStringLiteral("tt_new_lp"));
  QCOMPARE(h.list->currentIndex().data(WatchlistModel::ImdbIdRole).toString(),
           QStringLiteral("tt_new_lp"));
  sortCombo->setCurrentText(QStringLiteral("Priority rules"));
  QCOMPARE(idAt(*h.model, 0), QStringLiteral("tt_old_hp"));
}

void WatchlistCoreTest::sortsByModifiedDateOption() {
  MediaItem oldModified = makeShow("tt_old_mod", "Old Modified", 1, 2);
  oldModified.lastCheckedAt = QDateTime::currentDateTime().addSecs(-60);
  oldModified.updatedAt = QDateTime::currentDateTime().addDays(-10);
  oldModified.addedAt = QDateTime::currentDateTime().addDays(-1);
  MediaItem recentlyModified =
      makeShow("tt_recent_mod", "Recently Modified", 1, 1);
  recentlyModified.lastCheckedAt = QDateTime::currentDateTime().addDays(-30);
  recentlyModified.updatedAt = QDateTime::currentDateTime().addDays(-1);
  recentlyModified.addedAt = QDateTime::currentDateTime().addDays(-10);

  WatchlistModel model;
  model.setShows({oldModified, recentlyModified});

  model.setSortByRecentlyWatched(false);
  QCOMPARE(idsOf(model), QStringList({"tt_old_mod", "tt_recent_mod"}));

  model.setSortByModifiedDate(true);
  QCOMPARE(idsOf(model), QStringList({"tt_recent_mod", "tt_old_mod"}));

  model.setSortByModifiedDate(false);
  QCOMPARE(idsOf(model), QStringList({"tt_old_mod", "tt_recent_mod"}));

  MediaItem notesEdited = oldModified;
  notesEdited.notes = "personal note";
  notesEdited.updatedAt = QDateTime::currentDateTime();
  model.setShows({recentlyModified, notesEdited});

  model.setSortByModifiedDate(true);
  QCOMPARE(idsOf(model), QStringList({"tt_old_mod", "tt_recent_mod"}));

  MediaItem noCheck = makeShow("tt_no_check", "Never Checked", 1, 1);
  noCheck.addedAt = QDateTime::currentDateTime().addDays(-5);
  model.setShows({recentlyModified, noCheck, oldModified});

  model.setSortByModifiedDate(true);
  QCOMPARE(idsOf(model),
           QStringList({"tt_recent_mod", "tt_no_check", "tt_old_mod"}));

  WidgetHarness h;
  QVERIFY(h.ready());
  auto *sortCombo = h.control<QComboBox>("watchlistSort");
  QVERIFY(sortCombo);
  h.loadAndShow({oldModified, recentlyModified}, -1, false);
  h.widget.setSortByRecentlyWatched(false);
  QCOMPARE(idAt(*h.model, 0), QStringLiteral("tt_old_mod"));

  sortCombo->setCurrentText(QStringLiteral("Modified date"));
  QCOMPARE(idAt(*h.model, 0), QStringLiteral("tt_recent_mod"));
  sortCombo->setCurrentText(QStringLiteral("Priority rules"));
  QCOMPARE(idAt(*h.model, 0), QStringLiteral("tt_old_mod"));
}

void WatchlistCoreTest::sortShortcutOpensComboAndLocalShortcutFilters() {
  WidgetHarness h;
  QVERIFY(h.ready());
  MediaItem local = makeShow("tt_shortcut_local", "Local", 1, 1);
  local.localPath = h.tempDir.filePath("Media/Local");
  MediaItem remote = makeShow("tt_shortcut_remote", "Remote", 1, 1);
  h.loadAndShow({local, remote}, -1);

  auto *sortCombo = h.control<QComboBox>("watchlistSort");
  QVERIFY(sortCombo);
  QTest::keyClick(&h.widget, Qt::Key_1, Qt::ControlModifier);
  QVERIFY(sortCombo->view()->isVisible());
  QTest::keyClick(sortCombo->view(), Qt::Key_Escape);

  QTest::keyClick(&h.widget, Qt::Key_2, Qt::ControlModifier);
  QCOMPARE(h.list->model()->rowCount(), 1);
  QCOMPARE(idAt(*h.list->model(), 0), QStringLiteral("tt_shortcut_local"));
}

void WatchlistCoreTest::sortComboUsesCompactControlHeight() {
  const QString previousStyle = QApplication::style()->objectName();
  const auto restoreStyle = qScopeGuard([previousStyle] { QApplication::setStyle(previousStyle); });
  CommonUi::installProxyStyle(qApp);
  WidgetHarness h;
  QVERIFY(h.ready());
  h.loadAndShow({makeShow("tt_sort_combo_size", "Sort size", 1, 1)}, -1);

  auto *sortCombo = h.control<QComboBox>("watchlistSort");
  auto *localButton = h.control<QAbstractButton>("watchlistShowLocalOnly");
  QVERIFY(sortCombo);
  QVERIFY(localButton);
  QVERIFY(sortCombo->property(CommonUi::StyleProperties::Compact).toBool());
  QCOMPARE(sortCombo->sizeHint().height(), localButton->sizeHint().height());
  QCOMPARE(sortCombo->sizeHint().height(), CommonUi::smallControlHeight());
  QCOMPARE(sortCombo->height(), localButton->height());
}

void WatchlistCoreTest::filterLocallyAvailableOption() {
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem withLocal = makeShow("tt_with_local", "Example Series D", 1, 1);
  withLocal.localPath = h.tempDir.filePath("Media/Example Series D");
  MediaItem withoutLocal = makeShow("tt_no_local", "Example Series A", 1, 1);

  WatchlistModel model;
  model.setShows({withLocal, withoutLocal});

  model.setSortByRecentlyWatched(false);
  QCOMPARE(model.rowCount(), 2);

  model.setShowLocalOnly(true);
  QCOMPARE(idsOf(model), QStringList{"tt_with_local"});
  model.setShowLocalOnly(false);
  QCOMPARE(model.rowCount(), 2);

  auto *localOnlyCheck = h.control<QAbstractButton>("watchlistShowLocalOnly");

  h.loadAndShow({withLocal, withoutLocal}, -1, false);
  h.widget.setSortByRecentlyWatched(false);
  QCOMPARE(h.list->model()->rowCount(), 2);

  localOnlyCheck->setChecked(true);
  QCOMPARE(idsOf(*h.list->model()), QStringList{"tt_with_local"});
  localOnlyCheck->setChecked(false);
  QCOMPARE(h.list->model()->rowCount(), 2);
}

void WatchlistCoreTest::filterLocallyAvailableExcludesPlayedFileOutsideRoots() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString markedRoot = h.tempDir.filePath("Downloads/series");
  QVERIFY(QDir().mkpath(markedRoot));
  const QString played =
      h.tempDir.filePath("Downloads/Example Series D S01E02.mkv");
  QVERIFY(writeTestFile(played, "episode"));

  MediaItem playedShow = makeShow("tt_played", "Example Series D", 1, 2);
  playedShow.lastWatchedAt = QDateTime::fromString(
      QStringLiteral("2020-10-24T10:00:00Z"), Qt::ISODate);
  playedShow.lastWatchedPath = played;
  MediaItem notLocal = makeShow("tt_not_local", "Example Series A", 1, 1);

  WatchlistModel model;
  model.setMarkedFolders({markedRoot});
  model.setShows({playedShow, notLocal});

  model.setSortByRecentlyWatched(false);
  QCOMPARE(model.rowCount(), 2);

  model.setShowLocalOnly(true);
  QVERIFY(idsOf(model).isEmpty());

  model.setShowLocalOnly(false);
  model.setShowAvailableAnywhere(true);
  QVERIFY(idsOf(model).isEmpty());
}

void WatchlistCoreTest::filterAvailableAnywhereOption() {
  WidgetHarness h;
  QVERIFY(h.ready());

  MediaItem withLocal = makeShow("tt_with_local", "Example Series D", 1, 1);
  withLocal.localPath = h.tempDir.filePath("Media/Example Series D");
  MediaItem withRemote = makeShow("tt_remote_avail", "Remote Only Show", 1, 1);
  withRemote.remoteHosts = {"remote-box"};
  MediaItem withNeither = makeShow("tt_nowhere", "Nowhere Show", 1, 1);

  WatchlistModel model;
  model.setShows({withLocal, withRemote, withNeither});
  model.setLanPeerState(
      {WatchlistLANPeer{QStringLiteral("remote-box"),
                        QStringLiteral("10.0.0.5"), 18086, false}},
      false);

  model.setSortByRecentlyWatched(false);
  QCOMPARE(model.rowCount(), 3);

  const int remoteRow = rowOf(model, "tt_remote_avail");
  QVERIFY(remoteRow >= 0);
  QCOMPARE(model
               .data(model.index(remoteRow, 0),
                     WatchlistModel::RemoteAvailabilityRole)
               .toString(),
           QStringLiteral("Available at remote-box"));
  QVERIFY(model
              .data(model.index(remoteRow, 0),
                    WatchlistModel::AvailableAnywhereRole)
              .toBool());

  const int localRow = rowOf(model, "tt_with_local");
  QVERIFY(localRow >= 0);
  QVERIFY(
      model
          .data(model.index(localRow, 0), WatchlistModel::AvailableAnywhereRole)
          .toBool());
  QVERIFY(model
              .data(model.index(localRow, 0),
                    WatchlistModel::RemoteAvailabilityRole)
              .toString()
              .isEmpty());

  const int neitherRow = rowOf(model, "tt_nowhere");
  QVERIFY(neitherRow >= 0);
  QVERIFY(!model
               .data(model.index(neitherRow, 0),
                     WatchlistModel::AvailableAnywhereRole)
               .toBool());

  model.setShowAvailableAnywhere(true);
  QStringList anywhereIds = idsOf(model);
  QCOMPARE(anywhereIds.size(), 2);
  QVERIFY(anywhereIds.contains("tt_with_local"));
  QVERIFY(anywhereIds.contains("tt_remote_avail"));

  model.setShowLocalOnly(true);
  model.setShowAvailableAnywhere(false);
  QCOMPARE(idsOf(model), QStringList{"tt_with_local"});

  auto *anywhereCheck = h.control<QAbstractButton>("watchlistShowAvailableAnywhere");
  auto *localOnlyCheck = h.control<QAbstractButton>("watchlistShowLocalOnly");
  QVERIFY(!anywhereCheck->isChecked());

  h.loadAndShow({withLocal, withRemote, withNeither}, -1, false);
  h.widget.setSortByRecentlyWatched(false);
  QCOMPARE(h.list->model()->rowCount(), 3);

  anywhereCheck->setChecked(true);
  QCOMPARE(h.list->model()->rowCount(), 2);
  QVERIFY(!localOnlyCheck->isChecked());

  localOnlyCheck->setChecked(true);
  QCOMPARE(h.list->model()->rowCount(), 1);
  QVERIFY(!anywhereCheck->isChecked());

  localOnlyCheck->setChecked(false);
  QCOMPARE(h.list->model()->rowCount(), 3);
}

void WatchlistCoreTest::lanRemoteAvailabilityReflectsPeerState() {
  MediaItem remote = makeShow("tt_remote_peer_status", "Remote Title", 1, 1);
  remote.remoteHosts = {QStringLiteral("PEER-A")};

  WatchlistModel model;
  model.setSortByRecentlyWatched(false);
  model.setShows({remote});
  const int row = rowOf(model, remote.id);
  QVERIFY(row >= 0);
  const QModelIndex index = model.index(row, 0);
  QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);

  // Keep the existing roles stable when adding the presentation-only colour
  // role.
  QCOMPARE(static_cast<int>(WatchlistModel::IsDeletedRole),
           static_cast<int>(Qt::UserRole + 30));
  QCOMPARE(static_cast<int>(WatchlistModel::CollectionRole),
           static_cast<int>(Qt::UserRole + 31));
  QCOMPARE(static_cast<int>(WatchlistModel::LastReadAtRole),
           static_cast<int>(Qt::UserRole + 32));
  QCOMPARE(static_cast<int>(WatchlistModel::UpToDateRole),
           static_cast<int>(Qt::UserRole + 33));
  QCOMPARE(static_cast<int>(WatchlistModel::RemoteAvailabilityColorRole),
           static_cast<int>(Qt::UserRole + 34));

  const auto availabilityColor = [&]() {
    return model.data(index, WatchlistModel::RemoteAvailabilityColorRole)
        .value<QColor>();
  };
  QCOMPARE(model.data(index, WatchlistModel::RemoteAvailabilityRole).toString(),
           QStringLiteral("PEER-A peer unavailable"));
  const QColor unavailableColor = availabilityColor();
  QVERIFY(unavailableColor.isValid());

  const WatchlistLANPeer available{QStringLiteral("peer-a"),
                                   QStringLiteral("10.0.0.5"), 18086, false};
  model.setLanPeerState({available}, false);
  QCOMPARE(changed.count(), 1);
  QCOMPARE(model.data(index, WatchlistModel::RemoteAvailabilityRole).toString(),
           QStringLiteral("Available at peer-a"));
  const QColor availableColor = availabilityColor();
  QVERIFY(availableColor.isValid());
  QVERIFY(availableColor != unavailableColor);

  WatchlistLANPeer serving = available;
  serving.serving = true;
  model.setLanPeerState({serving}, false);
  QCOMPARE(model.data(index, WatchlistModel::RemoteAvailabilityRole).toString(),
           QStringLiteral("Serving from peer-a"));
  const QColor servingColor = availabilityColor();
  QVERIFY(servingColor.isValid());
  QVERIFY(servingColor != availableColor);
  QVERIFY(servingColor != unavailableColor);

  model.setLanPeerState({available}, true);
  QCOMPARE(model.data(index, WatchlistModel::RemoteAvailabilityRole).toString(),
           QStringLiteral("Failed connecting to peer-a"));
  const QColor failedColor = availabilityColor();
  QVERIFY(failedColor.isValid());
  QVERIFY(failedColor != availableColor);
  QVERIFY(failedColor != unavailableColor);
}

void WatchlistCoreTest::lanAvailabilityLocalPrecedence() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString localDir = h.tempDir.filePath("Media/Example Series D");
  MediaItem both = makeShow("tt_both", "Example Series D", 1, 1);
  both.localPath = localDir;
  both.remoteHosts = {"remote-box"};
  MediaItem remoteOnly = makeShow("tt_remote_only", "Remote Only Show", 1, 1);
  remoteOnly.remoteHosts = {"remote-box"};
  h.loadAndShow({both, remoteOnly}, -1, false);
  h.widget.setSortByRecentlyWatched(false);
  QCOMPARE(h.list->model()->rowCount(), 2);

  const int bothRow = rowOf(*h.model, "tt_both");
  QVERIFY(bothRow >= 0);
  QCOMPARE(
      h.model->data(h.model->index(bothRow, 0), WatchlistModel::LocalFolderRole)
          .toString(),
      localDir);
  QVERIFY(h.model
              ->data(h.model->index(bothRow, 0),
                     WatchlistModel::RemoteAvailabilityRole)
              .toString()
              .isEmpty());
  QVERIFY(h.model
              ->data(h.model->index(bothRow, 0),
                     WatchlistModel::AvailableAnywhereRole)
              .toBool());

  const int remoteRow = rowOf(*h.model, "tt_remote_only");
  QVERIFY(remoteRow >= 0);
  h.model->setLanPeerState(
      {WatchlistLANPeer{QStringLiteral("remote-box"),
                        QStringLiteral("10.0.0.5"), 18086, false}},
      false);
  QCOMPARE(h.model
               ->data(h.model->index(remoteRow, 0),
                      WatchlistModel::RemoteAvailabilityRole)
               .toString(),
           QStringLiteral("Available at remote-box"));

  QSignalSpy remoteSpy(&h.widget, &WatchlistWidget::openRemoteFolderRequested);
  h.list->setCurrentIndex(h.model->index(bothRow, 0));
  QApplication::processEvents();
  QCOMPARE(remoteSpy.count(), 0);
}

// Several machines can be discovered at once; only the one advertising the
// title may be opened, even when another serving peer both holds it and comes
// first in the list.
void WatchlistCoreTest::lanRemoteOpenMatchesTheHostThatServesIt() {
  MockHttpServer daemon;
  QVERIFY(daemon.listen(QHostAddress::LocalHost, 0));
  MockHttpServer otherPeer;
  QVERIFY(otherPeer.listen(QHostAddress::LocalHost, 0));
  MockHttpServer advertisedPeer;
  QVERIFY(advertisedPeer.listen(QHostAddress::LocalHost, 0));

  MediaItem remoteOnly = makeShow("tt_remote_only", "Remote Only Show", 1, 1);
  remoteOnly.remoteHosts = {"remote-box"};
  const QByteArray itemList =
      QJsonDocument(QJsonArray{remoteOnly.toJsonObject()})
          .toJson(QJsonDocument::Compact);
  const auto answerItem = [itemList](const MockHttpServer::Request &request) {
    return request.path.startsWith("/api/items") ? itemList
                                                 : QByteArrayLiteral("[]");
  };
  otherPeer.responseHandler = answerItem;
  advertisedPeer.responseHandler = answerItem;
  daemon.responseHandler = [&otherPeer, &advertisedPeer,
                            itemList](const MockHttpServer::Request &request) {
    if (request.path == "/api/lan/peers") {
      return QByteArrayLiteral(
                 R"json([{"hostname":"alpha-box","address":"127.0.0.1","port":)json") +
             QByteArray::number(otherPeer.serverPort()) +
             QByteArrayLiteral(
                 R"json(,"serving":true},{"hostname":"remote-box","address":"127.0.0.1","port":)json") +
             QByteArray::number(advertisedPeer.serverPort()) +
             QByteArrayLiteral(R"json(,"serving":true}])json");
    }
    return request.path.startsWith("/api/items") ? itemList
                                                 : QByteArrayLiteral("[]");
  };

  WidgetHarness h(
      [&daemon](Config &config) { config.watchlistApiUrl = daemon.apiUrl(); });
  QVERIFY(h.ready());
  h.client->flushPendingRequests();

  TestSupport::emitShowsLoaded(*h.client, {remoteOnly});
  QCoreApplication::processEvents();
  h.widget.refreshLocalRoots({h.tempDir.filePath("Media")});
  h.client->flushPendingRequests();
  QCoreApplication::processEvents();
  h.widget.setSortByRecentlyWatched(false);
  QCOMPARE(h.list->model()->rowCount(), 1);
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  QApplication::processEvents();

  QSignalSpy remoteSpy(&h.widget, &WatchlistWidget::openRemoteFolderRequested);
  h.widget.show();
  QApplication::processEvents();
  QVERIFY(clickDelegateOpenButton(h.list));
  QTRY_COMPARE_WITH_TIMEOUT(remoteSpy.count(), 1, 3000);
  QCOMPARE(remoteSpy.takeFirst().at(0).toString(),
           QStringLiteral("webdav://127.0.0.1:%1/media/tt_remote_only/")
               .arg(advertisedPeer.serverPort()));
  QCOMPARE(daemon.requestCount("GET", "/api/lan/peers"), 1);
}

// A peer can be discovered and still not be serving: the LAN title then has to
// stay closed and the user told how to ask for it, which is the switch in this
// app rather than one on the peer (a media host may run the daemon alone).
void WatchlistCoreTest::lanRemoteOpenWithoutServingPeerShowsHint() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  MediaItem remoteOnly = makeShow("tt_remote_only", "Remote Only Show", 1, 1);
  remoteOnly.remoteHosts = {"remote-box"};
  const QByteArray itemsBody =
      QJsonDocument(QJsonArray{remoteOnly.toJsonObject()})
          .toJson(QJsonDocument::Compact);
  server.responseHandler = [itemsBody](const MockHttpServer::Request &request) {
    if (request.path == "/api/lan/peers") {
      return QByteArray(R"json([
        {"hostname": "remote-box", "address": "10.0.0.5", "port": 0, "serving": false}
      ])json");
    }
    if (request.path.startsWith("/api/items")) {
      return itemsBody;
    }
    return QByteArrayLiteral("[]");
  };

  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());
  h.client->flushPendingRequests();

  TestSupport::emitShowsLoaded(*h.client, {remoteOnly});
  QCoreApplication::processEvents();
  h.widget.refreshLocalRoots({h.tempDir.filePath("Media")});
  h.client->flushPendingRequests();
  QCoreApplication::processEvents();
  h.widget.setSortByRecentlyWatched(false);
  QCOMPARE(h.list->model()->rowCount(), 1);
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  QApplication::processEvents();

  QSignalSpy remoteSpy(&h.widget, &WatchlistWidget::openRemoteFolderRequested);
  h.widget.show();
  QApplication::processEvents();
  QVERIFY(clickDelegateOpenButton(h.list));
  QTRY_VERIFY_WITH_TIMEOUT(server.requestCount("GET", "/api/lan/peers") >= 1,
                           3000);
  QVERIFY(remoteSpy.isEmpty());
  QTRY_VERIFY_WITH_TIMEOUT(
      QToolTip::text().contains(QStringLiteral("Serve from peers")), 3000);
  QVERIFY(QToolTip::text().contains(QStringLiteral("remote-box")));
  QToolTip::hideText();
}

void WatchlistCoreTest::lanPeersIndicatorReflectsDiscoveredPeers() {
  int peerCount = 2;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [&peerCount](const MockHttpServer::Request &request) {
        if (request.path != "/api/lan/peers") {
          return QByteArrayLiteral("[]");
        }
        QJsonArray peers;
        for (int index = 0; index < peerCount; ++index) {
          peers.append(QJsonObject{
              {"hostname", QStringLiteral("peer-%1").arg(index)},
              {"address", QStringLiteral("10.0.0.5")},
              {"port", index == 0 ? 18086 : 0},
              {"serving", index == 0},
          });
        }
        return QJsonDocument(peers).toJson(QJsonDocument::Compact);
      };

  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());

  auto *panel = h.control<CommonUi::InsetPanel>("watchlistLanPanel");
  auto *dot = h.control<QLabel>("watchlistLanDot");
  auto *count = h.control<QLabel>("watchlistLanCount");
  auto *connectButton = h.control<QPushButton>("watchlistLanConnect");
  auto *connectDivider = h.control<QFrame>("watchlistLanConnectDivider");
  auto *popover =
      h.widget.findChild<QWidget *>(QStringLiteral("watchlistLanPopover"));
  QVERIFY(popover);
  QVERIFY(dot->text().isEmpty());
  QVERIFY(!dot->pixmap(Qt::ReturnByValue).isNull());
  QCOMPARE(count->text(), QStringLiteral("No peers"));
  QCOMPARE(panel->layout()->contentsMargins(),
           QMargins(CommonUi::scalePx(8), CommonUi::scalePx(1),
                    CommonUi::scalePx(8), CommonUi::scalePx(1)));
  QCOMPARE(panel->layout()->spacing(), CommonUi::scalePx(6));
  QCOMPARE(panel->height(),
           std::max(CommonUi::smallControlHeight(),
                    CommonUi::themeFontPixelSize() + 2 * CommonUi::scalePx(1)));
  const QColor emptyCountColor = count->palette().color(QPalette::WindowText);
  QVERIFY(emptyCountColor.isValid());
  QVERIFY(connectButton->isHidden());
  QVERIFY(connectDivider->isHidden());

  h.widget.show();
  QApplication::processEvents();

  h.widget.refreshLANPeers();
  QTRY_COMPARE_WITH_TIMEOUT(count->text(), QStringLiteral("2 peers"), 3000);
  QVERIFY(!connectButton->isHidden());
  QVERIFY(!connectDivider->isHidden());
  QVERIFY(connectButton->isCheckable());
  QVERIFY(connectButton->isChecked());
  QVERIFY(CommonUi::styleVariant(connectButton) ==
          CommonUi::StyleVariant::Accent);
  QCOMPARE(connectButton->height(), panel->height() - 2 * CommonUi::scalePx(1));
  const QColor peerCountColor = count->palette().color(QPalette::WindowText);
  QVERIFY(peerCountColor.isValid());
  QVERIFY(peerCountColor != emptyCountColor);
  QVERIFY(panel->rect().contains(dot->mapTo(panel, dot->rect().center())));
  QVERIFY(panel->rect().contains(count->mapTo(panel, count->rect().center())));
  QVERIFY(qAbs(dot->geometry().center().y() - panel->height() / 2) <= 1);
  QVERIFY(qAbs(count->geometry().center().y() - panel->height() / 2) <= 1);
  QVERIFY(qAbs(dot->geometry().center().y() - count->geometry().center().y()) <=
          1);
  QVERIFY(qAbs(connectButton->geometry().center().y() - panel->height() / 2) <=
          2);

  QTest::mouseMove(panel, QPoint(1, 1));
  QTRY_VERIFY_WITH_TIMEOUT(popover->isVisible(), 1000);
  QVERIFY(popover->findChild<QLabel *>()->text().contains(
      QStringLiteral("peer-0 (serving on port 18086)")));
  QVERIFY(popover->findChild<QLabel *>()->text().contains(
      QStringLiteral("peer-1 (not serving)")));

  peerCount = 0;
  h.widget.refreshLANPeers();
  QTRY_COMPARE_WITH_TIMEOUT(count->text(), QStringLiteral("No peers"), 3000);
  QVERIFY(connectButton->isHidden());
  QVERIFY(connectDivider->isHidden());
  QVERIFY(CommonUi::styleVariant(connectButton) ==
          CommonUi::StyleVariant::PanelButton);
}

void WatchlistCoreTest::daemonHealthPollRunsOffTheGuiThread() {
  // Health polling is decoration that runs on a timer, so the widget must not
  // wait for it on the GUI thread; its answer still feeds the issue log.
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler =
      [](const MockHttpServer::Request &request) -> QByteArray {
    if (request.path == "/api/health") {
      return jsonResponse(R"json({
        "status": "ok",
        "skipped_events": 0,
        "jobs": [
          {"name": "tvmaze", "status": "failing",
           "message": "TVmaze request failed: HTTP 503",
           "consecutive_failures": 4, "failing_since": "2020-11-15T04:00:00Z"}
        ]
      })json");
    }
    return QByteArrayLiteral("[]");
  };

  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());
  h.widget.initialize();

  QTRY_VERIFY_WITH_TIMEOUT(h.widget.issueLog()->warningCount() == 1, 5000);
  const CommonUi::IssueEntry issue = h.widget.issueLog()->issues().first();
  QVERIFY(issue.summary.contains(QStringLiteral("TVmaze")));
  QVERIFY(issue.summary.contains(QStringLiteral("4")));
  QVERIFY(issue.detail.contains(QStringLiteral("HTTP 503")));
  QCOMPARE(server.requestCount("GET", "/api/health"), 1);
}

void WatchlistCoreTest::lanServeToggleAsksPeersAndRevertsOnFailure() {
  bool refuse = false;
  int posts = 0;
  bool peerServing = false;
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [&refuse, &posts, &peerServing](
                               const MockHttpServer::Request &request) {
    if (request.method == QStringLiteral("GET") &&
        request.path == QStringLiteral("/api/lan/peers")) {
      const QJsonArray peers{
          QJsonObject{{QStringLiteral("hostname"), QStringLiteral("peer-a")},
                      {QStringLiteral("address"), QStringLiteral("10.0.0.5")},
                      {QStringLiteral("port"), 18086},
                      {QStringLiteral("serving"), peerServing}}};
      return QJsonDocument(peers).toJson(QJsonDocument::Compact);
    }
    if (request.path != "/api/lan/serving") {
      return QByteArrayLiteral("[]");
    }
    ++posts;
    if (refuse) {
      return httpResponse(400, "Bad Request",
                          R"json({"code":"LAN_UNAVAILABLE",
                                  "message":"LAN discovery is not running"})json");
    }
    const QJsonObject input = QJsonDocument::fromJson(request.body).object();
    peerServing = input.value(QStringLiteral("enabled")).toBool();
    return jsonResponse(
        R"json({"hostname":"local-box","serving":false,"port":0,"peer_count":1})json");
  };

  WidgetHarness h(
      [&server](Config &config) { config.watchlistApiUrl = server.apiUrl(); });
  QVERIFY(h.ready());
  h.client->flushPendingRequests();
  MediaItem remote = makeShow("tt_remote_connect_status", "Peer Copy", 1, 1);
  remote.remoteHosts = {QStringLiteral("peer-a")};
  h.loadAndShow({remote}, -1);

  auto *lanCheck = h.control<QPushButton>("watchlistLanConnect");
  h.widget.refreshLANPeers();
  QTRY_VERIFY_WITH_TIMEOUT(!lanCheck->isHidden(), 3000);
  QVERIFY(!lanCheck->isChecked());

  const auto postedEnabled = [&server]() {
    const MockHttpServer::Request request =
        waitForRequest(server, "/api/lan/serving", "POST");
    return QJsonDocument::fromJson(request.body)
        .object()
        .value("enabled")
        .toBool();
  };

  lanCheck->setChecked(true);
  QCOMPARE(postedEnabled(), true);
  QVERIFY(lanCheck->isChecked());
  QTRY_VERIFY_WITH_TIMEOUT(
      h.model
          ->data(h.model->index(rowOf(*h.model, remote.id), 0),
                 WatchlistModel::RemoteAvailabilityRole)
          .toString()
          .startsWith(QStringLiteral("Serving from peer-a")),
      3000);

  lanCheck->setChecked(false);
  QCOMPARE(postedEnabled(), false);
  QVERIFY(!lanCheck->isChecked());

  refuse = true;
  lanCheck->setChecked(true);
  QCOMPARE(postedEnabled(), true);
  QTRY_VERIFY_WITH_TIMEOUT(!lanCheck->isChecked(), 3000);
  QVERIFY(lanCheck->isEnabled());
  QTRY_COMPARE_WITH_TIMEOUT(
      h.model
          ->data(h.model->index(rowOf(*h.model, remote.id), 0),
                 WatchlistModel::RemoteAvailabilityRole)
          .toString(),
      QStringLiteral("Failed connecting to peer-a"), 3000);
  QCOMPARE(posts, 3);
}

void WatchlistCoreTest::lanServeDefaultsOffAndBuildsWebdavUrl() {
  WidgetHarness h;
  QVERIFY(h.ready());

  auto *lanCheck = h.control<QPushButton>("watchlistLanConnect");
  QVERIFY(!lanCheck->isChecked());
  QVERIFY(lanCheck->isHidden());
  QVERIFY(!h.widget.serveOnLAN());

  QCOMPARE(WatchlistLAN::mediaUrl("192.0.2.42", 18086, "tt7000003"),
           QStringLiteral("webdav://192.0.2.42:18086/media/tt7000003/"));
  QCOMPARE(WatchlistLAN::mediaUrl(QString(), 18086, "tt7000003"), QString());
  QCOMPARE(WatchlistLAN::mediaUrl("192.0.2.42", 0, "tt7000003"), QString());
  QCOMPARE(
      WatchlistLAN::mediaUrl("192.0.2.42", 18086, "ol:example novel messiah"),
      QStringLiteral(
          "webdav://192.0.2.42:18086/media/ol%3Aexample%20novel%20messiah/"));
}

void WatchlistCoreTest::filterAndSortByRecentlyWatchedOption() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString mediaDir = h.tempDir.filePath("media");
  MediaItem show1 = makeShow("tt_loc_1", "LocalShow1", 1, 1);
  MediaItem show2 = makeShow("tt_loc_2", "LocalShow2", 1, 1);
  MediaItem show3 = makeShow("tt_loc_3", "LocalShow3", 1, 1);
  MediaItem show4 = makeShow("tt_noloc", "NoLocalShow", 1, 1);
  MediaItem show5 = makeMovie("tt_watched_movie", "Watched Movie", true);
  MediaItem show6 =
      makeMovie("tt_remote_watched", "Remote Marked Watched", true);
  MediaItem show7 = makeShow("tt_remote_unwatched", "Remote Unwatched", 0, 1);

  show1.localPath = mediaDir + "/LocalShow1";
  show2.localPath = mediaDir + "/LocalShow2";
  show3.localPath = mediaDir + "/LocalShow3";
  show5.localPath = mediaDir + "/Watched Movie";
  show1.lastWatchedAt =
      QDateTime::fromString("2020-10-01T10:00:00Z", Qt::ISODate);
  show2.lastWatchedAt =
      QDateTime::fromString("2020-10-05T10:00:00Z", Qt::ISODate);
  show3.lastWatchedAt =
      QDateTime::fromString("2020-10-06T20:54:53Z", Qt::ISODate);
  show5.completedAt =
      QDateTime::fromString("2020-10-16T10:00:00Z", Qt::ISODate);
  show6.completedAt =
      QDateTime::fromString("2020-10-18T10:00:00Z", Qt::ISODate);

  const QList<MediaItem> shows = {show1, show2, show3, show4,
                                  show5, show6, show7};
  WatchlistModel model;
  model.setShows(shows);

  model.setSortByRecentlyWatched(true);
  QVERIFY(model.sortByRecentlyWatched());
  QCOMPARE(model.rowCount(), 5);
  QCOMPARE(idsOf(model), QStringList({"tt_remote_watched", "tt_watched_movie",
                                      "tt_loc_3", "tt_loc_2", "tt_loc_1"}));

  model.setShowLocalOnly(true);
  QCOMPARE(idsOf(model), QStringList({"tt_watched_movie", "tt_loc_3",
                                      "tt_loc_2", "tt_loc_1"}));
  model.setShowLocalOnly(false);

  model.setSortByRecentlyWatched(false);
  QCOMPARE(model.rowCount(), 7);

  auto *localOnlyCheck = h.control<QAbstractButton>("watchlistShowLocalOnly");

  h.loadAndShow(shows, -1, false);
  QCOMPARE(h.list->model()->rowCount(), 7);

  localOnlyCheck->setChecked(true);
  QCOMPARE(h.list->model()->rowCount(), 4);
  localOnlyCheck->setChecked(false);
  QCOMPARE(h.list->model()->rowCount(), 7);
}

void WatchlistCoreTest::dragAndDropReordersWithinCategory() {
  MediaItem s1 = makeShow("tt1", "Show Alpha", 0, 1);
  MediaItem s2 = makeShow("tt2", "Show Beta", 0, 1);
  MediaItem s3 = makeShow("tt3", "Show Gamma", 0, 1);
  s1.addedAt = utcDate(6000);
  s2.addedAt = utcDate(5000);
  s3.addedAt = utcDate(4000);

  MediaItem bl1 = makeShow("tt_bl1", "Backlog One", 1, 2);
  bl1.isBacklog = true;
  bl1.addedAt = utcDate(3000);
  MediaItem bl2 = makeShow("tt_bl2", "Backlog Two", 1, 2);
  bl2.isBacklog = true;
  bl2.addedAt = utcDate(2000);
  MediaItem ns1 = makeNewSeasonShow("tt_ns1", "New Season One", 1, 2);
  ns1.addedAt = utcDate(1000);

  WatchlistModel model;
  installModelTester(&model);
  model.setShows({s1, s2, s3, bl1, bl2, ns1});

  model.setSortByRecentlyWatched(false);
  QCOMPARE(idsOf(model),
           QStringList({"tt_ns1", "tt_bl1", "tt_bl2", "tt1", "tt2", "tt3"}));

  QScopedPointer<QMimeData> mimeBl2(model.mimeData({model.index(2, 0)}));
  QVERIFY(mimeBl2);
  QVERIFY(mimeBl2->hasFormat(QStringLiteral("application/x-watchlist-show")));

  QVERIFY(!model.canDropMimeData(mimeBl2.data(), Qt::MoveAction, 0, 0,
                                 QModelIndex()));
  QVERIFY(!model.canDropMimeData(mimeBl2.data(), Qt::MoveAction, 4, 0,
                                 QModelIndex()));
  QVERIFY(model.canDropMimeData(mimeBl2.data(), Qt::MoveAction, 1, 0,
                                QModelIndex()));

  model.setSortByAddedDate(true);
  QVERIFY(!model.canDropMimeData(mimeBl2.data(), Qt::MoveAction, 1, 0,
                                 QModelIndex()));
  model.setSortByAddedDate(false);

  QSignalSpy orderSpy(&model, &WatchlistModel::customOrderChanged);
  QVERIFY(
      model.dropMimeData(mimeBl2.data(), Qt::MoveAction, 1, 0, QModelIndex()));
  QCOMPARE(orderSpy.count(), 1);
  QCOMPARE(idAt(model, 1), QStringLiteral("tt_bl2"));
  QCOMPARE(idAt(model, 2), QStringLiteral("tt_bl1"));

  QScopedPointer<QMimeData> mimeTt3(model.mimeData({model.index(5, 0)}));
  QVERIFY(
      model.dropMimeData(mimeTt3.data(), Qt::MoveAction, 3, 0, QModelIndex()));
  QCOMPARE(idsOf(model).mid(3), QStringList({"tt3", "tt1", "tt2"}));
}

void WatchlistCoreTest::reorderShowToFirstKeepsCategoryBoundaries() {
  MediaItem first = makeShow("tt_first", "First normal", 0, 1);
  MediaItem second = makeShow("tt_second", "Second normal", 0, 1);
  MediaItem backlog = makeShow("tt_backlog", "Backlog", 1, 2);
  backlog.isBacklog = true;

  WatchlistModel model;
  model.setShows({first, second, backlog});

  model.setSortByRecentlyWatched(false);
  model.setCustomOrder({"tt_backlog", "tt_first", "tt_second"});
  QSignalSpy orderSpy(&model, &WatchlistModel::customOrderChanged);
  QVERIFY(model.reorderShowToFirst("tt_second"));
  QCOMPARE(idsOf(model), QStringList({"tt_backlog", "tt_second", "tt_first"}));
  QCOMPARE(orderSpy.size(), 1);

  model.setSortByAddedDate(true);
  QVERIFY(!model.reorderShowToFirst("tt_first"));
}

void WatchlistCoreTest::customOrderPersistenceAndCategoryPrecedence() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  Config config;
  config.watchlistApiUrl = TestSupport::kOfflineApiUrl;
  config.watchlistDir = tempDir.filePath("watchlist");
  QVERIFY(QDir().mkpath(config.watchlistDir));

  WatchlistClient client(config);
  const QStringList order = {"tt_bl2", "tt_bl1", "tt3", "tt1", "tt2"};
  client.setCustomOrder(order);
  QCOMPARE(client.cachedCustomOrder(), order);

  MediaItem s1 = makeShow("tt1", "Show Alpha", 0, 1);
  MediaItem s2 = makeShow("tt2", "Show Beta", 0, 1);
  MediaItem s3 = makeShow("tt3", "Show Gamma", 0, 1);
  MediaItem bl1 = makeShow("tt_bl1", "Backlog One", 1, 2);
  bl1.isBacklog = true;
  MediaItem bl2 = makeShow("tt_bl2", "Backlog Two", 1, 2);
  bl2.isBacklog = true;
  MediaItem ns1 = makeNewSeasonShow("tt_ns1", "New Season One", 1, 2);

  WatchlistModel model;
  model.setCustomOrder(order);
  model.setShows({s1, s2, s3, bl1, bl2, ns1});

  model.setSortByRecentlyWatched(false);
  QCOMPARE(idsOf(model),
           QStringList({"tt_ns1", "tt_bl2", "tt_bl1", "tt3", "tt1", "tt2"}));
}

void WatchlistCoreTest::caseInsensitiveSessionDeletionAndNotesUpdate() {
  MediaItem show = makeShow("tt_case_show", "Case Show", 1, 1);
  WatchlistModel model;
  installModelTester(&model);
  model.setShows({show});

  model.setSortByRecentlyWatched(false);

  model.updateNotes("TT_CASE_SHOW", "Uppercase note updated");
  QCOMPARE(model.data(model.index(0, 0), WatchlistModel::NotesRole).toString(),
           QStringLiteral("Uppercase note updated"));

  MediaItem upper = makeShow("TT_UPPER_CASE", "Upper Case Show", 1, 1);
  model.setShows({show, upper});

  model.markSessionDeleted("TT_CASE_SHOW");
  model.markSessionDeleted("tt_upper_case");
  QVERIFY(model.isSessionDeleted("tt_case_show"));
  QVERIFY(model
              .data(model.index(rowOf(model, "tt_case_show"), 0),
                    WatchlistModel::IsDeletedRole)
              .toBool());
  QVERIFY(model
              .data(model.index(rowOf(model, "TT_UPPER_CASE"), 0),
                    WatchlistModel::IsDeletedRole)
              .toBool());

  model.clearSessionDeleted("tt_case_show");
  QVERIFY(!model.isSessionDeleted("TT_CASE_SHOW"));
  QVERIFY(
      !model.data(model.index(0, 0), WatchlistModel::IsDeletedRole).toBool());
}

void WatchlistCoreTest::modelSetShowsDeduplicatesIdenticalImdbIds() {
  WatchlistModel model;
  MediaItem first = makeShow("tt_dup_guard", "Show Dup 1", 1, 1);
  first.tags = {QStringLiteral(" Action "), QStringLiteral("ACTION"),
                QString()};
  const MediaItem duplicate = makeShow("TT_DUP_GUARD", "Show Dup 2", 1, 1);
  const QList<MediaItem> input{first, duplicate};

  model.setShows(input);

  model.setSortByRecentlyWatched(false);

  QCOMPARE(model.rowCount(), 1);
  QCOMPARE(model.totalCount(), 1);
  const MediaItem *stored = model.showById(QStringLiteral("TT_DUP_GUARD"));
  QVERIFY(stored);
  QCOMPARE(stored->title, QStringLiteral("Show Dup 1"));
  QCOMPARE(stored->tags, QStringList({QStringLiteral("ACTION")}));
  // Passing a shared input list must not normalize or otherwise mutate the
  // caller's copy.
  QCOMPARE(input.first().tags, first.tags);
}

void WatchlistCoreTest::unindexedTvSeriesWithZeroSeasonsIsNotMovie() {
  ImdbApi api;
  CatalogueController catalogue(nullptr, &api);
  AddShowDialog dialog(&catalogue, {});
  ImdbSearchResult result;
  result.imdbId = "tt23148340";
  result.title = "Crystal Lake";
  result.type = "TV series";
  result.isMovie = false;
  emit api.searchCompleted({result});

  QVERIFY(!dialog.isMovie());

  MediaItem series = makeShow("tt23148340", result.title, 0, 0);
  WatchlistModel model;
  model.setShows({series});

  model.setSortByRecentlyWatched(false);

  QCOMPARE(model.data(model.index(0, 0), WatchlistModel::IsMovieRole).toBool(),
           false);
  QCOMPARE(model.data(model.index(0, 0), WatchlistModel::PriorityRole).toInt(),
           3);
}

void WatchlistCoreTest::unseasonedSeriesDoesNotRenderAsMovie() {
  MediaItem series =
      makeShow("tt23148340", "Crystal Lake", 0, 0,
               CommonUi::Dates::today().addDays(30).toString(Qt::ISODate));
  series.progress.reset();
  series.totalUnits.reset();
  series.nextReleaseUnit = 1;
  QCOMPARE(series.priority(), 1);
  QVERIFY(!series.isMovie());

  MediaItem watchedSeries = series;
  watchedSeries.progress = 1;
  QCOMPARE(watchedSeries.priority(), 4);

  MediaItem startedSeries = series;
  startedSeries.nextReleaseDate.clear();
  startedSeries.nextReleaseUnit.reset();
  startedSeries.totalUnits = 1;
  startedSeries.premiereStartedSeason = 1;
  startedSeries.premiereStartedDate =
      QDateTime::currentDateTimeUtc().date().addDays(-1).toString(Qt::ISODate);
  QCOMPARE(startedSeries.priority(), 1);
  QVERIFY(startedSeries.premiereHasStarted());
  QCOMPARE(startedSeries.premiereSeasonForDisplay(), 1u);
  QVERIFY(!startedSeries.hasNewSeason());

  MediaItem movie = series;
  movie.type = QStringLiteral("movie");
  MediaItem backlogSeries = series;
  backlogSeries.isBacklog = true;
  QCOMPARE(backlogSeries.priority(), 2);

  QCOMPARE(RuleEngine::instance().evaluate(series).badgeText,
           RuleEngine::instance().evaluate(movie).badgeText);
}

void WatchlistCoreTest::seasonGapWithoutMarkerIsAvailableNotStarted() {
  WidgetHarness h;
  auto &widget = h.widget;
  QVERIFY(h.ready());
  RuleEngine::instance().resetToDefaults();
  MediaItem gentlemen = makeShow("tt13210838", "The Gentlemen", 0, 2);
  gentlemen.progress.reset();
  gentlemen.status = "Running";
  QCOMPARE(RuleEngine::instance().evaluate(gentlemen).priority, 3);
  QCOMPARE(gentlemen.priority(), 3);
  QCOMPARE(gentlemen.premiereSeasonForDisplay(), 2u);

  MediaItem girlfriends = makeShow("tt28919914", "Example Series K", 1, 3);
  girlfriends.status = "Ended";
  QVERIFY(!girlfriends.premiereStartedSeason.has_value());
  QCOMPARE(RuleEngine::instance().evaluate(girlfriends).priority, 3);
  QCOMPARE(girlfriends.priority(), 3);

  widget.show();

  auto *client = h.client;
  auto *list = h.list;
  auto *label = widget.findChild<QLabel *>("watchlistSeasons");
  auto *model = h.model;
  QVERIFY(label);
  TestSupport::emitShowsLoaded(*client, {gentlemen, girlfriends});
  QCoreApplication::processEvents();
  widget.setSortByRecentlyWatched(false);

  const auto verifyAvailable = [&](const QString &imdbId,
                                   const QString &expectedLabel) {
    const int row = rowOf(*model, imdbId);
    QVERIFY2(row >= 0, qPrintable(imdbId));
    QCOMPARE(
        model->data(model->index(row, 0), WatchlistModel::PremiereStartedRole)
            .toBool(),
        false);
    list->setCurrentIndex(model->index(row, 0));
    QApplication::processEvents();
    QCOMPARE(label->text(), expectedLabel);
  };

  verifyAvailable(QStringLiteral("tt13210838"),
                  QStringLiteral("Not started yet (Latest aired: S2)"));
  verifyAvailable(QStringLiteral("tt28919914"),
                  QStringLiteral("Watched through S1 (Latest aired: S3)"));
}

void WatchlistCoreTest::
    openedItemMatchesRightPanelAcrossFocusChangesAndNavigation() {
  WidgetHarness h;
  auto &config = h.config;
  auto &widget = h.widget;
  QVERIFY(h.ready());
  QVERIFY(seedPosterCache("tt_sync_1"));
  QVERIFY(seedPosterCache("tt_sync_2"));
  QVERIFY(seedPosterCache("tt_sync_3"));

  MediaItem s1 = makeShow("tt_sync_1", "Alpha Sync", 1, 1);
  MediaItem s2 = makeShow("tt_sync_2", "Beta Sync", 1, 1);
  MediaItem s3 = makeShow("tt_sync_3", "Gamma Sync", 1, 1);
  s1.addedAt = QDateTime::fromMSecsSinceEpoch(3000, QTimeZone::UTC);
  s2.addedAt = QDateTime::fromMSecsSinceEpoch(2000, QTimeZone::UTC);
  s3.addedAt = QDateTime::fromMSecsSinceEpoch(1000, QTimeZone::UTC);

  QVERIFY(writeShowToDir(config.watchlistDir, s1));
  QVERIFY(writeShowToDir(config.watchlistDir, s2));
  QVERIFY(writeShowToDir(config.watchlistDir, s3));

  widget.show();
  QApplication::processEvents();

  auto *list = h.list;
  auto *titleLabel = h.control<QLabel>("watchlistTitle");
  auto *notesEdit = h.control<QPlainTextEdit>("watchlistNotes");
  auto *search = h.control<QLineEdit>("watchlistSearch");
  auto *model = h.model;

  h.loadAndShow({s1, s2, s3}, -1);
  widget.setSortByRecentlyWatched(false);
  QApplication::processEvents();

  QCOMPARE(model->rowCount(), 3);
  QCOMPARE(widget.currentlyOpenedImdbId(), QStringLiteral("tt_sync_1"));
  QCOMPARE(titleLabel->text(), QStringLiteral("Alpha Sync"));
  QCOMPARE(currentId(*list), QStringLiteral("tt_sync_1"));

  auto *delegate = qobject_cast<WatchlistDelegate *>(list->itemDelegate());
  QVERIFY(delegate);
  QCOMPARE(delegate->openedImdbId(), QStringLiteral("tt_sync_1"));

  notesEdit->setFocus();
  QApplication::processEvents();
  QVERIFY(!list->hasFocus());
  QVERIFY(notesEdit->hasFocus());
  QCOMPARE(widget.currentlyOpenedImdbId(), QStringLiteral("tt_sync_1"));
  QCOMPARE(delegate->openedImdbId(), QStringLiteral("tt_sync_1"));
  QCOMPARE(titleLabel->text(), QStringLiteral("Alpha Sync"));

  list->setCurrentIndex(model->index(1, 0));
  QApplication::processEvents();
  QCOMPARE(widget.currentlyOpenedImdbId(), QStringLiteral("tt_sync_2"));
  QCOMPARE(delegate->openedImdbId(), QStringLiteral("tt_sync_2"));
  QCOMPARE(titleLabel->text(), QStringLiteral("Beta Sync"));
  QCOMPARE(currentId(*list), QStringLiteral("tt_sync_2"));

  search->setFocus();
  QApplication::processEvents();
  QVERIFY(!list->hasFocus());
  QVERIFY(search->hasFocus());
  QCOMPARE(widget.currentlyOpenedImdbId(), QStringLiteral("tt_sync_2"));
  QCOMPARE(delegate->openedImdbId(), QStringLiteral("tt_sync_2"));
  QCOMPARE(titleLabel->text(), QStringLiteral("Beta Sync"));

  search->setText("Gamma");
  QTRY_COMPARE(model->rowCount(), 1);
  QCOMPARE(widget.currentlyOpenedImdbId(), QStringLiteral("tt_sync_3"));
  QCOMPARE(delegate->openedImdbId(), QStringLiteral("tt_sync_3"));
  QCOMPARE(titleLabel->text(), QStringLiteral("Gamma Sync"));
  QCOMPARE(currentId(*list), QStringLiteral("tt_sync_3"));

  search->setText("NothingMatchesThis");
  QTRY_COMPARE(model->rowCount(), 0);
  QVERIFY(widget.currentlyOpenedImdbId().isEmpty());
  QVERIFY(delegate->openedImdbId().isEmpty());
  QCOMPARE(titleLabel->text(), QStringLiteral("No title selected"));

  search->clear();
  QTRY_COMPARE(model->rowCount(), 3);
  QVERIFY(!widget.currentlyOpenedImdbId().isEmpty());
  QCOMPARE(widget.currentlyOpenedImdbId(), currentId(*list));
  QCOMPARE(delegate->openedImdbId(), widget.currentlyOpenedImdbId());
  QCOMPARE(titleLabel->text(),
           list->currentIndex().data(WatchlistModel::TitleRole).toString());
}

void WatchlistCoreTest::seasonEpisodeCodeExtraction_data() {
  QTest::addColumn<QString>("path");
  QTest::addColumn<QString>("expected");

  QTest::newRow("dots") << "/media/Show/Show.S01E02.1080p.WEB.mkv" << "S01E02";
  QTest::newRow("compact") << "/media/Show/show_s2e10.mkv" << "S02E10";
  QTest::newRow("spaces") << "/media/Show/Show S03 E04.mkv" << "S03E04";
  QTest::newRow("ep-prefix") << "/media/Show/Show.S01EP05.mkv" << "S01E05";
  QTest::newRow("cross-format") << "/media/Show/Show 1x07.mkv" << "S01E07";
  QTest::newRow("long-form")
      << "/media/Show/Season 4 Episode 12.mkv" << "S04E12";
  QTest::newRow("season-03-dash")
      << "/mnt/example-volume/torrents/[ExampleGroup] Example Series L "
         "S1+S2+S3+OVAs+Movie (BD 1080p) "
         "[Dual-Audio]/[ExampleGroup] Example Series L Season "
         "03/[ExampleGroup] Example Series L Season 03 - "
         "02.mkv"
      << "S03E02";
  QTest::newRow("season-3-dash")
      << "[ExampleGroup] Example Series L Season 3 - 02.mkv" << "S03E02";
  QTest::newRow("season-dot-dash")
      << "[ExampleGroup] Example Series L Season.03 - 02.mkv" << "S03E02";
  QTest::newRow("season-dot-num") << "Date.A.Live.Season.03.02.mkv" << "S03E02";
  QTest::newRow("season-720p-ignored")
      << "Example Series L Season 03 [720p].mkv" << "";
  QTest::newRow("season-year-ignored")
      << "Example Series L Season 03 (2024).mkv" << "";
  QTest::newRow("bracketed")
      << "/media/Show/[Group] Show - [S02E03].mkv" << "S02E03";
  QTest::newRow("film") << "/media/Movies/Example Novel C Part Two (2024).mkv"
                        << "";
  QTest::newRow("special") << "/media/Show/Show Special.mkv" << "";
  QTest::newRow("resolution") << "/media/Show/Show 1920x1080.mkv" << "";
  QTest::newRow("year-only") << "/media/Show/Show.2019.mkv" << "";
  QTest::newRow("folder-only") << "/media/Show/Season 1" << "";
  QTest::newRow("empty") << "" << "";
}

void WatchlistCoreTest::seasonEpisodeCodeExtraction() {
  QFETCH(QString, path);
  QFETCH(QString, expected);
  QCOMPARE(seasonEpisodeCodeFromPath(path), expected);
}

void WatchlistCoreTest::lastWatchedPathComesFromDaemon() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString played = QStringLiteral("/media/Example Series D/ep1.mkv");
  MediaItem remote =
      withPlayback(makeShow("tt_persisted", "Example Series D", 1, 1),
                   "2020-10-24T10:00:00Z", played);
  WatchlistModel model;
  model.setShows({remote});
  QCOMPARE(model.rowCount(), 1);
  QCOMPARE(model.lastWatchedPath("tt_persisted"), played);
  QCOMPARE(model.lastWatchedPath("TT_PERSISTED"), played);
  QVERIFY(model.lastWatchedPath("tt_unknown").isEmpty());

  const QString localPlayed =
      QStringLiteral("/media/Example Series A/Example Series A S02E03.mkv");
  MediaItem local =
      withPlayback(makeShow("tt_from_snapshot", "Example Series A", 2, 3),
                   "2020-10-20T10:00:00Z", localPlayed);
  model.setShows({remote, local});
  QCOMPARE(model.lastWatchedPath("tt_from_snapshot"), localPlayed);
  QCOMPARE(model.lastWatchedPath("tt_persisted"), played);
}

// The daemon stores twenty plays, newest first; the row menu lists five and the
// store's order is what makes "newest" true.
void WatchlistCoreTest::watchHistoryMenuTakesTheNewestFive() {
  const auto entry = [](const QString &path) {
    ViewHistoryEntry play;
    play.path = path;
    play.at = QDateTime::fromMSecsSinceEpoch(1000, QTimeZone::UTC);
    return play;
  };
  QList<ViewHistoryEntry> stored;
  for (int episode = 1; episode <= 7; ++episode) {
    stored.append(
        entry(QStringLiteral("/media/Show S01E0%1.mkv").arg(episode)));
  }
  stored.insert(2, entry(QStringLiteral("   ")));

  const QList<ViewHistoryEntry> newest = WatchHistory::newest(stored);
  QCOMPARE(newest.size(), kMenuHistoryEntries);
  for (int index = 0; index < newest.size(); ++index) {
    QCOMPARE(newest.at(index).path,
             QStringLiteral("/media/Show S01E0%1.mkv").arg(index + 1));
  }
}

void WatchlistCoreTest::watchHistoryTargetResolution_data() {
  using Kind = WatchHistoryTarget::Kind;
  QTest::addColumn<QString>("entry");
  QTest::addColumn<QString>("kind");
  QTest::addColumn<QString>("hash");
  QTest::addColumn<int>("fileId");
  QTest::addColumn<bool>("peerHostsItem");
  QTest::addColumn<int>("expectedKind");
  // Key into the path table below, or empty when nothing may be reopened.
  QTest::addColumn<QString>("expectedPath");

  QTest::newRow("file in a marked folder")
      << "in-root" << "local" << QString() << 0 << false << int(Kind::Local)
      << "in-root";
  QTest::newRow("file outside the marked folders")
      << "outside-root" << "local" << QString() << 0 << false
      << int(Kind::Unavailable) << QString();
  QTest::newRow("vanished file, no peer")
      << "missing" << "local" << QString() << 0 << false
      << int(Kind::Unavailable) << QString();
  QTest::newRow("vanished file a peer hosts")
      << "missing" << "local" << QString() << 0 << true << int(Kind::Remote)
      << "missing";
  QTest::newRow("torrent with its file index")
      << "torrent-path" << "torrent" << "abc123" << 7 << false
      << int(Kind::Torrent) << "torrent-path";
  QTest::newRow("torrent without a file index")
      << "torrent-path" << "torrent" << "abc123" << 0 << false
      << int(Kind::Unavailable) << QString();
  QTest::newRow("torrent without a hash")
      << "torrent-path" << "torrent" << QString() << 4 << false
      << int(Kind::Unavailable) << QString();
  // Both streams lack a kind, but only the one with an identity is a stream.
  QTest::newRow("entry written before kind, with a hash")
      << "torrent-path" << QString() << "abc123" << 5 << false
      << int(Kind::Torrent) << "torrent-path";
  QTest::newRow("entry written before kind, a local path")
      << "in-root" << QString() << QString() << 0 << false << int(Kind::Local)
      << "in-root";
  QTest::newRow("blank path") << "blank" << "local" << QString() << 0 << true
                              << int(Kind::Unavailable) << QString();
}

// A play is offered only where this machine could reopen it: its own marked
// folders, a torrent it can re-add, or a title a discovered peer serves.
void WatchlistCoreTest::watchHistoryTargetResolution() {
  QFETCH(QString, entry);
  QFETCH(QString, kind);
  QFETCH(QString, hash);
  QFETCH(int, fileId);
  QFETCH(bool, peerHostsItem);
  QFETCH(int, expectedKind);
  QFETCH(QString, expectedPath);

  const QString root =
      QDir(tempPath()).filePath(QStringLiteral("History Root"));
  const QString playedHere = root + QStringLiteral("/Show S01E01.mkv");
  const QString playedElsewhere =
      QDir(tempPath()).filePath(QStringLiteral("Elsewhere S01E01.mkv"));
  QVERIFY(writeTestFile(playedHere));
  QVERIFY(writeTestFile(playedElsewhere));

  const QHash<QString, QString> paths{
      {QStringLiteral("in-root"), playedHere},
      {QStringLiteral("outside-root"), playedElsewhere},
      {QStringLiteral("missing"), root + QStringLiteral("/Show S01E09.mkv")},
      {QStringLiteral("torrent-path"),
       QStringLiteral("Season 1/Show S01E02.mkv")},
      {QStringLiteral("blank"), QStringLiteral("   ")}};
  QVERIFY2(paths.contains(entry), qPrintable(entry));

  ViewHistoryEntry play;
  play.path = paths.value(entry);
  play.kind = kind;
  play.hash = hash;
  if (fileId > 0) {
    play.fileId = fileId;
  }
  play.position = 42.5;

  const WatchHistoryTarget target =
      WatchHistory::resolve(play, {root}, peerHostsItem);
  QCOMPARE(int(target.kind), expectedKind);
  // A playable row must name the file it reopens, not merely some path.
  QCOMPARE(target.path,
           expectedPath.isEmpty() ? QString() : paths.value(expectedPath));
  if (target.isPlayable()) {
    QCOMPARE(target.startSeconds, 42.5);
  }
}

void WatchlistCoreTest::serverRefreshReplacesPlaybackPath() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString stored = QStringLiteral("/media/Gone/Stored Show S01E01.mkv");
  MediaItem show = makeShow("tt_stored", "Stored Show", 1, 1);
  show.lastWatchedAt = QDateTime::fromString(
      QStringLiteral("2020-05-01T20:00:00Z"), Qt::ISODate);
  show.lastWatchedPath = stored;

  WatchlistModel model;
  model.setShows({show});

  QCOMPARE(model.lastWatchedPath("tt_stored"), stored);
  model.setSortByRecentlyWatched(true);
  QCOMPARE(model.rowCount(), 1);

  const QString local =
      QStringLiteral("/media/Stored Show/Stored Show S01E02.mkv");
  MediaItem refreshed = withPlayback(makeShow("tt_stored", "Stored Show", 1, 2),
                                     "2020-06-01T20:00:00Z", local);
  model.setShows({refreshed});
  QCOMPARE(model.lastWatchedPath("tt_stored"), local);
}

void WatchlistCoreTest::notePlayedReordersRecentlyWatchedImmediately() {
  WatchlistModel model;
  installModelTester(&model);
  MediaItem earlier = makeShow("tt_note_a", "Earlier Show", 1, 1);
  earlier.lastWatchedAt =
      QDateTime::fromString("2020-11-01T10:00:00Z", Qt::ISODate);
  MediaItem later = makeShow("tt_note_b", "Later Show", 1, 1);
  later.lastWatchedAt =
      QDateTime::fromString("2020-11-02T10:00:00Z", Qt::ISODate);
  MediaItem unplayed = makeShow("tt_note_c", "Never Played", 1, 1);

  model.setShows({earlier, later, unplayed});

  model.setSortByRecentlyWatched(true);
  QVERIFY(model.sortByRecentlyWatched());
  QCOMPARE(idsOf(model), QStringList({"tt_note_b", "tt_note_a"}));

  const QString episode =
      QStringLiteral("/media/Never Played/Never Played S01E01.mkv");
  model.notePlayed("tt_note_c", episode);
  QTRY_COMPARE(idsOf(model),
               QStringList({"tt_note_c", "tt_note_b", "tt_note_a"}));
  QCOMPARE(model.lastWatchedPath("tt_note_c"), episode);

  model.notePlayed(
      "tt_note_a",
      QStringLiteral("/media/Earlier Show/Earlier Show S01E01.mkv"));
  QTRY_COMPARE(idsOf(model),
               QStringList({"tt_note_a", "tt_note_c", "tt_note_b"}));
}

void WatchlistCoreTest::storedPositionOnlyDescribesItsOwnPath() {
  const QString played =
      QStringLiteral("/media/Example Series D/Example Series D S01E02.mkv");
  MediaItem show = makeShow("tt_pair_pos", "Example Series D", 1, 2);
  show.lastWatchedPath = played;
  show.lastWatchedPosition = 1400.0;
  MediaItem legacy = makeShow("tt_pair_legacy", "Example Series D", 1, 2);
  legacy.lastWatchedPath = played;

  WatchlistModel model;
  model.setShows({show, legacy});

  QCOMPARE(model.lastWatchedPosition("tt_pair_pos", played).value_or(-1.0),
           1400.0);
  QCOMPARE(
      model.lastWatchedPosition("TT_PAIR_POS", played + "/").value_or(-1.0),
      1400.0);
  QVERIFY(!model
               .lastWatchedPosition(
                   "tt_pair_pos",
                   QStringLiteral(
                       "/media/Example Series D/Example Series D S01E03.mkv"))
               .has_value());
  QVERIFY(!model.lastWatchedPosition("tt_pair_legacy", played).has_value());
  QVERIFY(!model.lastWatchedPosition("tt_pair_unknown", played).has_value());
}

void WatchlistCoreTest::playbackHistoryFeedsWatchRules() {
  WidgetHarness h;
  QVERIFY(h.ready());

  RuleEngine &engine = RuleEngine::instance();
  engine.resetToDefaults();
  const auto restoreRules =
      qScopeGuard([&engine]() { engine.resetToDefaults(); });

  WatchlistRule watching;
  watching.id = "rule_watching_playback";
  watching.name = "Watching (playback)";
  watching.priority = 1;
  watching.conditions = {{"type", "equals", QStringLiteral("tv")},
                         {"is_completed", "equals", false},
                         {"has_playback_history", "equals", true}};
  watching.badgeText = "WATCHING";
  watching.subtitleTemplate = "In progress  •  last played {last_played}";
  auto rules = engine.rules();
  rules.prepend(watching);
  engine.setRules(rules);

  MediaItem mid = makeShow("tt_mid", "Example Series A", 0, 1);
  mid.lastWatchedAt =
      QDateTime::fromString("2020-10-20T10:00:00Z", Qt::ISODate);
  mid.lastWatchedPath =
      QStringLiteral("/media/Example Series A/Example Series A S01E02.mkv");
  WatchlistModel model;
  model.setShows({mid, makeShow("tt_cold", "Example Series D", 0, 1)});

  model.setSortByRecentlyWatched(false);

  QCOMPARE(idAt(model, 0), QStringLiteral("tt_mid"));
  QCOMPARE(model.data(model.index(0, 0), WatchlistModel::PriorityRole).toInt(),
           1);
  QCOMPARE(model.data(model.index(0, 0), WatchlistModel::EvaluationBadgeRole)
               .toString(),
           QStringLiteral("WATCHING"));
  QCOMPARE(idAt(model, 1), QStringLiteral("tt_cold"));
  QCOMPARE(model.data(model.index(1, 0), WatchlistModel::PriorityRole).toInt(),
           3);
}
void WatchlistCoreTest::openButtonFocusesMediaTreeTarget_data() {
  QTest::addColumn<QString>("imdbId");
  QTest::addColumn<bool>("playedExists");
  QTest::addColumn<bool>("nestedSeason");
  QTest::addColumn<bool>("outsideMarkedRoot");
  QTest::addColumn<bool>("markedRootExists");
  QTest::newRow("existing-played-file")
      << QStringLiteral("tt_open_hist") << true << false << false << false;
  QTest::newRow("nested-played-file")
      << QStringLiteral("tt_open_nested") << true << true << false << false;
  QTest::newRow("deleted-episode-folder-fallback")
      << QStringLiteral("tt_deleted_ep") << false << false << false << false;
  QTest::newRow("missing-series-path-outside-existing-series-root")
      << QStringLiteral("tt_example_outside_existing") << false << false << true
      << true;
  QTest::newRow("missing-series-path-outside-missing-series-root")
      << QStringLiteral("tt_example_outside_missing") << false << false << true
      << false;
}

void WatchlistCoreTest::openButtonFocusesMediaTreeTarget() {
  QFETCH(QString, imdbId);
  QFETCH(bool, playedExists);
  QFETCH(bool, nestedSeason);
  QFETCH(bool, outsideMarkedRoot);
  QFETCH(bool, markedRootExists);

  WidgetHarness h;
  QVERIFY(h.ready());

  const QString mediaDir = outsideMarkedRoot
                               ? h.tempDir.filePath("Downloads/series")
                               : h.tempDir.filePath("Media");
  const QString showDir =
      outsideMarkedRoot
          ? h.tempDir.filePath("Downloads/Example Series K (Season 03) [1080p]")
          : mediaDir + "/Example Series D";
  const QString played =
      outsideMarkedRoot ? showDir + "/Example Series K S03E14v2.mkv"
      : nestedSeason    ? showDir + "/Season 1/Example Series D S01E02.mkv"
                        : showDir + "/Example Series D S01E02.mkv";
  if (outsideMarkedRoot) {
    if (markedRootExists) {
      QVERIFY(QDir().mkpath(mediaDir));
    }
    QVERIFY(!QFileInfo::exists(played));
    QCOMPARE(QFileInfo(mediaDir).isDir(), markedRootExists);
  } else {
    QVERIFY(writeTestFile(
        playedExists ? played : showDir + "/Example Series D S01E01.mkv",
        "episode"));
  }

  const QString title = outsideMarkedRoot ? QStringLiteral("Example Series K")
                                          : QStringLiteral("Example Series D");
  MediaItem show = withPlayback(makeShow(imdbId, title, 1, 2),
                                "2020-10-24T10:00:00Z", played);
  if (!outsideMarkedRoot) {
    show.localPath = showDir;
  }
  TestSupport::emitShowsLoaded(*h.client, {show});
  QCoreApplication::processEvents();
  h.widget.refreshLocalRoots({mediaDir});
  QCoreApplication::processEvents();
  QCOMPARE(h.list->model()->rowCount(), 1);
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  h.widget.show();
  QApplication::processEvents();

  QCOMPARE(h.model->lastWatchedPath(imdbId), played);
  if (outsideMarkedRoot) {
    const MediaItem *loaded = h.model->showById(imdbId);
    QVERIFY(loaded);
    QCOMPARE(h.model->localFolderFor(*loaded), QString());
    QVERIFY(h.model->data(h.model->index(0, 0), WatchlistModel::LocalFolderRole)
                .toString()
                .isEmpty());
    QVERIFY(!clickDelegateOpenButton(h.list));
    QVERIFY(!h.widget.mediaTreePopup());
    return;
  }

  QVERIFY(clickDelegateOpenButton(h.list));

  auto *popup = h.widget.mediaTreePopup();
  QVERIFY(popup);
  QVERIFY(popup->isVisible());
  QCOMPARE(popup->treeWidget()->currentPath(), playedExists ? played : showDir);
  if (playedExists) {
    QCOMPARE(popup->treeWidget()->lastPlayedPath(), played);
  }
}

void WatchlistCoreTest::historyFrameIsLinkOnlyInsideMarkedFolder() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString mediaDir = h.tempDir.filePath("Media");
  const QString keptShowDir = mediaDir + "/Example Series D";
  const QString deletedEpisode = keptShowDir + "/Example Series D S01E02.mkv";
  QVERIFY(
      writeTestFile(keptShowDir + "/Example Series D S01E01.mkv", "episode"));
  QVERIFY(!QFileInfo::exists(deletedEpisode));

  const QString goneShowEpisode = mediaDir + "/Vanished/Vanished S01E01.mkv";
  QVERIFY(!QFileInfo::exists(mediaDir + "/Vanished"));

  TestSupport::emitShowsLoaded(*h.client,
      {withPlayback(makeShow("tt_link_kept", "Example Series D", 1, 2),
                    "2020-10-24T10:00:00Z", deletedEpisode),
       withPlayback(makeShow("tt_link_gone", "Vanished", 1, 1),
                    "2020-10-23T10:00:00Z", goneShowEpisode)});
  QCoreApplication::processEvents();
  h.widget.refreshLocalRoots({mediaDir});
  QCoreApplication::processEvents();
  QCOMPARE(h.list->model()->rowCount(), 2);

  auto *frame = h.widget.findChild<QLabel *>("watchlistLastFrame");
  QVERIFY(frame);
  h.widget.show();
  QApplication::processEvents();

  const auto select = [&](const QString &imdbId) {
    const int row = rowOf(*h.model, imdbId);
    QVERIFY2(row >= 0, qPrintable(imdbId));
    h.list->setCurrentIndex(h.model->index(row, 0));
    QApplication::processEvents();
  };

  select("tt_link_kept");
  // The episode is gone, so the panel names it; the surviving show folder
  // inside the marked root keeps that name a reveal link. Resolution walks the
  // show folder off the GUI thread, so the answer lands on the event loop.
  QTRY_COMPARE_WITH_TIMEOUT(frame->text(), QFileInfo(deletedEpisode).fileName(),
                            3000);
  QVERIFY(frame->isVisible());
  QCOMPARE(frame->cursor().shape(), Qt::PointingHandCursor);
  QTest::mouseClick(frame, Qt::LeftButton);
  auto *popup = h.widget.mediaTreePopup();
  QVERIFY(popup);
  QVERIFY(popup->isVisible());
  QCOMPARE(popup->treeWidget()->currentPath(), keptShowDir);

  popup->hide();
  select("tt_link_gone");
  QTRY_COMPARE_WITH_TIMEOUT(frame->text(),
                            QFileInfo(goneShowEpisode).fileName(), 3000);
  QVERIFY(frame->cursor().shape() != Qt::PointingHandCursor);
  QTest::mouseClick(frame, Qt::LeftButton);
  QVERIFY(!popup->isVisible());
}

void WatchlistCoreTest::historyResolutionRunsOffTheGuiThread() {
  // Relocating a moved episode walks its show folder, and a reveal target
  // canonicalizes every marked root. On a sleeping or synced mount those reads
  // blocked the GUI thread for seconds on each selection, which read as a
  // random five-second freeze while clicking through the list.
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString mediaDir = h.tempDir.filePath("Media");
  const QString recorded = mediaDir + "/Show/Show S01E03.mkv";
  const QString relocated =
      mediaDir + "/Show/Season 1/[Subs] Show - S01E03.mkv";
  QVERIFY(writeDecodableEpisode(relocated));
  QVERIFY(!QFileInfo::exists(recorded));

  MediaItem show = withPlayback(makeShow("tt_thread_history", "Show", 1, 3),
                                "2020-11-06T18:25:42Z", recorded);
  show.localPath = mediaDir + "/Show";
  TestSupport::emitShowsLoaded(*h.client, {show});
  QCoreApplication::processEvents();
  h.widget.refreshLocalRoots({mediaDir});
  QCoreApplication::processEvents();
  QCOMPARE(h.list->model()->rowCount(), 1);

  h.widget.show();
  QApplication::processEvents();

  auto *frame = h.control<QLabel>("watchlistLastFrame");
  h.list->setCurrentIndex(QModelIndex());
  QApplication::processEvents();
  QVERIFY(!frame->isVisible());

  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  QVERIFY(!frame->isVisible());

  QTRY_VERIFY_WITH_TIMEOUT(frame->isVisible(), 3000);
  // The recording has no resume position, so ffmpeg decodes the frame and the
  // panel keeps the play action rather than falling back to naming the file.
  QTRY_VERIFY_WITH_TIMEOUT(!frame->pixmap().isNull(), 3000);
  QCOMPARE(frame->cursor().shape(), Qt::PointingHandCursor);
  QSignalSpy playSpy(&h.widget, &WatchlistWidget::playLocalFileRequested);
  QVERIFY(playSpy.isValid());
  QTest::mouseClick(frame, Qt::LeftButton);
  QCOMPARE(playSpy.count(), 1);
  QCOMPARE(playSpy.first().at(0).toString(), relocated);
}

void WatchlistCoreTest::historyFrameIgnoresAnotherShowsSameEpisode() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString mediaDir = h.tempDir.filePath("Media");
  const QString recorded = mediaDir + "/Example Series A S02E06.mkv";
  const QString otherShow =
      mediaDir + "/series/Haunted Hotel/Haunted Hotel S02E06.mkv";
  QVERIFY(writeTestFile(otherShow, "episode"));
  QVERIFY(!QFileInfo::exists(recorded));

  TestSupport::emitShowsLoaded(*h.client,
      {withPlayback(makeShow("tt_frame_scope", "Example Series A", 2, 2),
                    "2020-11-06T16:36:00Z", recorded, 1248.164)});
  QCoreApplication::processEvents();
  QCOMPARE(h.list->model()->rowCount(), 1);
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  h.widget.show();
  QApplication::processEvents();

  auto *frame = h.widget.findChild<QLabel *>("watchlistLastFrame");
  QVERIFY(frame);
  QTRY_VERIFY_WITH_TIMEOUT(frame->isVisible(), 3000);
  QCOMPARE(frame->text(), QFileInfo(recorded).fileName());
}

void WatchlistCoreTest::historyFrameLinkOpensTreeAtStartup() {
  QTemporaryDir mediaRoot;
  QVERIFY(mediaRoot.isValid());
  const QString played =
      mediaRoot.filePath("Example Series D/Example Series D S01E02.mkv");
  QVERIFY(QDir().mkpath(mediaRoot.filePath("Example Series D")));
  QVERIFY(!QFileInfo::exists(played));

  // A fresh app has no folders pushed to the watchlist yet; both the panel link
  // and the popup have to come from the marked-folders state that is already on
  // disk, so write it before the widget exists.
  const QString statePath = FolderManager::stateFilePath();
  QFile previousState(statePath);
  const bool hadState = previousState.exists();
  QByteArray previousContents;
  if (hadState && previousState.open(QIODevice::ReadOnly)) {
    previousContents = previousState.readAll();
    previousState.close();
  }
  {
    FolderManager folderMgr;
    folderMgr.setAllFolders({mediaRoot.path()});
  }
  const auto restoreState = qScopeGuard([&]() {
    if (hadState) {
      writeTestFile(statePath, previousContents);
    } else {
      QFile::remove(statePath);
    }
  });

  WidgetHarness h;
  QVERIFY(h.ready());

  TestSupport::emitShowsLoaded(*h.client,
      {withPlayback(makeShow("tt_startup_link", "Example Series D", 1, 2),
                    "2020-10-24T10:00:00Z", played)});
  QCoreApplication::processEvents();
  QCOMPARE(h.list->model()->rowCount(), 1);
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  h.widget.show();
  QApplication::processEvents();

  auto *frame = h.widget.findChild<QLabel *>("watchlistLastFrame");
  QVERIFY(frame);
  QTRY_VERIFY_WITH_TIMEOUT(frame->isVisible(), 3000);
  QCOMPARE(frame->text(), QFileInfo(played).fileName());
  QCOMPARE(frame->cursor().shape(), Qt::PointingHandCursor);

  QTest::mouseClick(frame, Qt::LeftButton);
  auto *popup = h.widget.mediaTreePopup();
  QVERIFY(popup);
  QVERIFY(h.widget.isMediaTreePopupVisible());
  QCOMPARE(popup->treeWidget()->currentPath(),
           mediaRoot.filePath("Example Series D"));
}

void WatchlistCoreTest::historyFrameFallbackSurvivesModelRowRebuild() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString mediaDir = h.tempDir.filePath("Media");
  const QString showDir = mediaDir + "/Example Series D";
  const QString played = showDir + "/Example Series D S01E02.mkv";
  QVERIFY(writeTestFile(showDir + "/Example Series D S01E01.mkv", "episode"));
  QVERIFY(!QFileInfo::exists(played));

  TestSupport::emitShowsLoaded(*h.client,
      {withPlayback(makeShow("tt_rebuild_link", "Example Series D", 1, 2),
                    "2020-10-24T10:00:00Z", played)});
  QCoreApplication::processEvents();
  h.widget.refreshLocalRoots({mediaDir});
  QCoreApplication::processEvents();
  QCOMPARE(h.list->model()->rowCount(), 1);

  auto *frame = h.widget.findChild<QLabel *>("watchlistLastFrame");
  QVERIFY(frame);
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  h.widget.show();
  QApplication::processEvents();
  QTRY_COMPARE_WITH_TIMEOUT(frame->text(), QFileInfo(played).fileName(), 3000);
  QTRY_COMPARE_WITH_TIMEOUT(frame->cursor().shape(), Qt::PointingHandCursor,
                            3000);

  h.model->setFilter(QString(), QStringList{});
  QTRY_COMPARE_WITH_TIMEOUT(h.widget.currentlyOpenedImdbId(),
                            QStringLiteral("tt_rebuild_link"), 2000);
  QVERIFY(h.list->currentIndex().isValid());
  QCOMPARE(h.list->currentIndex().data(WatchlistModel::ImdbIdRole).toString(),
           QStringLiteral("tt_rebuild_link"));

  QSignalSpy playSpy(&h.widget, &WatchlistWidget::playLocalFileRequested);
  QVERIFY(playSpy.isValid());
  QTRY_COMPARE_WITH_TIMEOUT(frame->text(), QFileInfo(played).fileName(), 5000);
  QVERIFY(!frame->wordWrap());
  QTest::mouseClick(frame, Qt::LeftButton);
  QCOMPARE(playSpy.count(), 0);
  QVERIFY(h.widget.isMediaTreePopupVisible());
  QCOMPARE(h.widget.mediaTreePopup()->treeWidget()->currentPath(), showDir);
}

void WatchlistCoreTest::historyFrameClickPlaysAFileWhoseFrameFailed() {
  WidgetHarness h;
  QVERIFY(h.ready());
  // The episode exists but its bytes are not video, so ffmpeg cannot render a
  // frame for the panel. The preview is decoration: clicking the label must
  // still play the file instead of opening the media tree.
  const QString played = seedShowWithPlayedEpisode(h, "tt_frame_failed");
  QVERIFY(!played.isEmpty());

  auto *frame = h.control<QLabel>("watchlistLastFrame");
  QTRY_COMPARE_WITH_TIMEOUT(frame->text(), QFileInfo(played).fileName(), 5000);
  QVERIFY(!frame->wordWrap());
  QVERIFY(frame->fontMetrics().horizontalAdvance(frame->text()) <=
          frame->contentsRect().width());
  QCOMPARE(frame->cursor().shape(), Qt::PointingHandCursor);

  QSignalSpy playSpy(&h.widget, &WatchlistWidget::playLocalFileRequested);
  QVERIFY(playSpy.isValid());
  QTest::mouseClick(frame, Qt::LeftButton);
  QCOMPARE(playSpy.count(), 1);
  QCOMPARE(playSpy.first().at(0).toString(), played);
  QCOMPARE(playSpy.first().at(1).toString(), QStringLiteral("tt_frame_failed"));
  QVERIFY(!h.widget.isMediaTreePopupVisible());
}

void WatchlistCoreTest::
    historyFramePreviewRetriesWhenTheResumePositionIsEmpty() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString mediaDir = h.tempDir.filePath("Media");
  const QString showDir =
      mediaDir + "/[ExampleGroup] Example Series L Season 03";
  const QString played =
      showDir + "/[ExampleGroup] Example Series L Season 03 - 02.mkv";
  QVERIFY(writeTestFile(played, "episode"));

  // A player reports the end of the file as the last position, and a seek there
  // has no frame left to decode (the real S03E02 does exactly this at 1421.084
  // of 1421.097). ffmpeg is stubbed to return nothing for that one position and
  // a still for any other, so the retry is what makes the preview appear.
  const QString binDir = h.tempDir.filePath("bin");
  QVERIFY(QDir().mkpath(binDir));
  const QString seekLog = h.tempDir.filePath("seeks.log");
  const QString ffmpeg = binDir + QStringLiteral("/ffmpeg");
  QVERIFY(writeTestFile(
      ffmpeg,
      QStringLiteral(
          "#!/bin/sh\necho \"$5\" >> '%1'\n"
          "if [ \"$5\" = \"1421.084\" ]; then exit 0; fi\n"
          "base64 -d <<'EOF'\n"
          "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+"
          "M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==\n"
          "EOF\n")
          .arg(seekLog)
          .toUtf8()));
  QFile ffmpegScript(ffmpeg);
  QVERIFY(ffmpegScript.setPermissions(QFileDevice::ReadOwner |
                                      QFileDevice::WriteOwner |
                                      QFileDevice::ExeOwner));
  const QByteArray previousPath = qgetenv("PATH");
  const auto restorePath =
      qScopeGuard([&previousPath]() { qputenv("PATH", previousPath); });
  qputenv("PATH", binDir.toUtf8() + ':' + previousPath);

  MediaItem show =
      withPlayback(makeShow("tt_frame_retry", "Example Series F", 1, 2),
                   "2020-11-18T14:50:56Z", played, 1421.084);
  show.localPath = showDir;
  TestSupport::emitShowsLoaded(*h.client, {show});
  QCoreApplication::processEvents();
  h.widget.refreshLocalRoots({mediaDir});
  QCoreApplication::processEvents();
  QCOMPARE(h.list->model()->rowCount(), 1);
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  h.widget.show();
  QApplication::processEvents();

  auto *frame = h.control<QLabel>("watchlistLastFrame");
  QTRY_VERIFY_WITH_TIMEOUT(!frame->pixmap().isNull(), 5000);
  QVERIFY(frame->text().isEmpty());
  QCOMPARE(frame->cursor().shape(), Qt::PointingHandCursor);

  QFile log(seekLog);
  QVERIFY(log.open(QIODevice::ReadOnly));
  const QStringList seeks =
      QString::fromUtf8(log.readAll()).split('\n', Qt::SkipEmptyParts);
  QVERIFY2(seeks.size() >= 2, qPrintable(seeks.join(", ")));
  QCOMPARE(seeks.first(), QStringLiteral("1421.084"));
  QVERIFY2(std::any_of(seeks.cbegin(), seeks.cend(),
                       [](const QString &seek) {
                         return std::abs(seek.toDouble() - 1416.084) < 0.01;
                       }),
           qPrintable(seeks.join(", ")));

  QSignalSpy playSpy(&h.widget, &WatchlistWidget::playLocalFileRequested);
  QVERIFY(playSpy.isValid());
  QTest::mouseClick(frame, Qt::LeftButton);
  QCOMPARE(playSpy.count(), 1);
  QCOMPARE(playSpy.first().at(1).toString(), QStringLiteral("tt_frame_retry"));
  QVERIFY(!h.widget.isMediaTreePopupVisible());
}

void WatchlistCoreTest::deleteKeyInTreeKeepsWatchlistItem() {
  WidgetHarness h;
  QVERIFY(h.ready());
  const QString played = seedShowWithPlayedEpisode(h, "tt_tree_delete");
  QVERIFY(!played.isEmpty());

  QVERIFY(clickDelegateOpenButton(h.list));
  auto *popup = h.widget.mediaTreePopup();
  QVERIFY(popup);
  QVERIFY(popup->isVisible());
  MediaTreeWidget *tree = popup->treeWidget();
  QCOMPARE(tree->currentPath(), played);

  QStringList prompts;
  tree->setDeleteConfirmation([&prompts](const QString &path) {
    prompts.append(path);
    return true;
  });
  QTest::keyClick(tree->treeView(), Qt::Key_Delete);

  QVERIFY(!QFileInfo::exists(played));
  QCOMPARE(prompts.size(), 1);
  QCOMPARE(prompts.first(), played);
  QCOMPARE(h.list->model()->rowCount(), 1);
  QVERIFY(h.model->showById(QStringLiteral("tt_tree_delete")));
  QVERIFY(!h.model->isSessionDeleted(QStringLiteral("tt_tree_delete")));
}

void WatchlistCoreTest::mediaTreePopupUsesShowTitlesForReleaseFolders() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString mediaDir = h.tempDir.filePath("Media");
  const QString release =
      mediaDir + "/[ExampleGroup] Example Series D (2025) S01 [1080p]";
  const QString extras = release + "/Extras";
  const QString played = release + "/Example Series D S01E02.mkv";
  const QString extraFile = extras + "/behind the scenes.mkv";
  QVERIFY(writeTestFile(played, "episode"));
  QVERIFY(writeTestFile(extraFile, "extra"));

  MediaItem show =
      withPlayback(makeShow("tt_tree_label", "Example Series D", 1, 2),
                   "2020-10-24T10:00:00Z", played);
  show.localPath = release;
  TestSupport::emitShowsLoaded(*h.client, {show});
  QCoreApplication::processEvents();
  h.widget.refreshLocalRoots({mediaDir});
  QCoreApplication::processEvents();
  QCOMPARE(h.list->model()->rowCount(), 1);
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  h.widget.show();
  QCoreApplication::processEvents();

  QVERIFY(clickDelegateOpenButton(h.list));
  auto *popup = h.widget.mediaTreePopup();
  QVERIFY(popup);
  QVERIFY(popup->isVisible());
  MediaTreeWidget *tree = popup->treeWidget();
  QCOMPARE(tree->currentPath(), played);

  const QModelIndex root = tree->model()->index(0, 0);
  QVERIFY(root.isValid());
  QCOMPARE(root.data(Qt::DisplayRole).toString(), QStringLiteral("Media"));
  const QModelIndex releaseIndex = tree->model()->index(0, 0, root);
  QVERIFY(releaseIndex.isValid());
  QCOMPARE(releaseIndex.data(Qt::DisplayRole).toString(),
           QStringLiteral("Example Series D"));
  QCOMPARE(releaseIndex.data(MediaTreeModel::FullPathRole).toString(), release);
  QCOMPARE(tree->model()->indexForPath(extras).data(Qt::DisplayRole).toString(),
           QStringLiteral("Extras"));
  QCOMPARE(tree->model()->indexForPath(played).data(Qt::DisplayRole).toString(),
           QStringLiteral("Example Series D S01E02.mkv"));

  tree->setDeleteConfirmation([](const QString &) { return true; });
  QTest::keyClick(tree->treeView(), Qt::Key_Delete);
  QVERIFY(!QFileInfo::exists(played));
  QVERIFY(QFileInfo::exists(extraFile));
  QVERIFY(QFileInfo::exists(release));
  QCOMPARE(
      tree->model()->indexForPath(release).data(Qt::DisplayRole).toString(),
      QStringLiteral("Example Series D"));
}

void WatchlistCoreTest::escapeClosesMediaTreePopup() {
  WidgetHarness h;
  QVERIFY(h.ready());
  QVERIFY(!seedShowWithPlayedEpisode(h, "tt_popup_escape").isEmpty());

  QVERIFY(clickDelegateOpenButton(h.list));
  auto *popup = h.widget.mediaTreePopup();
  QVERIFY(popup);
  QVERIFY(popup->isVisible());

  // Escape reaches the popup itself (the window handler uses closePopup()).
  QTest::keyClick(popup->treeWidget()->treeView(), Qt::Key_Escape);
  QVERIFY(!popup->isVisible());
  QVERIFY(!h.widget.isMediaTreePopupVisible());
  QVERIFY(!h.widget.closeMediaTreePopup());

  QVERIFY(clickDelegateOpenButton(h.list));
  QVERIFY(h.widget.isMediaTreePopupVisible());
  QVERIFY(h.widget.closeMediaTreePopup());
  QVERIFY(!popup->isVisible());
}

void WatchlistCoreTest::playingFromMediaTreeClosesPopup() {
  WidgetHarness h;
  QVERIFY(h.ready());
  const QString played = seedShowWithPlayedEpisode(h, "tt_popup_play");
  QVERIFY(!played.isEmpty());

  QVERIFY(clickDelegateOpenButton(h.list));
  auto *popup = h.widget.mediaTreePopup();
  QVERIFY(popup);
  QVERIFY(popup->isVisible());
  MediaTreeWidget *tree = popup->treeWidget();
  QSignalSpy activated(tree, &MediaTreeWidget::mediaActivated);

  QTest::keyClick(tree->treeView(), Qt::Key_Return);
  QCOMPARE(activated.count(), 1);
  QCOMPARE(activated.first().at(0).toString(), played);
  QVERIFY(!popup->isVisible());
  QCOMPARE(tree->lastPlayedPath(), played);
}

void WatchlistCoreTest::detailsPanelShowsViewHistoryAndFrameActions() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString mediaDir = h.tempDir.filePath("Media");
  const QString episodePath =
      mediaDir + "/Example Series N/Example Series N S02E07.mkv";
  const QString filmPath = mediaDir + "/Films/Example Novel C Part Two.mkv";
  const QString deletedPath =
      mediaDir + "/Example Series A/Example Series A S01E01.mkv";
  QVERIFY(writeTestFile(episodePath, "episode"));
  QVERIFY(writeTestFile(filmPath, "film"));
  QVERIFY(!QFileInfo::exists(deletedPath));

  const auto withHistory = [](MediaItem item, const QString &watchedAt,
                              const QString &path) {
    item = withPlayback(item, watchedAt, path);
    ViewHistoryEntry entry;
    entry.path = path;
    entry.at = QDateTime::fromString(watchedAt, Qt::ISODate);
    entry.kind = QStringLiteral("local");
    item.viewHistory = {entry};
    return item;
  };

  h.loadAndShow(
      {withHistory(makeShow("tt_history_ui", "Example Series N", 2, 7),
                   "2020-10-24T10:00:00Z", episodePath),
       withHistory(
           makeMovie("tt_history_film", "Example Novel C Part Two", true),
           "2020-10-22T10:00:00Z", filmPath),
       withHistory(makeShow("tt_history_gone", "Example Series A", 1, 1),
                   "2020-10-23T10:00:00Z", deletedPath)},
      -1, false);
  h.widget.refreshLocalRoots({mediaDir});
  h.client->flushPendingRequests();
  QCoreApplication::processEvents();
  QCOMPARE(h.list->model()->rowCount(), 3);

  auto *details = h.widget.findChild<ItemDetailsWidget *>();
  QVERIFY(details);
  auto *historyButton = h.control<QPushButton>("watchlistHistory");
  auto *frame = h.control<QLabel>("watchlistLastFrame");
  QVERIFY(historyButton);
  h.widget.show();

  QSignalSpy playSpy(&h.widget, &WatchlistWidget::playLocalFileRequested);
  QVERIFY(playSpy.isValid());

  const auto select = [&](const QString &imdbId) {
    const int row = rowOf(*h.model, imdbId);
    QVERIFY2(row >= 0, qPrintable(imdbId));
    h.list->setCurrentIndex(h.model->index(row, 0));
    QApplication::processEvents();
  };

  struct ActionCase {
    const char *id;
    QString historyEntry;
    QString historyButtonText;
    bool historyHidden;
    bool historyPlayable;
    Qt::CursorShape cursor;
    QString playedPath;
  };
  const QList<ActionCase> cases = {
      {"tt_history_ui", QStringLiteral("Example Series N S02E07.mkv"),
       QStringLiteral("S02E07"), false, true, Qt::PointingHandCursor,
       episodePath},
      {"tt_history_film", QStringLiteral("Example Novel C Part Two.mkv"),
       QStringLiteral("S??E??"), false, true, Qt::PointingHandCursor, filmPath},
      {"tt_history_gone", QStringLiteral("Example Series A S01E01.mkv"),
       QStringLiteral("S01E01"), false, false, Qt::ArrowCursor, QString()}};

  for (const auto &tc : cases) {
    select(QString::fromLatin1(tc.id));
    QCOMPARE(historyButton->isHidden(), tc.historyHidden);
    QCOMPARE(historyButton->text(), tc.historyButtonText);
    if (!tc.historyHidden) {
      QTest::mouseClick(historyButton, Qt::LeftButton);
      QApplication::processEvents();
      QMenu *history = details->watchHistoryMenu();
      QVERIFY(history);
      QVERIFY(history->toolTipsVisible());
      const QList<QAction *> rows = history->actions();
      QCOMPARE(rows.size(), 1);
      QCOMPARE(rows.first()->text(), tc.historyEntry);
      QCOMPARE(rows.first()->isEnabled(), tc.historyPlayable);
      QVERIFY(!rows.first()->icon().isNull());
      history->close();
    }
    QTRY_VERIFY_WITH_TIMEOUT(frame->isVisible(), 3000);
    if (tc.cursor == Qt::PointingHandCursor) {
      QCOMPARE(frame->cursor().shape(), tc.cursor);
    }
    QTest::mouseClick(frame, Qt::LeftButton);
    if (!tc.playedPath.isEmpty()) {
      QCOMPARE(playSpy.count(), 1);
      QCOMPARE(playSpy.takeFirst().at(0).toString(), tc.playedPath);
    } else {
      QCOMPARE(playSpy.count(), 0);
    }
    QVERIFY(!h.widget.isMediaTreePopupVisible());
  }

  h.list->setCurrentIndex(QModelIndex());
  QApplication::processEvents();
  QVERIFY(frame->isHidden());
  QVERIFY(historyButton->isHidden());
  QTest::mouseClick(frame, Qt::LeftButton);
  QCOMPARE(playSpy.count(), 0);
  QVERIFY(!h.widget.isMediaTreePopupVisible());
}

void WatchlistCoreTest::detailsPanelPlaysRelocatedHistoryPath() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString mediaDir = h.tempDir.filePath("Media");
  const QString recorded = mediaDir + "/Old Name/Season 1/Old Name S01E09.mkv";
  const QString showDir = mediaDir + "/Example Series I";
  const QString relocated =
      showDir +
      "/Season 1 (random string)/[ExampleGroup] Example Series E - S01E09.mkv";
  QVERIFY(writeDecodableEpisode(relocated));
  QVERIFY(!QFileInfo::exists(recorded));

  // No resume position: a still image only yields a frame at offset 0, and a
  // failed extraction swaps the play action for a reveal. The position the play
  // action carries is covered by enterPlaysResolvedEpisode().
  MediaItem show =
      withPlayback(makeShow("tt_relocated_details", "Example Series I", 1, 9),
                   "2020-11-06T18:25:42Z", recorded);
  show.localPath = showDir;
  TestSupport::emitShowsLoaded(*h.client, {show});
  QCoreApplication::processEvents();
  h.widget.refreshLocalRoots({mediaDir});
  QCoreApplication::processEvents();
  QCOMPARE(h.list->model()->rowCount(), 1);
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  h.widget.show();
  QApplication::processEvents();

  auto *frame = h.control<QLabel>("watchlistLastFrame");
  // Relocating the recorded file walks the show folder off the GUI thread.
  QTRY_VERIFY_WITH_TIMEOUT(frame->isVisible(), 3000);
  QTRY_VERIFY_WITH_TIMEOUT(!frame->pixmap().isNull(), 3000);

  QSignalSpy playSpy(&h.widget, &WatchlistWidget::playLocalFileRequested);
  QVERIFY(playSpy.isValid());
  QTest::mouseClick(frame, Qt::LeftButton);
  QCOMPARE(playSpy.count(), 1);
  const QList<QVariant> args = playSpy.takeFirst();
  QCOMPARE(args.at(0).toString(), relocated);
  QCOMPARE(args.at(1).toString(), QStringLiteral("tt_relocated_details"));
}

void WatchlistCoreTest::enterPlaysResolvedEpisode_data() {
  QTest::addColumn<QString>("itemId");
  QTest::addColumn<QString>("title");
  QTest::addColumn<QStringList>("existingRelPaths");
  QTest::addColumn<QString>("recordedRelPath");
  QTest::addColumn<QString>("localFolderRel");
  QTest::addColumn<bool>("refreshMarkedRoots");
  QTest::addColumn<double>("recordedPosition");
  QTest::addColumn<QString>("mpvLogLine");
  QTest::addColumn<QString>("ffprobeJson");
  QTest::addColumn<bool>("pressInSearch");
  QTest::addColumn<QString>("expectedTargetRel");
  QTest::addColumn<double>("expectedStartSeconds");

  const QString wbEp2 =
      QStringLiteral("Example Series D/Example Series D S01E02.mkv");
  const QString wbEp3 =
      QStringLiteral("Example Series D/Example Series D S01E03.mkv");
  const QString polarDir = QStringLiteral("Example Series I");
  const QString polarEp2 =
      QStringLiteral("Example Series I/Season 1 (random string)/S01E02.mkv");
  const QString polarEp3 =
      QStringLiteral("Example Series I/Season 1 (random string)/S01E03.mkv");
  const QString oldEp2 =
      QStringLiteral("Old Name/Season 1/Old Name S01E02.mkv");
  const QString lomDir = QStringLiteral(
      "[ExampleGroup] Example Series C S01 [1440p EAC3 AV1][Dual Audio]");
  const QString lomEp2 =
      lomDir + QStringLiteral("/Season 01/[ExampleGroup] Example Series C "
                              "S01E02 [1440p EAC3 AV1][Dual Audio].mkv");
  const QString lomEp3 =
      lomDir + QStringLiteral("/Season 01/[ExampleGroup] Example Series C "
                              "S01E03 [1440p EAC3 AV1][Dual Audio].mkv");
  // Cover filenames with an explicit season folder and with only a season code.
  const QString dalDir =
      QStringLiteral("[ExampleGroup] Example Series L Season 03");
  const QString dalEp1 =
      dalDir +
      QStringLiteral("/[ExampleGroup] Example Series L Season 03 - 01.mkv");
  const QString dalEp2 =
      dalDir +
      QStringLiteral("/[ExampleGroup] Example Series L Season 03 - 02.mkv");
  const QString dalEp3 =
      dalDir +
      QStringLiteral("/[ExampleGroup] Example Series L Season 03 - 03.mkv");
  const QString dalShortEp1 =
      dalDir + QStringLiteral("/[ExampleGroup] Example Series L S03 - 01.mkv");
  const QString dalShortEp2 =
      dalDir + QStringLiteral("/[ExampleGroup] Example Series L S03 - 02.mkv");
  const QString dalShortEp3 =
      dalDir + QStringLiteral("/[ExampleGroup] Example Series L S03 - 03.mkv");
  // Synthetic ffprobe output ends just after the recorded stop and has a short
  // final chapter, exercising the near-end credits classifier.
  const QString epilogueFfprobeJson = QStringLiteral(
      R"({"format":{"duration":"1421.097000"},"chapters":[{"start_time":"0.000000","end_time":"106.023000","tags":{"title":"Prologue"}},{"start_time":"106.023000","end_time":"206.998000","tags":{"title":"Opening"}},{"start_time":"206.998000","end_time":"747.914000","tags":{"title":"Part A"}},{"start_time":"747.914000","end_time":"1324.990000","tags":{"title":"Part B"}},{"start_time":"1324.990000","end_time":"1414.997000","tags":{"title":"Ending"}},{"start_time":"1414.997000","end_time":"1419.960000","tags":{"title":"Epilogue"}}]})");
  // The same tail chapter under a name that means nothing to the classifier.
  const QString namedTailFfprobeJson = QStringLiteral(
      R"({"format":{"duration":"1421.097000"},"chapters":[{"start_time":"0.000000","end_time":"1324.990000","tags":{"title":"Part A"}},{"start_time":"1324.990000","end_time":"1414.997000","tags":{"title":"Ending"}},{"start_time":"1414.997000","end_time":"1419.960000","tags":{"title":"Tag"}}]})");

  const QString creditsFfprobeJson = QStringLiteral(
      R"({"chapters":[{"start_time":"0.000000","end_time":"1300.000000","tags":{"title":"Chapter 01"}},{"start_time":"1300.000000","end_time":"1433.620000","tags":{"title":"End Credits"}}]})");
  const QString chapterCreditsEp2 = QStringLiteral(
      "Example Series H S02/Example Series H S02E02 Episode Two.mkv");
  const QString chapterCreditsEp3 = QStringLiteral(
      "Example Series H S02/Example Series H S02E03 Episode Three.mkv");
  const QString chapterCreditsFfprobeJson = QStringLiteral(
      R"({"format":{"duration":"2651.456000"},"chapters":[{"start_time":"2586.000000","end_time":"2651.456000","tags":{"title":"Credits"}}]})");
  const QString durationFfprobeJson =
      QStringLiteral(R"({"format":{"duration":"2142.000000"},"chapters":[]})");

  QTest::newRow("recorded-file")
      << "tt9900003" << "Example Series D" << QStringList{wbEp2} << wbEp2 << ""
      << true << -1.0 << "" << "" << false << wbEp2 << 0.0;
  QTest::newRow("in-search-box")
      << "tt9900004" << "Example Series D" << QStringList{wbEp2} << wbEp2 << ""
      << true << -1.0 << "" << "" << true << wbEp2 << 0.0;
  QTest::newRow("next-episode-at-credits-from-log")
      << "tt9900005" << "Example Series D" << QStringList{wbEp2, wbEp3} << wbEp2
      << "" << true << -1.0
      << "[Thursday/January 02/01/2020 23:44:55] %1 | length=1433.62 | "
         "time=1400\n"
      << creditsFfprobeJson << false << wbEp3 << 0.0;
  QTest::newRow("stopped-at-start-of-credits-chapter")
      << "tt7000005" << "Example Series H"
      << QStringList{chapterCreditsEp2, chapterCreditsEp3} << chapterCreditsEp2
      << "" << true << 2586.2 << "" << chapterCreditsFfprobeJson << false
      << chapterCreditsEp3 << 0.0;
  QTest::newRow("next-episode-with-trimmed-history")
      << "tt9900006" << "Example Series D" << QStringList{wbEp2, wbEp3} << wbEp2
      << "" << false << 1400.0
      << "[Friday/January 03/01/2020 08:00:00] /media/Other/Other S01E01.mkv | "
         "length=60 | "
         "time=59\n"
      << creditsFfprobeJson << false << wbEp3 << 0.0;
  QTest::newRow("resumes-from-reported-position")
      << "tt_resume_reported" << "Example Series D" << QStringList{wbEp2}
      << wbEp2 << "" << true << 944.944
      << "[Friday/January 03/01/2020 18:25:52] %1 | length=1432.021 | "
         "time=928.219\n"
      << "" << false << wbEp2 << 944.944;
  QTest::newRow("resumes-relocated-after-rename")
      << "tt_resume_renamed" << polarDir << QStringList{polarEp2} << oldEp2
      << polarDir << true << 944.944 << "" << "" << false << polarEp2
      << 944.944;
  QTest::newRow("next-episode-at-credits-after-rename")
      << "tt_next_renamed" << polarDir << QStringList{polarEp2, polarEp3}
      << oldEp2 << polarDir << true << 1400.0 << "" << creditsFfprobeJson
      << false << polarEp3 << 0.0;
  QTest::newRow("near-end-past-duration-without-chapters")
      << "tt7000002" << "Example Series C" << QStringList{lomEp2, lomEp3}
      << lomEp2 << lomDir << true << 2142.072 << "" << durationFfprobeJson
      << false << lomEp3 << 0.0;
  QTest::newRow("near-end-within-one-second-without-chapters")
      << "tt7000002" << "Example Series C" << QStringList{lomEp2, lomEp3}
      << lomEp2 << lomDir << true << 2141.2 << "" << durationFfprobeJson
      << false << lomEp3 << 0.0;
  QTest::newRow("before-last-second-without-chapters")
      << "tt7000002" << "Example Series C" << QStringList{lomEp2, lomEp3}
      << lomEp2 << lomDir << true << 2140.5 << "" << durationFfprobeJson
      << false << lomEp2 << 2140.5;
  // The reported stop: 1421.084 of a 1421.097 file, so playback was at the end
  // and the play action moves on to the next episode.
  QTest::newRow("next-episode-from-last-millisecond-of-file")
      << "tt7000004" << "Example Series F"
      << QStringList{dalEp1, dalEp2, dalEp3} << dalEp2 << "" << true << 1421.084
      << "" << epilogueFfprobeJson << false << dalEp3 << 0.0;
  QTest::newRow("next-episode-from-last-millisecond-with-season-code-names")
      << "tt7000004" << "Example Series F"
      << QStringList{dalShortEp1, dalShortEp2, dalShortEp3} << dalShortEp2 << ""
      << true << 1421.084 << "" << epilogueFfprobeJson << false << dalShortEp3
      << 0.0;
  // Inside the short final chapter the episode is over even though nothing in
  // its title says "credits" or "ending".
  QTest::newRow(
      "next-episode-inside-a-short-final-chapter-without-a-known-name")
      << "tt7000004" << "Example Series F"
      << QStringList{dalEp1, dalEp2, dalEp3} << dalEp2 << "" << true << 1416.0
      << "" << namedTailFfprobeJson << false << dalEp3 << 0.0;
  QTest::newRow("next-episode-inside-the-short-epilogue-chapter")
      << "tt7000004" << "Example Series F"
      << QStringList{dalEp1, dalEp2, dalEp3} << dalEp2 << "" << true << 1416.0
      << "" << epilogueFfprobeJson << false << dalEp3 << 0.0;
  // The same chapters mid-episode: resuming keeps the recorded file.
  QTest::newRow("resumes-inside-the-episode-before-the-ending-chapters")
      << "tt7000004" << "Example Series F"
      << QStringList{dalEp1, dalEp2, dalEp3} << dalEp2 << "" << true << 1100.0
      << "" << epilogueFfprobeJson << false << dalEp2 << 1100.0;
  // A long final chapter is ordinary content: keep playing the recorded file.
  QTest::newRow("resumes-inside-a-long-final-chapter")
      << "tt7000004" << "Example Series F"
      << QStringList{dalEp1, dalEp2, dalEp3} << dalEp2 << "" << true << 1380.0
      << ""
      << QStringLiteral(
             R"({"format":{"duration":"1800.000000"},"chapters":[{"start_time":"0.000000","end_time":"1324.990000","tags":{"title":"Part A"}},{"start_time":"1324.990000","end_time":"1790.000000","tags":{"title":"Finale"}}]})")
      << false << dalEp2 << 1380.0;
}

void WatchlistCoreTest::enterPlaysResolvedEpisode() {
  QFETCH(QString, itemId);
  QFETCH(QString, title);
  QFETCH(QStringList, existingRelPaths);
  QFETCH(QString, recordedRelPath);
  QFETCH(QString, localFolderRel);
  QFETCH(bool, refreshMarkedRoots);
  QFETCH(double, recordedPosition);
  QFETCH(QString, mpvLogLine);
  QFETCH(QString, ffprobeJson);
  QFETCH(bool, pressInSearch);
  QFETCH(QString, expectedTargetRel);
  QFETCH(double, expectedStartSeconds);

  WidgetHarness h;
  QVERIFY(h.ready());

  const QString mediaDir = h.tempDir.filePath("Media");
  for (const QString &rel : existingRelPaths) {
    QVERIFY(writeTestFile(mediaDir + '/' + rel, "episode"));
  }
  const QString recordedPath = mediaDir + '/' + recordedRelPath;

  const QByteArray previousPath = qgetenv("PATH");
  const auto restorePath =
      qScopeGuard([&previousPath]() { qputenv("PATH", previousPath); });
  if (!ffprobeJson.isEmpty()) {
    const QString binDir = h.tempDir.filePath("bin");
    const QString ffprobe = binDir + QStringLiteral("/ffprobe");
    QVERIFY(writeTestFile(ffprobe,
                          QStringLiteral("#!/bin/sh\ncat <<'EOF'\n%1\nEOF\n")
                              .arg(ffprobeJson)
                              .toUtf8()));
    QFile script(ffprobe);
    QVERIFY(script.setPermissions(QFileDevice::ReadOwner |
                                  QFileDevice::WriteOwner |
                                  QFileDevice::ExeOwner));
    qputenv("PATH", binDir.toUtf8() + ':' + previousPath);
  }

  MediaItem show = makeShow(itemId, title, 1, 2);
  if (!localFolderRel.isEmpty()) {
    show.localPath = mediaDir + '/' + localFolderRel;
  }
  const std::optional<double> pos =
      recordedPosition >= 0.0 ? std::optional<double>(recordedPosition)
                              : std::nullopt;
  if (refreshMarkedRoots) {
    show = withPlayback(show, "2020-11-06T18:25:42Z", recordedPath, pos);
    TestSupport::emitShowsLoaded(*h.client, {show});
    QCoreApplication::processEvents();
    h.widget.refreshLocalRoots({mediaDir});
    QCoreApplication::processEvents();
  } else {
    show.lastWatchedAt =
        QDateTime::fromString("2020-11-05T23:44:55Z", Qt::ISODate);
    show.lastWatchedPath = recordedPath;
    show.lastWatchedPosition = pos;
    TestSupport::emitShowsLoaded(*h.client, {show});
    QCoreApplication::processEvents();
  }

  QCOMPARE(h.list->model()->rowCount(), 1);
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  h.widget.show();
  QApplication::processEvents();

  const QString logPath = PlaybackResolver::defaultHistoryLogPath();
  const auto removeLog =
      qScopeGuard([&logPath, hasLog = !mpvLogLine.isEmpty()]() {
        if (hasLog) {
          QFile::remove(logPath);
        }
      });
  if (!mpvLogLine.isEmpty()) {
    const QString line =
        mpvLogLine.contains("%1") ? mpvLogLine.arg(recordedPath) : mpvLogLine;
    QVERIFY(writeTestFile(logPath, line.toUtf8()));
  }

  QWidget *focusTarget =
      pressInSearch
          ? static_cast<QWidget *>(h.control<QLineEdit>("watchlistSearch"))
          : static_cast<QWidget *>(h.list);
  if (pressInSearch) {
    focusTarget->setFocus();
    QApplication::processEvents();
  }

  QSignalSpy playSpy(&h.widget, &WatchlistWidget::playLocalFileRequested);
  QVERIFY(playSpy.isValid());
  QTest::keyClick(focusTarget, Qt::Key_Return);

  QCOMPARE(playSpy.count(), 1);
  const QList<QVariant> args = playSpy.takeFirst();
  QCOMPARE(args.at(0).toString(), mediaDir + '/' + expectedTargetRel);
  QCOMPARE(args.at(1).toString(), itemId);
  QCOMPARE(args.at(2).toDouble(), expectedStartSeconds);
}

namespace {

/// A stub ffprobe, so the credits rules see the payload a test names.
bool writeStubFfprobe(const QString &binDir, const QByteArray &payload,
                      int sleepMs = 0) {
  if (!QDir().mkpath(binDir)) {
    return false;
  }
  const QString path = binDir + QStringLiteral("/ffprobe");
  QByteArray script = QByteArrayLiteral("#!/bin/sh\n");
  if (sleepMs > 0) {
    script += QByteArrayLiteral("sleep ") +
              QByteArray::number(sleepMs / 1000.0, 'f', 3) + '\n';
  }
  script += QByteArrayLiteral("cat <<'EOF'\n") + payload +
            QByteArrayLiteral("\nEOF\n");
  if (!writeTestFile(path, script)) {
    return false;
  }
  QFile file(path);
  return file.setPermissions(QFileDevice::ReadOwner |
                             QFileDevice::WriteOwner | QFileDevice::ExeOwner);
}

/// One mock server acting as both daemon and serving peer.
struct PlayablePeer {
  MockHttpServer server;
  QTemporaryDir mediaDir;
  QString peerFolder;
  QString relative;
  QString recorded;
  int port = 0;

  QByteArray itemBody() const {
    return QJsonDocument(QJsonObject{{"id", "tt_remote_only"},
                                     {"local_path", peerFolder}})
        .toJson(QJsonDocument::Compact);
  }
  QString expectedUrl(const QString &path) const {
    return QStringLiteral("http://127.0.0.1:%1/media/tt_remote_only/")
               .arg(port) +
           path;
  }
};

} // namespace

// A remote-only title previews and resumes the peer's file, reporting its path.
void WatchlistCoreTest::lanRemoteTitlePreviewsAndPlaysThePeerFile() {
  PlayablePeer peer;
  QVERIFY(peer.server.listen(QHostAddress::LocalHost, 0));
  QVERIFY(peer.mediaDir.isValid());
  peer.peerFolder = peer.mediaDir.filePath(QStringLiteral("Example Series L"));
  peer.relative = QStringLiteral(
      "Season 03/[ExampleGroup] Example Series L S03E05 [1080p].mkv");
  peer.recorded = peer.peerFolder + QLatin1Char('/') + peer.relative;
  peer.port = peer.server.serverPort();

  MediaItem remoteOnly = makeShow(QStringLiteral("tt_remote_only"),
                                  QStringLiteral("Example Series L"), 1, 5);
  remoteOnly.remoteHosts = {QStringLiteral("remote-box")};
  remoteOnly = withPlayback(remoteOnly, QStringLiteral("2020-10-24T10:00:00Z"),
                            peer.recorded, 300.0);

  const QByteArray itemList =
      QJsonDocument(QJsonArray{remoteOnly.toJsonObject()})
          .toJson(QJsonDocument::Compact);
  peer.server.responseHandler = [&peer, itemList](
                                    const MockHttpServer::Request &request) {
    if (request.path == QStringLiteral("/api/lan/peers")) {
      return QByteArrayLiteral(
                 R"json([{"hostname":"remote-box","address":"127.0.0.1","port":)json") +
             QByteArray::number(peer.port) +
             QByteArrayLiteral(R"json(,"serving":true}])json");
    }
    if (request.path == QStringLiteral("/api/items/tt_remote_only")) {
      return peer.itemBody();
    }
    if (request.path.startsWith(QStringLiteral("/api/items"))) {
      return itemList;
    }
    return QByteArrayLiteral("[]");
  };

  // No chapters or duration: the recorded episode plays at its position.
  const QString binDir = peer.mediaDir.filePath(QStringLiteral("bin"));
  QVERIFY(writeStubFfprobe(
      binDir,
      QByteArrayLiteral("{\"format\":{\"duration\":\"0\"},\"chapters\":[]}")));
  const QByteArray previousPath = qgetenv("PATH");
  qputenv("PATH", binDir.toUtf8() + ':' + previousPath);
  const auto restorePath =
      qScopeGuard([previousPath]() { qputenv("PATH", previousPath); });

  WidgetHarness h([&peer](Config &config) {
    config.watchlistApiUrl = peer.server.apiUrl();
  });
  QVERIFY(h.ready());
  h.client->flushPendingRequests();
  TestSupport::emitShowsLoaded(*h.client, {remoteOnly});
  QCoreApplication::processEvents();
  h.widget.refreshLocalRoots({h.tempDir.filePath(QStringLiteral("Media"))});
  h.client->flushPendingRequests();
  QCoreApplication::processEvents();
  h.widget.setSortByRecentlyWatched(false);
  QCOMPARE(h.list->model()->rowCount(), 1);
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  h.widget.show();
  QApplication::processEvents();

  const QString expectedUrl = peer.expectedUrl(QStringLiteral(
      "Season%2003/%5BExampleGroup%5D%20Example%20Series%20L%20S03E05%20"
      "%5B1080p%5D.mkv"));

  QTRY_COMPARE_WITH_TIMEOUT(h.widget.detailsWidget()->frameStreamPath(),
                            expectedUrl, 5000);

  QSignalSpy remoteSpy(&h.widget, &WatchlistWidget::remotePlayRequested);
  QSignalSpy localSpy(&h.widget, &WatchlistWidget::playLocalFileRequested);
  QVERIFY(QMetaObject::invokeMethod(&h.widget, "playSelectedMedia"));
  QTRY_COMPARE_WITH_TIMEOUT(remoteSpy.count(), 1, 5000);
  QVERIFY(localSpy.isEmpty());

  const QList<QVariant> args = remoteSpy.takeFirst();
  QCOMPARE(args.at(0).toString(), expectedUrl);
  QCOMPARE(args.at(1).toString(), peer.recorded);
  QCOMPARE(args.at(2).toString(), QStringLiteral("tt_remote_only"));
  QCOMPARE(args.at(3).toDouble(), 300.0);
  QCOMPARE(args.at(4).toString(), QString());
  QCOMPARE(args.at(5).toString(), QString());
}

// Stopping in the credits advances within the peer's folder, as a local file
// does.
void WatchlistCoreTest::lanRemoteTitleAdvancesToTheNextEpisodeAtCredits() {
  PlayablePeer peer;
  QVERIFY(peer.server.listen(QHostAddress::LocalHost, 0));
  QVERIFY(peer.mediaDir.isValid());
  peer.peerFolder = peer.mediaDir.filePath(QStringLiteral("Example Series L"));
  peer.relative = QStringLiteral(
      "Season 03/[ExampleGroup] Example Series L S03E05 [1080p].mkv");
  peer.recorded = peer.peerFolder + QLatin1Char('/') + peer.relative;
  peer.port = peer.server.serverPort();

  MediaItem remoteOnly = makeShow(QStringLiteral("tt_remote_only"),
                                  QStringLiteral("Example Series L"), 1, 5);
  remoteOnly.remoteHosts = {QStringLiteral("remote-box")};
  remoteOnly = withPlayback(remoteOnly, QStringLiteral("2020-10-24T10:00:00Z"),
                            peer.recorded, 1350.0);

  const QByteArray listing = QByteArrayLiteral(
      "<?xml version=\"1.0\"?><D:multistatus xmlns:D=\"DAV:\">"
      "<D:response><D:href>/media/tt_remote_only/Season%2003/</D:href>"
      "<D:propstat><D:prop><D:displayname>[ExampleGroup] Example Series L "
      "S03E05 [1080p].mkv"
      "</D:displayname></D:prop></D:propstat></D:response>"
      "<D:response><D:href>/media/tt_remote_only/Season%2003/e06.mkv</D:href>"
      "<D:propstat><D:prop><D:displayname>[ExampleGroup] Example Series L "
      "S03E06 [1080p].mkv"
      "</D:displayname></D:prop></D:propstat></D:response>"
      "<D:response><D:href>/media/tt_remote_only/Season%2003/e07.mkv</D:href>"
      "<D:propstat><D:prop><D:displayname>[ExampleGroup] Example Series L "
      "S03E07 [1080p].mkv"
      "</D:displayname></D:prop></D:propstat></D:response>"
      "</D:multistatus>");
  const QByteArray itemList =
      QJsonDocument(QJsonArray{remoteOnly.toJsonObject()})
          .toJson(QJsonDocument::Compact);
  peer.server.responseHandler = [&peer, itemList, listing](
                                    const MockHttpServer::Request &request) {
    if (request.path == QStringLiteral("/api/lan/peers")) {
      return QByteArrayLiteral(
                 R"json([{"hostname":"remote-box","address":"127.0.0.1","port":)json") +
             QByteArray::number(peer.port) +
             QByteArrayLiteral(R"json(,"serving":true}])json");
    }
    if (request.path == QStringLiteral("/api/items/tt_remote_only")) {
      return peer.itemBody();
    }
    if (request.path.startsWith(QStringLiteral("/media/"))) {
      return listing;
    }
    if (request.path.startsWith(QStringLiteral("/api/items"))) {
      return itemList;
    }
    return QByteArrayLiteral("[]");
  };

  const QString binDir = peer.mediaDir.filePath(QStringLiteral("bin"));
  QVERIFY(writeStubFfprobe(
      binDir, QByteArrayLiteral(
                  "{\"format\":{\"duration\":\"1433.620000\"},\"chapters\":["
                  "{\"start_time\":\"1300.000000\",\"end_time\":"
                  "\"1400.000000\",\"tags\":{\"title\":\"ED\"}}]}")));
  const QByteArray previousPath = qgetenv("PATH");
  qputenv("PATH", binDir.toUtf8() + ':' + previousPath);
  const auto restorePath =
      qScopeGuard([previousPath]() { qputenv("PATH", previousPath); });

  WidgetHarness h([&peer](Config &config) {
    config.watchlistApiUrl = peer.server.apiUrl();
  });
  QVERIFY(h.ready());
  h.client->flushPendingRequests();
  TestSupport::emitShowsLoaded(*h.client, {remoteOnly});
  QCoreApplication::processEvents();
  h.widget.refreshLocalRoots({h.tempDir.filePath(QStringLiteral("Media"))});
  h.client->flushPendingRequests();
  QCoreApplication::processEvents();
  h.widget.setSortByRecentlyWatched(false);
  QCOMPARE(h.list->model()->rowCount(), 1);
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  h.widget.show();
  QApplication::processEvents();

  QSignalSpy remoteSpy(&h.widget, &WatchlistWidget::remotePlayRequested);
  QVERIFY(QMetaObject::invokeMethod(&h.widget, "playSelectedMedia"));
  QTRY_COMPARE_WITH_TIMEOUT(remoteSpy.count(), 1, 5000);

  const QList<QVariant> args = remoteSpy.takeFirst();
  QCOMPARE(args.at(0).toString(),
           peer.expectedUrl(QStringLiteral(
               "Season%2003/%5BExampleGroup%5D%20Example%20Series%20L%20"
               "S03E06%20%5B1080p%5D.mkv")));
  QCOMPARE(
      args.at(1).toString(),
      peer.peerFolder +
          QStringLiteral(
              "/Season 03/[ExampleGroup] Example Series L S03E06 [1080p].mkv"));
  QCOMPARE(args.at(3).toDouble(), 0.0);
  QCOMPARE(args.at(4).toString(),
           peer.expectedUrl(QStringLiteral(
               "Season%2003/%5BExampleGroup%5D%20Example%20Series%20L%20"
               "S03E07%20%5B1080p%5D.mkv")));
  QCOMPARE(
      args.at(5).toString(),
      peer.peerFolder +
          QStringLiteral(
              "/Season 03/[ExampleGroup] Example Series L S03E07 [1080p].mkv"));
  QCOMPARE(peer.server.requestCount(
               QStringLiteral("PROPFIND"),
               QStringLiteral("/media/tt_remote_only/Season%2003/")),
           1);
}

// A peer's copy can have lost the episode this host recorded: mymedia streams
// the nearest one the peer lists instead of handing mpv a URL that 404s.
void WatchlistCoreTest::
    lanRemoteTitlePlaysThePeersEpisodeWhenTheRecordedOneIsGone() {
  PlayablePeer peer;
  QVERIFY(peer.server.listen(QHostAddress::LocalHost, 0));
  QVERIFY(peer.mediaDir.isValid());
  peer.peerFolder = peer.mediaDir.filePath(QStringLiteral("Kill la Kill"));
  peer.relative = QStringLiteral(
      "Season 1/Kill La Kill - S01E07 - A Loser I Can't Hate.mkv");
  peer.recorded = peer.peerFolder + QLatin1Char('/') + peer.relative;
  peer.port = peer.server.serverPort();

  MediaItem remoteOnly = makeShow(QStringLiteral("tt_remote_only"),
                                  QStringLiteral("Kill la Kill"), 1, 1);
  remoteOnly.remoteHosts = {QStringLiteral("remote-box")};
  remoteOnly = withPlayback(remoteOnly, QStringLiteral("2020-10-24T10:00:00Z"),
                            peer.recorded, 300.0);

  const QByteArray listing = QByteArrayLiteral(
      "<?xml version=\"1.0\"?><D:multistatus xmlns:D=\"DAV:\">"
      "<D:response><D:propstat><D:prop><D:displayname>Season 1</D:displayname>"
      "</D:prop></D:propstat></D:response>"
      "<D:response><D:propstat><D:prop><D:displayname>Kill La Kill - S01E08 - "
      "Wipe My Own "
      "Tears.mkv</D:displayname></D:prop></D:propstat></D:response>"
      "<D:response><D:propstat><D:prop><D:displayname>Kill La Kill - S01E09 - "
      "A Once In A "
      "Lifetime Chance.mkv</D:displayname></D:prop></D:propstat></D:response>"
      "</D:multistatus>");
  const QByteArray itemList =
      QJsonDocument(QJsonArray{remoteOnly.toJsonObject()})
          .toJson(QJsonDocument::Compact);
  peer.server.responseHandler = [&peer, itemList, listing](
                                    const MockHttpServer::Request &request) {
    if (request.path == QStringLiteral("/api/lan/peers")) {
      return QByteArrayLiteral(
                 R"json([{"hostname":"remote-box","address":"127.0.0.1","port":)json") +
             QByteArray::number(peer.port) +
             QByteArrayLiteral(R"json(,"serving":true}])json");
    }
    if (request.path == QStringLiteral("/api/items/tt_remote_only")) {
      return peer.itemBody();
    }
    if (request.path.startsWith(QStringLiteral("/media/"))) {
      return listing;
    }
    if (request.path.startsWith(QStringLiteral("/api/items"))) {
      return itemList;
    }
    return QByteArrayLiteral("[]");
  };

  // No chapters and no duration: the position alone cannot finish the episode.
  const QString binDir = peer.mediaDir.filePath(QStringLiteral("bin"));
  QVERIFY(writeStubFfprobe(
      binDir,
      QByteArrayLiteral("{\"format\":{\"duration\":\"0\"},\"chapters\":[]}")));
  const QByteArray previousPath = qgetenv("PATH");
  qputenv("PATH", binDir.toUtf8() + ':' + previousPath);
  const auto restorePath =
      qScopeGuard([previousPath]() { qputenv("PATH", previousPath); });

  WidgetHarness h([&peer](Config &config) {
    config.watchlistApiUrl = peer.server.apiUrl();
  });
  QVERIFY(h.ready());
  h.client->flushPendingRequests();
  TestSupport::emitShowsLoaded(*h.client, {remoteOnly});
  QCoreApplication::processEvents();
  h.widget.refreshLocalRoots({h.tempDir.filePath(QStringLiteral("Media"))});
  h.client->flushPendingRequests();
  QCoreApplication::processEvents();
  h.widget.setSortByRecentlyWatched(false);
  QCOMPARE(h.list->model()->rowCount(), 1);
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  h.widget.show();
  QApplication::processEvents();

  QSignalSpy remoteSpy(&h.widget, &WatchlistWidget::remotePlayRequested);
  QVERIFY(QMetaObject::invokeMethod(&h.widget, "playSelectedMedia"));
  QTRY_COMPARE_WITH_TIMEOUT(remoteSpy.count(), 1, 5000);

  const QList<QVariant> args = remoteSpy.takeFirst();
  const QString expectedRelative =
      QStringLiteral("Season 1/Kill La Kill - S01E08 - Wipe My Own Tears.mkv");
  QCOMPARE(args.at(0).toString(),
           peer.expectedUrl(QStringLiteral(
               "Season%201/Kill%20La%20Kill%20-%20S01E08%20-%20Wipe%20"
               "My%20Own%20Tears.mkv")));
  QCOMPARE(args.at(1).toString(),
           peer.peerFolder + QLatin1Char('/') + expectedRelative);
  QCOMPARE(args.at(3).toDouble(), 0.0);
  QCOMPARE(args.at(4).toString(),
           peer.expectedUrl(QStringLiteral(
               "Season%201/Kill%20La%20Kill%20-%20S01E09%20-%20A%20"
               "Once%20In%20A%20Lifetime%20Chance.mkv")));
  QCOMPARE(args.at(5).toString(),
           peer.peerFolder + QStringLiteral("/Season 1/Kill La Kill - S01E09 - "
                                            "A Once In A Lifetime Chance.mkv"));
  // One listing decided the name: the episode the history names was never asked
  // for.
  QCOMPARE(peer.server.requestCount(
               QStringLiteral("PROPFIND"),
               QStringLiteral("/media/tt_remote_only/Season%201/")),
           1);
}

// The credits probe runs ffprobe over the peer URL. Keep it off the GUI thread
// so a slow network probe cannot freeze the whole window while the player opens.
void WatchlistCoreTest::lanRemotePlaybackProbeDoesNotBlockGuiThread() {
  PlayablePeer peer;
  QVERIFY(peer.server.listen(QHostAddress::LocalHost, 0));
  QVERIFY(peer.mediaDir.isValid());
  peer.peerFolder = peer.mediaDir.filePath(QStringLiteral("Example Series L"));
  peer.relative = QStringLiteral("Season 03/Example Series L S03E05.mkv");
  peer.recorded = peer.peerFolder + QLatin1Char('/') + peer.relative;
  peer.port = peer.server.serverPort();

  MediaItem remoteOnly = makeShow(QStringLiteral("tt_remote_only"),
                                  QStringLiteral("Example Series L"), 1, 5);
  remoteOnly.remoteHosts = {QStringLiteral("remote-box")};
  remoteOnly = withPlayback(remoteOnly, QStringLiteral("2020-10-24T10:00:00Z"),
                            peer.recorded, 300.0);

  const QByteArray itemList =
      QJsonDocument(QJsonArray{remoteOnly.toJsonObject()})
          .toJson(QJsonDocument::Compact);
  peer.server.responseHandler = [&peer, itemList](
                                    const MockHttpServer::Request &request) {
    if (request.path == QStringLiteral("/api/lan/peers")) {
      return QByteArrayLiteral(
                 R"json([{"hostname":"remote-box","address":"127.0.0.1","port":)json") +
             QByteArray::number(peer.port) +
             QByteArrayLiteral(R"json(,"serving":true}])json");
    }
    if (request.path == QStringLiteral("/api/items/tt_remote_only")) {
      return peer.itemBody();
    }
    if (request.path.startsWith(QStringLiteral("/api/items"))) {
      return itemList;
    }
    return QByteArrayLiteral("[]");
  };

  const QString binDir = peer.mediaDir.filePath(QStringLiteral("bin"));
  QVERIFY(writeStubFfprobe(
      binDir,
      QByteArrayLiteral("{\"format\":{\"duration\":\"0\"},\"chapters\":[]}"),
      800));
  const QByteArray previousPath = qgetenv("PATH");
  qputenv("PATH", binDir.toUtf8() + ':' + previousPath);
  const auto restorePath =
      qScopeGuard([previousPath]() { qputenv("PATH", previousPath); });

  WidgetHarness h([&peer](Config &config) {
    config.watchlistApiUrl = peer.server.apiUrl();
  });
  QVERIFY(h.ready());
  h.client->flushPendingRequests();
  TestSupport::emitShowsLoaded(*h.client, {remoteOnly});
  QCoreApplication::processEvents();
  h.widget.refreshLocalRoots({h.tempDir.filePath(QStringLiteral("Media"))});
  h.client->flushPendingRequests();
  QCoreApplication::processEvents();
  h.widget.setSortByRecentlyWatched(false);
  QCOMPARE(h.list->model()->rowCount(), 1);
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  h.widget.show();
  QApplication::processEvents();

  QElapsedTimer tickTimer;
  tickTimer.start();
  qint64 maxTickGapMs = 0;
  int ticks = 0;
  QTimer heartbeat;
  heartbeat.setInterval(20);
  connect(&heartbeat, &QTimer::timeout, &h.widget, [&]() {
    maxTickGapMs = std::max(maxTickGapMs, tickTimer.restart());
    ++ticks;
  });
  heartbeat.start();

  QSignalSpy remoteSpy(&h.widget, &WatchlistWidget::remotePlayRequested);
  QVERIFY(QMetaObject::invokeMethod(&h.widget, "playSelectedMedia"));
  QTRY_COMPARE_WITH_TIMEOUT(remoteSpy.count(), 1, 5000);
  heartbeat.stop();

  QVERIFY2(ticks > 0, "the event loop never ran while resolving remote playback");
  QVERIFY2(maxTickGapMs < 500,
           qPrintable(QStringLiteral("GUI thread stalled for %1 ms during ffprobe")
                          .arg(maxTickGapMs)));
  const QList<QVariant> args = remoteSpy.takeFirst();
  QCOMPARE(args.at(1).toString(), peer.recorded);
  QCOMPARE(args.at(3).toDouble(), 300.0);
}

// A history entry recorded against the peer's own path reopens that copy,
// keeping the stored position for the file it names.
void WatchlistCoreTest::lanRemoteHistoryEntryPlaysAtPeerCopy() {
  PlayablePeer peer;
  QVERIFY(peer.server.listen(QHostAddress::LocalHost, 0));
  QVERIFY(peer.mediaDir.isValid());
  peer.peerFolder = peer.mediaDir.filePath(QStringLiteral("Example Series L"));
  peer.relative = QStringLiteral("Season 03/Example Series L S03E05.mkv");
  peer.recorded = peer.peerFolder + QLatin1Char('/') + peer.relative;
  peer.port = peer.server.serverPort();

  ViewHistoryEntry history;
  history.path = peer.recorded;
  history.at = QDateTime(QDate(2026, 1, 1), QTime(0, 30), QTimeZone::UTC);
  history.kind = QStringLiteral("local");
  history.hostname = QStringLiteral("host-a");
  history.position = 124.0;

  MediaItem remoteOnly = makeShow(QStringLiteral("tt_remote_only"),
                                  QStringLiteral("Example Series L"), 1, 5);
  remoteOnly.remoteHosts = {QStringLiteral("remote-box")};
  remoteOnly.viewHistory = {history};

  const QByteArray itemList =
      QJsonDocument(QJsonArray{remoteOnly.toJsonObject()})
          .toJson(QJsonDocument::Compact);
  peer.server.responseHandler = [&peer, itemList](
                                    const MockHttpServer::Request &request) {
    if (request.path == QStringLiteral("/api/lan/peers")) {
      return QByteArrayLiteral(
                 R"json([{"hostname":"remote-box","address":"127.0.0.1","port":)json") +
             QByteArray::number(peer.port) +
             QByteArrayLiteral(R"json(,"serving":true}])json");
    }
    if (request.path == QStringLiteral("/api/items/tt_remote_only")) {
      return peer.itemBody();
    }
    if (request.path.startsWith(QStringLiteral("/api/items"))) {
      return itemList;
    }
    return QByteArrayLiteral("[]");
  };

  const QString binDir = peer.mediaDir.filePath(QStringLiteral("bin"));
  QVERIFY(writeStubFfprobe(
      binDir,
      QByteArrayLiteral("{\"format\":{\"duration\":\"0\"},\"chapters\":[]}")));
  const QByteArray previousPath = qgetenv("PATH");
  qputenv("PATH", binDir.toUtf8() + ':' + previousPath);
  const auto restorePath =
      qScopeGuard([previousPath]() { qputenv("PATH", previousPath); });

  WidgetHarness h([&peer](Config &config) {
    config.watchlistApiUrl = peer.server.apiUrl();
  });
  QVERIFY(h.ready());
  h.client->flushPendingRequests();
  TestSupport::emitShowsLoaded(*h.client, {remoteOnly});
  QCoreApplication::processEvents();
  h.widget.refreshLocalRoots({h.tempDir.filePath(QStringLiteral("Media"))});
  h.client->flushPendingRequests();
  QCoreApplication::processEvents();
  h.widget.setSortByRecentlyWatched(false);
  QCOMPARE(h.list->model()->rowCount(), 1);
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  h.widget.show();
  QApplication::processEvents();

  auto *details = h.widget.findChild<ItemDetailsWidget *>();
  QVERIFY(details);
  auto *historyButton = details->watchHistoryButton();
  QVERIFY(historyButton);
  QVERIFY(!historyButton->isHidden());
  QTest::mouseClick(historyButton, Qt::LeftButton);
  QApplication::processEvents();
  QMenu *menu = details->watchHistoryMenu();
  QVERIFY(menu);
  QCOMPARE(menu->actions().size(), 1);
  QAction *row = menu->actions().first();
  QVERIFY(row->isEnabled());

  QSignalSpy remoteSpy(&h.widget, &WatchlistWidget::remotePlayRequested);
  row->trigger();
  QTRY_COMPARE_WITH_TIMEOUT(remoteSpy.count(), 1, 5000);
  const QList<QVariant> args = remoteSpy.takeFirst();
  QCOMPARE(args.at(0).toString(),
           peer.expectedUrl(QStringLiteral("Season%2003/Example%20Series%20L%20S03E05.mkv")));
  QCOMPARE(args.at(1).toString(), peer.recorded);
  QCOMPARE(args.at(2).toString(), QStringLiteral("tt_remote_only"));
  QCOMPARE(args.at(3).toDouble(), 124.0);
  menu->close();
}

// A title kept only on a peer has no local folder: "Show media tree" opens the
// tree that host serves over WebDAV instead of an empty local one.
void WatchlistCoreTest::lanShowMediaTreeBrowsesThePeersFolder() {
  PlayablePeer peer;
  QVERIFY(peer.server.listen(QHostAddress::LocalHost, 0));
  QVERIFY(peer.mediaDir.isValid());
  peer.peerFolder = peer.mediaDir.filePath(QStringLiteral("Example Series L"));
  peer.relative = QStringLiteral(
      "Season 03/[ExampleGroup] Example Series L S03E05 [1080p].mkv");
  peer.recorded = peer.peerFolder + QLatin1Char('/') + peer.relative;
  peer.port = peer.server.serverPort();

  MediaItem remoteOnly = makeShow(QStringLiteral("tt_remote_only"),
                                  QStringLiteral("Example Series L"), 1, 5);
  remoteOnly.remoteHosts = {QStringLiteral("remote-box")};
  remoteOnly = withPlayback(remoteOnly, QStringLiteral("2020-10-24T10:00:00Z"),
                            peer.recorded, 300.0);

  const QByteArray itemList =
      QJsonDocument(QJsonArray{remoteOnly.toJsonObject()})
          .toJson(QJsonDocument::Compact);
  peer.server.responseHandler = [&peer, itemList](
                                    const MockHttpServer::Request &request) {
    if (request.path == QStringLiteral("/api/lan/peers")) {
      return QByteArrayLiteral(
                 R"json([{"hostname":"remote-box","address":"127.0.0.1","port":)json") +
             QByteArray::number(peer.port) +
             QByteArrayLiteral(R"json(,"serving":true}])json");
    }
    if (request.path == QStringLiteral("/api/items/tt_remote_only")) {
      return peer.itemBody();
    }
    if (request.path.startsWith(QStringLiteral("/api/items"))) {
      return itemList;
    }
    return QByteArrayLiteral("[]");
  };

  WidgetHarness h([&peer](Config &config) {
    config.watchlistApiUrl = peer.server.apiUrl();
  });
  QVERIFY(h.ready());
  h.client->flushPendingRequests();
  TestSupport::emitShowsLoaded(*h.client, {remoteOnly});
  QCoreApplication::processEvents();
  h.widget.setSortByRecentlyWatched(false);
  QCOMPARE(h.list->model()->rowCount(), 1);

  QSignalSpy browseSpy(&h.widget, &WatchlistWidget::openRemoteFolderRequested);
  QMenu *menu =
      h.widget.buildRowMenu(h.list, h.list->model()->index(0, 0), true);
  QAction *action = actionNamed(menu, QStringLiteral("Show media tree"));
  QVERIFY(action);
  action->trigger();

  QTRY_COMPARE_WITH_TIMEOUT(browseSpy.count(), 1, 5000);
  QCOMPARE(browseSpy.first().at(0).toString(),
           QStringLiteral("webdav://127.0.0.1:%1/media/tt_remote_only/")
               .arg(peer.port));
  QVERIFY(!h.widget.mediaTreePopup() ||
          !h.widget.mediaTreePopup()->isVisible());
  delete menu;
}

void WatchlistCoreTest::nextEpisodeButtonPlaysSiblingAndHidesWhenUnavailable() {
  WidgetHarness h;
  QVERIFY(h.ready());

  const QString mediaDir = h.tempDir.filePath("Media");
  const QString showDir = mediaDir + "/Example Series N";
  const QString ep1 = showDir + "/Example Series N S01E01.mkv";
  const QString ep2 = showDir + "/Example Series N S01E02.mkv";
  const QString ep3 = showDir + "/Example Series N S01E03.mkv";
  const QString deletedCurrDir = mediaDir + "/Deleted Current";
  const QString deletedEp1 = deletedCurrDir + "/Deleted Current S01E01.mkv";
  const QString existingEp2 = deletedCurrDir + "/Deleted Current S01E02.mkv";
  const QString goneNextDir = mediaDir + "/Gone Next";
  const QString goneNextEp1 = goneNextDir + "/Gone Next S01E01.mkv";
  const QString goneNextEp2 = goneNextDir + "/Gone Next S01E02.mkv";
  const QString movieFile = mediaDir + "/Films/Standalone Film.mkv";

  QVERIFY(writeTestFile(ep1, "ep1"));
  QVERIFY(writeTestFile(ep2, "ep2"));
  QVERIFY(writeTestFile(ep3, "ep3"));
  QVERIFY(writeTestFile(existingEp2, "ep2"));
  QVERIFY(!QFileInfo::exists(deletedEp1));
  QVERIFY(writeTestFile(goneNextEp1, "ep1"));
  QVERIFY(writeTestFile(goneNextEp2, "ep2"));
  QVERIFY(writeTestFile(movieFile, "film"));

  MediaItem midShow = withPlayback(makeShow("tt_next_ep_mid", "Example Series N", 1, 3),
                                   "2020-10-24T10:00:00Z", ep2, 120.0);
  midShow.localPath = showDir;
  MediaItem lastShow = withPlayback(makeShow("tt_next_ep_last", "Example Series N Last", 1, 3),
                                    "2020-10-23T10:00:00Z", ep3);
  lastShow.localPath = showDir;
  MediaItem deletedCurrShow = withPlayback(
      makeShow("tt_next_ep_deleted_curr", "Deleted Current", 1, 2),
      "2020-10-22T10:00:00Z", deletedEp1);
  deletedCurrShow.localPath = deletedCurrDir;
  MediaItem goneNextShow = withPlayback(
      makeShow("tt_next_ep_gone_next", "Gone Next", 1, 2),
      "2020-10-21T10:00:00Z", goneNextEp1);
  goneNextShow.localPath = goneNextDir;
  MediaItem movie = withPlayback(makeMovie("tt_next_ep_movie", "Standalone Film", false),
                                 "2020-10-20T10:00:00Z", movieFile);
  MediaItem torrentShow = makeShow("tt_next_ep_torrent", "Torrent Show", 1, 3);
  torrentShow.torrentLastWatchedAt = QDateTime::fromString("2020-10-19T10:00:00Z", Qt::ISODate);
  torrentShow.torrentLastWatchedPath = QStringLiteral("Season 1/Torrent Show S01E02.mkv");
  torrentShow.torrentLastWatchedHash = QString(40, QLatin1Char('a'));
  torrentShow.torrentLastWatchedSource =
      QStringLiteral("magnet:?xt=urn:btih:%1").arg(torrentShow.torrentLastWatchedHash);
  torrentShow.torrentLastWatchedFileID = 2;
  MediaItem trashedShow = withPlayback(makeShow("tt_next_ep_trashed", "Trashed Show", 1, 3),
                                       "2020-10-18T10:00:00Z", ep2);
  trashedShow.localPath = showDir;
  trashedShow.isDeleted = true;

  auto *details = h.widget.findChild<ItemDetailsWidget *>();
  QVERIFY(details);
  auto *nextBtn = h.control<QPushButton>("watchlistNextEpisode");
  QVERIFY(nextBtn);
  QVERIFY(nextBtn->text().isEmpty());
  QVERIFY(!nextBtn->icon().isNull());
  QCOMPARE(nextBtn->accessibleName(), QStringLiteral("Next episode"));
  QVERIFY(nextBtn->isHidden());
  QVERIFY(!nextBtn->isEnabled());

  h.loadAndShow({midShow, lastShow, deletedCurrShow, goneNextShow, movie, torrentShow, trashedShow},
                -1, false);
  h.widget.refreshLocalRoots({mediaDir});
  h.client->flushPendingRequests();
  QCoreApplication::processEvents();

  h.widget.show();
  QSignalSpy playSpy(&h.widget, &WatchlistWidget::playLocalFileRequested);
  QVERIFY(playSpy.isValid());

  const auto select = [&](const QString &imdbId) {
    const int row = rowOf(*h.model, imdbId);
    QVERIFY2(row >= 0, qPrintable(imdbId));
    h.list->setCurrentIndex(h.model->index(row, 0));
    QApplication::processEvents();
  };

  select("tt_next_ep_mid");
  QTRY_VERIFY_WITH_TIMEOUT(nextBtn->isVisible(), 3000);
  QVERIFY(nextBtn->isEnabled());
  QCOMPARE(details->nextEpisodePath(), ep3);
  QVERIFY(nextBtn->toolTip().contains(QFileInfo(ep3).fileName()));

  QTest::mouseClick(nextBtn, Qt::LeftButton);
  QCOMPARE(playSpy.count(), 1);
  const QList<QVariant> args = playSpy.takeFirst();
  QCOMPARE(args.at(0).toString(), ep3);
  QCOMPARE(args.at(1).toString(), QStringLiteral("tt_next_ep_mid"));
  QCOMPARE(args.at(2).toDouble(), 0.0);
  QCOMPARE(h.model->lastWatchedPath("tt_next_ep_mid"), ep3);
  QTRY_COMPARE_WITH_TIMEOUT(details->frameStreamPath(), ep3, 3000);
  QTRY_VERIFY_WITH_TIMEOUT(nextBtn->isHidden(), 3000);
  QVERIFY(!nextBtn->isEnabled());

  select("tt_next_ep_last");
  QTRY_COMPARE_WITH_TIMEOUT(details->frameStreamPath(), ep3, 3000);
  QVERIFY(nextBtn->isHidden());
  QVERIFY(!nextBtn->isEnabled());
  QVERIFY(details->nextEpisodePath().isEmpty());

  select("tt_next_ep_deleted_curr");
  QTRY_COMPARE_WITH_TIMEOUT(details->nextEpisodePath(), existingEp2, 3000);
  QVERIFY(nextBtn->isVisible());
  QVERIFY(nextBtn->isEnabled());

  select("tt_next_ep_gone_next");
  QTRY_COMPARE_WITH_TIMEOUT(details->nextEpisodePath(), goneNextEp2, 3000);
  QVERIFY(nextBtn->isVisible());
  QVERIFY(QFile::remove(goneNextEp2));
  QTest::mouseClick(nextBtn, Qt::LeftButton);
  QCOMPARE(playSpy.count(), 0);
  QCOMPARE(h.model->lastWatchedPath("tt_next_ep_gone_next"), goneNextEp1);

  select("tt_next_ep_movie");
  QTRY_COMPARE_WITH_TIMEOUT(details->frameStreamPath(), movieFile, 3000);
  QVERIFY(nextBtn->isHidden());
  QVERIFY(!nextBtn->isEnabled());

  select("tt_next_ep_torrent");
  QVERIFY(nextBtn->isHidden());
  QVERIFY(!nextBtn->isEnabled());
  QVERIFY(details->nextEpisodePath().isEmpty());

  select("tt_next_ep_trashed");
  QVERIFY(nextBtn->isHidden());
  QVERIFY(!nextBtn->isEnabled());

  h.list->setCurrentIndex(QModelIndex());
  QApplication::processEvents();
  QVERIFY(nextBtn->isHidden());
  QVERIFY(!nextBtn->isEnabled());
  QVERIFY(details->nextEpisodePath().isEmpty());
}

void WatchlistCoreTest::framePreviewShowsTimestampBadge_data() {
  QTest::addColumn<double>("positionSeconds");
  QTest::addColumn<QString>("expectedText");

  QTest::newRow("no-position") << -1.0 << QStringLiteral("00:00");
  QTest::newRow("under-one-minute") << 5.9 << QStringLiteral("00:05");
  QTest::newRow("mm-ss") << 1421.084 << QStringLiteral("23:41");
  QTest::newRow("just-under-one-hour") << 3599.9 << QStringLiteral("59:59");
  QTest::newRow("exact-one-hour") << 3600.0 << QStringLiteral("01:00:00");
  QTest::newRow("hh-mm-ss") << 3725.4 << QStringLiteral("01:02:05");
}

void WatchlistCoreTest::framePreviewShowsTimestampBadge() {
  QFETCH(double, positionSeconds);
  QFETCH(QString, expectedText);

  WidgetHarness h;
  QVERIFY(h.ready());

  const QString mediaDir = h.tempDir.filePath("Media");
  const QString showDir = mediaDir + "/Timestamp Show";
  const QString played = showDir + "/Timestamp Show S01E01.mkv";
  QVERIFY(writeTestFile(played, "episode"));

  const QString binDir = h.tempDir.filePath("bin");
  QVERIFY(QDir().mkpath(binDir));
  const QString ffmpeg = binDir + QStringLiteral("/ffmpeg");
  QVERIFY(writeTestFile(
      ffmpeg,
      QByteArrayLiteral(
          "#!/bin/sh\n"
          "base64 -d <<'EOF'\n"
          "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNk+"
          "M9QDwADhgGAWjR9awAAAABJRU5ErkJggg==\n"
          "EOF\n")));
  QFile ffmpegScript(ffmpeg);
  QVERIFY(ffmpegScript.setPermissions(QFileDevice::ReadOwner |
                                      QFileDevice::WriteOwner |
                                      QFileDevice::ExeOwner));
  const QByteArray previousPath = qgetenv("PATH");
  const auto restorePath =
      qScopeGuard([&previousPath]() { qputenv("PATH", previousPath); });
  qputenv("PATH", binDir.toUtf8() + ':' + previousPath);

  const std::optional<double> pos =
      positionSeconds >= 0.0 ? std::optional<double>(positionSeconds) : std::nullopt;
  MediaItem show =
      withPlayback(makeShow("tt_frame_ts", "Timestamp Show", 1, 1),
                   "2020-11-18T14:50:56Z", played, pos);
  show.localPath = showDir;
  TestSupport::emitShowsLoaded(*h.client, {show});
  QCoreApplication::processEvents();
  h.widget.refreshLocalRoots({mediaDir});
  QCoreApplication::processEvents();
  QCOMPARE(h.list->model()->rowCount(), 1);
  h.list->setCurrentIndex(h.list->model()->index(0, 0));
  h.widget.show();
  QApplication::processEvents();

  auto *frame = h.control<QLabel>("watchlistLastFrame");
  auto *badge = h.widget.detailsWidget()->frameTimestampLabel();
  QVERIFY(badge);
  QCOMPARE(badge->parentWidget(), frame);
  QVERIFY(badge->testAttribute(Qt::WA_TransparentForMouseEvents));
  QVERIFY(badge->property(CommonUi::StyleProperties::Mono).toBool());
  QVERIFY(badge->property(CommonUi::StyleProperties::Radius).toInt() > 0);
  const QColor fill = badge->property(CommonUi::StyleProperties::Fill).value<QColor>();
  QVERIFY(fill.isValid());
  QCOMPARE(fill.alpha(), 255);
  QCOMPARE(badge->property(CommonUi::StyleProperties::Border).value<QColor>(), fill);
  QCOMPARE(badge->property(CommonUi::StyleProperties::BorderWidth).toInt(), 0);
  QCOMPARE(badge->property(CommonUi::StyleProperties::Ink).value<QColor>(),
           CommonUi::themeColor(CommonUi::ColorRole::SecondaryText));

  QTRY_VERIFY_WITH_TIMEOUT(!frame->pixmap().isNull(), 5000);
  QTRY_VERIFY_WITH_TIMEOUT(badge->isVisible(), 3000);
  QCOMPARE(badge->text(), expectedText);
  QVERIFY(frame->text().isEmpty());

  const QRect room = frame->contentsRect();
  const int inset = CommonUi::scalePx(10);
  QCOMPARE(badge->geometry().right(), room.right() - inset);
  QCOMPARE(badge->geometry().bottom(), room.bottom() - inset);

  QSignalSpy playSpy(&h.widget, &WatchlistWidget::playLocalFileRequested);
  QVERIFY(playSpy.isValid());
  QTest::mouseClick(frame, Qt::LeftButton, Qt::NoModifier, badge->geometry().center());
  QCOMPARE(playSpy.count(), 1);
  QCOMPARE(playSpy.first().at(0).toString(), played);

  h.list->setCurrentIndex(QModelIndex());
  QApplication::processEvents();
  QVERIFY(badge->isHidden());
}

QTEST_MAIN(WatchlistCoreTest)
#include "watchlist_core_test.moc"
