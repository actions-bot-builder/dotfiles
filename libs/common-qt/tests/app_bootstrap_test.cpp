#include <common-qt/app_bootstrap.h>
#include <common-qt/single_instance.h>

#include <QApplication>
#include <QTimer>
#include <QWidget>
#include <QtTest>

class AppBootstrapTest : public QObject {
  Q_OBJECT

private slots:
  void multiWindowLauncherStartsBesideAnExistingSingleInstance();
  void singleInstanceLauncherStillHandsOffToExistingWindow();
};

void AppBootstrapTest::multiWindowLauncherStartsBesideAnExistingSingleInstance() {
  const QString appId = QStringLiteral("common-qt-test-multiwindow-%1")
                            .arg(QCoreApplication::applicationPid());
  CommonUi::SingleInstance existing(appId);
  int activations = 0;
  QVERIFY(existing.listen([&](const QString &) { ++activations; }));

  bool startupCalled = false;
  bool startupWindowVisible = false;
  bool activationCalled = false;
  CommonUi::AppOptions options;
  options.appId = appId;
  options.makeWindow = []() { return new QWidget; };
  options.startupPayload = QStringLiteral("song.wav");
  options.onStartup = [&](QWidget *window, const QString &payload) {
    startupCalled = payload == QStringLiteral("song.wav");
    startupWindowVisible = window->isVisible();
    QTimer::singleShot(0, qApp, &QCoreApplication::quit);
  };
  options.onActivate = [&](QWidget *, const QString &) {
    activationCalled = true;
  };

  QCOMPARE(CommonUi::runMultiWindowApp(*qApp, options), 0);
  QVERIFY(startupCalled);
  QVERIFY(startupWindowVisible);
  QVERIFY(!activationCalled);
  QCOMPARE(activations, 0);
}

void AppBootstrapTest::singleInstanceLauncherStillHandsOffToExistingWindow() {
  const QString appId = QStringLiteral("common-qt-test-singlewindow-%1")
                            .arg(QCoreApplication::applicationPid());
  CommonUi::SingleInstance existing(appId);
  int activations = 0;
  QString received;
  QVERIFY(existing.listen([&](const QString &payload) {
    ++activations;
    received = payload;
  }));

  bool windowCreated = false;
  CommonUi::AppOptions options;
  options.appId = appId;
  options.handoverPayload = QStringLiteral("next-song.wav");
  options.makeWindow = [&]() {
    windowCreated = true;
    return new QWidget;
  };

  QCOMPARE(CommonUi::runSingleInstanceApp(*qApp, options), 0);
  QVERIFY(!windowCreated);
  QTRY_COMPARE(activations, 1);
  QCOMPARE(received, QStringLiteral("next-song.wav"));
}

QTEST_MAIN(AppBootstrapTest)
#include "app_bootstrap_test.moc"
