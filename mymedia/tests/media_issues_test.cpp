#include "watchlist/view/mediaissuesdialog.h"
#include "core/models.h"
#include "support/test_support.h"
#include "support/widget_harness.h"
#include "watchlist/controller/watchlistdaemonstatus.h"
#include "api/watchlistpoller.h"
#include "watchlist/view/watchlistwidget.h"
#include "api/watchlistclient.h"

#include <QLabel>
#include <QPushButton>
#include <QtTest>

class MediaIssuesTest : public QObject {
  Q_OBJECT

private slots:
  void testMediaIssuesButtonAndDialog();
  void daemonStatusParsesMediaIssues();
};

void MediaIssuesTest::testMediaIssuesButtonAndDialog() {
  WidgetHarness harness;
  MediaItem item = makeShow(QStringLiteral("tt12590266"), QStringLiteral("Cyberpunk: Edgerunners"), 1, 1);
  item.tags = {QStringLiteral("ANIME")};
  harness.loadAndShow({item});

  QVERIFY(harness.widget.mediaIssuesButton());
  QVERIFY(!harness.widget.mediaIssuesButton()->isVisible());

  WatchlistJobHealth healthJob;
  healthJob.name = QStringLiteral("anilist");
  healthJob.status = QStringLiteral("failing");
  healthJob.message = QStringLiteral("1 title(s) failed:\nCyberpunk: Edgerunners: anilist relations fetch failed for 1 node(s): returned error 404");
  healthJob.consecutiveFailures = 2;
  healthJob.failingSince = QDateTime::currentDateTimeUtc();

  auto *poller = harness.widget.findChild<WatchlistPoller *>();
  QVERIFY(poller);
  emit poller->healthReceived(0, QStringLiteral("degraded"), {healthJob});
  QApplication::processEvents();

  QVERIFY(harness.widget.mediaIssuesButton()->isVisible());
  QCOMPARE(harness.widget.mediaIssuesButton()->text(), QStringLiteral("1 media issue"));

  const QList<MediaIssueItem> issues = harness.widget.currentMediaIssues();
  QCOMPARE(issues.size(), 1);
  QCOMPARE(issues.first().showTitle, QStringLiteral("Cyberpunk: Edgerunners"));
  QCOMPARE(issues.first().showId, QStringLiteral("tt12590266"));
  QVERIFY(!issues.first().isIgnored);

  harness.widget.setAnilistIssueIgnored(QStringLiteral("tt12590266"), true);
  QApplication::processEvents();

  QVERIFY(harness.widget.isAnilistIssueIgnored(QStringLiteral("tt12590266")));
  QVERIFY(harness.config.ignoredAnilistShows.contains(QStringLiteral("tt12590266")));
  QVERIFY(!harness.widget.mediaIssuesButton()->isVisible());

  MediaIssuesDialog dialog(harness.widget.currentMediaIssues(),
                           harness.config.ignoredAnilistShows, harness.client, harness.model);
  QCOMPARE(dialog.issues().size(), 1);
  QVERIFY(dialog.issues().first().isIgnored);

  QSignalSpy ignoreToggled(&dialog, &MediaIssuesDialog::issueIgnoreToggled);
  QVERIFY(ignoreToggled.isValid());
  dialog.show();
  QVERIFY(dialog.isVisible());

  QWidget *issueCard = dialog.findChild<QWidget *>(QStringLiteral("mediaIssueCard_0"));
  QVERIFY(issueCard);
  bool titleIsVisible = false;
  for (QLabel *label : issueCard->findChildren<QLabel *>()) {
    if (label->text() == QStringLiteral("Cyberpunk: Edgerunners (tt12590266)")) {
      titleIsVisible = label->isVisible();
    }
  }
  QVERIFY(titleIsVisible);

  auto *ignoreButton = dialog.findChild<QPushButton *>(QStringLiteral("mediaIssueIgnoreBtn_0"));
  QVERIFY(ignoreButton);
  QCOMPARE(ignoreButton->text(), QStringLiteral("Unignore AniList issues"));
  QTest::mouseClick(ignoreButton, Qt::LeftButton);
  QCOMPARE(ignoreToggled.count(), 1);
  const auto ignoreArgs = ignoreToggled.takeFirst();
  QCOMPARE(ignoreArgs.size(), 2);
  QCOMPARE(ignoreArgs.at(0).toString(), QStringLiteral("tt12590266"));
  QCOMPARE(ignoreArgs.at(1).toBool(), false);

  harness.widget.setAnilistIssueIgnored(QStringLiteral("tt12590266"), false);
  QApplication::processEvents();
  QVERIFY(!harness.widget.isAnilistIssueIgnored(QStringLiteral("tt12590266")));
  QVERIFY(harness.widget.mediaIssuesButton()->isVisible());
}

void MediaIssuesTest::daemonStatusParsesMediaIssues() {
  WatchlistDaemonStatus status(nullptr, nullptr, nullptr);
  WatchlistJobHealth anilist;
  anilist.name = QStringLiteral("anilist");
  anilist.status = QStringLiteral("failing");
  anilist.message = QStringLiteral("1 title(s) failed:\n"
                                   "Cyberpunk: Edgerunners: relations fetch failed");
  WatchlistJobHealth tvmaze;
  tvmaze.name = QStringLiteral("tvmaze");
  tvmaze.status = QStringLiteral("retrying");
  tvmaze.message = QStringLiteral("Show X: provider timeout");
  status.reportHealth(0, {anilist, tvmaze});

  const MediaItem show = makeShow(QStringLiteral("tt12590266"),
                                  QStringLiteral("Cyberpunk: Edgerunners"), 1, 1);
  const MediaItem other = makeShow(QStringLiteral("tt2"), QStringLiteral("Other Show"), 1, 1);
  const QList<MediaIssueItem> issues = status.mediaIssues(
      {show, other}, {QStringLiteral("tt12590266")},
      {QStringLiteral("Second Show: manual failure"),
       QStringLiteral("Second Show: manual failure")});
  QCOMPARE(issues.size(), 3);

  QCOMPARE(issues.at(0).showTitle, QStringLiteral("Cyberpunk: Edgerunners"));
  QCOMPARE(issues.at(0).showId, QStringLiteral("tt12590266"));
  QCOMPARE(issues.at(0).service, QStringLiteral("AniList"));
  QCOMPARE(issues.at(0).errorMessage, QStringLiteral("relations fetch failed"));
  QVERIFY(issues.at(0).isIgnored);

  QCOMPARE(issues.at(1).showTitle, QStringLiteral("Show X"));
  QCOMPARE(issues.at(1).service, QStringLiteral("TVmaze"));
  QCOMPARE(issues.at(1).errorMessage, QStringLiteral("provider timeout"));

  QCOMPARE(issues.at(2).showTitle, QStringLiteral("Second Show"));
  QCOMPARE(issues.at(2).service, QStringLiteral("AniList"));
  QVERIFY(!issues.at(2).isIgnored);
}

QTEST_MAIN(MediaIssuesTest)
#include "media_issues_test.moc"
