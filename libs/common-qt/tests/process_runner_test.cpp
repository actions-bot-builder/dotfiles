#include <common-qt/process_runner.h>

#include <QElapsedTimer>
#include <QProcessEnvironment>
#include <QSignalSpy>
#include <QtTest>

#include <chrono>
#include <thread>

using CommonUi::ProcessResult;
using CommonUi::ProcessRunner;

class ProcessRunnerTest : public QObject {
  Q_OBJECT

private slots:
  void runSyncCapturesOutputAndExitCode();
  void signalledChildPreservesOutput();
  void runSyncEnforcesTimeout();
  void runSyncCancellationReportsKilledChild();
  void runSyncPassesEnvironment();
  void stdinIsDeliveredAndClosed();
  void missingBinaryIsReportedAsNotStarted();
  void runAsyncDeliversResultOnce();
  void runAsyncTimeoutReportsPartialOutputAndKilledStatus();
};

namespace {

const QString kMissingBinary = QStringLiteral("definitely-not-a-real-binary-codebuff");

} // namespace

void ProcessRunnerTest::runSyncCapturesOutputAndExitCode() {
  const ProcessResult result = ProcessRunner::runSync(
      QStringLiteral("/bin/sh"),
      {QStringLiteral("-c"),
       QStringLiteral("printf out; printf err >&2; exit 3")});

  QVERIFY(result.started);
  QVERIFY(!result.timedOut);
  QCOMPARE(result.exitCode, 3);
  QCOMPARE(result.standardOutput, QByteArray("out"));
  QCOMPARE(result.standardError, QStringLiteral("err"));
  QVERIFY(!result.succeeded());

  const ProcessResult ok = ProcessRunner::runSync(
      QStringLiteral("/bin/sh"), {QStringLiteral("-c"), QStringLiteral("exit 0")});
  QVERIFY(ok.succeeded());
}

void ProcessRunnerTest::signalledChildPreservesOutput() {
  const ProcessResult result = ProcessRunner::runSync(
      QStringLiteral("/bin/sh"),
      {QStringLiteral("-c"), QStringLiteral("printf partial; kill -TERM $$")});
  QVERIFY(result.started);
  QVERIFY(!result.timedOut && !result.cancelled);
  QCOMPARE(result.exitCode, -1);
  QCOMPARE(result.standardOutput, QByteArray("partial"));
  QVERIFY(!result.succeeded());
}

void ProcessRunnerTest::stdinIsDeliveredAndClosed() {
  const ProcessResult sync = ProcessRunner::runSync(
      QStringLiteral("/bin/sh"), {QStringLiteral("-c"), QStringLiteral("cat")}, 5000,
      QProcessEnvironment(), QByteArray("payload"));
  QVERIFY(sync.succeeded());
  QCOMPARE(sync.standardOutput, QByteArray("payload"));

  QEventLoop loop;
  ProcessResult received;
  ProcessRunner::runAsync(
      this, QStringLiteral("/bin/sh"), {QStringLiteral("-c"), QStringLiteral("cat")}, 5000,
      [&](const ProcessResult &result) {
        received = result;
        loop.quit();
      },
      QProcessEnvironment(), QByteArray("async-payload"));
  QTimer::singleShot(5000, &loop, &QEventLoop::quit);
  loop.exec();

  QVERIFY(received.succeeded());
  QCOMPARE(received.standardOutput, QByteArray("async-payload"));
}

void ProcessRunnerTest::missingBinaryIsReportedAsNotStarted() {
  const ProcessResult sync = ProcessRunner::runSync(kMissingBinary, {});
  QVERIFY(!sync.started);
  QCOMPARE(sync.exitCode, -1);
  QVERIFY(!sync.errorString.isEmpty());
  QVERIFY(!sync.succeeded());

  QEventLoop loop;
  ProcessResult async;
  int callbacks = 0;
  ProcessRunner::runAsync(this, kMissingBinary, {}, 5000,
                          [&](const ProcessResult &result) {
                            ++callbacks;
                            async = result;
                            loop.quit();
                          });
  QTimer::singleShot(5000, &loop, &QEventLoop::quit);
  loop.exec();

  QCOMPARE(callbacks, 1);
  QVERIFY(!async.started);
  QVERIFY(!async.succeeded());
}

