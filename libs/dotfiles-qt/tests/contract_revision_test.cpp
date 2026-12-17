#include <dotfiles-qt/contract_revision.h>

#include "mock_http_server.h"
#include "test_environment.h"

#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

/// A value, or an explicit "unavailable": the startup gate must never see an
/// empty revision and treat it as a match.
class ContractRevisionTest : public QObject, public TestEnvironment {
  Q_OBJECT

private slots:
  void initTestCase() { init(); }
  void fetchesTheRevisionOriginPublishes();
  void rejectsAJsonEnvelopeInsteadOfComparingIt();
  void reportsAnHttpErrorAsUnavailable();
  void reportsAMissingTokenAsUnavailable();
  void rejectsAnIncompleteRequest();
  void reportsWhichSideOfOriginIsNewer();
  void treatsAnUnpushedBuildCommitAsUnknown();
  void treatsAMalformedCompareResponseAsUnknown();

private:
  static QUrl serverRoot(const MockHttpServer &server) {
    return QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
  }
};

void ContractRevisionTest::fetchesTheRevisionOriginPublishes() {
  qputenv("GH_TOKEN", "test-token");
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return CommonQtTest::httpResponse(200, "OK", "sha256:abc123\n",
                                      "Content-Type: text/plain\r\n");
  };

  const DotfilesQt::PublishedContractRevision result =
      DotfilesQt::fetchPublishedContractRevision(serverRoot(server),
                                                 QStringLiteral("owner/repo"),
                                                 QStringLiteral("apps/contract.revision"));

  QVERIFY(result.available);
  QCOMPARE(result.revision, QStringLiteral("sha256:abc123"));
  QVERIFY(!server.receivedRequests.isEmpty());
  QCOMPARE(server.receivedRequests.first().path,
           QStringLiteral("/repos/owner/repo/contents/apps/contract.revision?ref=main"));
}

void ContractRevisionTest::rejectsAJsonEnvelopeInsteadOfComparingIt() {
  qputenv("GH_TOKEN", "test-token");
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &) {
    // What the contents API returns when the raw media type is ignored.
    return CommonQtTest::jsonResponse(
        QByteArray(R"json({"content":"c2hhMjU2OmFiYw==","encoding":"base64"})json"));
  };

  const DotfilesQt::PublishedContractRevision result =
      DotfilesQt::fetchPublishedContractRevision(serverRoot(server),
                                                 QStringLiteral("owner/repo"),
                                                 QStringLiteral("contract.revision"));

  QVERIFY(!result.available);
  QVERIFY(!result.notice.isEmpty());
  QVERIFY(result.revision.isEmpty());
}

void ContractRevisionTest::reportsAnHttpErrorAsUnavailable() {
  qputenv("GH_TOKEN", "test-token");
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return CommonQtTest::httpResponse(404, "Not Found", "{}");
  };

  const DotfilesQt::PublishedContractRevision result =
      DotfilesQt::fetchPublishedContractRevision(serverRoot(server),
                                                 QStringLiteral("owner/repo"),
                                                 QStringLiteral("contract.revision"));

  QVERIFY(!result.available);
  QVERIFY(result.notice.contains(QStringLiteral("404")));
}

void ContractRevisionTest::reportsAMissingTokenAsUnavailable() {
  qunsetenv("GH_TOKEN");
  qunsetenv("GITHUB_TOKEN");
  // The token lookup falls back to `gh auth token`. Without this the case only
  // fails on a machine without an authenticated gh CLI: with one it would call
  // the real GitHub API and report that response instead of the missing token.
  QTemporaryDir withoutGh;
  QVERIFY(withoutGh.isValid());
  const QByteArray previousPath = qgetenv("PATH");
  qputenv("PATH", withoutGh.path().toUtf8());

  const DotfilesQt::PublishedContractRevision result =
      DotfilesQt::fetchPublishedContractRevision(QUrl(QStringLiteral("https://api.github.com")),
                                                 QStringLiteral("owner/repo"),
                                                 QStringLiteral("contract.revision"));

  qputenv("PATH", previousPath);
  QVERIFY(!result.available);
  QVERIFY(result.notice.contains(QStringLiteral("token")));
}

void ContractRevisionTest::rejectsAnIncompleteRequest() {
  const DotfilesQt::PublishedContractRevision result = DotfilesQt::fetchPublishedContractRevision(
      QUrl(), QStringLiteral("owner/repo"), QStringLiteral("contract.revision"));
  QVERIFY(!result.available);
}

void ContractRevisionTest::reportsWhichSideOfOriginIsNewer() {
  qputenv("GH_TOKEN", "test-token");
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  QString status = QStringLiteral("ahead");
  server.responseHandler = [&status](const MockHttpServer::Request &) {
    QJsonObject payload;
    payload.insert(QStringLiteral("status"), status);
    return CommonQtTest::jsonResponse(QJsonDocument(payload).toJson(QJsonDocument::Compact));
  };

  const QString commit = QStringLiteral("0123456789abcdef0123456789abcdef01234567");
  using DotfilesQt::CommitOrder;
  QCOMPARE(DotfilesQt::compareBuildWithOrigin(serverRoot(server),
                                              QStringLiteral("owner/repo"), commit,
                                              QStringLiteral("main")),
           CommitOrder::OriginAhead);
  QVERIFY(server.receivedRequests.last().path.endsWith(
      QStringLiteral("/compare/%1...main").arg(commit)));

  status = QStringLiteral("behind");
  QCOMPARE(DotfilesQt::compareBuildWithOrigin(serverRoot(server),
                                              QStringLiteral("owner/repo"), commit,
                                              QStringLiteral("main")),
           CommitOrder::BuildAhead);

  status = QStringLiteral("diverged");
  QCOMPARE(DotfilesQt::compareBuildWithOrigin(serverRoot(server),
                                              QStringLiteral("owner/repo"), commit,
                                              QStringLiteral("main")),
           CommitOrder::Diverged);

  status = QStringLiteral("identical");
  QCOMPARE(DotfilesQt::compareBuildWithOrigin(serverRoot(server),
                                              QStringLiteral("owner/repo"), commit,
                                              QStringLiteral("main")),
           CommitOrder::Identical);
}

void ContractRevisionTest::treatsAnUnpushedBuildCommitAsUnknown() {
  qputenv("GH_TOKEN", "test-token");
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  // GitHub has never seen a local-only build commit.
  server.responseHandler = [](const MockHttpServer::Request &) {
    return CommonQtTest::httpResponse(404, "Not Found", "{}");
  };

  QCOMPARE(DotfilesQt::compareBuildWithOrigin(
               serverRoot(server), QStringLiteral("owner/repo"),
               QStringLiteral("0123456789abcdef0123456789abcdef01234567"),
               QStringLiteral("main")),
           DotfilesQt::CommitOrder::Unknown);
}

void ContractRevisionTest::treatsAMalformedCompareResponseAsUnknown() {
  qputenv("GH_TOKEN", "test-token");
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return CommonQtTest::httpResponse(200, "OK", "not json",
                                      "Content-Type: application/json\r\n");
  };

  QCOMPARE(DotfilesQt::compareBuildWithOrigin(
               serverRoot(server), QStringLiteral("owner/repo"),
               QStringLiteral("0123456789abcdef0123456789abcdef01234567"),
               QStringLiteral("main")),
           DotfilesQt::CommitOrder::Unknown);
}

QTEST_MAIN(ContractRevisionTest)
#include "contract_revision_test.moc"
