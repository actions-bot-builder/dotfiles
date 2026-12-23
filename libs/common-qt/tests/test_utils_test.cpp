#include "mock_http_server.h"
// Tests common Qt setup helpers, mock HTTP transport, and network error handling.
#include "test_environment.h"

#include <common-qt/logging_network_access_manager.h>
#include <common-qt/rest_client.h>

#include <common-qt/prelude.h>
#include <QLoggingCategory>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSignalSpy>
#include <QTcpSocket>
#include <QtTest>

namespace {

QStringList *g_capturedMessages = nullptr;

void captureMessage(QtMsgType, const QMessageLogContext &, const QString &message) {
  if (g_capturedMessages) {
    *g_capturedMessages << message;
  }
}

} // namespace

class TestUtilsTest : public QObject {
  Q_OBJECT

private slots:
  void testEnvironmentIsolatesAndRestoresConfigHome();
  void mockServerRecordsRequestsAndServesJson();
  void mockServerWaitsForFragmentedRequestBody();
  void mockServerCanServeRawHttpStatus();
  void restClientGraphqlReportsQueryErrors();
  void loggingNetworkManagerRespectsDebugCategory();
};

void TestUtilsTest::testEnvironmentIsolatesAndRestoresConfigHome() {
  const bool hadConfigHome = qEnvironmentVariableIsSet("XDG_CONFIG_HOME");
  const QByteArray previous = qgetenv("XDG_CONFIG_HOME");
  QString sandboxPath;
  QDir sandboxDir;

  {
    TestEnvironment environment;
    QVERIFY(environment.configHome.isValid());
    sandboxPath = environment.configHomePath();
    QCOMPARE(qEnvironmentVariable("XDG_CONFIG_HOME"), sandboxPath);
    QVERIFY(QDir(sandboxPath).exists());

    // init() stays callable from initTestCase() without double-applying.
    environment.init();
    QCOMPARE(qEnvironmentVariable("XDG_CONFIG_HOME"), sandboxPath);
  }

  QVERIFY(!QDir(sandboxPath).exists());
  if (hadConfigHome) {
    QCOMPARE(qgetenv("XDG_CONFIG_HOME"), previous);
  } else {
    QVERIFY(!qEnvironmentVariableIsSet("XDG_CONFIG_HOME"));
  }
}

void TestUtilsTest::mockServerRecordsRequestsAndServesJson() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    return QJsonDocument(QJsonObject{{QStringLiteral("path"), request.path}})
        .toJson(QJsonDocument::Compact);
  };

  QNetworkAccessManager network;
  QNetworkReply *reply =
      network.get(QNetworkRequest(QUrl(server.apiUrl() + QStringLiteral("/probe"))));
  QSignalSpy finished(reply, &QNetworkReply::finished);
  QVERIFY(finished.wait(5000));

  QCOMPARE(reply->error(), QNetworkReply::NoError);
  const QJsonObject body = QJsonDocument::fromJson(reply->readAll()).object();
  QCOMPARE(body.value(QStringLiteral("path")).toString(), QStringLiteral("/api/probe"));
  QCOMPARE(server.requestCount(QStringLiteral("GET"), QStringLiteral("/api/probe")), 1);
  reply->deleteLater();
}

void TestUtilsTest::mockServerWaitsForFragmentedRequestBody() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));

  QSignalSpy incomplete(&server, &MockHttpServer::incompleteRequestDataReceived);
  QVERIFY(incomplete.isValid());

  QTcpSocket socket;
  socket.connectToHost(QHostAddress::LocalHost, server.serverPort());
  QVERIFY(socket.waitForConnected(3000));

  const QByteArray headers =
      "POST /api/fragmented HTTP/1.1\r\nHost: localhost\r\nContent-Length: 8\r\n";
  QCOMPARE(socket.write(headers), headers.size());
  QVERIFY(socket.waitForBytesWritten(3000));
  QVERIFY(incomplete.wait(3000));
  QCOMPARE(server.receivedRequests.size(), 0);

  const QByteArray partialHeaders = "\r\nfirst-";
  QCOMPARE(socket.write(partialHeaders), partialHeaders.size());
  QVERIFY(socket.waitForBytesWritten(3000));
  QTRY_COMPARE_WITH_TIMEOUT(incomplete.count(), 2, 3000);
  QCOMPARE(server.receivedRequests.size(), 0);

  const QByteArray remainingBody = "up";
  QCOMPARE(socket.write(remainingBody), remainingBody.size());
  QVERIFY(socket.waitForBytesWritten(3000));

  const MockHttpServer::Request request =
      waitForRequest(server, QStringLiteral("/api/fragmented"),
                     QStringLiteral("POST"), 3000);
  QCOMPARE(request.method, QStringLiteral("POST"));
  QCOMPARE(request.path, QStringLiteral("/api/fragmented"));
  QCOMPARE(request.body, QByteArray("first-up"));
}

void TestUtilsTest::mockServerCanServeRawHttpStatus() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return CommonQtTest::httpResponse(503, "Service Unavailable", "{\"message\":\"try later\"}");
  };

  QNetworkAccessManager network;
  QNetworkReply *reply =
      network.get(QNetworkRequest(QUrl(server.apiUrl() + QStringLiteral("/down"))));
  QSignalSpy finished(reply, &QNetworkReply::finished);
  QVERIFY(finished.wait(5000));

  QCOMPARE(reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt(), 503);
  reply->deleteLater();
}

