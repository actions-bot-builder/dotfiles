#include "mock_http_server.h"

#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonDocument>
#include <QPointer>
#include <QTcpSocket>

#include <algorithm>
#include <limits>

namespace CommonQtTest {

QByteArray httpResponse(int status, const char *reason, const QByteArray &body,
                        const QByteArray &headers) {
  return "HTTP/1.1 " + QByteArray::number(status) + ' ' + reason + "\r\n" +
         headers + "Content-Length: " + QByteArray::number(body.size()) +
         "\r\nConnection: close\r\n\r\n" + body;
}

QByteArray jsonResponse(const QByteArray &body, const QByteArray &headers) {
  return httpResponse(200, "OK", body,
                      "Content-Type: application/json\r\n" + headers);
}

QByteArray sseResponse(const QByteArray &body) {
  return httpResponse(200, "OK", body, "Content-Type: text/event-stream\r\n");
}

} // namespace CommonQtTest

MockHttpServer::MockHttpServer(QObject *parent) : QTcpServer(parent) {
  connect(this, &QTcpServer::newConnection, this, [this]() {
    while (hasPendingConnections()) {
      QTcpSocket *socket = nextPendingConnection();
      connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
        readRequest(socket);
      });
      connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
        m_requestBuffers.remove(socket);
        socket->deleteLater();
      });
    }
  });
}

void MockHttpServer::readRequest(QTcpSocket *socket) {
  QByteArray &buffer = m_requestBuffers[socket];
  buffer.append(socket->readAll());

  const int headerEnd = buffer.indexOf("\r\n\r\n");
  if (headerEnd < 0) {
    emit incompleteRequestDataReceived();
    return;
  }

  const QByteArray headers = buffer.left(headerEnd);
  qsizetype contentLength = 0;
  const QList<QByteArray> lines = headers.split('\n');
  for (qsizetype i = 1; i < lines.size(); ++i) {
    const QByteArray line = lines.at(i).trimmed();
    const qsizetype colon = line.indexOf(':');
    if (colon < 0 || line.first(colon).trimmed().compare(
                          "Content-Length", Qt::CaseInsensitive) != 0) {
      continue;
    }

    bool ok = false;
    const qlonglong parsedLength = line.mid(colon + 1).trimmed().toLongLong(&ok);
    if (!ok || parsedLength < 0 ||
        parsedLength > std::numeric_limits<qsizetype>::max()) {
      socket->disconnectFromHost();
      return;
    }
    contentLength = static_cast<qsizetype>(parsedLength);
    break;
  }

  const qsizetype bodyStart = headerEnd + 4;
  if (contentLength > std::numeric_limits<qsizetype>::max() - bodyStart) {
    socket->disconnectFromHost();
    return;
  }
  const qsizetype requestLength = bodyStart + contentLength;
  if (buffer.size() < requestLength) {
    emit incompleteRequestDataReceived();
    return;
  }

  const QByteArray requestBytes = buffer.left(requestLength);
  buffer.remove(0, requestLength);
  const int firstLineEnd = requestBytes.indexOf("\r\n");
  if (firstLineEnd <= 0) {
    socket->disconnectFromHost();
    return;
  }

  const QStringList parts =
      QString::fromUtf8(requestBytes.left(firstLineEnd)).split(' ', Qt::SkipEmptyParts);
  if (parts.size() < 2) {
    socket->disconnectFromHost();
    return;
  }

  Request request;
  request.method = parts[0];
  request.path = parts[1];
  request.body = requestBytes.mid(bodyStart, contentLength);
  const QByteArray headerLines = requestBytes.mid(firstLineEnd + 2, headerEnd - firstLineEnd - 2);
  for (const QByteArray &line : headerLines.split('\n')) {
    const QByteArray trimmed = line.trimmed();
    const qsizetype colon = trimmed.indexOf(':');
    if (colon <= 0) {
      continue;
    }
    request.headers.insert(
        QString::fromLatin1(trimmed.left(colon).trimmed()).toLower(),
        trimmed.mid(colon + 1).trimmed());
  }
  receivedRequests.append(request);
  emit requestReceived();
  respond(socket, request);
}

void MockHttpServer::respond(QTcpSocket *socket, const Request &request) {
  QByteArray response;
  if (responseHandler) {
    const QByteArray result = responseHandler(request);
    response = result.startsWith("HTTP/1.")
                   ? result
                   : CommonQtTest::jsonResponse(result);
  } else {
    response = CommonQtTest::jsonResponse("[]");
  }

  const QPointer<QTcpSocket> guardedSocket(socket);
  const auto sendResponse = [this, guardedSocket, response, request]() {
    if (!guardedSocket ||
        guardedSocket->state() == QAbstractSocket::UnconnectedState) {
      return;
    }
    guardedSocket->write(response);
    guardedSocket->flush();
    ++responsesSent;
    ++responsesSentByPath[request.method + " " + request.path];
    guardedSocket->disconnectFromHost();
  };
  if (responseDelayMs > 0) {
    QTimer::singleShot(responseDelayMs, this, sendResponse);
  } else {
    sendResponse();
  }
}

int MockHttpServer::requestCount(const QString &method,
                                 const QString &path) const {
  return std::count_if(receivedRequests.cbegin(), receivedRequests.cend(),
                       [&](const Request &request) {
                         return request.method == method &&
                                request.path == path;
                       });
}

bool MockHttpServer::hasRequestBody(const QString &path,
                                    const QByteArray &fragment) const {
  return std::any_of(receivedRequests.cbegin(), receivedRequests.cend(),
                     [&](const Request &request) {
                       return request.path == path &&
                              request.body.contains(fragment);
                     });
}

QJsonObject MockHttpServer::lastBody(const QString &path) const {
  for (auto it = receivedRequests.crbegin(); it != receivedRequests.crend();
       ++it) {
    if (it->path == path) {
      return QJsonDocument::fromJson(it->body).object();
    }
  }
  return {};
}

MockHttpServer::Request waitForRequest(MockHttpServer &server,
                                       const QString &path,
                                       const QString &method,
                                       int timeoutMs) {
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < timeoutMs) {
    for (int i = 0; i < server.receivedRequests.size(); ++i) {
      const MockHttpServer::Request &request = server.receivedRequests[i];
      if (request.path == path && request.method == method) {
        return server.receivedRequests.takeAt(i);
      }
    }
    const int remaining = timeoutMs - static_cast<int>(timer.elapsed());
    if (remaining <= 0) {
      break;
    }

    QEventLoop wait;
    QTimer timeout;
    timeout.setSingleShot(true);
    QObject::connect(&server, &MockHttpServer::requestReceived, &wait,
                     &QEventLoop::quit);
    QObject::connect(&timeout, &QTimer::timeout, &wait, &QEventLoop::quit);
    timeout.start(remaining);
    wait.exec();
  }
  return {};
}
