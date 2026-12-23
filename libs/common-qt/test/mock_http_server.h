#pragma once

#include <QByteArray>
#include <QHash>
#include <QJsonObject>
#include <QString>
#include <QTcpServer>
#include <QTimer>

#include <functional>

namespace CommonQtTest {

/// HTTP/1.1 response with `body` sent verbatim.
QByteArray httpResponse(int status, const char *reason, const QByteArray &body,
                        const QByteArray &headers = QByteArray());
/// 200 JSON response.
QByteArray jsonResponse(const QByteArray &body,
                        const QByteArray &headers = QByteArray());
/// 200 event-stream response.
QByteArray sseResponse(const QByteArray &body);

} // namespace CommonQtTest

/// Test HTTP server for exercising network clients without external backends.
class MockHttpServer : public QTcpServer {
  Q_OBJECT
public:
  struct Request {
    QString method;
    QString path;
    QByteArray body;
    /// Lower-cased header names mapped to trimmed values.
    QHash<QString, QByteArray> headers;
  };

  explicit MockHttpServer(QObject *parent = nullptr);

  QList<Request> receivedRequests;
  std::function<QByteArray(const Request &)> responseHandler;
  int responseDelayMs = 0;
  int responsesSent = 0;
  QHash<QString, int> responsesSentByPath;

  QString apiUrl() const {
    return QStringLiteral("http://127.0.0.1:%1/api").arg(serverPort());
  }

  int requestCount(const QString &method, const QString &path) const;
  bool hasRequestBody(const QString &path, const QByteArray &fragment) const;
  QJsonObject lastBody(const QString &path) const;

signals:
  /// Emitted after one complete request has been recorded.
  void requestReceived();

  /// Emitted when more bytes are needed to finish a request currently buffered.
  /// Test clients can use this to exercise fragmented writes deterministically.
  void incompleteRequestDataReceived();

private:
  void readRequest(QTcpSocket *socket);
  void respond(QTcpSocket *socket, const Request &request);

  QHash<QTcpSocket *, QByteArray> m_requestBuffers;
};

/// Waits for matching request and removes it from the server queue.
MockHttpServer::Request waitForRequest(MockHttpServer &server,
                                       const QString &path,
                                       const QString &method,
                                       int timeoutMs = 3000);
