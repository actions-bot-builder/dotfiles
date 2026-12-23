#include "common-qt/shutdown_signal_watcher.h"

#include <QSocketNotifier>

#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace CommonUi {

namespace {

int g_signalWriteFd = -1;

void setDefaultSignalHandler(int signalNumber) {
  struct sigaction action;
  std::memset(&action, 0, sizeof(action));
  action.sa_handler = SIG_DFL;
  sigemptyset(&action.sa_mask);
  sigaction(signalNumber, &action, nullptr);
}

}
ShutdownSignalWatcher::ShutdownSignalWatcher(QObject *parent)
    : QObject(parent) {}

ShutdownSignalWatcher::~ShutdownSignalWatcher() { uninstall(); }

bool ShutdownSignalWatcher::install() {
  if (m_notifier) {
    return true;
  }

  int fds[2] = {-1, -1};
  if (::socketpair(AF_UNIX, SOCK_STREAM, 0, fds) != 0) {
    return false;
  }
  m_readFd = fds[0];
  m_writeFd = fds[1];

  // Non-blocking read side so draining stops at EAGAIN instead of blocking.
  const int flags = ::fcntl(m_readFd, F_GETFL, 0);
  if (flags >= 0) {
    ::fcntl(m_readFd, F_SETFL, flags | O_NONBLOCK);
  }
  g_signalWriteFd = m_writeFd;

  m_notifier = new QSocketNotifier(m_readFd, QSocketNotifier::Read, this);
  connect(m_notifier, &QSocketNotifier::activated, this,
          &ShutdownSignalWatcher::drainPendingSignals);

  struct sigaction action;
  std::memset(&action, 0, sizeof(action));
  action.sa_handler = &ShutdownSignalWatcher::handleSignal;
  sigemptyset(&action.sa_mask);
  action.sa_flags = SA_RESTART;
  sigaction(SIGTERM, &action, nullptr);
  sigaction(SIGINT, &action, nullptr);
  sigaction(SIGHUP, &action, nullptr);
  return true;
}

void ShutdownSignalWatcher::uninstall() {
  if (m_notifier) {
    m_notifier->setEnabled(false);
    delete m_notifier;
    m_notifier = nullptr;
  }

  setDefaultSignalHandler(SIGTERM);
  setDefaultSignalHandler(SIGINT);
  setDefaultSignalHandler(SIGHUP);

  g_signalWriteFd = -1;
  if (m_readFd >= 0) {
    ::close(m_readFd);
    m_readFd = -1;
  }
  if (m_writeFd >= 0) {
    ::close(m_writeFd);
    m_writeFd = -1;
  }
}

void ShutdownSignalWatcher::handleSignal(int signalNumber) {
  const int fd = g_signalWriteFd;
  if (fd < 0) {
    return;
  }
  // async-signal-safe write; the QSocketNotifier drains it on the main thread.
  const unsigned char payload = static_cast<unsigned char>(signalNumber);
  const ssize_t written = ::write(fd, &payload, 1);
  (void)written;
}

void ShutdownSignalWatcher::drainPendingSignals() {
  if (m_readFd < 0) {
    return;
  }
  unsigned char buffer[64];
  for (;;) {
    const ssize_t bytes = ::read(m_readFd, buffer, sizeof(buffer));
    if (bytes <= 0) {
      break;
    }
    for (ssize_t i = 0; i < bytes; ++i) {
      emit terminationSignalReceived(static_cast<int>(buffer[i]));
    }
  }
}

}