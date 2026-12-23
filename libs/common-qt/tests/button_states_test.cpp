#include <common-qt/confirm_button.h>
#include <common-qt/feedback_button.h>

#include <QSignalSpy>
#include <QtTest>

class ButtonStatesTest : public QObject {
  Q_OBJECT

private slots:
  void confirmRequiresTwoClicks();
  void confirmRevertsOnTimeout();
  void confirmResetDropsTheConfirmation();
  void feedbackShowsTemporarily();
  void feedbackCanReportAFailure();
  void feedbackResetRestoresTheLabel();
};

void ButtonStatesTest::confirmRequiresTwoClicks() {
  CommonUi::ConfirmButton button(QStringLiteral("Delete"), QStringLiteral("Confirm?"), 3000);
  QSignalSpy confirmed(&button, &CommonUi::ConfirmButton::confirmed);

  button.click();
  QVERIFY(button.isConfirming());
  QCOMPARE(button.text(), QStringLiteral("Confirm?"));
  QCOMPARE(confirmed.count(), 0);

  button.click();
  QVERIFY(!button.isConfirming());
  QCOMPARE(button.text(), QStringLiteral("Delete"));
  QCOMPARE(confirmed.count(), 1);
}

void ButtonStatesTest::confirmRevertsOnTimeout() {
  CommonUi::ConfirmButton button(QStringLiteral("Delete"), QStringLiteral("Confirm?"), 40);
  QSignalSpy confirmed(&button, &CommonUi::ConfirmButton::confirmed);

  button.click();
  QVERIFY(button.isConfirming());
  QTRY_VERIFY_WITH_TIMEOUT(!button.isConfirming(), 1000);
  QCOMPARE(button.text(), QStringLiteral("Delete"));

  // A click after the revert starts a new confirmation, not a deletion.
  button.click();
  QCOMPARE(confirmed.count(), 0);
  button.click();
  QCOMPARE(confirmed.count(), 1);
}

void ButtonStatesTest::confirmResetDropsTheConfirmation() {
  CommonUi::ConfirmButton button(QStringLiteral("Delete"), QStringLiteral("Confirm?"), 3000);
  QSignalSpy confirmed(&button, &CommonUi::ConfirmButton::confirmed);

  button.click();
  button.reset();
  QVERIFY(!button.isConfirming());
  QCOMPARE(button.text(), QStringLiteral("Delete"));

  button.click();
  QCOMPARE(confirmed.count(), 0);
}

void ButtonStatesTest::feedbackShowsTemporarily() {
  CommonUi::FeedbackButton button(QStringLiteral("Copy text"), QStringLiteral("Copied!"), 40);
  QSignalSpy clicked(&button, &QPushButton::clicked);

  button.click();
  QCOMPARE(clicked.count(), 1);
  QVERIFY(button.isShowingFeedback());
  QCOMPARE(button.text(), QStringLiteral("Copied!"));

  QTRY_VERIFY_WITH_TIMEOUT(!button.isShowingFeedback(), 1000);
  QCOMPARE(button.text(), QStringLiteral("Copy text"));
}

void ButtonStatesTest::feedbackCanReportAFailure() {
  CommonUi::FeedbackButton button(QStringLiteral("Copy text"), QStringLiteral("Copied!"), 3000);

  button.click();
  // A handler connected after construction replaces the automatic feedback.
  button.showFeedback(QStringLiteral("Copy failed"), 40);
  QCOMPARE(button.text(), QStringLiteral("Copy failed"));

  QTRY_VERIFY_WITH_TIMEOUT(!button.isShowingFeedback(), 1000);
  QCOMPARE(button.text(), QStringLiteral("Copy text"));
}

void ButtonStatesTest::feedbackResetRestoresTheLabel() {
  CommonUi::FeedbackButton button(QStringLiteral("Copy text"), QStringLiteral("Copied!"), 3000);

  button.click();
  button.reset();
  QVERIFY(!button.isShowingFeedback());
  QCOMPARE(button.text(), QStringLiteral("Copy text"));
}

QTEST_MAIN(ButtonStatesTest)
#include "button_states_test.moc"
