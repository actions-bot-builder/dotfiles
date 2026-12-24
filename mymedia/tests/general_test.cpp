#include "core/anilistmodels.h"
#include "core/config.h"
#include "app/contractgate.h"
#include "app/ipccommand.h"
#include "core/models.h"
#include "catalogue/openlibraryclient.h"
#include "app/settingsdialog.h"
#include "core/settingsmanager.h"
#include "media/playback/foldermanager.h"
#include "mock_http_server.h"
#include "support/test_support.h"
#include "test_environment.h"
#include "seriesgraph/seriesgraphdialog.h"
#include "api/watchlistclient.h"
#include "watchlist/model/watchlistmodel.h"

#include <common-qt/form_field.h>
#include <common-qt/json_store.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QTemporaryDir>
#include <common-qt/small_button.h>
#include <common-qt/theme.h>

#include <QCompleter>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSignalSpy>
#include <QtTest>
#include <common-qt/widgets.h>

#include <algorithm>

namespace {

constexpr const char *kBuildHeadCommit =
    "0123456789abcdef0123456789abcdef01234567";

QByteArray compareStatusResponse(const QString &status) {
  QJsonObject payload;
  payload.insert(QStringLiteral("status"), status);
  return CommonQtTest::jsonResponse(
      QJsonDocument(payload).toJson(QJsonDocument::Compact));
}

bool requested(const MockHttpServer &server, const QString &fragment) {
  return std::any_of(server.receivedRequests.cbegin(),
                     server.receivedRequests.cend(),
                     [&fragment](const MockHttpServer::Request &request) {
                       return request.path.contains(fragment);
                     });
}

constexpr const char *kContractReleaseTag = "watchlistd-v0.0.1";

QByteArray contractReleaseManifest() {
  return QByteArray(R"json({"schema_version":1,"tag_format":"{component}-v0.0.{sequence}","components":[{"id":"watchlistd","version":"v0.0.1","release":true}]})json");
}

QByteArray contractReleaseTagResponse() {
  return QByteArray(R"json({"tag_name":"watchlistd-v0.0.1","draft":false,"assets":[{"name":"watchlistd-native-watchlistd","state":"uploaded"}]})json");
}

QByteArray contractOriginResponse(const MockHttpServer::Request &request,
                                  const QByteArray &contractRevision,
                                  const QByteArray &compareResponse) {
  if (request.path.contains(QStringLiteral("/contents/release-components.json"))) {
    return CommonQtTest::httpResponse(200, "OK", contractReleaseManifest(),
                                      "Content-Type: application/json\r\n");
  }
  if (request.path.contains(
          QStringLiteral("/releases/tags/%1").arg(QLatin1String(kContractReleaseTag)))) {
    return CommonQtTest::httpResponse(200, "OK", contractReleaseTagResponse(),
                                      "Content-Type: application/json\r\n");
  }
  if (request.path.contains(QStringLiteral("/contents/watchlistd/contract.revision"))) {
    return CommonQtTest::httpResponse(200, "OK", contractRevision + '\n',
                                      "Content-Type: text/plain\r\n");
  }
  if (request.path.contains(QStringLiteral("/compare/"))) {
    return compareResponse.isEmpty() ? compareStatusResponse(QStringLiteral("ahead"))
                                     : compareResponse;
  }
  return CommonQtTest::httpResponse(404, "Not Found", "{}");
}

QString comparePath() {
  return QStringLiteral("/compare/%1...%2")
      .arg(QString::fromLatin1(kBuildHeadCommit), QLatin1String(kContractReleaseTag));
}

class ScopedEnvironmentVariable {
public:
  explicit ScopedEnvironmentVariable(QByteArray name)
      : m_name(std::move(name)),
        m_wasSet(qEnvironmentVariableIsSet(m_name.constData())),
        m_previous(qgetenv(m_name.constData())) {}

  ~ScopedEnvironmentVariable() {
    if (m_wasSet) {
      qputenv(m_name.constData(), m_previous);
    } else {
      qunsetenv(m_name.constData());
    }
  }

  void set(const QByteArray &value) { qputenv(m_name.constData(), value); }
  void unset() { qunsetenv(m_name.constData()); }

private:
  QByteArray m_name;
  bool m_wasSet;
  QByteArray m_previous;
};

} // namespace

/// Core application behavior for configuration, providers, search and startup.
class GeneralTest : public QObject, public TestEnvironment {
  Q_OBJECT

private slots:
  void initTestCase() { init(); }
  void normalizesWatchlistApiUrl_data();
  void normalizesWatchlistApiUrl();
  void normalizesTagsForMediaItems();
  void mediaItemExposesProviderUrls();
  void readingSearchUsesWatchlistDaemon();
  void openLibrarySearchIgnoresStaleResponses();
  void openLibraryQueuedSearchesAllReport();
  void openLibraryReportsCatalogueFailure();
  void openLibrarySkipsQueueWhenCatalogueIsUnreachable();

  void settingsDialogAppliesConfigChangesImmediately();
  void settingsDialogKeepsConfigWhenSaveIsRefused();
  void privateApiKeysStayOutOfSyncedConfig();
  void settingsDialogCompletesMediaFolderPaths();
  void addRequestIpcPreservesPipeCharactersInTitle();
  void mymediaUrlArgumentBecomesAddRequest();
  void addRequestResolvesFromOptionsAndUrlArguments();
  void contractGateComparesThePublishedRevision();
  void contractGatePublishesToThePerMachineCache();
  void contractGateBlocksOnTheLiveDaemonRevision();
  void contractGateBlocksWhenOriginPublishesANewerRevision();
  void contractGateIgnoresAnUnpublishedRelease();
  void contractGateBlocksWithoutABuildCommit();
  void contractGateIgnoresAnOriginBehindTheBuild();
  void contractGateIgnoresAnUnpushedBuildCommit();
  void contractGateIgnoresAnUnanswerableDirectionProbe();
  void contractGateSkipsOriginWhenContractSourcesAreDirty();
  void contractGateSkipsSourcesItCannotRead();
  void contractGateLocalCheckSkipsRemoteRequests();
};