void TestUtilsTest::restClientGraphqlReportsQueryErrors() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return QByteArray(R"({"errors":[{"message":"Field does not exist"}]})");
  };

  CommonUi::RestClient client(QUrl(server.apiUrl()));
  bool completed = false;
  bool succeeded = true;
  CommonUi::ApiErrorInfo actualError;
  QObject callbackContext;
  client.postGraphql(
      &callbackContext, QStringLiteral("graphql"), QStringLiteral("query { x }"), {},
      [&completed, &succeeded, &actualError](bool success, const QJsonDocument &,
                                             const CommonUi::ApiErrorInfo &error) {
        succeeded = success;
        actualError = error;
        completed = true;
      });

  QTRY_VERIFY_WITH_TIMEOUT(completed, 3000);
  QVERIFY(!succeeded);
  QCOMPARE(actualError.errorCode, QStringLiteral("graphql_error"));
  QCOMPARE(actualError.message, QStringLiteral("Field does not exist"));
}

void TestUtilsTest::loggingNetworkManagerRespectsDebugCategory() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.contains(QStringLiteral("down"))) {
      return CommonQtTest::httpResponse(503, "Service Unavailable", "{\"message\":\"try later\"}");
    }
    return QByteArray("{\"ok\":true}");
  };

  QStringList messages;
  g_capturedMessages = &messages;
  const QtMessageHandler previous = qInstallMessageHandler(captureMessage);
  auto restoreHandler = qScopeGuard([previous]() {
    qInstallMessageHandler(previous);
    g_capturedMessages = nullptr;
  });
  auto resetNetworkCategory = qScopeGuard([]() {
    QLoggingCategory::setFilterRules(QStringLiteral("commonui.network.debug=false"));
  });

  QLoggingCategory::setFilterRules(QStringLiteral("commonui.network.debug=false"));
  CommonUi::LoggingNetworkAccessManager quietNetwork;
  QNetworkReply *quietSuccess =
      quietNetwork.get(QNetworkRequest(QUrl(server.apiUrl() + QStringLiteral("/probe"))));
  QSignalSpy quietSuccessFinished(quietSuccess, &QNetworkReply::finished);
  QVERIFY(quietSuccessFinished.wait(5000));
  quietSuccess->deleteLater();
  QNetworkReply *quietFailure =
      quietNetwork.get(QNetworkRequest(QUrl(server.apiUrl() + QStringLiteral("/down"))));
  QSignalSpy quietFailureFinished(quietFailure, &QNetworkReply::finished);
  QVERIFY(quietFailureFinished.wait(5000));
  quietFailure->deleteLater();
  for (const QString &message : messages) {
    QVERIFY2(!message.contains(QStringLiteral("[net]")), qPrintable(message));
  }
  messages.clear();

  QLoggingCategory::setFilterRules(QStringLiteral("commonui.network.debug=true"));
  // RestClient hands its source name to the manager it owns, so a client whose
  // request fails names itself in the log.
  CommonUi::RestClient client(QUrl(server.apiUrl()));
  client.setNetworkLogSource(QStringLiteral("restclient"));
  bool succeeded = false;
  client.postJson(&client, QStringLiteral("probe"), QJsonObject{},
                  [&succeeded](bool success, const QJsonDocument &,
                               const CommonUi::ApiErrorInfo &) { succeeded = success; });
  QTRY_VERIFY_WITH_TIMEOUT(succeeded, 5000);

  CommonUi::LoggingNetworkAccessManager network;
  network.setLogSource(QStringLiteral("test"));
  // The key must never reach a log line, even though the request needs it.
  QNetworkReply *ok = network.get(
      QNetworkRequest(QUrl(server.apiUrl() + QStringLiteral("/probe?api_key=synthetic-key-for-test&q=sample"))));
  QSignalSpy okFinished(ok, &QNetworkReply::finished);
  QVERIFY(okFinished.wait(5000));
  ok->deleteLater();

  QNetworkReply *down =
      network.get(QNetworkRequest(QUrl(server.apiUrl() + QStringLiteral("/down"))));
  QSignalSpy downFinished(down, &QNetworkReply::finished);
  QVERIFY(downFinished.wait(5000));
  down->deleteLater();

  restoreHandler.dismiss();
  qInstallMessageHandler(previous);
  g_capturedMessages = nullptr;

  bool sawRestClient = false;
  bool sawRequest = false;
  bool sawSuccess = false;
  bool sawFailure = false;
  for (const QString &message : messages) {
    QVERIFY2(!message.contains(QStringLiteral("synthetic-key-for-test")),
             qPrintable(QStringLiteral("the log leaked a credential: %1").arg(message)));
    if (message.contains(QStringLiteral("[net] restclient POST")) &&
        message.contains(QStringLiteral("/api/probe"))) {
      sawRestClient = true;
    }
    if (message.contains(QStringLiteral("[net] test GET")) &&
        message.contains(QStringLiteral("/api/probe"))) {
      sawRequest = true;
      QVERIFY2(message.contains(QStringLiteral("REDACTED")), qPrintable(message));
    }
    if (message.contains(QStringLiteral("[net] test GET")) &&
        message.contains(QStringLiteral("-> HTTP 200"))) {
      sawSuccess = true;
    }
    if (message.contains(QStringLiteral("/api/down")) &&
        message.contains(QStringLiteral("FAILED"))) {
      sawFailure = true;
      QVERIFY2(message.contains(QStringLiteral("HTTP 503")), qPrintable(message));
    }
  }
  QVERIFY2(sawRestClient, "RestClient did not log through its source");
  QVERIFY2(sawRequest, "no request line was logged");
  QVERIFY2(sawSuccess, "no successful reply was logged");
  QVERIFY2(sawFailure, "no failed reply was logged");
  QLoggingCategory::setFilterRules(QStringLiteral("commonui.network.debug=false"));
  resetNetworkCategory.dismiss();
}

QTEST_GUILESS_MAIN(TestUtilsTest)
#include "test_utils_test.moc"
