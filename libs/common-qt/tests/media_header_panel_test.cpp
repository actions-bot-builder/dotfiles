#include <common-qt/media_header_panel.h>

#include <common-qt/widgets.h>
#include <QRect>
#include <QSignalSpy>
#include <QtTest>

namespace {

QPixmap solidPixmap(int width, int height) {
  QPixmap pixmap(width, height);
  pixmap.fill(Qt::darkGray);
  return pixmap;
}

} // namespace

class MediaHeaderPanelTest : public QObject {
  Q_OBJECT

private slots:
  void defaultsShowPlaceholderAndSynopsis();
  void posterScalesToTheConfiguredHeight();
  void fixedWidthOverridesAspectRatio();
  void growingThePosterHeightRescalesArtwork();
  void clearingThePosterRestoresThePlaceholder();
  void scoreBadgeShowsPercentAndClears();
  void synopsisTextAndVisibilityRoundTrip();
  void clickingThePosterEmitsPosterClicked();
  void posterAboveSynopsisLayoutBuilds();
};

void MediaHeaderPanelTest::defaultsShowPlaceholderAndSynopsis() {
  CommonUi::MediaHeaderPanel panel;

  QCOMPARE(panel.posterHeight(), 266);
  QVERIFY(panel.posterLabel());
  QVERIFY(panel.synopsisEdit());
  QVERIFY(panel.synopsisEdit()->isReadOnly());
  QVERIFY(panel.isSynopsisVisible());
  QVERIFY(panel.posterPixmap().isNull());
  QCOMPARE(panel.posterLabel()->text(), QStringLiteral("[No artwork]"));
  QVERIFY(!panel.scoreBadge());
}

void MediaHeaderPanelTest::posterScalesToTheConfiguredHeight() {
  CommonUi::MediaHeaderPanel panel;
  panel.setPoster(solidPixmap(100, 150));

  QCOMPARE(panel.posterPixmap().height(), 266);
  // 100x150 kept at the poster height is 177 wide.
  QVERIFY(qAbs(panel.posterPixmap().width() - 177) <= 1);
  QVERIFY(panel.posterLabel()->text().isEmpty());
}

void MediaHeaderPanelTest::fixedWidthOverridesAspectRatio() {
  CommonUi::MediaHeaderPanel panel;
  panel.setPosterFixedWidth(120);
  panel.setPoster(solidPixmap(100, 150));

  QCOMPARE(panel.posterPixmap().width(), 120);
  QVERIFY(panel.posterPixmap().height() <= panel.posterHeight());

  // 0 restores the aspect-ratio width.
  panel.setPosterFixedWidth(0);
  panel.setPoster(solidPixmap(100, 150));
  QVERIFY(panel.posterPixmap().width() > 120);
}

void MediaHeaderPanelTest::growingThePosterHeightRescalesArtwork() {
  CommonUi::MediaHeaderPanel panel;
  panel.setPoster(solidPixmap(100, 150));
  panel.setPosterHeight(400);

  QCOMPARE(panel.posterHeight(), 400);
  QCOMPARE(panel.posterLabel()->height(), 400);
  QCOMPARE(panel.posterPixmap().height(), 400);

  // Non-positive heights are ignored.
  panel.setPosterHeight(0);
  QCOMPARE(panel.posterHeight(), 400);
}

void MediaHeaderPanelTest::clearingThePosterRestoresThePlaceholder() {
  CommonUi::MediaHeaderPanel panel;
  panel.setPoster(solidPixmap(100, 150));
  panel.setPosterPlaceholder(QStringLiteral("[No poster]"));
  panel.clearPoster();

  QVERIFY(panel.posterPixmap().isNull());
  QCOMPARE(panel.posterLabel()->text(), QStringLiteral("[No poster]"));

  panel.setPosterPlaceholder(QStringLiteral("[Empty]"));
  QCOMPARE(panel.posterLabel()->text(), QStringLiteral("[Empty]"));

  // A null pixmap clears the artwork like clearPoster().
  panel.setPoster(solidPixmap(100, 150));
  panel.setPoster(QPixmap());
  QVERIFY(panel.posterPixmap().isNull());
  QCOMPARE(panel.posterLabel()->text(), QStringLiteral("[Empty]"));
}

