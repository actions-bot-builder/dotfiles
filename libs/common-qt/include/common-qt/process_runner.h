#pragma once

#include <QByteArray>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <memory>

class QObject;

namespace CommonUi {

/// Outcome of one subprocess invocation. A normal exit supplies the child's
/// exit code. A failed start, crash, cancellation or timeout yields -1.
struct ProcessResult {
  bool started = false;
  bool timedOut = false;
  bool cancelled = false;
  int exitCode = -1;
  QByteArray standardOutput;
  QString standardError;
  QString errorString;

  bool succeeded() const { return started && !timedOut && exitCode == 0; }
};

/// Runs an external program with a bounded lifetime, collecting both output
/// channels.
class ProcessRunner {
public:
  using Callback = std::function<void(const ProcessResult &)>;
  /// Set to true by an owner that is shutting down. Checked while the runSync
  /// loop waits, so a worker blocked in JobQueue can be killed instead of
  /// holding its pool alive for the whole timeout.
  using CancelToken = std::shared_ptr<std::atomic_bool>;

  /// Blocking run. Safe from a worker thread, not from the GUI thread.
  /// An empty `environment` inherits the parent environment. A non-empty
  /// `stdinData` is written to the child and its write channel is closed, so a
  /// filter program sees end-of-file.
  static ProcessResult runSync(const QString &program, const QStringList &arguments,
                               int timeoutMs = 30000,
                               const QProcessEnvironment &environment = QProcessEnvironment(),
                               const QByteArray &stdinData = QByteArray());

  /// Blocking run that aborts as soon as `cancelToken` is set. The child is
  /// killed, its partial output is still collected, and the result carries
  /// `cancelled = true`.
  static ProcessResult runSync(const QString &program, const QStringList &arguments,
                               const CancelToken &cancelToken, int timeoutMs = 30000,
                               const QProcessEnvironment &environment = QProcessEnvironment(),
                               const QByteArray &stdinData = QByteArray());

  /// Non-blocking run. The callback fires on `context`'s thread and is dropped
  /// if the context is destroyed first. A timeout of 0 disables it. A
  /// non-empty `stdinData` is written to the child and its write channel is
  /// closed, so a filter program sees end-of-file.
  static void runAsync(QObject *context, const QString &program, const QStringList &arguments,
                       int timeoutMs, Callback onFinished,
                       const QProcessEnvironment &environment = QProcessEnvironment(),
                       const QByteArray &stdinData = QByteArray());
};

}
