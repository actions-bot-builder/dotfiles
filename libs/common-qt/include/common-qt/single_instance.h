#pragma once

#include <QLocalServer>
#include <QLockFile>
#include <QObject>
#include <QString>
#include <functional>
#include <memory>
#include <optional>

class QWidget;

namespace CommonUi {

/// Enforces one running instance per application through a local socket; later
/// launches activate the existing window. `stopListening()` releases the
/// socket and lock before shutdown handlers run, preventing a relaunch from
/// being handed to a process that is already tearing down.

class SingleInstance : public QObject {
  Q_OBJECT
public:
  using ActivationHandler = std::function<void(const QString &payload)>;
  /// Handles a message that wants an answer (an IPC command rather than a
  /// launch). Returning std::nullopt means "not a request", and the payload
  /// goes to the activation handler instead.
  using RequestHandler = std::function<std::optional<QString>(const QString &payload)>;

  explicit SingleInstance(const QString &appId, QObject *parent = nullptr);
  ~SingleInstance() override;

  /// True when another instance answered this launch. The payload is handed
  /// to that instance, which is expected to activate its window.
  bool hasPrevious(const QString &payload = QString(), int timeoutMs = 350);
  bool listen(ActivationHandler handler = nullptr, RequestHandler responder = nullptr);

  /// Stops answering launches: closes and unlinks the socket and releases the
  /// lock file, so the next launch starts its own instance. Idempotent.
  void stopListening();
  bool isListening() const { return m_server != nullptr; }

  static void activateWindow(QWidget *window);

private:
  void onNewConnection();
  void handlePayload(QLocalSocket *socket, const QString &payload);

  QString m_appId;
  QString m_socketName;
  std::unique_ptr<QLockFile> m_lockFile;
  QLocalServer *m_server = nullptr;
  ActivationHandler m_handler;
  RequestHandler m_responder;
  bool m_accepting = false;
};

}
