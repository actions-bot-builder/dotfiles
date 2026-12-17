#include <common-qt/empty_state.h>

#include <common-qt/widgets.h>
#include <QSignalSpy>
#include <QtTest>

class EmptyStateTest : public QObject {
  Q_OBJECT

private slots:
  void titleAndMessageDriveVisibility();
  void actionButtonEmitsAndHides();
  void iconIsOptional();
  void contentCenteringCanBeDisabled();
};

void EmptyStateTest::titleAndMessageDriveVisibility() {
  CommonUi::EmptyState state;
  QVERIFY(!state.titleLabel()->isVisible());
  QVERIFY(!state.messageLabel()->isVisible());

  state.setTitle(QStringLiteral("Nothing here"));
  QVERIFY(!state.titleLabel()->isHidden());

  state.setMessage(QStringLiteral("Try another filter."));
  QVERIFY(!state.messageLabel()->isHidden());

  state.setTitle(QString());
  QVERIFY(state.titleLabel()->isHidden());
}

void EmptyStateTest::actionButtonEmitsAndHides() {
  CommonUi::EmptyState state;
  QVERIFY(state.actionButton()->isHidden());

  int calls = 0;
  QSignalSpy spy(&state, &CommonUi::EmptyState::actionTriggered);
  state.setAction(QStringLiteral("Retry"), [&calls]() { ++calls; });
  QVERIFY(!state.actionButton()->isHidden());

  state.actionButton()->click();
  QCOMPARE(spy.count(), 1);
  QCOMPARE(calls, 1);

  state.clearAction();
  QVERIFY(state.actionButton()->isHidden());
}

void EmptyStateTest::iconIsOptional() {
  CommonUi::EmptyState state;
  QVERIFY(state.iconLabel()->isHidden());

  QPixmap pixmap(8, 8);
  pixmap.fill(Qt::red);
  state.setIcon(QIcon(pixmap));
  QVERIFY(!state.iconLabel()->isHidden());

  state.clearIcon();
  QVERIFY(state.iconLabel()->isHidden());
}

void EmptyStateTest::contentCenteringCanBeDisabled() {
  CommonUi::EmptyState state;
  auto *layout = qobject_cast<QVBoxLayout *>(state.layout());
  QVERIFY(layout);
  QVERIFY(layout->itemAt(0)->spacerItem());

  state.setContentCentered(false);
  QVERIFY(!layout->itemAt(0)->spacerItem());
  QVERIFY(!layout->itemAt(layout->count() - 1)->spacerItem());

  state.setContentCentered(true);
  QVERIFY(layout->itemAt(0)->spacerItem());
}

QTEST_MAIN(EmptyStateTest)
#include "empty_state_test.moc"
