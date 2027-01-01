#include <dotfiles-qt/update_checker.h>
#include <dotfiles-qt/update_notice.h>

#include "mock_http_server.h"
#include "test_environment.h"

#include <common-qt/theme.h>

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QHostAddress>
#include <QIcon>
#include <QImage>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QWidget>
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

QJsonObject releaseManifest(const QString &component = QStringLiteral("demo-app"),
                            const QString &version = QStringLiteral("v0.0.2"),
                            const QString &tagFormat =
                                QStringLiteral("{component}-v0.0.{sequence}")) {
  QJsonObject entry{{QStringLiteral("id"), component},
                    {QStringLiteral("release"), true},
                    {QStringLiteral("version"), version},
                    {QStringLiteral("artifact"), QStringLiteral("{app}/demo-app")},
                    {QStringLiteral("runtime_assets"),
                     QJsonArray{QJsonObject{
                         {QStringLiteral("source"), QStringLiteral("scripts/helper.js")},
                         {QStringLiteral("install"), QStringLiteral("demo-app/helper.js")}}}}};
  return QJsonObject{
      {QStringLiteral("schema_version"), 1},
      {QStringLiteral("tag_format"), tagFormat},
      {QStringLiteral("cpu_targets"),
       QJsonObject{{QStringLiteral("native"), QJsonObject{}},
                   {QStringLiteral("intel11"), QJsonObject{}},
                   {QStringLiteral("intel13"), QJsonObject{}}}},
      {QStringLiteral("components"), QJsonArray{entry}}};
}

QByteArray manifestContentsBody(const QJsonObject &manifest) {
  const QByteArray encoded =
      QJsonDocument(manifest).toJson(QJsonDocument::Compact).toBase64();
  QJsonObject response{
      {QStringLiteral("encoding"), QStringLiteral("base64")},
      {QStringLiteral("content"), QString::fromLatin1(encoded)}};
  return QJsonDocument(response).toJson(QJsonDocument::Compact);
}

QByteArray manifestContentsResponse(const QJsonObject &manifest) {
  return CommonQtTest::jsonResponse(manifestContentsBody(manifest));
}

QByteArray manifestResponse(const QString &component, const QString &version) {
  return manifestContentsResponse(releaseManifest(component, version));
}

QJsonObject publishedRelease(
    const QString &tag,
    const QJsonArray &assets = QJsonArray{
        QJsonObject{{QStringLiteral("name"), QStringLiteral("demo-app-intel11-demo-app")},
                    {QStringLiteral("state"), QStringLiteral("uploaded")}},
        QJsonObject{{QStringLiteral("name"), QStringLiteral("demo-app-intel13-demo-app")},
                    {QStringLiteral("state"), QStringLiteral("uploaded")}},
        QJsonObject{{QStringLiteral("name"), QStringLiteral("demo-app-intel11-runtime-demo-app-helper.js")},
                    {QStringLiteral("state"), QStringLiteral("uploaded")}},
        QJsonObject{{QStringLiteral("name"), QStringLiteral("demo-app-intel13-runtime-demo-app-helper.js")},
                    {QStringLiteral("state"), QStringLiteral("uploaded")}}}) {
  return QJsonObject{{QStringLiteral("tag_name"), tag},
                     {QStringLiteral("draft"), false},
                     {QStringLiteral("assets"), assets}};
}

