#include <common-qt/debouncer.h>
#include <common-qt/hover_action_controller.h>
#include <common-qt/lazy_reloader.h>

#include <QApplication>
#include <QEvent>
#include <QPoint>
#include <QWidget>
#include <QtTest>

class TimingHelpersTest : public QObject {
  Q_OBJECT

private slots:
  void debouncerCoalescesBursts();
  void debouncerCancelDropsPendingCallback();
  void debouncerZeroIntervalRunsImmediately();
  void lazyReloaderCoalescesTriggers();
  void lazyReloaderCancelAndDelay();
  void hoverControllerFiresWithLatestPosition();
  void hoverControllerRestartsDelayAndCancelsPriorGesture();
  void hoverControllerCancelRunsHandlerAndStops();
  void hoverControllerWatchesEnterAndLeave();
  void hoverControllerCancelsWhenWatchedWidgetHidesOrDeactivates();
};

void TimingHelpersTest::debouncerCoalescesBursts() {
  CommonUi::Debouncer debouncer(25);
  QCOMPARE(debouncer.interval(), 25);

  int calls = 0;
  int lastPayload = 0;
  for (int payload = 1; payload <= 5; ++payload) {
    debouncer.call([&calls, &lastPayload, payload]() {
      ++calls;
      lastPayload = payload;
    });
  }
  QVERIFY(debouncer.isPending());
  QTest::qWait(60);

  QCOMPARE(calls, 1);
  QCOMPARE(lastPayload, 5);
  QVERIFY(!debouncer.isPending());
}

void TimingHelpersTest::debouncerCancelDropsPendingCallback() {
  CommonUi::Debouncer debouncer(25);
  int calls = 0;
  debouncer.call([&calls]() { ++calls; });

  QVERIFY(debouncer.cancel());
  QVERIFY(!debouncer.cancel());
  QTest::qWait(50);

  QCOMPARE(calls, 0);
}

void TimingHelpersTest::debouncerZeroIntervalRunsImmediately() {
  CommonUi::Debouncer debouncer(25);
  int calls = 0;
  debouncer.setInterval(0);
  QCOMPARE(debouncer.interval(), 0);

  debouncer.call([&calls]() { ++calls; });

  QCOMPARE(calls, 1);
  QVERIFY(!debouncer.isPending());
}

void TimingHelpersTest::lazyReloaderCoalescesTriggers() {
  int reloads = 0;
  CommonUi::LazyReloader reloader(20, [&reloads]() { ++reloads; });
  QCOMPARE(reloader.delay(), 20);

  reloader.trigger();
  reloader.trigger();
  reloader.trigger();
  QVERIFY(reloader.isPending());
  QTest::qWait(50);

  QCOMPARE(reloads, 1);
  QVERIFY(!reloader.isPending());
}

void TimingHelpersTest::lazyReloaderCancelAndDelay() {
  int reloads = 0;
  CommonUi::LazyReloader reloader(20, [&reloads]() { ++reloads; });

  reloader.trigger();
  QVERIFY(reloader.cancel());
  QTest::qWait(40);
  QCOMPARE(reloads, 0);

  reloader.setDelay(5);
  QCOMPARE(reloader.delay(), 5);
  reloader.trigger();
  QTest::qWait(30);
  QCOMPARE(reloads, 1);
}

void TimingHelpersTest::hoverControllerFiresWithLatestPosition() {
  CommonUi::HoverActionController controller;
  controller.setDelayMs(20);
  QCOMPARE(controller.delayMs(), 20);

  QList<QPoint> positions;
  controller.setCallback([&positions](const QPoint &pos) { positions.append(pos); });

  controller.start(QPoint(10, 10));
  controller.start(QPoint(40, 50));
  QVERIFY(controller.isPending());
  QTest::qWait(50);

  QCOMPARE(positions.size(), 1);
  QCOMPARE(positions.first(), QPoint(40, 50));
  QVERIFY(!controller.isPending());
}

void TimingHelpersTest::hoverControllerRestartsDelayAndCancelsPriorGesture() {
  CommonUi::HoverActionController controller;
  controller.setDelayMs(100);

  QList<QPoint> positions;
  int cancelled = 0;
  controller.setCallback([&positions](const QPoint &pos) { positions.append(pos); });
  controller.setCancelHandler([&cancelled]() { ++cancelled; });

  controller.start(QPoint(10, 10));
  QTest::qWait(70);
  controller.start(QPoint(40, 50));
  QCOMPARE(cancelled, 1);
  QVERIFY(controller.isPending());

  QTest::qWait(50);
  QCOMPARE(positions.size(), 0);
  QTest::qWait(70);
  QCOMPARE(positions.size(), 1);
  QCOMPARE(positions.first(), QPoint(40, 50));
  QVERIFY(!controller.isPending());
}

void TimingHelpersTest::hoverControllerCancelRunsHandlerAndStops() {
  CommonUi::HoverActionController controller;
  controller.setDelayMs(20);

  int fired = 0;
  int cancelled = 0;
  controller.setCallback([&fired](const QPoint &) { ++fired; });
  controller.setCancelHandler([&cancelled]() { ++cancelled; });

  controller.start(QPoint(1, 2));
  controller.cancel();
  QTest::qWait(40);

  QCOMPARE(fired, 0);
  QCOMPARE(cancelled, 1);
  QVERIFY(!controller.isPending());
}

void TimingHelpersTest::hoverControllerWatchesEnterAndLeave() {
  QWidget target;
  CommonUi::HoverActionController controller;
  controller.setDelayMs(200);
  controller.watch(&target);

  QEvent enter(QEvent::Enter);
  QApplication::sendEvent(&target, &enter);
  QVERIFY(controller.isPending());

  QEvent leave(QEvent::Leave);
  QApplication::sendEvent(&target, &leave);
  QVERIFY(!controller.isPending());
}

void TimingHelpersTest::hoverControllerCancelsWhenWatchedWidgetHidesOrDeactivates() {
  QWidget target;
  CommonUi::HoverActionController controller;
  controller.watch(&target);

  for (const QEvent::Type type : {QEvent::Hide, QEvent::WindowDeactivate}) {
    controller.start(QPoint(10, 10));
    QVERIFY(controller.isPending());
    QEvent event(type);
    QApplication::sendEvent(&target, &event);
    QVERIFY(!controller.isPending());
  }
}

QTEST_MAIN(TimingHelpersTest)
#include "timing_helpers_test.moc"
