#include <common-qt/job_queue.h>

#include <QElapsedTimer>
#include <QSemaphore>
#include <QThread>
#include <QtTest>

#include <atomic>
#include <memory>
#include <thread>

using CommonUi::JobQueue;

class JobQueueTest : public QObject {
  Q_OBJECT

private slots:
  void runsWorkAndReportsCompletion();
  void deliversProgressBeforeCompletion();
  void cancelAllAbandonsResults();
  void newerGenerationDropsStaleOutputs();
  void ownerDestructionDropsQueuedDeliveries();
  void generationReadsStayConsistentWhileAdvancing();
};

void JobQueueTest::runsWorkAndReportsCompletion() {
  QObject owner;
  JobQueue<int, int> queue(&owner, 2);

  QList<int> completed;
  int finished = 0;
  queue.setHandlers(
      {}, [&completed](quint64, int output) { completed.append(output); },
      [&finished](quint64) { ++finished; });

  const quint64 generation = queue.startGeneration();
  queue.submit(generation, 21,
               [](const int &input, const JobQueue<int, int>::CancelToken &,
                  const JobQueue<int, int>::Emit &) { return input * 2; });

  QCOMPARE(queue.pendingJobs(), 1);
  QTRY_COMPARE_WITH_TIMEOUT(finished, 1, 5000);
  QCOMPARE(completed, QList<int>{42});
  QCOMPARE(queue.pendingJobs(), 0);
}

void JobQueueTest::deliversProgressBeforeCompletion() {
  QObject owner;
  JobQueue<int, int> queue(&owner, 1);

  QList<int> progress;
  QList<int> completed;
  int finished = 0;
  queue.setHandlers(
      [&progress](quint64, int output) { progress.append(output); },
      [&completed](quint64, int output) { completed.append(output); },
      [&finished](quint64) { ++finished; });

  const quint64 generation = queue.startGeneration();
  queue.submit(
      generation, 0,
      [](const int &, const JobQueue<int, int>::CancelToken &,
         const JobQueue<int, int>::Emit &report) {
        report(1);
        report(2);
        return 3;
      });

  QTRY_COMPARE_WITH_TIMEOUT(finished, 1, 5000);
  QCOMPARE(progress, QList<int>({1, 2}));
  QCOMPARE(completed, QList<int>{3});
}

void JobQueueTest::cancelAllAbandonsResults() {
  QObject owner;
  JobQueue<int, int> queue(&owner, 1);

  QList<int> completed;
  QList<quint64> finished;
  queue.setHandlers(
      {}, [&completed](quint64, int output) { completed.append(output); },
      [&finished](quint64 generation) { finished.append(generation); });

  const quint64 generation = queue.startGeneration();
  queue.submit(
      generation, 0,
      [](const int &, const JobQueue<int, int>::CancelToken &cancelled,
         const JobQueue<int, int>::Emit &) {
        QElapsedTimer timer;
        timer.start();
        while (!cancelled->load() && timer.elapsed() < 3000) {
          QThread::msleep(10);
        }
        return 7;
      });

  QTRY_COMPARE_WITH_TIMEOUT(queue.pendingJobs(), 1, 2000);
  queue.cancelAll();
  QCOMPARE(queue.pendingJobs(), 0);
  QCOMPARE(finished.size(), 1);
  QCOMPARE(finished.first(), generation);

  QTest::qWait(150);
  QVERIFY2(completed.isEmpty(),
           "a cancelled job must not deliver its result");
}

void JobQueueTest::newerGenerationDropsStaleOutputs() {
  QObject owner;
  JobQueue<int, int> queue(&owner, 2);

  QList<quint64> completedGenerations;
  queue.setHandlers({},
                    [&completedGenerations](quint64 generation, int) {
                      completedGenerations.append(generation);
                    },
                    [](quint64) {});

  const quint64 stale = queue.startGeneration();
  queue.submit(
      stale, 0,
      [](const int &, const JobQueue<int, int>::CancelToken &cancelled,
         const JobQueue<int, int>::Emit &) {
        QElapsedTimer timer;
        timer.start();
        while (!cancelled->load() && timer.elapsed() < 200) {
          QThread::msleep(5);
        }
        return 1;
      });

  const quint64 fresh = queue.startGeneration();
  QVERIFY(fresh > stale);
  queue.submit(fresh, 0,
               [](const int &, const JobQueue<int, int>::CancelToken &,
                  const JobQueue<int, int>::Emit &) { return 2; });

  QTRY_VERIFY_WITH_TIMEOUT(completedGenerations.contains(fresh), 3000);
  QTest::qWait(300);
  QVERIFY2(!completedGenerations.contains(stale),
           "outputs from a superseded generation must be dropped");
  QCOMPARE(completedGenerations.count(fresh), 1);
}

void JobQueueTest::ownerDestructionDropsQueuedDeliveries() {
  auto owner = std::make_unique<QObject>();
  JobQueue<int, int> queue(owner.get(), 1);
  QSemaphore progressPosted;
  QSemaphore allowWorkToFinish;
  std::atomic_bool workReturned{false};
  int callbacks = 0;
  queue.setHandlers([&](quint64, int) { ++callbacks; },
                    [&](quint64, int) { ++callbacks; },
                    [&](quint64) { ++callbacks; });

  const quint64 generation = queue.startGeneration();
  queue.submit(
      generation, 0,
      [&](const int &, const JobQueue<int, int>::CancelToken &,
          const JobQueue<int, int>::Emit &report) {
        report(1);
        progressPosted.release();
        allowWorkToFinish.acquire();
        workReturned.store(true);
        return 2;
      });

  QVERIFY(progressPosted.tryAcquire(1, 3000));
  owner.reset();
  allowWorkToFinish.release();
  QTRY_VERIFY_WITH_TIMEOUT(workReturned.load(), 3000);
  QTest::qWait(100);
  QCOMPARE(callbacks, 0);
}

void JobQueueTest::generationReadsStayConsistentWhileAdvancing() {
  JobQueue<int, int> queue(nullptr, 1);
  std::atomic_bool done{false};
  std::atomic_bool monotonic{true};
  std::thread reader([&]() {
    quint64 previous = queue.generation();
    while (!done.load()) {
      const quint64 current = queue.generation();
      if (current < previous) {
        monotonic.store(false);
      }
      previous = current;
    }
  });

  for (int i = 0; i < 10000; ++i) {
    queue.startGeneration();
  }
  done.store(true);
  reader.join();

  QCOMPARE(queue.generation(), quint64(10000));
  QVERIFY(monotonic.load());
}

QTEST_GUILESS_MAIN(JobQueueTest)
#include "job_queue_test.moc"