void MediaHeaderPanelTest::scoreBadgeShowsPercentAndClears() {
  CommonUi::MediaHeaderPanel panel;
  panel.setPoster(solidPixmap(100, 150));

  panel.setScore(85);
  QVERIFY(panel.scoreBadge());
  QCOMPARE(panel.scoreBadge()->text(), QStringLiteral("85%"));

  panel.setScore(100);
  QVERIFY(panel.scoreBadge());
  QCOMPARE(panel.scoreBadge()->text(), QStringLiteral("100%"));

  panel.setScore(0);
  QVERIFY(!panel.scoreBadge());

  panel.setScore(-5);
  QVERIFY(!panel.scoreBadge());

  panel.setScore(42);
  QVERIFY(panel.scoreBadge());
  panel.clearScore();
  QVERIFY(!panel.scoreBadge());
}

void MediaHeaderPanelTest::synopsisTextAndVisibilityRoundTrip() {
  CommonUi::MediaHeaderPanel panel;
  panel.setSynopsis(QStringLiteral("A detective follows a cold case."));
  QCOMPARE(panel.synopsisEdit()->toPlainText(), QStringLiteral("A detective follows a cold case."));

  panel.setSynopsisVisible(false);
  QVERIFY(!panel.isSynopsisVisible());
  panel.setSynopsisVisible(true);
  QVERIFY(panel.isSynopsisVisible());

  panel.setSynopsisHeight(120);
  QCOMPARE(panel.synopsisEdit()->height(), 120);

  panel.clearSynopsis();
  QVERIFY(panel.synopsisEdit()->toPlainText().isEmpty());
}

void MediaHeaderPanelTest::clickingThePosterEmitsPosterClicked() {
  CommonUi::MediaHeaderPanel panel;
  panel.resize(400, 300);
  panel.show();
  QVERIFY(QTest::qWaitForWindowExposed(&panel));

  QSignalSpy spy(&panel, &CommonUi::MediaHeaderPanel::posterClicked);
  QTest::mouseClick(panel.posterLabel(), Qt::RightButton);
  QCOMPARE(spy.count(), 0);

  QTest::mouseClick(panel.posterLabel(), Qt::LeftButton);
  QCOMPARE(spy.count(), 1);
}

void MediaHeaderPanelTest::posterAboveSynopsisLayoutBuilds() {
  CommonUi::MediaHeaderPanel panel(CommonUi::MediaHeaderPanel::Layout::PosterAboveSynopsis);
  panel.setPoster(solidPixmap(200, 300));
  panel.setSynopsis(QStringLiteral("Vertical layout synopsis"));
  panel.resize(400, 600);
  panel.show();
  QVERIFY(QTest::qWaitForWindowExposed(&panel));

  QCOMPARE(panel.posterPixmap().height(), panel.posterHeight());
  QCOMPARE(panel.synopsisEdit()->toPlainText(), QStringLiteral("Vertical layout synopsis"));
  QVERIFY(panel.isSynopsisVisible());

  const QRect posterRect = panel.posterLabel()->geometry();
  const QRect synopsisRect = panel.synopsisEdit()->geometry();
  QVERIFY(panel.posterLabel()->isVisibleTo(&panel));
  QVERIFY(panel.synopsisEdit()->isVisibleTo(&panel));
  QVERIFY(panel.rect().contains(posterRect));
  QVERIFY(panel.rect().contains(synopsisRect));
  QVERIFY2(posterRect.bottom() < synopsisRect.top(),
           "poster must appear above synopsis in PosterAboveSynopsis layout");
}

QTEST_MAIN(MediaHeaderPanelTest)
#include "media_header_panel_test.moc"