void GeneralTest::readingSearchUsesWatchlistDaemon() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return jsonResponse(QByteArray(R"json([
      {
        "id": "al:manga:105398",
        "format": "MANGA",
        "status": "Running",
        "chapters": 100,
        "volumes": 12,
        "title": "Example Series F",
        "cover_url": "https://example.test/cover.png",
        "genres": ["Adventure"],
        "description": "A traveler explores a distant land.",
        "start_date": "2020-04-28"
      }
    ])json"));
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient client(config);
  bool completed = false;
  client.searchReadingMedia(
      QStringLiteral("example-series-f"), false,
      [&completed](bool success,
                   const QList<AniListMediaSearchResult> &results) {
        QVERIFY(success);
        QCOMPARE(results.size(), 1);
        QCOMPARE(results.first().title, QStringLiteral("Example Series F"));
        QCOMPARE(results.first().id, QStringLiteral("al:manga:105398"));
        QCOMPARE(results.first().startDate, QStringLiteral("2020-04-28"));
        completed = true;
      });

  QTRY_VERIFY_WITH_TIMEOUT(completed, 5000);
  const auto readingRequests = std::count_if(
      server.receivedRequests.cbegin(), server.receivedRequests.cend(),
      [](const auto &request) {
        return request.path.startsWith(QStringLiteral("/api/reading/search?"));
      });
  QCOMPARE(readingRequests, 1);
  const auto readingRequest = std::find_if(
      server.receivedRequests.cbegin(), server.receivedRequests.cend(),
      [](const auto &request) {
        return request.path.startsWith(QStringLiteral("/api/reading/search?"));
      });
  QVERIFY(readingRequest != server.receivedRequests.cend());
  QCOMPARE(readingRequest->method, QStringLiteral("GET"));
  QVERIFY(readingRequest->path.contains(QStringLiteral("q=example-series-f")));
  QVERIFY(readingRequest->path.contains(QStringLiteral("format=manga")));
}

void GeneralTest::openLibrarySearchIgnoresStaleResponses() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseDelayMs = 200;
  server.responseHandler = [](const MockHttpServer::Request &request) {
    const bool stale = request.path.contains(QStringLiteral("q=old"));
    const QByteArray title =
        stale ? QByteArrayLiteral("Old title") : QByteArrayLiteral("New title");
    return QByteArray(R"([{"id":"ol:OL1W","title":")") + title +
           QByteArray(R"("}])");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient watchlist(config);
  OpenLibraryClient client(watchlist.bookSearcher());
  int callbacks = 0;
  QString reportedTitle;

  client.searchBooks(QStringLiteral("old"),
                     [&](bool success, const QList<BookSearchResult> &results) {
                       ++callbacks;
                       QVERIFY(success);
                       if (!results.isEmpty()) {
                         reportedTitle = results.first().title;
                       }
                     });
  client.searchBooks(QStringLiteral("new"),
                     [&](bool success, const QList<BookSearchResult> &results) {
                       ++callbacks;
                       QVERIFY(success);
                       if (!results.isEmpty()) {
                         reportedTitle = results.first().title;
                       }
                     });

  QTRY_COMPARE_WITH_TIMEOUT(callbacks, 1, 5000);
  QCOMPARE(reportedTitle, QStringLiteral("New title"));

  bool searchedStaleQuery = false;
  for (const MockHttpServer::Request &request : server.receivedRequests) {
    if (request.method == QStringLiteral("GET") &&
        request.path.startsWith(QStringLiteral("/api/books/search")) &&
        request.path.contains(QStringLiteral("q=old"))) {
      searchedStaleQuery = true;
    }
  }
  QVERIFY2(searchedStaleQuery, "both searches must reach the daemon");
}

void GeneralTest::openLibraryQueuedSearchesAllReport() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    const QUrl url(QStringLiteral("http://127.0.0.1") + request.path);
    const QString query =
        QUrlQuery(url).queryItemValue(QStringLiteral("q"), QUrl::FullyDecoded);
    return QByteArray(R"([{"id":"ol:OL1W","title":")") + query.toUtf8() +
           QByteArray(R"(","cover_url":"https://covers.test/b/id/7-L.jpg"}])");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient watchlist(config);
  OpenLibraryClient client(watchlist.bookSearcher());
  QStringList reported;
  for (const QString &query :
       {QStringLiteral("first"), QStringLiteral("second"),
        QStringLiteral("third")}) {
    client.enqueueSearch(
        query, [&reported](bool success, const QList<BookSearchResult> &books) {
          QVERIFY(success);
          reported << (books.isEmpty() ? QStringLiteral("-")
                                       : books.first().title);
        });
  }

  // A search-box query arrives while the queue runs: it must neither cancel the
  // queued jobs nor be cancelled by them.
  bool uiSearchReported = false;
  client.searchBooks(
      QStringLiteral("typed"),
      [&uiSearchReported](bool success, const QList<BookSearchResult> &books) {
        QVERIFY(success);
        QVERIFY(!books.isEmpty());
        uiSearchReported = true;
      });

  QTRY_COMPARE_WITH_TIMEOUT(reported.size(), 3, 8000);
  QTRY_VERIFY_WITH_TIMEOUT(uiSearchReported, 8000);
  QCOMPARE(reported,
           QStringList({QStringLiteral("first"), QStringLiteral("second"),
                        QStringLiteral("third")}));
  QCOMPARE(client.pendingSearches(), 0);
  QVERIFY(client.lastError().isEmpty());
}

void GeneralTest::openLibraryReportsCatalogueFailure() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.contains(QStringLiteral("q=example%20novel2"))) {
      return QByteArray(R"([{"id":"ol:OL9W","title":"Example Novel C"}])");
    }
    return CommonQtTest::httpResponse(
        502, "Bad Gateway",
        QByteArrayLiteral(
            R"({"code":"OPENLIBRARY_ERROR","message":"catalogue maintenance"})"),
        "Content-Type: application/json\r\n");
  };

  Config config;
  config.watchlistApiUrl = server.apiUrl();
  WatchlistClient watchlist(config);
  OpenLibraryClient client(watchlist.bookSearcher());
  QSignalSpy drained(&client, &OpenLibraryClient::queueDrained);

  bool success = true;
  client.enqueueSearch(
      QStringLiteral("example novel"),
      [&success](bool ok, const QList<BookSearchResult> &) { success = ok; });
  // The next book in the same batch succeeds; that must not erase the reason
  // the first one failed, which is what the import summary reports.
  bool secondSucceeded = false;
  client.enqueueSearch(
      QStringLiteral("example novel2"),
      [&secondSucceeded](bool ok, const QList<BookSearchResult> &) {
        secondSucceeded = ok;
      });

  QTRY_COMPARE_WITH_TIMEOUT(drained.count(), 1, 8000);
  QVERIFY(secondSucceeded);
  QVERIFY(!success);
  QCOMPARE(drained.first().at(0).toInt(), 1);
  const QString drainedError = drained.first().at(1).toString();
  QVERIFY2(drainedError.contains(QStringLiteral("catalogue maintenance")),
           qPrintable(drainedError));
  QCOMPARE(client.pendingSearches(), 0);
}

