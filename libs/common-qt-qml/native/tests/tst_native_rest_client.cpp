#include "../NativeRestClient.h"

#include <common-qt/pending_network_tracker.h>

#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QHash>
#include <QList>
#include <QSet>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>
#include <QtTest>

namespace {

class HttpTestServer final : public QTcpServer {
public:
    struct Request {
        QString method;
        QByteArray target;
        QByteArray rawHeaders;
        QByteArray body;
    };

    QByteArray responseBody = QByteArrayLiteral("{}");
    int responseStatus = 200;
    int responseDelayMs = 0;
    QList<Request> requests;

    explicit HttpTestServer(QObject *parent = nullptr) : QTcpServer(parent) {
        connect(this, &QTcpServer::newConnection, this, [this]() {
            while (hasPendingConnections()) {
                QTcpSocket *socket = nextPendingConnection();
                connect(socket, &QTcpSocket::readyRead, this,
                        [this, socket]() { readRequest(socket); });
                connect(socket, &QTcpSocket::disconnected, this, [this, socket]() {
                    m_buffers.remove(socket);
                    m_handled.remove(socket);
                    socket->deleteLater();
                });
            }
        });
    }

    QUrl baseUrl() const {
        return QUrl(QStringLiteral("http://127.0.0.1:%1/api").arg(serverPort()));
    }

private:
    void readRequest(QTcpSocket *socket) {
        if (m_handled.contains(socket)) {
            return;
        }
        QByteArray &buffer = m_buffers[socket];
        buffer.append(socket->readAll());
        const qsizetype headerEnd = buffer.indexOf(QByteArrayLiteral("\r\n\r\n"));
        if (headerEnd < 0) {
            return;
        }

        const QByteArray headers = buffer.left(headerEnd);
        qsizetype contentLength = 0;
        const QList<QByteArray> headerLines = headers.split('\n');
        for (qsizetype i = 1; i < headerLines.size(); ++i) {
            const QByteArray line = headerLines.at(i).trimmed();
            const qsizetype colon = line.indexOf(':');
            if (colon > 0 && line.left(colon).trimmed().compare(
                                 QByteArrayLiteral("Content-Length"), Qt::CaseInsensitive) == 0) {
                contentLength = line.mid(colon + 1).trimmed().toLongLong();
                break;
            }
        }

        const qsizetype bodyStart = headerEnd + 4;
        if (buffer.size() < bodyStart + contentLength) {
            return;
        }

        const QByteArray bytes = buffer.left(bodyStart + contentLength);
        const qsizetype lineEnd = bytes.indexOf(QByteArrayLiteral("\r\n"));
        const QList<QByteArray> firstLine = bytes.left(lineEnd).split(' ');
        if (firstLine.size() < 2) {
            socket->disconnectFromHost();
            return;
        }

        Request request;
        request.method = QString::fromLatin1(firstLine.at(0));
        request.target = firstLine.at(1);
        request.rawHeaders = headers;
        request.body = bytes.mid(bodyStart, contentLength);
        requests.append(request);
        m_handled.insert(socket);

        const QPointer<QTcpSocket> guardedSocket(socket);
        const QByteArray statusText = responseStatus == 200
            ? QByteArrayLiteral("OK")
            : QByteArrayLiteral("Service Unavailable");
        const QByteArray response = QByteArrayLiteral("HTTP/1.1 ")
            + QByteArray::number(responseStatus) + ' ' + statusText
            + QByteArrayLiteral("\r\nContent-Type: application/json\r\nContent-Length: ")
            + QByteArray::number(responseBody.size())
            + QByteArrayLiteral("\r\nConnection: close\r\n\r\n") + responseBody;
        QTimer::singleShot(responseDelayMs, this, [guardedSocket, response]() {
            if (!guardedSocket || guardedSocket->state() == QAbstractSocket::UnconnectedState) {
                return;
            }
            guardedSocket->write(response);
            guardedSocket->flush();
            guardedSocket->disconnectFromHost();
        });
    }

    QHash<QTcpSocket *, QByteArray> m_buffers;
    QSet<QTcpSocket *> m_handled;
};

} // namespace

class NativeRestClientTest final : public QObject {
    Q_OBJECT

private slots:
    void getJsonIsAsyncAndUsesCommonClientSettings();
    void postJsonSendsAnObjectBody();
    void graphqlErrorIsExposedAsApiErrorInfo();
    void httpFailurePreservesStructuredApiError();
    void trackedWaitTimesOutWithoutBlockingRequests();
    void destroyingServiceSuppressesCallbacksAndReleasesManager();
};

