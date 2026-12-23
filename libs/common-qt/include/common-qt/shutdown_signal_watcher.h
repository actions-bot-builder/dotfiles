#pragma once

#include <QObject>

class QSocketNotifier;

namespace CommonUi {

/// Forwards SIGTERM, SIGINT and SIGHUP into the Qt event loop via a self-pipe:
/// the handler only performs an async-signal-safe write(); a QSocketNotifier
/// drains the pipe on the GUI thread and emits terminationSignalReceived(), so
/// slots may safely touch widgets and flush pending saves.
class ShutdownSignalWatcher : public QObject {
  Q_OBJECT
public:
  explicit ShutdownSignalWatcher(QObject *parent = nullptr);
  ~ShutdownSignalWatcher() override;

  /// Installs the handlers. Returns false when the self-pipe cannot be made.
  bool install();
  void uninstall();
  bool isInstalled() const { return m_notifier != nullptr; }

signals:
  void terminationSignalReceived(int signalNumber);

private:
  static void handleSignal(int signalNumber);
  void drainPendingSignals();

  int m_readFd = -1;
  int m_writeFd = -1;
  QSocketNotifier *m_notifier = nullptr;
};

}