QByteArray releaseResponse(const QString &tag) {
  return CommonQtTest::jsonResponse(
      QJsonDocument(publishedRelease(tag)).toJson(QJsonDocument::Compact));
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

class ScopedEnvironmentVariable {
public:
  explicit ScopedEnvironmentVariable(const char *name)
      : m_name(name), m_wasSet(qEnvironmentVariableIsSet(name)),
        m_previous(qgetenv(name)) {}

  ~ScopedEnvironmentVariable() {
    if (m_wasSet) {
      qputenv(m_name.constData(), m_previous);
    } else {
      qunsetenv(m_name.constData());
    }
  }

private:
  QByteArray m_name;
  bool m_wasSet;
  QByteArray m_previous;
};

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
  void releaseManifestValidation_data();
  void releaseManifestValidation();
  void releasePublicationValidation_data();
  void releasePublicationValidation();
  void releaseNeedsOnlyOneCompleteCpuTarget();
  void nativeOnlyReleaseManifestIsRecognized();
  void releaseCheckReusesEtagCachedResponse();
  void releaseTagFormatExpansion();
  void newerLocalReleaseDoesNotLookUpLatestTag();
  void updateNoticeAnchorsToHostOnResize();
  void updateNoticeIconUsesContrastInk();
  void updateNoticeActivationDismissesRevision();
  void updateNoticeRequestsInstallerForItsComponent();
  void attachToCreatesChildAndChecksOnLaunch();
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

void UpdateCheckerTest::releaseManifestValidation_data() {
  QTest::addColumn<QString>("response");
  QTest::addColumn<QString>("expectedNotice");

  auto addRow = [](const char *name, const QByteArray &response,
                   const char *expected) {
    QTest::newRow(name) << QString::fromLatin1(response)
                        << QString::fromLatin1(expected);
  };
  auto addManifestRow = [&](const char *name, const QJsonObject &manifest,
                            const char *expected) {
    addRow(name, manifestContentsBody(manifest), expected);
  };

  addRow("non-object-response", QByteArrayLiteral("[]"),
         "invalid app release manifest");
  addRow("wrong-encoding",
         QJsonDocument(QJsonObject{
                           {QStringLiteral("encoding"), QStringLiteral("utf-8")},
                           {QStringLiteral("content"), QStringLiteral("e30=")}})
             .toJson(QJsonDocument::Compact),
         "invalid app release manifest");
  addRow("content-not-string",
         QJsonDocument(QJsonObject{
                           {QStringLiteral("encoding"), QStringLiteral("base64")},
                           {QStringLiteral("content"), 42}})
             .toJson(QJsonDocument::Compact),
         "invalid app release manifest");
  addRow("decoded-not-json",
         QJsonDocument(QJsonObject{
                           {QStringLiteral("encoding"), QStringLiteral("base64")},
                           {QStringLiteral("content"),
                            QString::fromLatin1(
                                QByteArrayLiteral("not json").toBase64())}})
             .toJson(QJsonDocument::Compact),
         "invalid app release manifest");

  QJsonObject manifest = releaseManifest();
  manifest.insert(QStringLiteral("schema_version"), 2);
  addManifestRow("schema-version", manifest, "invalid app release manifest");

  manifest = releaseManifest();
  manifest.insert(QStringLiteral("components"), QStringLiteral("bad"));
  addManifestRow("components-not-array", manifest,
                 "invalid app release manifest");

  addManifestRow("tag-missing-sequence",
                 releaseManifest(QStringLiteral("demo-app"),
                                 QStringLiteral("v0.0.2"),
                                 QStringLiteral("{component}-{version}")),
                 "invalid tag format");
  addManifestRow("tag-unknown-placeholder",
                 releaseManifest(QStringLiteral("demo-app"),
                                 QStringLiteral("v0.0.2"),
                                 QStringLiteral("{component}-{sequence}-{bogus}")),
                 "invalid tag format");
  addManifestRow("tag-invalid-braces",
                 releaseManifest(QStringLiteral("demo-app"),
                                 QStringLiteral("v0.0.2"),
                                 QStringLiteral("{component}-{sequence")),
                 "invalid tag format");
  addManifestRow("missing-component",
                 releaseManifest(QStringLiteral("other-app")),
                 "no released version is listed");

  manifest = releaseManifest();
  QJsonObject entry = manifest.value(QStringLiteral("components"))
                          .toArray()
                          .at(0)
                          .toObject();
  entry.insert(QStringLiteral("release"), false);
  manifest.insert(QStringLiteral("components"), QJsonArray{entry});
  addManifestRow("release-disabled", manifest,
                 "no released version is listed");

  manifest = releaseManifest();
  entry = manifest.value(QStringLiteral("components"))
              .toArray()
              .at(0)
              .toObject();
  entry.insert(QStringLiteral("version"), QStringLiteral("v0.0.02"));
  manifest.insert(QStringLiteral("components"), QJsonArray{entry});
  addManifestRow("invalid-version", manifest,
                 "no released version is listed");
}

void UpdateCheckerTest::releaseManifestValidation() {
  QFETCH(QString, response);
  QFETCH(QString, expectedNotice);

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [response](const MockHttpServer::Request &) {
    return CommonQtTest::jsonResponse(response.toUtf8());
  };

  const DotfilesQt::VersionCheckResult result =
      DotfilesQt::checkRemoteReleaseVersion(QStringLiteral("demo-app"),
                                            QStringLiteral("v0.0.1"),
                                            serverRoot(server), 2000);

  QVERIFY2(!result.outdated, qPrintable(result.notice));
  QVERIFY(result.releaseVersionCheck);
  QVERIFY2(result.notice.contains(expectedNotice), qPrintable(result.notice));
  QCOMPARE(server.receivedRequests.size(), 1);
}

void UpdateCheckerTest::releasePublicationValidation_data() {
  QTest::addColumn<QString>("releaseJson");
  QTest::addColumn<bool>("expectedOutdated");
  QTest::addColumn<QString>("expectedNotice");

  auto addRow = [](const char *name, const QJsonObject &release,
                   bool outdated, const char *notice) {
    QTest::newRow(name)
        << QString::fromLatin1(
               QJsonDocument(release).toJson(QJsonDocument::Compact))
        << outdated << QString::fromLatin1(notice);
  };
  const QString tag = QStringLiteral("demo-app-v0.0.2");

  addRow("published-uploaded", publishedRelease(tag), true, "is available");
  addRow("published-no-state",
         publishedRelease(tag, QJsonArray{
             QJsonObject{{QStringLiteral("name"), QStringLiteral("demo-app-intel11-demo-app")}},
             QJsonObject{{QStringLiteral("name"), QStringLiteral("demo-app-intel13-demo-app")}},
             QJsonObject{{QStringLiteral("name"), QStringLiteral("demo-app-intel11-runtime-demo-app-helper.js")}},
             QJsonObject{{QStringLiteral("name"), QStringLiteral("demo-app-intel13-runtime-demo-app-helper.js")}}}),
         true, "is available");
  addRow("partial-assets",
         publishedRelease(tag, QJsonArray{QJsonObject{
             {QStringLiteral("name"), QStringLiteral("demo-app-intel11-demo-app")},
             {QStringLiteral("state"), QStringLiteral("uploaded")}}}),
         false, "not published");
  addRow("uploading-asset",
         publishedRelease(
             tag, QJsonArray{QJsonObject{
                      {QStringLiteral("name"), QStringLiteral("demo")},
                      {QStringLiteral("state"), QStringLiteral("uploading")}}}),
         false, "not published");
  addRow("empty-assets", publishedRelease(tag, QJsonArray{}), false,
         "not published");
  addRow("non-array-assets",
         QJsonObject{{QStringLiteral("tag_name"), tag},
                     {QStringLiteral("draft"), false},
                     {QStringLiteral("assets"), QStringLiteral("bad")}},
         false, "not published");
  addRow("draft-release",
         QJsonObject{{QStringLiteral("tag_name"), tag},
                     {QStringLiteral("draft"), true},
                     {QStringLiteral("assets"),
                      QJsonArray{publishedRelease(tag)
                                     .value(QStringLiteral("assets"))
                                     .toArray()
                                     .at(0)}}},
         false, "not published");
  addRow("tag-mismatch", publishedRelease(QStringLiteral("demo-app-v0.0.1")),
         false, "not published");
}

void UpdateCheckerTest::releasePublicationValidation() {
  QFETCH(QString, releaseJson);
  QFETCH(bool, expectedOutdated);
  QFETCH(QString, expectedNotice);

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [releaseJson](const MockHttpServer::Request &request) {
    if (request.path.endsWith(
            QStringLiteral("/contents/release-components.json"))) {
      return manifestResponse(QStringLiteral("demo-app"),
                              QStringLiteral("v0.0.2"));
    }
    if (request.path.endsWith(
            QStringLiteral("/releases/tags/demo-app-v0.0.2"))) {
      return CommonQtTest::jsonResponse(releaseJson.toUtf8());
    }
    return CommonQtTest::httpResponse(404, "Not Found", "{}");
  };

  const DotfilesQt::VersionCheckResult result =
      DotfilesQt::checkRemoteReleaseVersion(QStringLiteral("demo-app"),
                                            QStringLiteral("v0.0.1"),
                                            serverRoot(server), 2000);

  QCOMPARE(result.outdated, expectedOutdated);
  QVERIFY2(result.notice.contains(expectedNotice), qPrintable(result.notice));
  QCOMPARE(server.receivedRequests.size(), 2);
}

void UpdateCheckerTest::releaseNeedsOnlyOneCompleteCpuTarget() {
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
      // Only intel11 finished uploading; intel13 is not there yet.
      return CommonQtTest::jsonResponse(
          QJsonDocument(publishedRelease(
                            QStringLiteral("demo-app-v0.0.2"),
                            QJsonArray{
                                QJsonObject{{QStringLiteral("name"),
                                             QStringLiteral("demo-app-intel11-demo-app")},
                                            {QStringLiteral("state"),
                                             QStringLiteral("uploaded")}},
                                QJsonObject{{QStringLiteral("name"),
                                             QStringLiteral("demo-app-intel11-runtime-demo-app-helper.js")},
                                            {QStringLiteral("state"),
                                             QStringLiteral("uploaded")}}}))
              .toJson(QJsonDocument::Compact));
    }
    return CommonQtTest::httpResponse(404, "Not Found", "{}");
  };

  const DotfilesQt::VersionCheckResult result =
      DotfilesQt::checkRemoteReleaseVersion(QStringLiteral("demo-app"),
                                            QStringLiteral("v0.0.1"),
                                            serverRoot(server), 2000);
  QVERIFY2(result.outdated, qPrintable(result.notice));
}