void ProcessRunnerTest::runSyncEnforcesTimeout() {
  QElapsedTimer timer;
  timer.start();
  const ProcessResult result = ProcessRunner::runSync(
      QStringLiteral("/bin/sh"),
      {QStringLiteral("-c"), QStringLiteral("exec sleep 10")}, 200);

  QVERIFY(result.started);
  QVERIFY(result.timedOut);
  QCOMPARE(result.exitCode, -1);
  QVERIFY(!result.succeeded());
  QVERIFY2(timer.elapsed() < 5000,
           "runSync must return promptly after killing a timed-out child");
}

void ProcessRunnerTest::runSyncCancellationReportsKilledChild() {
  const ProcessRunner::CancelToken cancel =
      std::make_shared<std::atomic_bool>(false);
  std::thread canceller([cancel]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    cancel->store(true);
  });

  QElapsedTimer timer;
  timer.start();
  const ProcessResult result = ProcessRunner::runSync(
      QStringLiteral("/bin/sh"), {QStringLiteral("-c"), QStringLiteral("exec sleep 10")},
      cancel, 5000);
  canceller.join();

  QVERIFY(result.started);
  QVERIFY(result.cancelled);
  QVERIFY(!result.timedOut);
  QCOMPARE(result.exitCode, -1);
  QVERIFY(timer.elapsed() < 2000);
}

void ProcessRunnerTest::runSyncPassesEnvironment() {
  QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
  environment.insert(QStringLiteral("CB_PROCESS_RUNNER_TEST"),
                     QStringLiteral("expected-value"));

  const ProcessResult result = ProcessRunner::runSync(
      QStringLiteral("/bin/sh"),
      {QStringLiteral("-c"),
       QStringLiteral("printf %s \"$CB_PROCESS_RUNNER_TEST\"")},
      5000, environment);
  QVERIFY(result.succeeded());
  QCOMPARE(result.standardOutput, QByteArray("expected-value"));
}

void ProcessRunnerTest::runAsyncDeliversResultOnce() {
  QEventLoop loop;
  int callbacks = 0;
  ProcessResult received;

  ProcessRunner::runAsync(
      this, QStringLiteral("/bin/sh"),
      {QStringLiteral("-c"),
       QStringLiteral("printf async-out; printf async-err >&2; exit 7")},
      5000,
      [&](const ProcessResult &result) {
        ++callbacks;
        received = result;
        loop.quit();
      });

  QTimer::singleShot(8000, &loop, &QEventLoop::quit);
  loop.exec();

  QCOMPARE(callbacks, 1);
  QVERIFY(received.started);
  QCOMPARE(received.exitCode, 7);
  QCOMPARE(received.standardOutput, QByteArray("async-out"));
  QCOMPARE(received.standardError, QStringLiteral("async-err"));
}

void ProcessRunnerTest::runAsyncTimeoutReportsPartialOutputAndKilledStatus() {
  QEventLoop loop;
  int callbacks = 0;
  ProcessResult received;
  ProcessRunner::runAsync(
      this, QStringLiteral("/bin/sh"),
      {QStringLiteral("-c"), QStringLiteral("printf before-timeout; exec sleep 10")}, 100,
      [&](const ProcessResult &result) {
        ++callbacks;
        received = result;
        loop.quit();
      });

  QTimer::singleShot(3000, &loop, &QEventLoop::quit);
  loop.exec();

  QCOMPARE(callbacks, 1);
  QVERIFY(received.started);
  QVERIFY(received.timedOut);
  QCOMPARE(received.exitCode, -1);
  QCOMPARE(received.standardOutput, QByteArray("before-timeout"));
  QVERIFY(!received.succeeded());
}

QTEST_GUILESS_MAIN(ProcessRunnerTest)
#include "process_runner_test.moc"