void GeneralTest::openLibrarySkipsQueueWhenCatalogueIsUnreachable() {
  // Port 1 is closed, so every request is refused without leaving the machine.
  Config config;
  config.watchlistApiUrl = QStringLiteral("http://127.0.0.1:1/api");
  WatchlistClient watchlist(config);
  OpenLibraryClient client(watchlist.bookSearcher());
  QSignalSpy drained(&client, &OpenLibraryClient::queueDrained);

  QStringList failed;
  for (const QString &query :
       {QStringLiteral("first"), QStringLiteral("second"),
        QStringLiteral("third")}) {
    client.enqueueSearch(
        query, [&failed, query](bool success, const QList<BookSearchResult> &) {
          QVERIFY(!success);
          failed << query;
        });
  }

  QTRY_COMPARE_WITH_TIMEOUT(drained.count(), 1, 8000);
  // Every queued book is answered, not just the one that was in flight, and the
  // answer says the daemon was unreachable.
  QCOMPARE(failed.size(), 3);
  QCOMPARE(client.pendingSearches(), 0);
  QCOMPARE(drained.first().at(0).toInt(), 3);
  QCOMPARE(client.lastErrorStatus(), 0);
  QVERIFY2(!client.lastError().isEmpty(),
           "the failure reason must be reported");
}

void GeneralTest::normalizesWatchlistApiUrl_data() {
  QTest::addColumn<QString>("configured");
  QTest::addColumn<QString>("expected");

  // The value is the full API base; no path is guessed onto it.
  QTest::newRow("api-suffix") << "http://127.0.0.1:8787/api"
                              << "http://127.0.0.1:8787/api";
  QTest::newRow("api-trailing-slash") << "http://127.0.0.1:8787/api/"
                                      << "http://127.0.0.1:8787/api";
  QTest::newRow("host-port") << "http://127.0.0.1:8787"
                             << "http://127.0.0.1:8787";
  QTest::newRow("empty-falls-back") << "" << "http://127.0.0.1:8787/api";
}

void GeneralTest::normalizesWatchlistApiUrl() {
  QFETCH(QString, configured);
  QFETCH(QString, expected);

  // The suite points WATCHLIST_API_URL at a refused port so no test can reach a
  // live daemon; this case is about the fallback that applies without it.
  const QByteArray previousApiUrl = qgetenv("WATCHLIST_API_URL");
  qunsetenv("WATCHLIST_API_URL");
  Config cfg;
  cfg.watchlistApiUrl = configured;
  const QString resolved = cfg.resolvedWatchlistApiUrl();
  if (!previousApiUrl.isEmpty()) {
    qputenv("WATCHLIST_API_URL", previousApiUrl);
  }
  QCOMPARE(resolved, expected);
}

void GeneralTest::normalizesTagsForMediaItems() {
  QCOMPARE(normalizeTags({" anime ", "ANIME", "Comedy"}),
           QStringList({"ANIME", "COMEDY"}));

  QJsonObject json;
  json["id"] = "tt_tags";
  json["title"] = "Tagged";
  json["tags"] = QJsonArray{"anime", "Comedy", "ANIME"};
  const MediaItem loaded = MediaItem::fromJsonObject(json);
  QCOMPARE(loaded.tags, QStringList({"ANIME", "COMEDY"}));
  QCOMPARE(loaded.toJsonObject().value("tags").toArray(),
           QJsonArray({"ANIME", "COMEDY"}));

  MediaItem show = makeShow("tt_tags", "Tagged", 1, 1);
  show.tags = {"anime", "Comedy"};
  WatchlistModel model;
  // The recently-watched default view would hide a never-played title.
  model.setSortByRecentlyWatched(false);
  model.setShows({show});

  QCOMPARE(model.showAt(0)->tags, QStringList({"ANIME", "COMEDY"}));
}

void GeneralTest::mediaItemExposesProviderUrls() {
  struct ProviderCase {
    MediaItem item;
    QString url;
    QString provider;
    bool startsWithOnly = false;
  };
  const QList<ProviderCase> cases = {
      {makeMovie("tt7000006", "Example Series B"),
       QStringLiteral("https://www.imdb.com/title/tt7000006/"),
       QStringLiteral("IMDb")},
      {makeBook("ol:OL123W", "Some Book"),
       QStringLiteral("https://openlibrary.org/works/OL123W"),
       QStringLiteral("OpenLibrary")},
      {makeMediaItem("al:manga:105398", "manga", "Example Series F"),
       QStringLiteral("https://anilist.co/manga/105398"),
       QStringLiteral("AniList")},
      {makeGame("igdb:1942", "Example Game B"),
       QStringLiteral("https://www.igdb.com/"), QStringLiteral("IGDB"), true}};

  for (const auto &tc : cases) {
    if (tc.startsWithOnly) {
      QVERIFY(tc.item.providerUrl().startsWith(tc.url));
    } else {
      QCOMPARE(tc.item.providerUrl(), tc.url);
    }
    QCOMPARE(tc.item.providerDisplayName(), tc.provider);
  }
  QVERIFY(MediaItem::providerUrlForId(QStringLiteral("unknown-id")).isEmpty());
}