void UpdateCheckerTest::nativeOnlyReleaseManifestIsRecognized() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.endsWith(
            QStringLiteral("/contents/release-components.json"))) {
      QJsonObject manifest = releaseManifest();
      manifest.insert(QStringLiteral("cpu_targets"),
                      QJsonObject{{QStringLiteral("native"), QJsonObject{}}});
      return manifestContentsResponse(manifest);
    }
    if (request.path.endsWith(
            QStringLiteral("/releases/tags/demo-app-v0.0.2"))) {
      return CommonQtTest::jsonResponse(
          QJsonDocument(publishedRelease(
                            QStringLiteral("demo-app-v0.0.2"),
                            QJsonArray{
                                QJsonObject{{QStringLiteral("name"),
                                             QStringLiteral("demo-app-native-demo-app")},
                                            {QStringLiteral("state"),
                                             QStringLiteral("uploaded")}},
                                QJsonObject{{QStringLiteral("name"),
                                             QStringLiteral("demo-app-native-runtime-demo-app-helper.js")},
                                            {QStringLiteral("state"),
                                             QStringLiteral("uploaded")}}}))
              .toJson(QJsonDocument::Compact));
    }
    return CommonQtTest::httpResponse(404, "Not Found", "{}");
  };

  const DotfilesQt::VersionCheckResult result =
      DotfilesQt::checkRemoteReleaseVersion(QStringLiteral("demo-app"),
                                            QStringLiteral("v0.0.1"),
                                            serverRoot(server), 2000);
  QVERIFY2(result.outdated, qPrintable(result.notice));
}

