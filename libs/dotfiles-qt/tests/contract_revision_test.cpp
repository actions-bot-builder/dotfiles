#include <dotfiles-qt/contract_revision.h>

#include "mock_http_server.h"
#include "test_environment.h"

#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

namespace {

QByteArray releaseManifestJson(const QString &version = QStringLiteral("v0.0.5"),
                               int schemaVersion = 1) {
  QJsonObject component;
  component.insert(QStringLiteral("id"), QStringLiteral("watchlistd"));
  component.insert(QStringLiteral("version"), version);
  component.insert(QStringLiteral("release"), true);
  QJsonObject manifest;
  manifest.insert(QStringLiteral("schema_version"), schemaVersion);
  manifest.insert(QStringLiteral("tag_format"),
                  QStringLiteral("{component}-v0.0.{sequence}"));
  manifest.insert(QStringLiteral("components"), QJsonArray{component});
  return QJsonDocument(manifest).toJson(QJsonDocument::Compact);
}

QByteArray releaseTagJson(bool draft = false, bool withAssets = true) {
  QJsonObject release;
  release.insert(QStringLiteral("tag_name"), QStringLiteral("watchlistd-v0.0.5"));
  release.insert(QStringLiteral("draft"), draft);
  if (withAssets) {
    QJsonObject asset;
    asset.insert(QStringLiteral("name"), QStringLiteral("watchlistd-native-watchlistd"));
    asset.insert(QStringLiteral("state"), QStringLiteral("uploaded"));
    release.insert(QStringLiteral("assets"), QJsonArray{asset});
  } else {
    release.insert(QStringLiteral("assets"), QJsonArray{});
  }
  return QJsonDocument(release).toJson(QJsonDocument::Compact);
}

} // namespace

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
  void resolvesThePublishedWatchlistdRelease();
  void rejectsUnpublishedOrIncompleteReleases();
  void rejectsInvalidReleaseManifests();
  void reusesCachedBodyOnNotModified();
  void invalidatesCacheWhenSuccessHasNoEtag();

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

void ContractRevisionTest::resolvesThePublishedWatchlistdRelease() {
  qputenv("GH_TOKEN", "test-token");
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path == QStringLiteral("/repos/owner/repo/contents/release-components.json")) {
      return CommonQtTest::httpResponse(200, "OK", releaseManifestJson(),
                                        "Content-Type: application/json\r\n");
    }
    if (request.path == QStringLiteral("/repos/owner/repo/releases/tags/watchlistd-v0.0.5")) {
      return CommonQtTest::httpResponse(200, "OK", releaseTagJson(),
                                        "Content-Type: application/json\r\n");
    }
    return CommonQtTest::httpResponse(404, "Not Found", "{}");
  };

  const DotfilesQt::PublishedReleaseRef result = DotfilesQt::resolvePublishedReleaseRef(
      serverRoot(server), QStringLiteral("owner/repo"), QStringLiteral("watchlistd"));

  QVERIFY(result.available);
  QCOMPARE(result.tag, QStringLiteral("watchlistd-v0.0.5"));
  QCOMPARE(server.receivedRequests.size(), 2);
}

void ContractRevisionTest::rejectsUnpublishedOrIncompleteReleases() {
  qputenv("GH_TOKEN", "test-token");
  struct Case {
    int status;
    QByteArray body;
  };
  for (const Case &test : {
           Case{200, releaseTagJson(true, true)},
           Case{200, releaseTagJson(false, false)},
           Case{404, QByteArray("{}")},
       }) {
    MockHttpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    server.responseHandler = [&test](const MockHttpServer::Request &request) {
      if (request.path == QStringLiteral("/repos/owner/repo/contents/release-components.json")) {
        return CommonQtTest::httpResponse(200, "OK", releaseManifestJson(),
                                          "Content-Type: application/json\r\n");
      }
      if (request.path == QStringLiteral("/repos/owner/repo/releases/tags/watchlistd-v0.0.5")) {
        return CommonQtTest::httpResponse(test.status,
                                          test.status == 200 ? "OK" : "Not Found",
                                          test.body,
                                          "Content-Type: application/json\r\n");
      }
      return CommonQtTest::httpResponse(404, "Not Found", "{}");
    };

    const DotfilesQt::PublishedReleaseRef result = DotfilesQt::resolvePublishedReleaseRef(
        serverRoot(server), QStringLiteral("owner/repo"), QStringLiteral("watchlistd"));
    QVERIFY(!result.available);
    QVERIFY(result.tag.isEmpty());
    QVERIFY(!result.notice.isEmpty());
  }
}

