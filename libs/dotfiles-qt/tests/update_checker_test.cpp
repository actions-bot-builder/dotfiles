#include <dotfiles-qt/update_checker.h>

#include "mock_http_server.h"
#include "test_environment.h"

#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtTest>

namespace {

/// Forty hex digits, as git writes a tree id.
QString treeId(char digit) { return QString(40, QLatin1Char(digit)); }

DotfilesQt::VersionScope scope(const QString &path, char worktree,
                               char committed) {
  return {path, treeId(worktree), treeId(committed)};
}

DotfilesQt::VersionScope uncommittedScope(const QString &path, char worktree) {
  return {path, treeId(worktree), QString()};
}

QString serverRoot(const MockHttpServer &server) {
  return QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort());
}

DotfilesQt::VersionCheckResult
check(MockHttpServer &server, const QList<DotfilesQt::VersionScope> &scopes) {
  return DotfilesQt::checkRemoteVersion(scopes, QStringLiteral("main"),
                                        serverRoot(server), 2000);
}

QByteArray shaResponse(char digit) {
  QJsonObject payload;
  payload.insert(QStringLiteral("sha"), treeId(digit));
  return CommonQtTest::jsonResponse(
      QJsonDocument(payload).toJson(QJsonDocument::Compact));
}

QByteArray compareResponse(const char *status) {
  QJsonObject payload;
  payload.insert(QStringLiteral("status"), QString::fromLatin1(status));
  return CommonQtTest::jsonResponse(
      QJsonDocument(payload).toJson(QJsonDocument::Compact));
}

QByteArray manifestResponse(const QString &component, const QString &version) {
  QJsonObject entry{{QStringLiteral("id"), component},
                    {QStringLiteral("release"), true},
                    {QStringLiteral("version"), version}};
  QJsonObject manifest{{QStringLiteral("schema_version"), 1},
                       {QStringLiteral("tag_format"),
                        QStringLiteral("{component}-v0.0.{sequence}")},
                       {QStringLiteral("components"), QJsonArray{entry}}};
  const QByteArray encoded =
      QJsonDocument(manifest).toJson(QJsonDocument::Compact).toBase64();
  QJsonObject response{
      {QStringLiteral("encoding"), QStringLiteral("base64")},
      {QStringLiteral("content"), QString::fromLatin1(encoded)}};
  return CommonQtTest::jsonResponse(
      QJsonDocument(response).toJson(QJsonDocument::Compact));
}

QByteArray releaseResponse(const QString &tag) {
  QJsonObject asset{{QStringLiteral("name"), QStringLiteral("demo-intel11")}};
  QJsonObject release{{QStringLiteral("tag_name"), tag},
                      {QStringLiteral("draft"), false},
                      {QStringLiteral("assets"), QJsonArray{asset}}};
  return CommonQtTest::jsonResponse(
      QJsonDocument(release).toJson(QJsonDocument::Compact));
}

/// What the real GitHub serves for a tree and a compare; the checker asks for
/// `/git/trees/<ref>:<path>` and `/compare/<head>...<ref>`.
QByteArray originResponse(const MockHttpServer::Request &request,
                          char treeDigit, const char *status) {
  if (request.path.contains(QStringLiteral("/compare/"))) {
    return compareResponse(status);
  }
  if (request.path.contains(QStringLiteral("/git/trees/"))) {
    return shaResponse(treeDigit);
  }
  return CommonQtTest::httpResponse(404, "Not Found", "{}");
}

QStringList compareRequests(const MockHttpServer &server) {
  QStringList paths;
  for (const MockHttpServer::Request &request : server.receivedRequests) {
    if (request.path.contains(QStringLiteral("/compare/"))) {
      paths.append(request.path);
    }
  }
  return paths;
}

constexpr const char *kHeadCommit = "0123456789abcdef0123456789abcdef01234567";

} // namespace

/// The update chip must only appear when origin holds something the build does
/// not. A build carrying uncommitted edits differs from origin without being
/// behind it, and pulling cannot fix that: clicking such a chip pulls nothing,
/// rebuilds the same content and leaves the chip in place on every launch.
class UpdateCheckerTest : public QObject, public TestEnvironment {
  Q_OBJECT

private slots:
  void initTestCase() {
    init();
    // Skip `gh auth token`: the mock server ignores the header.
    qputenv("GH_TOKEN", "test-token");
  }

  /// The head commit is process-wide, so a failing case must not leak it.
  void cleanup() {
    DotfilesQt::setBuildHeadCommit("");
    DotfilesQt::setBuildRelease("", "");
  }