void UpdateCheckerTest::releaseCheckReusesEtagCachedResponse() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  int manifestRequests = 0;
  server.responseHandler = [&manifestRequests](
                               const MockHttpServer::Request &request) {
    if (request.path.endsWith(
            QStringLiteral("/contents/release-components.json"))) {
      ++manifestRequests;
      if (manifestRequests > 1) {
        return CommonQtTest::httpResponse(304, "Not Modified", "");
      }
      return CommonQtTest::jsonResponse(
          manifestContentsBody(releaseManifest()),
          "ETag: \"manifest-v1\"\r\n");
    }
    if (request.path.endsWith(
            QStringLiteral("/releases/tags/demo-app-v0.0.2"))) {
      return releaseResponse(QStringLiteral("demo-app-v0.0.2"));
    }
    return CommonQtTest::httpResponse(404, "Not Found", "{}");
  };

  const DotfilesQt::VersionCheckResult first =
      DotfilesQt::checkRemoteReleaseVersion(QStringLiteral("demo-app"),
                                            QStringLiteral("v0.0.1"),
                                            serverRoot(server), 2000);
  QVERIFY2(first.outdated, qPrintable(first.notice));
  const DotfilesQt::VersionCheckResult second =
      DotfilesQt::checkRemoteReleaseVersion(QStringLiteral("demo-app"),
                                            QStringLiteral("v0.0.1"),
                                            serverRoot(server), 2000);
  QVERIFY2(second.outdated, qPrintable(second.notice));
  QCOMPARE(manifestRequests, 2);
}