void ContractRevisionTest::rejectsInvalidReleaseManifests() {
  qputenv("GH_TOKEN", "test-token");
  for (const QByteArray &manifest : {
           releaseManifestJson(QStringLiteral("v0.0.5"), 2),
           releaseManifestJson(QStringLiteral("not-a-version")),
           QByteArray("not json"),
       }) {
    MockHttpServer server;
    QVERIFY(server.listen(QHostAddress::LocalHost));
    server.responseHandler = [manifest](const MockHttpServer::Request &) {
      return CommonQtTest::httpResponse(200, "OK", manifest,
                                        "Content-Type: application/json\r\n");
    };

    const DotfilesQt::PublishedReleaseRef result = DotfilesQt::resolvePublishedReleaseRef(
        serverRoot(server), QStringLiteral("owner/repo"), QStringLiteral("watchlistd"));
    QVERIFY(!result.available);
    QVERIFY(!result.notice.isEmpty());
  }
}

void ContractRevisionTest::reusesCachedBodyOnNotModified() {
  qputenv("GH_TOKEN", "test-token");
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  QString body = QStringLiteral("sha256:one");
  QByteArray etag = QByteArrayLiteral("\"one\"");
  server.responseHandler = [&body, &etag](const MockHttpServer::Request &request) {
    if (request.headers.value(QStringLiteral("if-none-match")) == etag) {
      return CommonQtTest::httpResponse(304, "Not Modified", "",
                                        "ETag: " + etag + "\r\n");
    }
    return CommonQtTest::httpResponse(200, "OK", body.toUtf8() + "\n",
                                      "Content-Type: text/plain\r\nETag: " +
                                          etag + "\r\n");
  };
  const QUrl root = serverRoot(server);

  const auto first = DotfilesQt::fetchPublishedContractRevision(
      root, QStringLiteral("owner/repo"), QStringLiteral("contract.revision"));
  QVERIFY(first.available);
  QCOMPARE(first.revision, QStringLiteral("sha256:one"));
  QVERIFY(!server.receivedRequests.first().headers.contains(
      QStringLiteral("if-none-match")));

  const auto second = DotfilesQt::fetchPublishedContractRevision(
      root, QStringLiteral("owner/repo"), QStringLiteral("contract.revision"));
  QVERIFY(second.available);
  QCOMPARE(second.revision, QStringLiteral("sha256:one"));
  QCOMPARE(server.receivedRequests.size(), 2);
  QCOMPARE(server.receivedRequests.at(1).headers.value(
               QStringLiteral("if-none-match")),
           etag);

  // A changed ETag fetches the new body instead of reusing the old one.
  body = QStringLiteral("sha256:two");
  etag = QByteArrayLiteral("\"two\"");
  const auto third = DotfilesQt::fetchPublishedContractRevision(
      root, QStringLiteral("owner/repo"), QStringLiteral("contract.revision"));
  QVERIFY(third.available);
  QCOMPARE(third.revision, QStringLiteral("sha256:two"));
  QCOMPARE(server.receivedRequests.at(2).headers.value(
               QStringLiteral("if-none-match")),
           QByteArrayLiteral("\"one\""));

  const auto fourth = DotfilesQt::fetchPublishedContractRevision(
      root, QStringLiteral("owner/repo"), QStringLiteral("contract.revision"));
  QVERIFY(fourth.available);
  QCOMPARE(fourth.revision, QStringLiteral("sha256:two"));
  QCOMPARE(server.receivedRequests.at(3).headers.value(
               QStringLiteral("if-none-match")),
           etag);
  QCOMPARE(server.receivedRequests.size(), 4);
}

void ContractRevisionTest::invalidatesCacheWhenSuccessHasNoEtag() {
  qputenv("GH_TOKEN", "test-token");
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  int requests = 0;
  server.responseHandler = [&requests](const MockHttpServer::Request &) {
    ++requests;
    if (requests == 1) {
      return CommonQtTest::httpResponse(
          200, "OK", "sha256:first\n",
          "Content-Type: text/plain\r\nETag: \"first\"\r\n");
    }
    if (requests == 2) {
      return CommonQtTest::httpResponse(200, "OK", "sha256:second\n",
                                        "Content-Type: text/plain\r\n");
    }
    return CommonQtTest::httpResponse(200, "OK", "sha256:third\n",
                                      "Content-Type: text/plain\r\n");
  };
  const QUrl root = serverRoot(server);

  const auto first = DotfilesQt::fetchPublishedContractRevision(
      root, QStringLiteral("owner/repo"), QStringLiteral("contract.revision"));
  QVERIFY(first.available);
  QCOMPARE(first.revision, QStringLiteral("sha256:first"));

  const auto second = DotfilesQt::fetchPublishedContractRevision(
      root, QStringLiteral("owner/repo"), QStringLiteral("contract.revision"));
  QVERIFY(second.available);
  QCOMPARE(second.revision, QStringLiteral("sha256:second"));

  const auto third = DotfilesQt::fetchPublishedContractRevision(
      root, QStringLiteral("owner/repo"), QStringLiteral("contract.revision"));
  QVERIFY(third.available);
  QCOMPARE(third.revision, QStringLiteral("sha256:third"));
  QCOMPARE(server.receivedRequests.size(), 3);
  QVERIFY(!server.receivedRequests.at(2).headers.contains(
      QStringLiteral("if-none-match")));
}

QTEST_MAIN(ContractRevisionTest)
#include "contract_revision_test.moc"