  void aBuildThatMatchesOriginIsNotOutdated();
  void uncommittedWorkIsNotAnUpdate();
  void originAheadOfAnUncommittedBuildIsStillAnUpdate();
  void aScopeWithoutACommittedStampFallsBackToOutdated();
  void anUnreachableOriginAnswersRatherThanHangs();
  void unpushedCommitsAreNotAnUpdate();
  void aCommitOriginHasNeverSeenIsNotAnUpdate();
  void anOriginAheadOfTheBuildIsStillAnUpdate();
  void aDivergedOriginIsStillAnUpdate();
  void anUnanswerableDirectionProbeDoesNotNag();
  void theDirectionIsAskedOnceForTheWholeRun();
  void buildScopesReadTheCommittedListByPath();
  void releaseCheckUsesTheLatestPublishedComponentVersion();
  void aManifestVersionIsNotAvailableUntilItsReleaseIsPublished();
  void aCurrentReleaseDoesNotNeedAReleaseLookup();
};

void UpdateCheckerTest::aBuildThatMatchesOriginIsNotOutdated() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    return shaResponse(request.path.contains(QStringLiteral("demo-lib")) ? '2'
                                                                         : '1');
  };

  const DotfilesQt::VersionCheckResult result =
      check(server, {scope(QStringLiteral("apps/demo"), '1', '1'),
                     scope(QStringLiteral("apps/libs/demo-lib"), '2', '2')});

  QVERIFY2(!result.outdated, qPrintable(result.notice));
  QVERIFY(result.localOnlyPaths.isEmpty());
  QVERIFY(result.notice.contains(QStringLiteral("matches origin")));
  QCOMPARE(server.receivedRequests.size(), 2);
  QVERIFY(server.receivedRequests.at(0).path.startsWith(
      QStringLiteral("/repos/actions-bot-builder/dotfiles/git/trees/")));
  QVERIFY(server.receivedRequests.at(0).path.endsWith(QStringLiteral(":demo")));
  QVERIFY(server.receivedRequests.at(1).path.endsWith(
      QStringLiteral(":libs/demo-lib")));
}

void UpdateCheckerTest::uncommittedWorkIsNotAnUpdate() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  // Origin holds exactly the tree this build's HEAD records; the build read a
  // work tree that had uncommitted edits on top of it.
  server.responseHandler = [](const MockHttpServer::Request &) {
    return shaResponse('3');
  };

  const DotfilesQt::VersionCheckResult result =
      check(server, {scope(QStringLiteral("apps/demo"), '4', '3')});

  QVERIFY2(!result.outdated, qPrintable(result.notice));
  QCOMPARE(result.localOnlyPaths, QStringList{QStringLiteral("apps/demo")});
  QVERIFY(result.notice.contains(QStringLiteral("uncommitted")));
}

void UpdateCheckerTest::originAheadOfAnUncommittedBuildIsStillAnUpdate() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  // Origin moved past the commit this build came from, and the build also has
  // local edits: the pull still has something to give.
  server.responseHandler = [](const MockHttpServer::Request &) {
    return shaResponse('5');
  };

  const DotfilesQt::VersionCheckResult result =
      check(server, {scope(QStringLiteral("apps/demo"), '4', '3')});

  QVERIFY2(result.outdated, qPrintable(result.notice));
  QVERIFY(result.localOnlyPaths.isEmpty());
  QCOMPARE(result.localRevision, treeId('4'));
  QCOMPARE(result.remoteRevision, treeId('5'));
  QVERIFY(result.notice.contains(QStringLiteral("apps/demo")));
}

void UpdateCheckerTest::aScopeWithoutACommittedStampFallsBackToOutdated() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return shaResponse('7');
  };

  // No HEAD tree (never committed, or a stamp from before the pair existed):
  // the difference cannot be explained as local work, so keep reporting it.
  const DotfilesQt::VersionCheckResult result =
      check(server, {uncommittedScope(QStringLiteral("apps/demo"), '4')});

  QVERIFY2(result.outdated, qPrintable(result.notice));
  QVERIFY(result.localOnlyPaths.isEmpty());
}

void UpdateCheckerTest::anUnreachableOriginAnswersRatherThanHangs() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return CommonQtTest::httpResponse(500, "Server Error", "{}");
  };

  const DotfilesQt::VersionCheckResult result =
      check(server, {scope(QStringLiteral("apps/demo"), '1', '1')});

  // A failure to answer is not evidence of a newer origin.
  QVERIFY2(!result.outdated, qPrintable(result.notice));
  QVERIFY(result.notice.contains(QStringLiteral("500")));
}