void UpdateCheckerTest::releaseTagFormatExpansion() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.endsWith(
            QStringLiteral("/contents/release-components.json"))) {
      return manifestContentsResponse(releaseManifest(
          QStringLiteral("demo-app"), QStringLiteral("v0.0.2"),
          QStringLiteral("{component}-{version}-{sequence}")));
    }
    if (request.path.endsWith(
            QStringLiteral("/releases/tags/demo-app-v0.0.2-2"))) {
      return CommonQtTest::jsonResponse(
          QJsonDocument(publishedRelease(
                            QStringLiteral("demo-app-v0.0.2-2")))
              .toJson(QJsonDocument::Compact));
    }
    return CommonQtTest::httpResponse(404, "Not Found", "{}");
  };

  const DotfilesQt::VersionCheckResult result =
      DotfilesQt::checkRemoteReleaseVersion(QStringLiteral("demo-app"),
                                            QStringLiteral("v0.0.1"),
                                            serverRoot(server), 2000);

  QVERIFY2(result.outdated, qPrintable(result.notice));
  QCOMPARE(server.receivedRequests.size(), 2);
  QVERIFY(server.receivedRequests.at(1).path.endsWith(
      QStringLiteral("/releases/tags/demo-app-v0.0.2-2")));
}

void UpdateCheckerTest::newerLocalReleaseDoesNotLookUpLatestTag() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return manifestResponse(QStringLiteral("demo-app"),
                            QStringLiteral("v0.0.2"));
  };

  const DotfilesQt::VersionCheckResult result =
      DotfilesQt::checkRemoteReleaseVersion(QStringLiteral("demo-app"),
                                            QStringLiteral("v0.0.3"),
                                            serverRoot(server), 2000);

  QVERIFY2(!result.outdated, qPrintable(result.notice));
  QCOMPARE(result.notice, QStringLiteral("demo-app is current (latest v0.0.2)"));
  QCOMPARE(server.receivedRequests.size(), 1);
}

void UpdateCheckerTest::updateNoticeAnchorsToHostOnResize() {
  QWidget host;
  host.resize(400, 300);
  DotfilesQt::UpdateNotice notice(QStringLiteral("notice-anchor-test"), &host);
  notice.setUpdateDetail(QStringLiteral("v0.0.1"), QStringLiteral("v0.0.2"),
                         true);
  host.show();
  notice.show();
  notice.anchorToHost();
  QCoreApplication::processEvents();
  QCOMPARE(notice.x(), host.width() - notice.width() - 12);
  QCOMPARE(notice.y(), host.height() - notice.height() - 12);

  host.resize(640, 480);
  QCoreApplication::processEvents();
  QCOMPARE(notice.x(), host.width() - notice.width() - 12);
  QCOMPARE(notice.y(), host.height() - notice.height() - 12);
  notice.hide();
}