void GeneralTest::settingsDialogAppliesConfigChangesImmediately() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString privateRepo = tempDir.path() + QStringLiteral("/private");
  QVERIFY(QDir().mkpath(privateRepo));
  ScopedEnvironmentVariable privateRepoEnv("DOTFILES_PRIVATE_REPO");
  privateRepoEnv.set(privateRepo.toUtf8());

  Config config;
  config.availableTags = {"OLD_TAG"};
  FolderManager folderMgr;
  SettingsManager settingsMgr;

  SettingsDialog dialog(&folderMgr, &settingsMgr, &config);

  auto *tagsEdit = dialog.findChild<QPlainTextEdit *>("availableTagsEdit");
  QVERIFY(tagsEdit);
  tagsEdit->setPlainText("NEW_TAG");

  auto *omdbApiKeyEdit = dialog.findChild<QLineEdit *>("omdbApiKeyEdit");
  auto *omdbApiKeyField =
      dialog.findChild<CommonUi::FormField *>("omdbApiKeyField");
  QVERIFY(omdbApiKeyEdit);
  QVERIFY(omdbApiKeyField);
  QCOMPARE(omdbApiKeyEdit->placeholderText(),
           QStringLiteral("Your OMDb API key (optional)"));
  QVERIFY(omdbApiKeyField->hintText().contains(QStringLiteral("Without it")));
  omdbApiKeyEdit->setText(QStringLiteral("synthetic-test-api-key"));

  auto *scanEdit = dialog.findChild<QPlainTextEdit *>("scanFoldersEdit");
  QVERIFY(scanEdit);
  scanEdit->setPlainText("/bookmarks\n/bookmarks\n/more");

  // The Kindle connection the import uses is configurable here too.
  auto *kindleHost = dialog.findChild<QLineEdit *>("kindleHostEdit");
  auto *kindlePort = dialog.findChild<QSpinBox *>("kindlePortSpin");
  auto *kindleUser = dialog.findChild<QLineEdit *>("kindleUserEdit");
  auto *kindleDocuments = dialog.findChild<QLineEdit *>("kindleDocumentsEdit");
  QVERIFY(kindleHost);
  QVERIFY(kindlePort);
  QVERIFY(kindleUser);
  QVERIFY(kindleDocuments);
  QCOMPARE(kindleHost->text(), config.kindleHost);
  kindleHost->setText("kindle.lan");
  kindlePort->setValue(2223);
  kindleUser->setText("reader");
  kindleDocuments->setText("/mnt/us/ebooks");

  auto *closeBtn = dialog.findChild<QPushButton *>("settingsCloseBtn");
  QVERIFY(closeBtn);
  QSignalSpy savedSpy(&dialog, &SettingsDialog::settingsSaved);
  closeBtn->click();

  QCOMPARE(config.availableTags, QStringList{"NEW_TAG"});
  QCOMPARE(config.omdbApiKey, QStringLiteral("synthetic-test-api-key"));
  QCOMPARE(config.bookmarkScanFolders, QStringList({"/bookmarks", "/more"}));
  QCOMPARE(config.kindleHost, QStringLiteral("kindle.lan"));
  QCOMPARE(config.kindlePort, 2223);
  QCOMPARE(config.kindleUser, QStringLiteral("reader"));
  QCOMPARE(config.kindleDocumentsDir, QStringLiteral("/mnt/us/ebooks"));
  QCOMPARE(savedSpy.count(), 1);

  config.availableTags = {"BEFORE_ESCAPE"};
  SettingsDialog escapeDialog(&folderMgr, &settingsMgr, &config);
  auto *escapeTagsEdit =
      escapeDialog.findChild<QPlainTextEdit *>("availableTagsEdit");
  QVERIFY(escapeTagsEdit);
  escapeTagsEdit->setPlainText("AFTER_ESCAPE");
  QSignalSpy escapeSavedSpy(&escapeDialog, &SettingsDialog::settingsSaved);
  escapeDialog.show();
  QTest::keyClick(&escapeDialog, Qt::Key_Escape);
  QCOMPARE(config.availableTags, QStringList{"AFTER_ESCAPE"});
  QCOMPARE(escapeDialog.result(), int(QDialog::Accepted));
  QCOMPARE(escapeSavedSpy.count(), 1);
}

void GeneralTest::settingsDialogKeepsConfigWhenSaveIsRefused() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString configHome = tempDir.path() + QStringLiteral("/config");
  QVERIFY(QDir().mkpath(configHome + QStringLiteral("/mymedia")));
  ScopedEnvironmentVariable configHomeEnv("XDG_CONFIG_HOME");
  configHomeEnv.set(configHome.toUtf8());

  const QString configPath = Config::configFilePath();
  QFile configFile(configPath);
  QVERIFY(configFile.open(QIODevice::WriteOnly));
  const QByteArray newerConfig =
      R"json({"data_revision":999,"kindle_host":"old-kindle","kindle_port":2222,"available_tags":["OLD_TAG"]})json";
  QCOMPARE(configFile.write(newerConfig), qint64(newerConfig.size()));
  configFile.close();

  Config config = Config::load();
  QCOMPARE(config.kindleHost, QStringLiteral("old-kindle"));
  FolderManager folderMgr;
  SettingsManager settingsMgr;
  SettingsDialog dialog(&folderMgr, &settingsMgr, &config);

  auto *kindleHost = dialog.findChild<QLineEdit *>("kindleHostEdit");
  QVERIFY(kindleHost);
  kindleHost->setText(QStringLiteral("new-kindle"));

  QSignalSpy savedSpy(&dialog, &SettingsDialog::settingsSaved);
  bool modalClosed = false;
  QTimer::singleShot(0, &dialog, [&modalClosed]() {
    if (QWidget *modal = QApplication::activeModalWidget()) {
      modalClosed = true;
      if (auto *dialog = qobject_cast<QDialog *>(modal)) {
        dialog->accept();
      }
    }
  });
  auto *closeBtn = dialog.findChild<QPushButton *>("settingsCloseBtn");
  QVERIFY(closeBtn);
  closeBtn->click();

  QVERIFY(modalClosed);
  QCOMPARE(savedSpy.count(), 0);
  QCOMPARE(config.kindleHost, QStringLiteral("old-kindle"));
  const QJsonObject stored = CommonUi::JsonStore::readObject(configPath);
  QCOMPARE(stored.value(QStringLiteral("data_revision")).toInt(), 999);
  QCOMPARE(stored.value(QStringLiteral("kindle_host")).toString(),
           QStringLiteral("old-kindle"));
}

