#include "common-qt/single_instance.h"

#include <common-qt/widgets.h>
#include <QDir>
#include <QLocalSocket>
#include <QWindow>

#ifdef HAVE_KF6_WINDOWSYSTEM
#include <KWindowSystem>
#endif

namespace CommonUi {

namespace {

/// How long listen() waits for a live instance's lock file. Only a process that
/// is on its way out holds it while this instance starts -- it calls
/// stopListening() first and releases the lock right after closing the socket.
constexpr int kLockWaitMs = 1000;
constexpr qsizetype kMaxMessageBytes = 64 * 1024;

}
SingleInstance::SingleInstance(const QString &appId, QObject *parent)
    : QObject(parent), m_appId(appId), m_socketName(appId + "-singleton") {
  QString runtimeDirectory =
      QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
  if (runtimeDirectory.isEmpty()) {
    runtimeDirectory = QDir::tempPath();
  }
  const QString lockPath = QDir(runtimeDirectory).filePath(appId + QStringLiteral(".lock"));
  m_lockFile = std::make_unique<QLockFile>(lockPath);
  m_lockFile->setStaleLockTime(0);
}

SingleInstance::~SingleInstance() {
  stopListening();
}

void SingleInstance::stopListening() {
  m_accepting = false;
  if (m_server) {
    // removeServer() unlinks the socket file; close() alone leaves it behind
    // and a relaunch would connect to nothing but still fail to bind it.
    m_server->close();
    QLocalServer::removeServer(m_socketName);
    m_server->deleteLater();
    m_server = nullptr;
  }
  if (m_lockFile && m_lockFile->isLocked()) {
    m_lockFile->unlock();
  }
}

bool SingleInstance::hasPrevious(const QString &payload, int timeoutMs) {
  QLocalSocket socket;
  socket.connectToServer(m_socketName);
  if (socket.waitForConnected(timeoutMs)) {
    socket.write(payload.toUtf8() + "\n");
    socket.waitForBytesWritten(250);
    socket.disconnectFromServer();
    return true;
  }
  return false;
}

bool SingleInstance::listen(ActivationHandler handler, RequestHandler responder) {
  m_handler = std::move(handler);
  m_responder = std::move(responder);

  if (!m_lockFile->tryLock(kLockWaitMs)) {
    return false;
  }

  m_server = new QLocalServer(this);
  QLocalServer::removeServer(m_socketName);
  if (!m_server->listen(m_socketName)) {
    stopListening();
    return false;
  }
  m_accepting = true;

  connect(m_server, &QLocalServer::newConnection, this, &SingleInstance::onNewConnection);

  // Stop answering before the application's own quit handlers run: they can
  // block for seconds, and a launch during that window must start a new
  // instance rather than revive this one.
  if (QCoreApplication *app = QCoreApplication::instance()) {
    connect(app, &QCoreApplication::aboutToQuit, this, &SingleInstance::stopListening,
            Qt::UniqueConnection);
  }
  if (QGuiApplication *guiApp = qobject_cast<QGuiApplication *>(QCoreApplication::instance())) {
    connect(guiApp, &QGuiApplication::lastWindowClosed, this, &SingleInstance::stopListening,
            Qt::UniqueConnection);
  }
  return true;
}

void SingleInstance::onNewConnection() {
  while (m_server && m_server->hasPendingConnections()) {
    QLocalSocket *socket = m_server->nextPendingConnection();
    if (!socket) {
      continue;
    }

    auto handled = std::make_shared<bool>(false);
    auto message = std::make_shared<QByteArray>();
    const auto handle = [this, handled, message, socket](bool disconnected) {
      if (*handled) {
        return;
      }

      message->append(socket->readAll());
      if (message->size() > kMaxMessageBytes) {
        *handled = true;
        socket->abort();
        return;
      }

      QByteArray payload;
      const qsizetype newline = message->indexOf('\n');
      if (newline >= 0) {
        if (newline != message->size() - 1) {
          *handled = true;
          socket->abort();
          return;
        }
        payload = message->left(newline);
        if (payload.endsWith('\r')) {
          payload.chop(1);
        }
      } else if (disconnected) {
        payload = *message;
      } else {
        return;
      }

      const QString decoded = QString::fromUtf8(payload.constData(), payload.size());
      if (decoded.toUtf8() != payload) {
        *handled = true;
        socket->abort();
        return;
      }
      *handled = true;
      handlePayload(socket, decoded.trimmed());
    };

    connect(socket, &QLocalSocket::readyRead, this, [handle]() { handle(false); });

    // Qt never emits readyRead() for a connection closed without data, so an
    // empty launch must still activate the running window. The socket is
    // deleted only here: an IPC reply may still be flushing when the handler
    // returns.
    connect(socket, &QLocalSocket::disconnected, this, [socket, handle]() {
      handle(true);
      socket->deleteLater();
    });
  }
}

void SingleInstance::handlePayload(QLocalSocket *socket, const QString &payload) {
  // A connection accepted just before the quit handler ran must not bring the
  // window back: the process is going away, and the launch that made it will
  // have started its own instance by now.
  if (!m_accepting || QCoreApplication::closingDown()) {
    socket->disconnectFromServer();
    return;
  }

  if (m_responder) {
    if (const std::optional<QString> reply = m_responder(payload)) {
      socket->write(reply->toUtf8());
      socket->flush();
      socket->waitForBytesWritten(250);
      socket->disconnectFromServer();
      return;
    }
  }

  if (m_handler) {
    m_handler(payload);
  }
}

void SingleInstance::activateWindow(QWidget *window) {
  if (!window) {
    return;
  }

  window->setWindowState((window->windowState() & ~Qt::WindowMinimized) | Qt::WindowActive);
  window->show();
  window->raise();
  window->activateWindow();

#ifdef HAVE_KF6_WINDOWSYSTEM
  if (QWindow *winHandle = window->windowHandle()) {
    KWindowSystem::activateWindow(winHandle);
  }
#endif
}

}