void UpdateCheckerTest::updateNoticeIconUsesContrastInk() {
  QWidget host;
  DotfilesQt::UpdateNotice notice(QStringLiteral("notice-icon-test"), &host);
  const QImage image = notice.icon()
                           .pixmap(notice.iconSize())
                           .toImage()
                           .convertToFormat(QImage::Format_ARGB32);
  QVERIFY(!image.isNull());

  const QColor fill = CommonUi::themeColor(CommonUi::ColorRole::Warning);
  const QColor ink = CommonUi::contrastTextColor(fill);
  QVERIFY(ink.lightness() < fill.lightness());
  int opaquePixels = 0;
  for (int y = 0; y < image.height(); ++y) {
    for (int x = 0; x < image.width(); ++x) {
      const QColor pixel = image.pixelColor(x, y);
      if (pixel.alpha() == 0) {
        continue;
      }
      ++opaquePixels;
      QVERIFY2(pixel.lightness() < ink.lightness() + 16,
               qPrintable(QStringLiteral("pixel %1,%2 is %3, expected dark ink %4")
                              .arg(x)
                              .arg(y)
                              .arg(pixel.name(), ink.name())));
    }
  }
  QVERIFY(opaquePixels > 0);
}

void UpdateCheckerTest::updateNoticeActivationDismissesRevision() {
  const QString appName = QStringLiteral("notice-activate-test");
  QWidget host;
  DotfilesQt::UpdateNotice notice(appName, &host);
  notice.setUpdateDetail(QStringLiteral("v0.0.1"), QStringLiteral("v0.0.2"),
                         true);
  bool activated = false;
  notice.setActivateHandler([&activated]() { activated = true; });
  notice.show();
  notice.click();
  QVERIFY(activated);
  QVERIFY(!notice.isVisible());
  QCOMPARE(DotfilesQt::UpdateNotice::dismissedRevisionFor(appName),
           QStringLiteral("v0.0.2"));
}

void UpdateCheckerTest::updateNoticeRequestsInstallerForItsComponent() {
  QTemporaryDir directory;
  QVERIFY(directory.isValid());
  const QString installerPath =
      directory.filePath(QStringLiteral("commonui-installer"));
  const QString capturedArguments =
      directory.filePath(QStringLiteral("installer-arguments.txt"));
  QFile installer(installerPath);
  QVERIFY(installer.open(QIODevice::WriteOnly));
  const QByteArray script =
      "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$UPDATE_NOTICE_CAPTURE\"\n";
  QCOMPARE(installer.write(script), static_cast<qint64>(script.size()));
  QVERIFY(installer.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                   QFileDevice::ExeOwner));
  installer.close();

  ScopedEnvironmentVariable pathVariable("PATH");
  ScopedEnvironmentVariable captureVariable("UPDATE_NOTICE_CAPTURE");
  QByteArray path = directory.path().toLocal8Bit();
  path += QDir::listSeparator().toLatin1();
  path += qgetenv("PATH");
  qputenv("PATH", path);
  qputenv("UPDATE_NOTICE_CAPTURE", capturedArguments.toLocal8Bit());
  DotfilesQt::setBuildRelease("soundboard", "v0.0.2");

  QWidget host;
  DotfilesQt::UpdateNotice notice(QStringLiteral("soundboard"), &host);
  notice.setUpdateDetail(QStringLiteral("v0.0.1"), QStringLiteral("v0.0.2"),
                         true);
  notice.show();
  notice.click();

  QTRY_VERIFY(QFile::exists(capturedArguments));
  QFile output(capturedArguments);
  QVERIFY(output.open(QIODevice::ReadOnly));
  const QStringList arguments =
      QString::fromUtf8(output.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  const QStringList expected{QStringLiteral("sync"), QStringLiteral("soundboard")};
  QCOMPARE(arguments, expected);
}

void UpdateCheckerTest::attachToCreatesChildAndChecksOnLaunch() {
  QWidget host;
  host.resize(320, 240);
  DotfilesQt::UpdateNotice *notice =
      DotfilesQt::UpdateNotice::attachTo(&host, QStringLiteral("notice-attach-test"));
  QVERIFY(notice);
  QCOMPARE(notice->parentWidget(), &host);
  QVERIFY(!notice->isVisible());
  QCoreApplication::processEvents();
  QVERIFY(!notice->isVisible());
}

QTEST_MAIN(UpdateCheckerTest)
#include "update_checker_test.moc"