void GeneralTest::privateApiKeysStayOutOfSyncedConfig() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString privateRepo = tempDir.path() + QStringLiteral("/private");
  const QString configHome = tempDir.path() + QStringLiteral("/config");
  QVERIFY(QDir().mkpath(privateRepo));
  QVERIFY(QDir().mkpath(configHome));

  ScopedEnvironmentVariable privateRepoEnv("DOTFILES_PRIVATE_REPO");
  ScopedEnvironmentVariable configHomeEnv("XDG_CONFIG_HOME");
  ScopedEnvironmentVariable syncRepoEnv("DOTFILES_SYNC_REPO");
  ScopedEnvironmentVariable omdbEnv("OMDB_API_KEY");
  ScopedEnvironmentVariable jackettEnv("WATCHLISTD_JACKETT_API_KEY");
  configHomeEnv.set(configHome.toUtf8());
  omdbEnv.unset();
  jackettEnv.unset();

  privateRepoEnv.unset();
  QVERIFY(Config::load().omdbApiKey.isEmpty());

  privateRepoEnv.set(privateRepo.toUtf8());

  const QString envPath = privateRepo + QStringLiteral("/.env");
  QFile envFile(envPath);
  QVERIFY(envFile.open(QIODevice::WriteOnly));
  const QByteArray initialEnv =
      "# private credentials\nGH_TOKEN=synthetic-gh-token\nOMDB_API_KEY=\n";
  QCOMPARE(envFile.write(initialEnv), qint64(initialEnv.size()));
  envFile.close();

  const QString configPath = Config::configFilePath();
  QVERIFY(QDir().mkpath(QFileInfo(configPath).absolutePath()));
  QFile configFile(configPath);
  QVERIFY(configFile.open(QIODevice::WriteOnly));
  const QByteArray legacyConfig =
      R"json({"omdb_api_key":"legacy-omdb-key","jackett_api_key":"legacy-jackett-key","available_tags":[]})json";
  QCOMPARE(configFile.write(legacyConfig), qint64(legacyConfig.size()));
  configFile.close();

  omdbEnv.set("environment-during-migration");
  const Config migrated = Config::load();
  QCOMPARE(migrated.omdbApiKey, QStringLiteral("environment-during-migration"));
  QCOMPARE(migrated.jackettApiKey, QStringLiteral("legacy-jackett-key"));
  QVERIFY(!migrated.toJson().contains(QStringLiteral("omdb_api_key")));
  QVERIFY(!migrated.toJson().contains(QStringLiteral("jackett_api_key")));

  const QJsonObject syncedConfig = CommonUi::JsonStore::readObject(configPath);
  QVERIFY(!syncedConfig.contains(QStringLiteral("omdb_api_key")));
  QVERIFY(!syncedConfig.contains(QStringLiteral("jackett_api_key")));
  QFile persistedEnv(envPath);
  QVERIFY(persistedEnv.open(QIODevice::ReadOnly));
  const QByteArray privateEnvContents = persistedEnv.readAll();
  QVERIFY(privateEnvContents.contains("GH_TOKEN=synthetic-gh-token"));
  QVERIFY(privateEnvContents.contains("OMDB_API_KEY=legacy-omdb-key"));
  QVERIFY(privateEnvContents.contains(
      "WATCHLISTD_JACKETT_API_KEY=legacy-jackett-key"));
  const QFileDevice::Permissions permissions = QFileInfo(envPath).permissions();
  QVERIFY(permissions.testFlag(QFileDevice::ReadOwner));
  QVERIFY(permissions.testFlag(QFileDevice::WriteOwner));
  QVERIFY(!(permissions & (QFileDevice::ReadGroup | QFileDevice::WriteGroup |
                           QFileDevice::ExeGroup | QFileDevice::ReadOther |
                           QFileDevice::WriteOther | QFileDevice::ExeOther)));

  omdbEnv.set("environment-omdb-key");
  QCOMPARE(Config::load().omdbApiKey, QStringLiteral("environment-omdb-key"));
  Config overridden = Config::load();
  overridden.browserCommand = QStringLiteral("unrelated-setting-change");
  QVERIFY(overridden.save());
  QFile envAfterOverrideSave(envPath);
  QVERIFY(envAfterOverrideSave.open(QIODevice::ReadOnly));
  QVERIFY(
      envAfterOverrideSave.readAll().contains("OMDB_API_KEY=legacy-omdb-key"));
  envAfterOverrideSave.close();

  omdbEnv.set("");
  Config explicitlyEmpty = Config::load();
  explicitlyEmpty.browserCommand =
      QStringLiteral("empty-override-setting-change");
  QVERIFY(explicitlyEmpty.save());
  QFile envAfterEmptyOverride(envPath);
  QVERIFY(envAfterEmptyOverride.open(QIODevice::ReadOnly));
  QVERIFY(
      envAfterEmptyOverride.readAll().contains("OMDB_API_KEY=legacy-omdb-key"));
  envAfterEmptyOverride.close();

  omdbEnv.unset();

  Config edited = Config::load();
  edited.omdbApiKey = QStringLiteral("updated-omdb-key");
  edited.jackettApiKey = QStringLiteral("updated-jackett-key");
  QVERIFY(edited.save());
  const Config reloaded = Config::load();
  QCOMPARE(reloaded.omdbApiKey, QStringLiteral("updated-omdb-key"));
  QCOMPARE(reloaded.jackettApiKey, QStringLiteral("updated-jackett-key"));
  const QJsonObject finalConfig = CommonUi::JsonStore::readObject(configPath);
  QVERIFY(!finalConfig.contains(QStringLiteral("omdb_api_key")));
  QVERIFY(!finalConfig.contains(QStringLiteral("jackett_api_key")));

  privateRepoEnv.set(
      (tempDir.path() + QStringLiteral("/missing-private-repo")).toUtf8());
  const QString failedConfigHome =
      tempDir.path() + QStringLiteral("/failed-config");
  QVERIFY(QDir().mkpath(failedConfigHome + QStringLiteral("/mymedia")));
  configHomeEnv.set(failedConfigHome.toUtf8());
  QFile failedMigrationConfig(Config::configFilePath());
  QVERIFY(failedMigrationConfig.open(QIODevice::WriteOnly));
  const QByteArray legacySecrets =
      R"json({"omdb_api_key":"preserved-omdb-key","jackett_api_key":"preserved-jackett-key"})json";
  QCOMPARE(failedMigrationConfig.write(legacySecrets),
           qint64(legacySecrets.size()));
  failedMigrationConfig.close();
  const Config preserved = Config::load();
  QCOMPARE(preserved.omdbApiKey, QStringLiteral("preserved-omdb-key"));
  QCOMPARE(preserved.jackettApiKey, QStringLiteral("preserved-jackett-key"));
  const QJsonObject preservedConfig =
      CommonUi::JsonStore::readObject(Config::configFilePath());
  QVERIFY(preservedConfig.contains(QStringLiteral("omdb_api_key")));
  QVERIFY(preservedConfig.contains(QStringLiteral("jackett_api_key")));

  const QString aliasedRepo = tempDir.path() + QStringLiteral("/sync-repo");
  QVERIFY(QDir().mkpath(aliasedRepo));
  privateRepoEnv.set(aliasedRepo.toUtf8());
  syncRepoEnv.set(aliasedRepo.toUtf8());
  const QString aliasedConfigHome =
      tempDir.path() + QStringLiteral("/aliased-config");
  QVERIFY(QDir().mkpath(aliasedConfigHome + QStringLiteral("/mymedia")));
  configHomeEnv.set(aliasedConfigHome.toUtf8());
  QFile aliasedConfig(Config::configFilePath());
  QVERIFY(aliasedConfig.open(QIODevice::WriteOnly));
  QCOMPARE(aliasedConfig.write(legacySecrets), qint64(legacySecrets.size()));
  aliasedConfig.close();
  const Config aliasPreserved = Config::load();
  QCOMPARE(aliasPreserved.omdbApiKey, QStringLiteral("preserved-omdb-key"));
  QCOMPARE(aliasPreserved.jackettApiKey,
           QStringLiteral("preserved-jackett-key"));
  QVERIFY(!QFileInfo::exists(aliasedRepo + QStringLiteral("/.env")));
  const QJsonObject aliasedStored =
      CommonUi::JsonStore::readObject(Config::configFilePath());
  QVERIFY(aliasedStored.contains(QStringLiteral("omdb_api_key")));
  QVERIFY(aliasedStored.contains(QStringLiteral("jackett_api_key")));
}

