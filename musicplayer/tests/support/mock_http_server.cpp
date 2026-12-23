#include "mock_http_server.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QJsonDocument>
#include <QPointer>
#include <QTcpSocket>
#include <QThread>

#include <algorithm>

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
        const QByteArray data = socket->readAll();
        const int firstLineEnd = data.indexOf("\r\n");
        if (firstLineEnd <= 0) {
          return;
        }
        const QStringList parts =
            QString::fromUtf8(data.left(firstLineEnd)).split(' ');
        if (parts.size() < 2) {
          return;
        }

        Request request;
        request.method = parts[0];
        request.path = parts[1];
        const int bodyStart = data.indexOf("\r\n\r\n");
        if (bodyStart >= 0) {
          int lineStart = firstLineEnd + 2;
          while (lineStart < bodyStart) {
            const int lineEnd = data.indexOf("\r\n", lineStart);
            if (lineEnd < 0 || lineEnd > bodyStart) {
              break;
            }
            const QByteArray line = data.mid(lineStart, lineEnd - lineStart);
            const int colon = line.indexOf(':');
            if (colon > 0) {
              request.headers.insert(line.left(colon).trimmed().toLower(),
                                     line.mid(colon + 1).trimmed());
            }
            lineStart = lineEnd + 2;
          }
          request.body = data.mid(bodyStart + 4);
        }
        receivedRequests.append(request);

        QByteArray response;
        if (responseHandler) {
          const QByteArray result = responseHandler(request);
          response = result.startsWith("HTTP/1.") ? result
                                                  : CommonQtTest::jsonResponse(
                                                        result);
        } else {
          response = CommonQtTest::jsonResponse("[]");
        }

        const QPointer<QTcpSocket> guardedSocket(socket);
        const auto sendResponse = [this, guardedSocket, response, request]() {
          if (!guardedSocket || guardedSocket->state() == QAbstractSocket::UnconnectedState) {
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
      });
      connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
    }
  });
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
    QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
    QThread::msleep(10);
  }
  return {};
}
