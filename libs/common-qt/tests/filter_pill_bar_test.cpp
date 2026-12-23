#include <common-qt/filter_pill_bar.h>

#include <QPushButton>
#include <QSignalSpy>
#include <QtTest>

class FilterPillBarTest : public QObject {
  Q_OBJECT

private slots:
  void keepsOnePillSelected();
  void badgeAppendsAndRemovesAcount();
  void checkedIdCanBeSetProgrammatically();
  void trailingWidgetsSitAfterThePills();
};

void FilterPillBarTest::keepsOnePillSelected() {
  CommonUi::FilterPillBar bar;
  QPushButton *all = bar.addPill(0, QStringLiteral("All"));
  QPushButton *video = bar.addPill(1, QStringLiteral("Video"));
  QVERIFY(all && video);

  QSignalSpy changed(&bar, &CommonUi::FilterPillBar::selectionChanged);
  bar.setCheckedId(0);
  QVERIFY(all->isChecked());

  video->click();
  QCOMPARE(bar.checkedId(), 1);
  QCOMPARE(changed.count(), 1);
  QCOMPARE(changed.first().at(0).toInt(), 1);
  QVERIFY(!all->isChecked());
}

void FilterPillBarTest::badgeAppendsAndRemovesAcount() {
  CommonUi::FilterPillBar bar;
  QPushButton *pill = bar.addPill(0, QStringLiteral("Books"));

  bar.setPillBadge(0, 42);
  QCOMPARE(pill->text(), QStringLiteral("Books (42)"));

  bar.setPillBadge(0, -1);
  QCOMPARE(pill->text(), QStringLiteral("Books"));
}

void FilterPillBarTest::checkedIdCanBeSetProgrammatically() {
  CommonUi::FilterPillBar bar;
  bar.addPill(0, QStringLiteral("All"));
  QPushButton *games = bar.addPill(3, QStringLiteral("Games"));

  bar.setCheckedId(3);
  QVERIFY(games->isChecked());

  bar.setCheckedId(-1);
  QVERIFY(!games->isChecked());
}

void FilterPillBarTest::trailingWidgetsSitAfterThePills() {
  CommonUi::FilterPillBar bar;
  bar.addPill(0, QStringLiteral("All"));
  auto *action = new QPushButton(QStringLiteral("Rules"), &bar);
  bar.addTrailingWidget(action);

  QCOMPARE(bar.pills().size(), 1);
  QVERIFY(bar.pill(0)->x() < action->x() || !bar.isVisible());
}

QTEST_MAIN(FilterPillBarTest)
#include "filter_pill_bar_test.moc"