void GeneralTest::settingsDialogCompletesMediaFolderPaths() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  QDir(tempDir.path()).mkdir("Movies");

  Config config;
  FolderManager folderMgr;
  SettingsManager settingsMgr;
  SettingsDialog dialog(&folderMgr, &settingsMgr, &config);

  auto *input = dialog.findChild<QLineEdit *>("addMediaFolderEdit");
  QVERIFY(input);
  QVERIFY(input->completer());

  input->setText(tempDir.path() + "/");
  QTest::keyClicks(input, "Mov");

  QCOMPARE(input->completer()->completionCount(), 1);
  QCOMPARE(input->completer()->currentCompletion(),
           tempDir.path() + "/Movies/");

  QTest::keyClick(input, Qt::Key_Tab);
  QCOMPARE(input->text(), tempDir.path() + "/Movies/");
}

void GeneralTest::addRequestIpcPreservesPipeCharactersInTitle() {
  const auto parsed = parseAddRequestCommand(
      QStringLiteral("CMD:ADD|tt1234567|Mission: Impossible | Rogue Nation"));
  QCOMPARE(parsed.first, QStringLiteral("tt1234567"));
  QCOMPARE(parsed.second, QStringLiteral("Mission: Impossible | Rogue Nation"));
}

void GeneralTest::mymediaUrlArgumentBecomesAddRequest() {
  struct UrlCase {
    QString input;
    QString id;
    QString title;
  };
  const QList<UrlCase> cases = {
      {QStringLiteral("mymedia://tt1234567"), QStringLiteral("tt1234567"),
       QString()},
      {QStringLiteral("mymedia://tt9000001?title=Example%20Series%20B"),
       QStringLiteral("tt9000001"), QStringLiteral("Example Series B")},
      {QStringLiteral("mymedia:tt0108778/"), QStringLiteral("tt0108778"),
       QString()},
      {QStringLiteral("MYMEDIA://tt7000003"), QStringLiteral("tt7000003"),
       QString()},
      {QStringLiteral("mymedia://"), QString(), QString()},
      {QStringLiteral("--tab=watchlist"), QString(), QString()},
      {QStringLiteral("https://www.imdb.com/title/tt1/"), QString(),
       QString()}};

  for (const auto &tc : cases) {
    const auto res = parseMymediaUrl(tc.input);
    QCOMPARE(res.first, tc.id);
    QCOMPARE(res.second, tc.title);
  }

  const MymediaUrlRequest view =
      parseMymediaUrlRequest(QStringLiteral("mymedia://tt0468569/view"));
  QCOMPARE(view.imdbId, QStringLiteral("tt0468569"));
  QVERIFY(view.title.isEmpty());
  QVERIFY(view.action == MymediaUrlAction::View);

  const MymediaUrlRequest upperCaseView = resolveMymediaUrlRequest(
      QString(), QString(),
      {QStringLiteral("mymedia://tt7000003/VIEW/?title=ignored")});
  QCOMPARE(upperCaseView.imdbId, QStringLiteral("tt7000003"));
  QVERIFY(upperCaseView.action == MymediaUrlAction::View);
  QVERIFY(resolveAddRequest(QString(), QString(),
                            {QStringLiteral("mymedia://tt0468569/view")})
              .first.isEmpty());
  QCOMPARE(parseViewRequestCommand(QStringLiteral("CMD:VIEW|tt0468569")),
           QStringLiteral("tt0468569"));
  QVERIFY(
      parseViewRequestCommand(QStringLiteral("CMD:ADD|tt0468569|")).isEmpty());
}

void GeneralTest::addRequestResolvesFromOptionsAndUrlArguments() {
  auto request = resolveAddRequest(QString(), QString(),
                                   {QStringLiteral("mymedia://tt0306414")});
  QCOMPARE(request.first, QStringLiteral("tt0306414"));
  QCOMPARE(request.second, QString());

  request = resolveAddRequest(QString(), QString(),
                              {QStringLiteral("--tab=watchlist"),
                               QStringLiteral("mymedia://tt0306414")});
  QCOMPARE(request.first, QStringLiteral("tt0306414"));

  request = resolveAddRequest(QStringLiteral("tt_explicit"), QString(),
                              {QStringLiteral("mymedia://tt0306414")});
  QCOMPARE(request.first, QStringLiteral("tt_explicit"));

  request = resolveAddRequest(
      QString(), QStringLiteral("Option Title"),
      {QStringLiteral("mymedia://tt0306414?title=Link%20Title")});
  QCOMPARE(request.first, QStringLiteral("tt0306414"));
  QCOMPARE(request.second, QStringLiteral("Option Title"));

  request = resolveAddRequest(
      QString(), QString(),
      {QStringLiteral("mymedia://tt0306414?title=Link%20Title")});
  QCOMPARE(request.first, QStringLiteral("tt0306414"));
  QCOMPARE(request.second, QStringLiteral("Link Title"));

  request =
      resolveAddRequest(QString(), QString(), {QStringLiteral("--tab=mpv")});
  QVERIFY(request.first.isEmpty());
  QVERIFY(request.second.isEmpty());
}

