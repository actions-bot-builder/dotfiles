#include "common-qt/process_runner.h"

#include <common-qt/prelude.h>

namespace CommonUi {

namespace {

class GuardedProcess : public QProcess {
public:
  using QProcess::QProcess;
  ~GuardedProcess() override {
    blockSignals(true);
    disconnect();
    if (state() != QProcess::NotRunning) {
      kill();
      waitForFinished();
    }
  }
};

// Shared by the sync and async paths so both report the same result.
void collect(QProcess &process, ProcessResult &result) {
  result.standardOutput = process.readAllStandardOutput();
  result.standardError = QString::fromUtf8(process.readAllStandardError());
  result.exitCode = result.started && !result.timedOut && !result.cancelled &&
                            process.exitStatus() == QProcess::NormalExit
                        ? process.exitCode() : -1;
  result.errorString = process.errorString();
}

void applyEnvironment(QProcess &process, const QProcessEnvironment &environment) {
  if (!environment.isEmpty()) {
    process.setProcessEnvironment(environment);
  }
}

}
ProcessResult ProcessRunner::runSync(const QString &program, const QStringList &arguments,
                                     int timeoutMs, const QProcessEnvironment &environment,
                                     const QByteArray &stdinData) {
  return runSync(program, arguments, CancelToken(), timeoutMs, environment, stdinData);
}

ProcessResult ProcessRunner::runSync(const QString &program, const QStringList &arguments,
                                     const CancelToken &cancelToken, int timeoutMs,
                                     const QProcessEnvironment &environment,
                                     const QByteArray &stdinData) {
  ProcessResult result;
  QProcess process;
  applyEnvironment(process, environment);
  process.start(program, arguments);

  // A missing binary must not stall the caller for the full timeout.
  if (!process.waitForStarted(3000)) {
    collect(process, result);
    return result;
  }
  result.started = true;
  if (!stdinData.isEmpty()) {
    process.write(stdinData);
    process.closeWriteChannel();
  }

  // One bounded wait at a time: a single waitForFinished(timeoutMs) cannot see
  // a cancellation arriving mid-run, and the owner of the pool is waiting for
  // this job (and this child) before it can finish shutting down.
  QElapsedTimer elapsed;
  elapsed.start();
  while (process.state() != QProcess::NotRunning) {
    if (cancelToken && cancelToken->load()) {
      result.cancelled = true;
      process.kill();
      process.waitForFinished(1000);
      collect(process, result);
      return result;
    }
    if (timeoutMs > 0 && elapsed.elapsed() >= timeoutMs) {
      result.timedOut = true;
      process.kill();
      process.waitForFinished(1000);
      collect(process, result);
      return result;
    }
    process.waitForFinished(100);
  }

  collect(process, result);
  return result;
}

void ProcessRunner::runAsync(QObject *context, const QString &program, const QStringList &arguments,
                             int timeoutMs, Callback onFinished,
                             const QProcessEnvironment &environment, const QByteArray &stdinData) {
  if (!context) {
    return;
  }

  const QPointer<QObject> contextGuard(context);
  auto *process = new GuardedProcess(context);
  applyEnvironment(*process, environment);

  // Failed start and the exit signal can both finish, so deliver once.
  auto completed = std::make_shared<bool>(false);
  auto result = std::make_shared<ProcessResult>();
  auto deliver = std::make_shared<std::function<void()>>();
  *deliver = [contextGuard, process, completed, result,
              onFinished = std::move(onFinished)]() {
    if (*completed) {
      return;
    }
    *completed = true;
    process->deleteLater();
    if (contextGuard && onFinished) {
      onFinished(*result);
    }
  };

  QObject::connect(
      process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished),
      context, [process, result, deliver](int, QProcess::ExitStatus) {
        result->started = true;
        collect(*process, *result);
        (*deliver)();
      });

  QObject::connect(process, &QProcess::errorOccurred, context,
                   [process, result, deliver](QProcess::ProcessError error) {
                     if (error != QProcess::FailedToStart) {
                       return;
                     }
                     result->started = false;
                     result->exitCode = -1;
                     result->errorString = process->errorString();
                     (*deliver)();
                   });

  if (timeoutMs > 0) {
    QTimer::singleShot(timeoutMs, process,
                       [process, result, completed, deliver]() {
                         if (*completed ||
                             process->state() == QProcess::NotRunning) {
                           return;
                         }
                         result->timedOut = true;
                         process->kill();
                         // Let `finished` report partial output, but deliver
                         // anyway if the child never exits.
                         QTimer::singleShot(1000, process,
                                            [process, result, completed, deliver]() {
                                              if (*completed) {
                                                return;
                                              }
                                              collect(*process, *result);
                                              (*deliver)();
                                            });
                       });
  }

  if (!stdinData.isEmpty()) {
    QObject::connect(process, &QProcess::started, context, [process, stdinData]() {
      process->write(stdinData);
      process->closeWriteChannel();
    });
  }
  process->start(program, arguments);
}

}
