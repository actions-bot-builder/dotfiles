#include <common-qt/in_app_toast.h>

#include <QLabel>
#include <QPointer>
#include <QtTest>

class InAppToastTest : public QObject {
  Q_OBJECT

private slots:
  void toastStaysAnchoredInsideItsHostWhenResized();
  void repeatedPostUpdatesOneToastAndRestartsItsLifetime();
  void emptyPostsAreIgnoredAndInvalidDurationUsesDefault();
  void hidingHostDismissesToast();
  void toastTextCanBeSelected();
  void toastIsDestroyedWithItsHost();
};

void InAppToastTest::toastStaysAnchoredInsideItsHostWhenResized() {
  QWidget host;
  host.resize(720, 520);
  host.show();
  QTRY_VERIFY(host.isVisible());

  auto *toast = CommonUi::InAppToast::post(
      &host, QStringLiteral("Starting TorrServer…"), QStringLiteral("The Paper"), 5000);
  QVERIFY(toast);
  QTRY_VERIFY(toast->isVisible());
  QCOMPARE(toast->parentWidget(), &host);
  QCOMPARE(toast->titleText(), QStringLiteral("Starting TorrServer…"));
  QCOMPARE(toast->messageText(), QStringLiteral("The Paper"));
  QVERIFY(host.rect().contains(toast->geometry()));

  const int rightGap = host.width() - toast->geometry().right();
  const int bottomGap = host.height() - toast->geometry().bottom();
  host.resize(480, 360);
  QTRY_VERIFY(host.rect().contains(toast->geometry()));
  QCOMPARE(host.width() - toast->geometry().right(), rightGap);
  QCOMPARE(host.height() - toast->geometry().bottom(), bottomGap);
  QVERIFY(toast->width() < host.width());
}

void InAppToastTest::repeatedPostUpdatesOneToastAndRestartsItsLifetime() {
  QWidget host;
  host.resize(600, 400);
  host.show();
  QTRY_VERIFY(host.isVisible());

  QPointer<CommonUi::InAppToast> toast = CommonUi::InAppToast::post(
      &host, QStringLiteral("Starting"), QStringLiteral("First request"), 80);
  QVERIFY(toast);
  QTest::qWait(40);

  auto *updated = CommonUi::InAppToast::post(
      &host, QStringLiteral("Starting TorrServer…"), QStringLiteral("Second request"), 250);
  QCOMPARE(updated, toast.data());
  QCOMPARE(toast->titleText(), QStringLiteral("Starting TorrServer…"));
  QCOMPARE(toast->messageText(), QStringLiteral("Second request"));
  QCOMPARE(host.findChildren<CommonUi::InAppToast *>(QStringLiteral("commonUiInAppToast"),
                                                     Qt::FindDirectChildrenOnly)
               .size(),
           1);

  QTest::qWait(100);
  QVERIFY(toast && toast->isVisible());
  QTRY_VERIFY_WITH_TIMEOUT(toast.isNull(), 500);
}

void InAppToastTest::emptyPostsAreIgnoredAndInvalidDurationUsesDefault() {
  QVERIFY(!CommonUi::InAppToast::post(nullptr, QStringLiteral("Title"), QStringLiteral("Body")));

  QWidget host;
  host.resize(600, 400);
  host.show();
  QTRY_VERIFY(host.isVisible());
  QVERIFY(!CommonUi::InAppToast::post(&host, QString(), QStringLiteral("  \n")));

  QPointer<CommonUi::InAppToast> toast = CommonUi::InAppToast::post(
      &host, QStringLiteral("Status"), QStringLiteral("Still visible"), 0);
  QVERIFY(toast);
  QTest::qWait(30);
  QVERIFY(toast && toast->isVisible());
}

void InAppToastTest::hidingHostDismissesToast() {
  QWidget host;
  host.resize(600, 400);
  host.show();
  QTRY_VERIFY(host.isVisible());

  QPointer<CommonUi::InAppToast> toast = CommonUi::InAppToast::post(
      &host, QStringLiteral("Status"), QStringLiteral("Temporary"), 5000);
  QVERIFY(toast);
  host.hide();
  QTRY_VERIFY_WITH_TIMEOUT(toast.isNull(), 500);
}

void InAppToastTest::toastTextCanBeSelected() {
  QWidget host;
  host.resize(600, 400);
  host.show();
  QTRY_VERIFY(host.isVisible());

  auto *toast = CommonUi::InAppToast::post(&host, QStringLiteral("Watchlist synced"),
                                           QStringLiteral("3 episodes moved to watched."), 60000);
  QVERIFY(toast);
  QTRY_VERIFY(toast->isVisible());
  // The toast used to be mouse-transparent, so its text could not be marked at
  // all. Both labels now take a mouse or keyboard selection, and the frame no
  // longer swallows the events the selection needs.
  QVERIFY(!toast->testAttribute(Qt::WA_TransparentForMouseEvents));

  auto *message = toast->findChild<QLabel *>(QStringLiteral("commonUiInAppToastMessage"));
  QVERIFY(message);
  QVERIFY(message->textInteractionFlags() & Qt::TextSelectableByMouse);
  QVERIFY(message->textInteractionFlags() & Qt::TextSelectableByKeyboard);
  message->setSelection(0, 10);
  QCOMPARE(message->selectedText(), QStringLiteral("3 episodes"));
}

void InAppToastTest::toastIsDestroyedWithItsHost() {
  auto *host = new QWidget;
  QPointer<CommonUi::InAppToast> toast = CommonUi::InAppToast::post(
      host, QStringLiteral("Temporary"), QStringLiteral("Message"), 5000);
  QVERIFY(toast);
  delete host;
  QVERIFY(toast.isNull());
}

QTEST_MAIN(InAppToastTest)
#include "in_app_toast_test.moc"