void GeneralTest::contractGateComparesThePublishedRevision() {
  QVERIFY2(ContractGate::compiledRevision() != QLatin1String("unknown"),
           "mymedia was built without MYMEDIA_CONTRACT_REVISION");

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString marker = dir.filePath(QStringLiteral("contract.json"));

  QVERIFY(!ContractGate::check(marker).blocked);

  QJsonObject published;
  published.insert(QStringLiteral("revision"),
                   QStringLiteral("sha256:not-this-build"));
  QVERIFY(CommonUi::JsonStore::write(marker, published));
  const ContractGate::Verdict mismatch = ContractGate::check(marker);
  QVERIFY(mismatch.blocked);
  QVERIFY(mismatch.reason.contains(QStringLiteral("sha256:not-this-build")));
  QVERIFY(mismatch.reason.contains(ContractGate::compiledRevision()));
  QVERIFY(mismatch.reason.contains(marker));

  published.insert(QStringLiteral("revision"),
                   ContractGate::compiledRevision());
  QVERIFY(CommonUi::JsonStore::write(marker, published));
  QVERIFY(!ContractGate::check(marker).blocked);

  published.insert(QStringLiteral("revision"), QString());
  QVERIFY(CommonUi::JsonStore::write(marker, published));
  QVERIFY(!ContractGate::check(marker).blocked);

  QVERIFY(CommonUi::JsonStore::write(marker, QJsonObject{}));
  QVERIFY(!ContractGate::check(marker).blocked);

  // A cache file this build cannot parse must fail open, or the app is
  // stranded.
  QFile corrupt(marker);
  QVERIFY(corrupt.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QCOMPARE(corrupt.write("{ not json"), qint64(10));
  corrupt.close();
  QVERIFY(!ContractGate::check(marker).blocked);
}

void GeneralTest::contractGatePublishesToThePerMachineCache() {
  // Outside the synced config directory, or a stale machine would overwrite it.
  const QString path = ContractGate::markerPath();
  QVERIFY2(path.endsWith(QStringLiteral("/mymedia/contract.json")),
           qPrintable(path));
  QVERIFY2(!path.contains(QStringLiteral("/.config/")), qPrintable(path));
}

void GeneralTest::contractGateBlocksOnTheLiveDaemonRevision() {
  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  QString published = QStringLiteral("sha256:daemon-newer");
  server.responseHandler = [&published](
                               const MockHttpServer::Request &request) {
    if (request.path != QStringLiteral("/version")) {
      return CommonQtTest::httpResponse(404, "Not Found", "{}");
    }
    QJsonObject payload;
    payload.insert(QStringLiteral("version"), QStringLiteral("build-commit"));
    payload.insert(QStringLiteral("contract_revision"), published);
    return jsonResponse(QJsonDocument(payload).toJson(QJsonDocument::Compact));
  };

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  ContractGate::Options options;
  options.markerPath = dir.filePath(QStringLiteral("missing-marker.json"));
  options.daemonBaseUrl =
      QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));

  const ContractGate::Verdict mismatch = ContractGate::checkStartup(options);
  QVERIFY2(mismatch.blocked, "a newer running daemon did not block the client");
  QVERIFY(mismatch.reason.contains(published));
  QVERIFY(mismatch.reason.contains(ContractGate::compiledRevision()));
  QVERIFY(mismatch.reason.contains(QStringLiteral("running at")));

  published = ContractGate::compiledRevision();
  const ContractGate::Verdict current = ContractGate::checkStartup(options);
  QVERIFY2(!current.blocked, qPrintable(current.reason));
}

// Both local sources still agree with each other here.
void GeneralTest::contractGateBlocksWhenOriginPublishesANewerRevision() {
  const QByteArray previousToken = qgetenv("GH_TOKEN");
  qputenv("GH_TOKEN", "test-token");

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  QString published = QStringLiteral("sha256:origin-newer");
  server.responseHandler = [&published](
                               const MockHttpServer::Request &request) {
    return contractOriginResponse(
        request, published.toUtf8(), compareStatusResponse(QStringLiteral("ahead")));
  };

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  ContractGate::Options options;
  options.markerPath = dir.filePath(QStringLiteral("missing-marker.json"));
  options.remoteApiRoot =
      QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
  options.buildHeadCommit = QString::fromLatin1(kBuildHeadCommit);

  const ContractGate::Verdict mismatch = ContractGate::checkStartup(options);
  QVERIFY2(mismatch.blocked,
           "a newer published release contract did not block the client");
  QVERIFY(mismatch.reason.contains(published));
  QVERIFY(mismatch.reason.contains(ContractGate::compiledRevision()));
  QVERIFY(mismatch.reason.contains(QStringLiteral("watchlistd-v0.0.1")));
  QVERIFY(!server.receivedRequests.isEmpty());
  QVERIFY(server.receivedRequests.first().path.contains(
      QStringLiteral("release-components.json")));
  QVERIFY(requested(server, QStringLiteral(
      "watchlistd/contract.revision?ref=watchlistd-v0.0.1")));
  QVERIFY(requested(server, comparePath()));

  published = ContractGate::compiledRevision();
  QVERIFY(!ContractGate::checkStartup(options).blocked);

  qputenv("GH_TOKEN", previousToken);
}

void GeneralTest::contractGateIgnoresAnUnpublishedRelease() {
  const QByteArray previousToken = qgetenv("GH_TOKEN");
  qputenv("GH_TOKEN", "test-token");

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.contains(QStringLiteral("/contents/release-components.json"))) {
      return CommonQtTest::httpResponse(200, "OK", contractReleaseManifest(),
                                        "Content-Type: application/json\r\n");
    }
    return CommonQtTest::httpResponse(404, "Not Found", "{}");
  };

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  ContractGate::Options options;
  options.markerPath = dir.filePath(QStringLiteral("missing-marker.json"));
  options.remoteApiRoot =
      QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
  options.buildHeadCommit = QString::fromLatin1(kBuildHeadCommit);

  const ContractGate::Verdict verdict = ContractGate::checkStartup(options);
  QVERIFY2(!verdict.blocked, qPrintable(verdict.reason));
  QVERIFY(requested(server, QStringLiteral("release-components.json")));
  QVERIFY(!requested(server, QStringLiteral("/contents/watchlistd/contract.revision")));

  qputenv("GH_TOKEN", previousToken);
}

void GeneralTest::contractGateBlocksWithoutABuildCommit() {
  const QByteArray previousToken = qgetenv("GH_TOKEN");
  qputenv("GH_TOKEN", "test-token");

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    return contractOriginResponse(request, QByteArrayLiteral("sha256:origin-newer"),
                                  QByteArray());
  };

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  ContractGate::Options options;
  options.markerPath = dir.filePath(QStringLiteral("missing-marker.json"));
  options.remoteApiRoot =
      QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));

  // Without a recorded commit there is nothing to ask GitHub about, so the
  // revision difference stays conservative rather than silently passing.
  const ContractGate::Verdict verdict = ContractGate::checkStartup(options);
  QVERIFY2(verdict.blocked,
           "a build without a commit hid a newer release contract");
  QVERIFY(verdict.reason.contains(QStringLiteral("watchlistd-v0.0.1")));
  QVERIFY(!requested(server, QStringLiteral("/compare/")));

  qputenv("GH_TOKEN", previousToken);
}