void NativeRestClientTest::getJsonIsAsyncAndUsesCommonClientSettings() {
    HttpTestServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    server.responseDelayMs = 80;
    server.responseBody = QByteArrayLiteral(R"({"name":"Example"})");

    NativeRestClient client;
    client.setBaseUrl(server.baseUrl());
    client.setTimeoutMs(2000);
    client.setDefaultHeaders({{QStringLiteral("X-Client-Name"), QStringLiteral("qml-test")}});

    QSignalSpy finished(&client, &NativeRestClient::requestFinished);
    QSignalSpy waitFinished(&client, &NativeRestClient::trackedRequestsWaitFinished);
    QVERIFY(finished.isValid());
    QVERIFY(waitFinished.isValid());

    const int requestId = client.getJson(QStringLiteral("items"),
                                         {{QStringLiteral("tag"), QStringLiteral("a b")}});
    QVERIFY(requestId > 0);
    QCOMPARE(client.pendingRequestCount(), 1);
    QVERIFY(client.hasPendingRequests());
    QVERIFY(client.hasTrackedPendingRequests());
    QCOMPARE(finished.count(), 0);

    const int waitId = client.waitForTrackedRequests(2000);
    QVERIFY(waitId > 0);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);
    QTRY_COMPARE_WITH_TIMEOUT(waitFinished.count(), 1, 3000);

    const QList<QVariant> result = finished.takeFirst();
    QCOMPARE(result.at(0).toInt(), requestId);
    QVERIFY(result.at(1).toBool());
    QCOMPARE(result.at(2).toMap().value(QStringLiteral("name")).toString(),
             QStringLiteral("Example"));
    QVERIFY(result.at(3).toMap().isEmpty());
    QCOMPARE(client.pendingRequestCount(), 0);
    QVERIFY(!client.hasPendingRequests());

    QCOMPARE(waitFinished.first().at(0).toInt(), waitId);
    QVERIFY(waitFinished.first().at(1).toBool());
    QCOMPARE(server.requests.size(), 1);
    QCOMPARE(server.requests.first().method, QStringLiteral("GET"));
    QVERIFY(server.requests.first().rawHeaders.toLower().contains("x-client-name: qml-test"));
    const QUrl requestUrl = QUrl(QStringLiteral("http://localhost")
                                 + QString::fromUtf8(server.requests.first().target));
    QCOMPARE(QUrlQuery(requestUrl).queryItemValue(QStringLiteral("tag")),
             QStringLiteral("a b"));
}

void NativeRestClientTest::postJsonSendsAnObjectBody() {
    HttpTestServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    server.responseBody = QByteArrayLiteral(R"({"saved":true})");

    NativeRestClient client;
    client.setBaseUrl(server.baseUrl());
    QSignalSpy finished(&client, &NativeRestClient::requestFinished);
    QVERIFY(finished.isValid());

    const int requestId = client.postJson(
        QStringLiteral("items"), {{QStringLiteral("title"), QStringLiteral("Example Novel C")}});
    QVERIFY(requestId > 0);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);

    const QList<QVariant> result = finished.takeFirst();
    QCOMPARE(result.at(0).toInt(), requestId);
    QVERIFY(result.at(1).toBool());
    QCOMPARE(result.at(2).toMap().value(QStringLiteral("saved")).toBool(), true);
    QVERIFY(result.at(3).toMap().isEmpty());
    QCOMPARE(server.requests.size(), 1);
    QCOMPARE(server.requests.first().method, QStringLiteral("POST"));
    QCOMPARE(QJsonDocument::fromJson(server.requests.first().body).object()
                 .value(QStringLiteral("title")).toString(), QStringLiteral("Example Novel C"));
}

void NativeRestClientTest::graphqlErrorIsExposedAsApiErrorInfo() {
    HttpTestServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    server.responseBody = QByteArrayLiteral(R"({"errors":[{"message":"field invalid"}]})");

    NativeRestClient client;
    client.setBaseUrl(server.baseUrl());
    QSignalSpy finished(&client, &NativeRestClient::requestFinished);
    QVERIFY(finished.isValid());

    const int requestId = client.postGraphql(
        QStringLiteral("graphql"), QStringLiteral("query { item }") ,
        {{QStringLiteral("id"), 17}});
    QVERIFY(requestId > 0);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);

    const QList<QVariant> result = finished.takeFirst();
    QCOMPARE(result.at(0).toInt(), requestId);
    QVERIFY(!result.at(1).toBool());
    const QVariantMap response = result.at(2).toMap();
    QVERIFY(response.value(QStringLiteral("errors")).toList().size() == 1);
    const QVariantMap error = result.at(3).toMap();
    QCOMPARE(error.value(QStringLiteral("httpStatus")).toInt(), 200);
    QCOMPARE(error.value(QStringLiteral("statusText")).toString(), QStringLiteral("HTTP 200"));
    QCOMPARE(error.value(QStringLiteral("errorCode")).toString(), QStringLiteral("graphql_error"));
    QCOMPARE(error.value(QStringLiteral("message")).toString(), QStringLiteral("field invalid"));

    QCOMPARE(server.requests.size(), 1);
    QCOMPARE(server.requests.first().method, QStringLiteral("POST"));
    const QJsonObject body = QJsonDocument::fromJson(server.requests.first().body).object();
    QCOMPARE(body.value(QStringLiteral("query")).toString(), QStringLiteral("query { item }"));
    QCOMPARE(body.value(QStringLiteral("variables")).toObject()
                 .value(QStringLiteral("id")).toInt(), 17);
}