void UpdateCheckerTest::unpushedCommitsAreNotAnUpdate() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  // Clean build: work tree and HEAD agree. Origin is behind this commit, so its
  // tree differs and only the direction says the pull has nothing to give.
  // GitHub describes compare/<build>...<branch> from the branch's side, so
  // "behind" is what an origin that lacks the build's commits answers.
  server.responseHandler = [](const MockHttpServer::Request &request) {
    return originResponse(request, '9', "behind");
  };

  DotfilesQt::setBuildHeadCommit(kHeadCommit);
  const DotfilesQt::VersionCheckResult result =
      check(server, {scope(QStringLiteral("apps/demo"), '1', '1')});
  DotfilesQt::setBuildHeadCommit("");

  QVERIFY2(!result.outdated, qPrintable(result.notice));
  QCOMPARE(result.unpushedPaths, QStringList{QStringLiteral("apps/demo")});
  QVERIFY(result.localOnlyPaths.isEmpty());
  QVERIFY(result.notice.contains(QStringLiteral("ahead of origin")));

  // The probe names the stamped commit, so origin answers about this build.
  QCOMPARE(compareRequests(server).size(), 1);
  QVERIFY(compareRequests(server).first().contains(kHeadCommit));
}

void UpdateCheckerTest::aCommitOriginHasNeverSeenIsNotAnUpdate() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  // A commit that was never pushed does not exist on GitHub: compare is a 404.
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.contains(QStringLiteral("/compare/"))) {
      return CommonQtTest::httpResponse(404, "Not Found", "{}");
    }
    return shaResponse('9');
  };

  DotfilesQt::setBuildHeadCommit(kHeadCommit);
  const DotfilesQt::VersionCheckResult result =
      check(server, {scope(QStringLiteral("apps/demo"), '1', '1')});
  DotfilesQt::setBuildHeadCommit("");

  QVERIFY2(!result.outdated, qPrintable(result.notice));
  QCOMPARE(result.unpushedPaths, QStringList{QStringLiteral("apps/demo")});
}

void UpdateCheckerTest::anOriginAheadOfTheBuildIsStillAnUpdate() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    return originResponse(request, '9', "ahead");
  };

  DotfilesQt::setBuildHeadCommit(kHeadCommit);
  const DotfilesQt::VersionCheckResult result =
      check(server, {scope(QStringLiteral("apps/demo"), '1', '1')});
  DotfilesQt::setBuildHeadCommit("");

  QVERIFY2(result.outdated, qPrintable(result.notice));
  QVERIFY(result.notice.contains(QStringLiteral("apps/demo")));
}

void UpdateCheckerTest::aDivergedOriginIsStillAnUpdate() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    return originResponse(request, '9', "diverged");
  };

  DotfilesQt::setBuildHeadCommit(kHeadCommit);
  const DotfilesQt::VersionCheckResult result =
      check(server, {scope(QStringLiteral("apps/demo"), '1', '1')});
  DotfilesQt::setBuildHeadCommit("");

  QVERIFY2(result.outdated, qPrintable(result.notice));
}

void UpdateCheckerTest::anUnanswerableDirectionProbeDoesNotNag() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.contains(QStringLiteral("/compare/"))) {
      return CommonQtTest::httpResponse(500, "Server Error", "{}");
    }
    return shaResponse('9');
  };

  DotfilesQt::setBuildHeadCommit(kHeadCommit);
  const DotfilesQt::VersionCheckResult result =
      check(server, {scope(QStringLiteral("apps/demo"), '1', '1')});
  DotfilesQt::setBuildHeadCommit("");

  // Offline/failed checks never chip today, and this one is no different.
  QVERIFY2(!result.outdated, qPrintable(result.notice));
  QVERIFY(result.notice.contains(QStringLiteral("500")));
}

void UpdateCheckerTest::theDirectionIsAskedOnceForTheWholeRun() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    return originResponse(request, '9', "behind");
  };

  DotfilesQt::setBuildHeadCommit(kHeadCommit);
  const DotfilesQt::VersionCheckResult result =
      check(server, {scope(QStringLiteral("apps/demo"), '1', '1'),
                     scope(QStringLiteral("apps/libs/demo-lib"), '2', '2')});
  DotfilesQt::setBuildHeadCommit("");

  QVERIFY2(!result.outdated, qPrintable(result.notice));
  QCOMPARE(result.unpushedPaths.size(), 2);
  // One answer about this build's commit settles every scope.
  QCOMPARE(compareRequests(server).size(), 1);
}