void GeneralTest::contractGateIgnoresAnOriginBehindTheBuild() {
  const QByteArray previousToken = qgetenv("GH_TOKEN");
  qputenv("GH_TOKEN", "test-token");

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    return contractOriginResponse(
        request, QByteArrayLiteral("sha256:origin-older"),
        compareStatusResponse(QStringLiteral("behind")));
  };

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  ContractGate::Options options;
  options.markerPath = dir.filePath(QStringLiteral("missing-marker.json"));
  options.remoteApiRoot =
      QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
  options.buildHeadCommit = QString::fromLatin1(kBuildHeadCommit);

  // The published release is older than the build's commit; that is not a
  // reason to refuse startup.
  const ContractGate::Verdict verdict = ContractGate::checkStartup(options);
  QVERIFY2(!verdict.blocked, qPrintable(verdict.reason));
  QVERIFY(requested(server, comparePath()));

  qputenv("GH_TOKEN", previousToken);
}

void GeneralTest::contractGateIgnoresAnUnpushedBuildCommit() {
  const QByteArray previousToken = qgetenv("GH_TOKEN");
  qputenv("GH_TOKEN", "test-token");

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.contains(QStringLiteral("/compare/"))) {
      // GitHub has never seen a local-only commit.
      return CommonQtTest::httpResponse(404, "Not Found", "{}");
    }
    return contractOriginResponse(request, QByteArrayLiteral("sha256:origin-older"),
                                  QByteArray());
  };

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  ContractGate::Options options;
  options.markerPath = dir.filePath(QStringLiteral("missing-marker.json"));
  options.remoteApiRoot =
      QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
  options.buildHeadCommit = QString::fromLatin1(kBuildHeadCommit);

  const ContractGate::Verdict verdict = ContractGate::checkStartup(options);
  QVERIFY2(!verdict.blocked, qPrintable(verdict.reason));
  QVERIFY(requested(server, comparePath()));

  qputenv("GH_TOKEN", previousToken);
}

void GeneralTest::contractGateIgnoresAnUnanswerableDirectionProbe() {
  const QByteArray previousToken = qgetenv("GH_TOKEN");
  qputenv("GH_TOKEN", "test-token");

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &request) {
    if (request.path.contains(QStringLiteral("/compare/"))) {
      return CommonQtTest::httpResponse(500, "Server Error", "{}");
    }
    return contractOriginResponse(request, QByteArrayLiteral("sha256:origin-different"),
                                  QByteArray());
  };

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  ContractGate::Options options;
  options.markerPath = dir.filePath(QStringLiteral("missing-marker.json"));
  options.remoteApiRoot =
      QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
  options.buildHeadCommit = QString::fromLatin1(kBuildHeadCommit);

  // An unanswered direction probe is not evidence the release holds newer content.
  const ContractGate::Verdict verdict = ContractGate::checkStartup(options);
  QVERIFY2(!verdict.blocked, qPrintable(verdict.reason));
  QVERIFY(requested(server, comparePath()));

  qputenv("GH_TOKEN", previousToken);
}

void GeneralTest::contractGateSkipsOriginWhenContractSourcesAreDirty() {
  const QByteArray previousToken = qgetenv("GH_TOKEN");
  qputenv("GH_TOKEN", "test-token");

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return CommonQtTest::httpResponse(200, "OK", "sha256:origin-different\n",
                                      "Content-Type: text/plain\r\n");
  };

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  ContractGate::Options options;
  options.markerPath = dir.filePath(QStringLiteral("missing-marker.json"));
  options.remoteApiRoot =
      QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
  options.contractHasLocalChanges = true;

  const ContractGate::Verdict verdict = ContractGate::checkStartup(options);
  QVERIFY2(!verdict.blocked, qPrintable(verdict.reason));
  QVERIFY(server.receivedRequests.isEmpty());

  qputenv("GH_TOKEN", previousToken);
}

void GeneralTest::contractGateSkipsSourcesItCannotRead() {
  const QByteArray previousToken = qgetenv("GH_TOKEN");
  qputenv("GH_TOKEN", "test-token");

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return CommonQtTest::httpResponse(500, "Server Error", "{}");
  };

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  ContractGate::Options options;
  options.markerPath = dir.filePath(QStringLiteral("missing-marker.json"));
  options.daemonBaseUrl =
      QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
  options.remoteApiRoot =
      QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));

  const ContractGate::Verdict verdict = ContractGate::checkStartup(options);
  QVERIFY2(!verdict.blocked, qPrintable(verdict.reason));

  qputenv("GH_TOKEN", previousToken);
}

void GeneralTest::contractGateLocalCheckSkipsRemoteRequests() {
  const QByteArray previousToken = qgetenv("GH_TOKEN");
  qputenv("GH_TOKEN", "test-token");

  MockHttpServer server;
  QVERIFY(server.listen(QHostAddress::LocalHost));
  server.responseHandler = [](const MockHttpServer::Request &) {
    return CommonQtTest::httpResponse(404, "Not Found", "{}");
  };

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  ContractGate::Options options;
  options.markerPath = dir.filePath(QStringLiteral("missing-marker.json"));
  options.daemonBaseUrl =
      QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
  options.remoteApiRoot =
      QUrl(QStringLiteral("http://127.0.0.1:%1").arg(server.serverPort()));
  QVERIFY(ContractGate::shouldCheckRemote(options));

  const ContractGate::Verdict local = ContractGate::checkLocal(options);
  QVERIFY2(!local.blocked, qPrintable(local.reason));
  QCOMPARE(server.receivedRequests.size(), 1);
  QCOMPARE(server.receivedRequests.first().path, QStringLiteral("/version"));

  // A running daemon mismatch blocks local startup without any GitHub call.
  server.receivedRequests.clear();
  const QString published = QStringLiteral("sha256:daemon-newer");
  server.responseHandler = [&published](const MockHttpServer::Request &request) {
    if (request.path != QStringLiteral("/version")) {
      return CommonQtTest::httpResponse(404, "Not Found", "{}");
    }
    QJsonObject payload;
    payload.insert(QStringLiteral("version"), QStringLiteral("build-commit"));
    payload.insert(QStringLiteral("contract_revision"), published);
    return CommonQtTest::httpResponse(200, "OK",
                                      QJsonDocument(payload).toJson(QJsonDocument::Compact));
  };
  const ContractGate::Verdict mismatch = ContractGate::checkLocal(options);
  QVERIFY(mismatch.blocked);
  QCOMPARE(server.receivedRequests.size(), 1);
  QCOMPARE(server.receivedRequests.first().path, QStringLiteral("/version"));

  options.contractHasLocalChanges = true;
  QVERIFY(!ContractGate::shouldCheckRemote(options));
  options.contractHasLocalChanges = false;
  options.remoteApiRoot.clear();
  QVERIFY(!ContractGate::shouldCheckRemote(options));

  qputenv("GH_TOKEN", previousToken);
}

QTEST_MAIN(GeneralTest)
#include "general_test.moc"