void NativeRestClientTest::httpFailurePreservesStructuredApiError() {
    HttpTestServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    server.responseStatus = 503;
    server.responseBody = QByteArrayLiteral(R"({"code":"temporarily_unavailable","message":"try later"})");

    NativeRestClient client;
    client.setBaseUrl(server.baseUrl());
    QSignalSpy finished(&client, &NativeRestClient::requestFinished);
    QVERIFY(finished.isValid());

    const int requestId = client.getJson(QStringLiteral("catalog"));
    QVERIFY(requestId > 0);
    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);

    const QList<QVariant> result = finished.takeFirst();
    QCOMPARE(result.at(0).toInt(), requestId);
    QVERIFY(!result.at(1).toBool());
    const QVariantMap error = result.at(3).toMap();
    QCOMPARE(error.value(QStringLiteral("httpStatus")).toInt(), 503);
    QCOMPARE(error.value(QStringLiteral("statusText")).toString(), QStringLiteral("HTTP 503"));
    QCOMPARE(error.value(QStringLiteral("endpoint")).toString(), QStringLiteral("/api/catalog"));
    QCOMPARE(error.value(QStringLiteral("method")).toString(), QStringLiteral("GET"));
    QCOMPARE(error.value(QStringLiteral("errorCode")).toString(),
             QStringLiteral("temporarily_unavailable"));
    QCOMPARE(error.value(QStringLiteral("message")).toString(), QStringLiteral("try later"));
    QCOMPARE(error.value(QStringLiteral("rawResponse")).toString(),
             QString::fromUtf8(server.responseBody));
}

void NativeRestClientTest::trackedWaitTimesOutWithoutBlockingRequests() {
    HttpTestServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    server.responseDelayMs = 250;
    server.responseBody = QByteArrayLiteral(R"({"done":true})");

    NativeRestClient client;
    client.setBaseUrl(server.baseUrl());
    QSignalSpy finished(&client, &NativeRestClient::requestFinished);
    QSignalSpy waitFinished(&client, &NativeRestClient::trackedRequestsWaitFinished);
    QVERIFY(finished.isValid());
    QVERIFY(waitFinished.isValid());

    QVERIFY(client.getJson(QStringLiteral("slow")) > 0);
    const int waitId = client.waitForTrackedRequests(20);
    QVERIFY(waitId > 0);
    QTRY_COMPARE_WITH_TIMEOUT(waitFinished.count(), 1, 1000);
    QCOMPARE(waitFinished.first().at(0).toInt(), waitId);
    QVERIFY(!waitFinished.first().at(1).toBool());
    QVERIFY(client.hasPendingRequests());

    QTRY_COMPARE_WITH_TIMEOUT(finished.count(), 1, 3000);
    QVERIFY(!client.hasPendingRequests());
}

void NativeRestClientTest::destroyingServiceSuppressesCallbacksAndReleasesManager() {
    HttpTestServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost, 0));
    server.responseDelayMs = 200;

    auto *client = new NativeRestClient;
    client->setBaseUrl(server.baseUrl());
    QPointer<NativeRestClient> guard(client);
    int callbacks = 0;
    connect(client, &NativeRestClient::requestFinished, this,
            [&callbacks](int, bool, const QVariant &, const QVariantMap &) { ++callbacks; });

    QVERIFY(client->getJson(QStringLiteral("destroyed-context")) > 0);
    QTRY_COMPARE_WITH_TIMEOUT(server.requests.size(), 1, 1000);
    QVERIFY(client->hasTrackedPendingRequests());

    delete client;
    QVERIFY(guard.isNull());
    QTest::qWait(250);
    QCOMPARE(callbacks, 0);
    QVERIFY(!CommonUi::PendingNetworkTracker::instance().hasPendingRequests());
}

QTEST_GUILESS_MAIN(NativeRestClientTest)
#include "tst_native_rest_client.moc"