void UpdateCheckerTest::buildScopesReadTheCommittedListByPath() {
  DotfilesQt::setBuildStamp("apps/demo=aaaa|apps/libs/demo-lib=bbbb|", "main",
                            "apps/libs/demo-lib=cccc|");
  const QList<DotfilesQt::VersionScope> scopes = DotfilesQt::buildScopes();

  QCOMPARE(scopes.size(), 2);
  QCOMPARE(scopes.at(0).path, QStringLiteral("apps/demo"));
  QCOMPARE(scopes.at(0).revision, QStringLiteral("aaaa"));
  // A scope with no HEAD entry must not borrow its neighbour's.
  QVERIFY(scopes.at(0).committedRevision.isEmpty());
  QCOMPARE(scopes.at(1).path, QStringLiteral("apps/libs/demo-lib"));
  QCOMPARE(scopes.at(1).revision, QStringLiteral("bbbb"));
  QCOMPARE(scopes.at(1).committedRevision, QStringLiteral("cccc"));

  // Leave the process-wide stamp as it was for any later case.
  DotfilesQt::setBuildStamp("", "", "");
}

void UpdateCheckerTest::releaseCheckUsesTheLatestPublishedComponentVersion() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.endsWith(
            QStringLiteral("/contents/release-components.json"))) {
      return manifestResponse(QStringLiteral("demo-app"),
                              QStringLiteral("v0.0.2"));
    }
    if (request.path.endsWith(
            QStringLiteral("/releases/tags/demo-app-v0.0.2"))) {
      return releaseResponse(QStringLiteral("demo-app-v0.0.2"));
    }
    return CommonQtTest::httpResponse(404, "Not Found", "{}");
  };

  const DotfilesQt::VersionCheckResult result =
      DotfilesQt::checkRemoteReleaseVersion(QStringLiteral("demo-app"),
                                            QStringLiteral("v0.0.1"),
                                            serverRoot(server), 2000);

  QVERIFY2(result.outdated, qPrintable(result.notice));
  QVERIFY(result.releaseVersionCheck);
  QCOMPARE(result.localRevision, QStringLiteral("v0.0.1"));
  QCOMPARE(result.remoteRevision, QStringLiteral("v0.0.2"));
  QCOMPARE(server.receivedRequests.size(), 2);
  QVERIFY(server.receivedRequests.at(0).path.startsWith(QStringLiteral(
      "/repos/actions-bot-builder/dotfiles/contents/release-components.json")));
  QVERIFY(server.receivedRequests.at(1).path.endsWith(
      QStringLiteral("/releases/tags/demo-app-v0.0.2")));
}

void UpdateCheckerTest::
    aManifestVersionIsNotAvailableUntilItsReleaseIsPublished() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.endsWith(
            QStringLiteral("/contents/release-components.json"))) {
      return manifestResponse(QStringLiteral("demo-app"),
                              QStringLiteral("v0.0.2"));
    }
    return CommonQtTest::httpResponse(404, "Not Found", "{}");
  };

  const DotfilesQt::VersionCheckResult result =
      DotfilesQt::checkRemoteReleaseVersion(QStringLiteral("demo-app"),
                                            QStringLiteral("v0.0.1"),
                                            serverRoot(server), 2000);

  QVERIFY2(!result.outdated, qPrintable(result.notice));
  QVERIFY(result.releaseVersionCheck);
  QVERIFY(result.notice.contains(QStringLiteral("404")));
}

void UpdateCheckerTest::aCurrentReleaseDoesNotNeedAReleaseLookup() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return manifestResponse(QStringLiteral("demo-app"),
                            QStringLiteral("v0.0.1"));
  };

  const DotfilesQt::VersionCheckResult result =
      DotfilesQt::checkRemoteReleaseVersion(QStringLiteral("demo-app"),
                                            QStringLiteral("v0.0.1"),
                                            serverRoot(server), 2000);

  QVERIFY2(!result.outdated, qPrintable(result.notice));
  QCOMPARE(result.remoteRevision, QStringLiteral("v0.0.1"));
  QCOMPARE(server.receivedRequests.size(), 1);
}

QTEST_MAIN(UpdateCheckerTest)
#include "update_checker_test.moc"
