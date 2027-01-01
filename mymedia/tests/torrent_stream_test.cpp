#include "streaming/core/streamassignments.h"
#include "streaming/core/streamassignmentservice.h"
#include "streaming/dialog/streamdialog.h"
#include "streaming/streamcontroller.h"
#include "streaming/dialog/streamdialoginternal.h"
#include "streaming/core/torrenthistory.h"
#include "streaming/core/torrentmetadata.h"
#include "streaming/core/torrentstreamclient.h"
#include "streaming/core/torrentstreammanager.h"

#include "core/models.h"
#include "watchorder/watchordermodels.h"
#include "test_environment.h"

#include <common-qt/history_completer.h>
#include <common-qt/json_store.h>
#include <common-qt/theme.h>

#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QHeaderView>
#include <QHostAddress>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QPointer>
#include <QSet>
#include <QStandardPaths>
#include <QStorageInfo>
#include <QTableWidget>
#include <QTabWidget>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTreeView>
#include <QTreeWidget>
#include <QTreeWidgetItem>
#include <QUrlQuery>
#include <QWidget>
#include <QtTest>

#include <algorithm>
#include <functional>
#include <memory>

namespace {

class FakeWatchlistDaemon : public QTcpServer {
public:
  struct Request {
    QByteArray method;
    QByteArray path;
    QByteArray body;
  };

  std::function<QByteArray(const Request &)> handler;
  QList<Request> requests;
  QSet<QByteArray> deferredPaths;
  QHash<QByteArray, QPointer<QTcpSocket>> deferredSockets;

  bool respondTo(const QByteArray &path, const QByteArray &body) {
    QTcpSocket *socket = deferredSockets.value(path);
    if (!socket) {
      return false;
    }
    deferredSockets.remove(path);
    socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) +
                  "\r\nConnection: close\r\n\r\n" + body);
    socket->disconnectFromHost();
    return true;
  }

protected:
  void incomingConnection(qintptr socketDescriptor) override {
    auto *socket = new QTcpSocket(this);
    socket->setSocketDescriptor(socketDescriptor);
    auto buffer = std::make_shared<QByteArray>();
    connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer]() {
      buffer->append(socket->readAll());
      const int headerEnd = buffer->indexOf("\r\n\r\n");
      if (headerEnd < 0) {
        return;
      }
      const QByteArray header = buffer->left(headerEnd);
      int contentLength = 0;
      for (const QByteArray &line : header.split('\n')) {
        if (line.toLower().startsWith("content-length:")) {
          contentLength = line.mid(15).trimmed().toInt();
        }
      }
      if (buffer->size() < headerEnd + 4 + contentLength) {
        return;
      }

      Request request;
      const QList<QByteArray> requestLine = header.left(header.indexOf('\n')).trimmed().split(' ');
      request.method = requestLine.value(0);
      request.path = requestLine.value(1);
      request.body = buffer->mid(headerEnd + 4, contentLength);
      requests.append(request);

      if (deferredPaths.contains(request.path)) {
        deferredSockets.insert(request.path, socket);
        buffer->clear();
        return;
      }

      const QByteArray response = handler ? handler(request) : QByteArray();
      socket->write("HTTP/1.1 200 OK\r\nContent-Length: " +
                    QByteArray::number(response.size()) +
                    "\r\nConnection: close\r\n\r\n" + response);
      socket->disconnectFromHost();
      buffer->clear();
    });
    connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
  }
};

QByteArray historyFileBytes(const QString &path) {
  QFile file(path);
  return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

bool writeHistoryFileBytes(const QString &path, const QByteArray &bytes) {
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    return false;
  }
  return file.write(bytes) == bytes.size();
}

} // namespace

class TorrentStreamTest : public QObject {
  Q_OBJECT

private slots:
  void extractsHexInfoHashFromMagnet();
  void extractsBase32InfoHashFromMagnet();
  void acceptsBareInfoHash();
  void rejectsTextWithoutAHash();

  void parsesFileStats();
  void choosesLargestVideoFile();
  void choosesEpisodeFromSeasonPack();
  void skipsSampleVideo();
  void ignoresLargerNonVideoFile();
  void recognizesVideoContainers();
  void parsesTorrentEpisodeNames();
  void torrentSearchHistoryIsNewestFirstAndDeduplicated();
  void torrentSearchHistoryMigratesLegacyObject();
  void torrentSearchHistoryMigratesInterimArray();
  void torrentSearchHistoryPreservesUnknownKeysAndIsIdempotent();
  void torrentSearchHistoryRefusesNewerOrCorruptRevisions();
  void torrentSearchHistoryPreservesMalformedFiles();

  void buildsSeekableStreamUrl();

  void managerReportsAnUnreachableDaemon();
  void managerPingsTheDaemonOncePerBurst();
  void managerResetsReadinessAfterTransportFailure();
  void managerRequiresAnApiUrl();
  void streamDialogStaysCompactWithoutFiles();
  void streamDialogUsesEightyFivePercentOfHostHeight();
  void streamDialogShowsTorrentFilesAsTree();
  void playbackFeedbackShowsTorrentProgressAndPlayerState();
  void streamDialogAssignmentPageKeepsRowsCompact();
  void historyStoreRoundTripsMetadata();
  void historyStoreReplacesByHash();
  void historyStoreMergesLatestAndOpaqueRows();
  void historyStoreRefusesUnsupportedDocumentsAndCanRetry();
  void historyStoreKeepsOpaqueRowsWhenApplyingEntryLimit();
  void historyAndAssignmentsPreserveLargeIntegerSizes();
  void historyEntryPlayability();

  void streamTargetsCoverSeasonsAndWatchOrderMovies();
  void streamTargetsForMovieAndNonVideo();
  void streamTargetsFollowProgressAndPremiere();
  void streamTargetsHonourPinnedSeasonOverrides();
  void streamFoldersListVideoParentsRootFirst();
  void streamFolderMatchingHonoursPathBoundary();
  void streamAssignmentFromFolderSelectsOnlyVideo();
  void streamAssignmentFromFolderKeepsEpisodesTogether();
  void streamAssignmentFromFileSelectsSpecificVideo();
  void streamAssignmentStoreRoundTripsAndUpserts();
  void streamAssignmentServiceSharesSnapshotAndNotifies();
  void streamAssignmentStoreKeepsMoreThanFiveHundredEntries();
  void streamAssignmentStoreMergesLatestAndOpaqueRows();
  void streamAssignmentStoreRefusesUnsupportedDocumentsAndCanRetry();
  void streamDialogListsEveryAssignmentWithoutLoading();
  void streamDialogRememberedFollowsAssignedShow();
  void streamDialogPreloadsShowAndLastRemembered();
  void streamDialogShowsAndRemovesSavedAssignment();
  void streamDialogAllowsFileOrFolderSelectionForSingleReleases();
  void streamDialogDoubleClickMovesPlayMarkerToClickedEpisode();

  void clientAddsTorrentOverHttp();
  void clientDropsTorrentOverHttp();
  void clientParsesTorrentArrays();
  void clientParsesSearchResults();
  void clientSearchesTorrentsOverHttp();
  void streamDialogSearchesAndLoadsRelease();
  void streamDialogIgnoresMetadataFromPreviousMagnet();
  void streamDialogSearchHistoryUsesCtrlSpace();
  void streamDialogAutoLoadsRememberedTorrent();
};

void TorrentStreamTest::extractsHexInfoHashFromMagnet() {
  const QString magnet =
      QStringLiteral("magnet:?xt=urn:btih:a9993e364706816aba3e25717850c26c9cd0d89d&dn=Show");
  QCOMPARE(TorrentStreamClient::infoHash(magnet),
           QStringLiteral("a9993e364706816aba3e25717850c26c9cd0d89d"));
  QCOMPARE(TorrentStreamClient::infoHash(
               QStringLiteral("magnet:?xt=urn:btih:A9993E364706816ABA3E25717850C26C9CD0D89D")),
           QStringLiteral("a9993e364706816aba3e25717850c26c9cd0d89d"));
}

void TorrentStreamTest::extractsBase32InfoHashFromMagnet() {
  // base32 of the same 20-byte hash as the hex case above.
  const QString magnet =
      QStringLiteral("magnet:?xt=urn:btih:VGMT4NSHA2AWVOR6EVYXQUGCNSONBWE5&dn=Show");
  QCOMPARE(TorrentStreamClient::infoHash(magnet),
           QStringLiteral("a9993e364706816aba3e25717850c26c9cd0d89d"));
}

void TorrentStreamTest::acceptsBareInfoHash() {
  QCOMPARE(TorrentStreamClient::infoHash(
               QStringLiteral("a9993e364706816aba3e25717850c26c9cd0d89d")),
           QStringLiteral("a9993e364706816aba3e25717850c26c9cd0d89d"));
  QCOMPARE(TorrentStreamClient::infoHash(QStringLiteral("  A9993E364706816ABA3E25717850C26C9CD0D89D ")),
           QStringLiteral("a9993e364706816aba3e25717850c26c9cd0d89d"));
}

void TorrentStreamTest::rejectsTextWithoutAHash() {
  QVERIFY(TorrentStreamClient::infoHash(QString()).isEmpty());
  QVERIFY(TorrentStreamClient::infoHash(QStringLiteral("Show.S01E02.1080p.mkv")).isEmpty());
  QVERIFY(TorrentStreamClient::infoHash(QStringLiteral("magnet:?dn=Show")).isEmpty());
  QVERIFY(TorrentStreamClient::infoHash(QStringLiteral("magnet:?xt=urn:btih:xyz")).isEmpty());
}

void TorrentStreamTest::parsesFileStats() {
  const QJsonObject status = QJsonDocument::fromJson(R"({
    "file_stats": [
      {"id": 2, "path": "Show/Show.S02E04.mkv", "length": 2100000000},
      {"id": 1, "path": "Show/Show.S02E03.mkv", "length": 2000000000},
      {"id": 3, "path": "Show/readme.nfo", "length": 1200},
      {"id": 4, "path": "Show/large.mkv", "length": 9007199254740993}
    ]
  })")
                                     .object();
  const QList<TorrentFileInfo> files = TorrentStreamClient::parseFileStats(status);
  QCOMPARE(files.size(), 4);
  QCOMPARE(files.at(0).id, 2);
  QCOMPARE(files.at(0).path, QStringLiteral("Show/Show.S02E04.mkv"));
  QCOMPARE(files.at(0).length, qint64(2100000000));
  QCOMPARE(files.at(2).path, QStringLiteral("Show/readme.nfo"));
  QCOMPARE(files.at(3).length, qint64(9007199254740993LL));
}

void TorrentStreamTest::choosesLargestVideoFile() {
  const QList<TorrentFileInfo> files = {
      {1, QStringLiteral("Show.S01E01.720p.mkv"), 900000000},
      {2, QStringLiteral("Show.S01E01.1080p.mkv"), 2400000000},
      {3, QStringLiteral("Show.S01E01.srt"), 90000},
  };
  QCOMPARE(TorrentStreamClient::chooseFile(files), 2);
}

void TorrentStreamTest::choosesEpisodeFromSeasonPack() {
  const QList<TorrentFileInfo> files = {
      {1, QStringLiteral("Show.S02E03.1080p.mkv"), 2000000000},
      {2, QStringLiteral("Show.S02E04.1080p.mkv"), 2100000000},
      {3, QStringLiteral("Show.S02E05.1080p.mkv"), 2200000000},
  };
  QCOMPARE(TorrentStreamClient::chooseFile(files, QStringLiteral("S02E04")), 2);
  // An episode absent from the pack falls back to the largest video.
  QCOMPARE(TorrentStreamClient::chooseFile(files, QStringLiteral("S09E09")), 3);
}

void TorrentStreamTest::skipsSampleVideo() {
  const QList<TorrentFileInfo> files = {
      {1, QStringLiteral("Show.S01E01.sample.mkv"), 40000000},
      {2, QStringLiteral("Show.S01E01.mkv"), 2400000000},
  };
  QCOMPARE(TorrentStreamClient::chooseFile(files), 2);
}

void TorrentStreamTest::ignoresLargerNonVideoFile() {
  const QList<TorrentFileInfo> files = {
      {1, QStringLiteral("Show.S01E01.mkv"), 2400000000},
      {2, QStringLiteral("Show.S01E01.bonus.iso"), 50000000000},
  };
  QCOMPARE(TorrentStreamClient::chooseFile(files), 1);
}

void TorrentStreamTest::recognizesVideoContainers() {
  QVERIFY(TorrentStreamClient::isVideoFile(QStringLiteral("a.mkv")));
  QVERIFY(TorrentStreamClient::isVideoFile(QStringLiteral("a.MP4")));
  QVERIFY(TorrentStreamClient::isVideoFile(QStringLiteral("a.ts")));
  QVERIFY(TorrentStreamClient::isVideoFile(QStringLiteral("a.divx")));
  QVERIFY(!TorrentStreamClient::isVideoFile(QStringLiteral("a.srt")));
  QVERIFY(!TorrentStreamClient::isVideoFile(QStringLiteral("a.nfo")));
  QVERIFY(!TorrentStreamClient::isVideoFile(QStringLiteral("a.iso")));
}

void TorrentStreamTest::parsesTorrentEpisodeNames() {
  using TorrentMeta::episodeCode;
  QCOMPARE(episodeCode(QStringLiteral("Show.S02E05.1080p.mkv")), QStringLiteral("S02E05"));
  QCOMPARE(episodeCode(QStringLiteral("[Group] Show - 05 [1080p].mkv")), QStringLiteral("E05"));
  QCOMPARE(episodeCode(QStringLiteral("[Group] Show - 05v2.mkv")), QStringLiteral("E05"));
  QCOMPARE(episodeCode(QStringLiteral("Show - 01 - Name.mkv")), QStringLiteral("E01"));
  QCOMPARE(episodeCode(QStringLiteral("Show Episode 7.mkv")), QStringLiteral("E07"));
  // The assigned season wins over a code in the file name.
  QCOMPARE(episodeCode(QStringLiteral("Show - 05 [1080p].mkv"), 2), QStringLiteral("S02E05"));
  QCOMPARE(episodeCode(QStringLiteral("Show.S09E05.mkv"), 2), QStringLiteral("S02E05"));
  QCOMPARE(episodeCode(QStringLiteral("Show - 2024.mkv")), QString());
  QCOMPARE(episodeCode(QStringLiteral("Show - 1080p.mkv")), QString());

  QCOMPARE(episodeCode(QStringLiteral("S01E01-I Hate This World [9787AFBA].mkv")),
           QStringLiteral("S01E01"));
  QCOMPARE(episodeCode(QStringLiteral("s01e01-i hate this world [9787AFBA].mkv")),
           QStringLiteral("S01E01"));
  QCOMPARE(episodeCode(QStringLiteral("S01E01-I Hate This World [9787AFBA].mkv"), 2),
           QStringLiteral("S02E01"));

  // Release tags in parentheses and an underscore-separated episode number:
  // "[DB]Otome Game Sekai wa Mob ni Kibishii Sekai desu_-_01_"
  // "(Dual Audio_10bit_BD1080p_x265).mkv".
  const QString taggedRelease = QStringLiteral(
      "[DB]Otome Game Sekai wa Mob ni Kibishii Sekai desu_-_01_"
      "(Dual Audio_10bit_BD1080p_x265).mkv");
  QCOMPARE(episodeCode(taggedRelease), QStringLiteral("E01"));
  QCOMPARE(episodeCode(QStringLiteral(
                           "[DB]Otome Game Sekai wa Mob ni Kibishii Sekai desu_-_12_"
                           "(Dual Audio_10bit_BD1080p_x265).mkv"),
                       2),
           QStringLiteral("S02E12"));
  QCOMPARE(episodeCode(QStringLiteral("[Group] Show_-_03.mkv")), QStringLiteral("E03"));
  QCOMPARE(episodeCode(QStringLiteral("[Group] Show_-_04v2_(1080p).mkv")), QStringLiteral("E04"));
  // Tags and codec/resolution tokens are still not episodes.
  QCOMPARE(episodeCode(QStringLiteral("Show (2024).mkv")), QString());
  QCOMPARE(episodeCode(QStringLiteral("Show 1080p x264.mkv")), QString());
  QCOMPARE(episodeCode(QStringLiteral("Blade Runner 2049.mkv")), QString());
}

void TorrentStreamTest::torrentSearchHistoryMigratesLegacyObject() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("torrent_search_history.json"));
  QVERIFY(writeHistoryFileBytes(
      path,
      R"({"queries":["Older Query","older query","  Another Show  "],"future":{"keep":true}})"));
  const QStringList expected{QStringLiteral("Older Query"), QStringLiteral("Another Show")};
  QCOMPARE(StreamController::searchHistoryAt(path), expected);

  StreamController::rememberSearchAt(path, QStringLiteral("Newest Query"));
  const QStringList migrated{QStringLiteral("Newest Query"), QStringLiteral("Older Query"),
                             QStringLiteral("Another Show")};
  QCOMPARE(StreamController::searchHistoryAt(path), migrated);
  QVERIFY(CommonUi::JsonStore::readArray(path).isEmpty());
  const QJsonObject root = CommonUi::JsonStore::read(path);
  QCOMPARE(root.value(QStringLiteral("data_revision")).toInt(), 1);
  const QJsonArray queries = root.value(QStringLiteral("queries")).toArray();
  QCOMPARE(queries.size(), 3);
  for (qsizetype index = 0; index < migrated.size(); ++index) {
    QCOMPARE(queries.at(index).toString(), migrated.at(index));
  }
  QCOMPARE(root.value(QStringLiteral("future")).toObject().value(QStringLiteral("keep")).toBool(),
           true);
}

void TorrentStreamTest::torrentSearchHistoryMigratesInterimArray() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("torrent_search_history.json"));
  QVERIFY(writeHistoryFileBytes(path, R"(["Older Query","older query","Another Show"])"));
  QCOMPARE(StreamController::searchHistoryAt(path),
           QStringList({QStringLiteral("Older Query"), QStringLiteral("Another Show")}));

  StreamController::rememberSearchAt(path, QStringLiteral("Newest Query"));
  QCOMPARE(StreamController::searchHistoryAt(path),
           QStringList({QStringLiteral("Newest Query"), QStringLiteral("Older Query"),
                        QStringLiteral("Another Show")}));
  QVERIFY(CommonUi::JsonStore::readArray(path).isEmpty());
  const QJsonObject root = CommonUi::JsonStore::read(path);
  QCOMPARE(root.value(QStringLiteral("data_revision")).toInt(), 1);
  QCOMPARE(root.value(QStringLiteral("queries")).toArray().size(), 3);
}

void TorrentStreamTest::torrentSearchHistoryPreservesUnknownKeysAndIsIdempotent() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("torrent_search_history.json"));
  QVERIFY(writeHistoryFileBytes(
      path,
      R"({"data_revision":0,"queries":["First"],"nested":{"keep":[1,2]},"other":"keep"})"));
  QCOMPARE(StreamController::searchHistoryAt(path), QStringList({QStringLiteral("First")}));

  StreamController::rememberSearchAt(path, QStringLiteral("Second"));
  StreamController::rememberSearchAt(path, QStringLiteral("Third"));
  QCOMPARE(StreamController::searchHistoryAt(path),
           QStringList({QStringLiteral("Third"), QStringLiteral("Second"),
                        QStringLiteral("First")}));
  QJsonObject root = CommonUi::JsonStore::read(path);
  QCOMPARE(root.value(QStringLiteral("data_revision")).toInt(), 1);
  QCOMPARE(root.value(QStringLiteral("nested")).toObject().value(QStringLiteral("keep")).toArray().size(),
           2);
  QCOMPARE(root.value(QStringLiteral("other")).toString(), QStringLiteral("keep"));

  // Repeating the existing query is idempotent and keeps unknown data intact.
  StreamController::rememberSearchAt(path, QStringLiteral("second"));
  QCOMPARE(StreamController::searchHistoryAt(path),
           QStringList({QStringLiteral("second"), QStringLiteral("Third"),
                        QStringLiteral("First")}));
  root = CommonUi::JsonStore::read(path);
  QCOMPARE(root.value(QStringLiteral("data_revision")).toInt(), 1);
  QCOMPARE(root.value(QStringLiteral("queries")).toArray().size(), 3);
  QCOMPARE(root.value(QStringLiteral("nested")).toObject().value(QStringLiteral("keep")).toArray().size(),
           2);
  QCOMPARE(root.value(QStringLiteral("other")).toString(), QStringLiteral("keep"));
}

void TorrentStreamTest::torrentSearchHistoryRefusesNewerOrCorruptRevisions() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QList<QByteArray> payloads{
      R"({"data_revision":2,"queries":["Future Query"],"future":{"keep":true}})",
      R"({"queries":["Future Query"],"data_revision":"newer"})",
      R"({"queries":["Future Query"],"data_revision":-1})",
  };
  for (qsizetype index = 0; index < payloads.size(); ++index) {
    const QString path =
        dir.filePath(QStringLiteral("torrent_search_history_%1.json").arg(index));
    QVERIFY(writeHistoryFileBytes(path, payloads.at(index)));
    QCOMPARE(StreamController::searchHistoryAt(path),
             QStringList({QStringLiteral("Future Query")}));
    StreamController::rememberSearchAt(path, QStringLiteral("Blocked"));
    QCOMPARE(historyFileBytes(path), payloads.at(index));
  }
}

void TorrentStreamTest::torrentSearchHistoryPreservesMalformedFiles() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QList<QByteArray> payloads{
      QByteArrayLiteral("{not json"),
      QByteArrayLiteral(R"({"queries":"not-an-array"})"),
      QByteArrayLiteral(R"({"data_revision":1,"queries":["ok",7]})"),
      QByteArrayLiteral("42"),
  };
  const QList<QStringList> expected{QStringList(), QStringList(),
                                    QStringList({QStringLiteral("ok")}), QStringList()};
  for (qsizetype index = 0; index < payloads.size(); ++index) {
    const QString path =
        dir.filePath(QStringLiteral("torrent_search_history_malformed_%1.json").arg(index));
    QVERIFY(writeHistoryFileBytes(path, payloads.at(index)));
    QCOMPARE(StreamController::searchHistoryAt(path), expected.at(index));
    StreamController::rememberSearchAt(path, QStringLiteral("Blocked"));
    QCOMPARE(historyFileBytes(path), payloads.at(index));
  }
}

void TorrentStreamTest::torrentSearchHistoryIsNewestFirstAndDeduplicated() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("torrent_search_history.json"));

  StreamController::rememberSearchAt(path, QStringLiteral("  example series a "));
  StreamController::rememberSearchAt(path, QStringLiteral("sample query"));
  StreamController::rememberSearchAt(path, QStringLiteral("EXAMPLE SERIES A"));

  QCOMPARE(StreamController::searchHistoryAt(path),
           QStringList({QStringLiteral("EXAMPLE SERIES A"), QStringLiteral("sample query")}));
  // The stored document is the versioned recent-values object shared with CommonUi.
  QVERIFY(CommonUi::JsonStore::readArray(path).isEmpty());
  const QJsonObject root = CommonUi::JsonStore::read(path);
  QCOMPARE(root.value(QStringLiteral("data_revision")).toInt(), 1);
  const QJsonArray queries = root.value(QStringLiteral("queries")).toArray();
  QCOMPARE(queries.size(), 2);
  QCOMPARE(queries.at(0).toString(), QStringLiteral("EXAMPLE SERIES A"));
  QCOMPARE(queries.at(1).toString(), QStringLiteral("sample query"));
}

void TorrentStreamTest::buildsSeekableStreamUrl() {
  const QUrl url = TorrentStreamClient::streamUrlFor(
      QUrl(QStringLiteral("http://127.0.0.1:8787/api")), QStringLiteral("abc123"), 7,
      QStringLiteral("Show/Season 1/Show S01E02.mkv"));
  QCOMPARE(url.toEncoded(),
           QByteArray("http://127.0.0.1:8787/api/torrents/abc123/stream/7/Show%20S01E02.mkv"));
}

void TorrentStreamTest::managerReportsAnUnreachableDaemon() {
  // Bind and release a port so nothing answers on it.
  quint16 port = 0;
  {
    QTcpServer probe;
    QVERIFY(probe.listen(QHostAddress::LocalHost, 0));
    port = probe.serverPort();
  }

  TorrentStreamManager manager;
  TorrentStreamManager::Options options;
  options.apiUrl = QStringLiteral("http://127.0.0.1:%1/api").arg(port);
  manager.setOptions(options);

  bool done = false;
  bool ok = true;
  QString error;
  manager.ensureRunning([&done, &ok, &error](bool success, const QString &message) {
    done = true;
    ok = success;
    error = message;
  });
  QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
  QVERIFY(!ok);
  QVERIFY(!manager.isReady());
  QVERIFY2(error.contains(QStringLiteral("systemctl --user start watchlistd")),
           qPrintable(error));
}

void TorrentStreamTest::managerPingsTheDaemonOncePerBurst() {
  FakeWatchlistDaemon server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.handler = [](const FakeWatchlistDaemon::Request &request) -> QByteArray {
    if (request.path == QStringLiteral("/api/ping")) {
      return R"({"status":"ok"})";
    }
    return "{}";
  };

  TorrentStreamManager manager;
  TorrentStreamManager::Options options;
  options.apiUrl = QStringLiteral("http://127.0.0.1:%1/api").arg(server.serverPort());
  manager.setOptions(options);

  int callbacks = 0;
  int successes = 0;
  for (int attempt = 0; attempt < 5; ++attempt) {
    manager.ensureRunning([&callbacks, &successes](bool ok, const QString &) {
      ++callbacks;
      if (ok) {
        ++successes;
      }
    });
  }
  QTRY_COMPARE_WITH_TIMEOUT(callbacks, 5, 5000);
  QVERIFY(manager.isReady());
  QCOMPARE(successes, 5);
  QCOMPARE(server.requests.size(), 1);

  // A ready manager answers from memory instead of probing again.
  manager.ensureRunning([&callbacks](bool, const QString &) { ++callbacks; });
  QCOMPARE(callbacks, 6);
  QCOMPARE(server.requests.size(), 1);
}

void TorrentStreamTest::managerResetsReadinessAfterTransportFailure() {
  FakeWatchlistDaemon server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.handler = [](const FakeWatchlistDaemon::Request &request) -> QByteArray {
    if (request.path == QStringLiteral("/api/ping")) {
      return R"({"status":"ok"})";
    }
    return "{}";
  };

  TorrentStreamManager manager;
  TorrentStreamManager::Options options;
  options.apiUrl = QStringLiteral("http://127.0.0.1:%1/api").arg(server.serverPort());
  manager.setOptions(options);

  bool started = false;
  bool startOk = false;
  manager.ensureRunning([&started, &startOk](bool ok, const QString &) {
    started = true;
    startOk = ok;
  });
  QTRY_VERIFY_WITH_TIMEOUT(started, 5000);
  QVERIFY(startOk);
  QVERIFY(manager.isReady());

  server.close();
  bool listDone = false;
  bool listOk = true;
  manager.client()->listTorrents(
      [&listDone, &listOk](bool ok, const QJsonArray &, const QString &) {
        listDone = true;
        listOk = ok;
      });
  QTRY_VERIFY_WITH_TIMEOUT(listDone, 5000);
  QVERIFY(!listOk);
  QVERIFY(!manager.isReady());

  // The next stream attempt must probe again instead of trusting stale state.
  bool retryDone = false;
  bool retryOk = true;
  manager.ensureRunning([&retryDone, &retryOk](bool ok, const QString &) {
    retryDone = true;
    retryOk = ok;
  });
  QTRY_VERIFY_WITH_TIMEOUT(retryDone, 5000);
  QVERIFY(!retryOk);
  QVERIFY(!manager.isReady());
}

void TorrentStreamTest::managerRequiresAnApiUrl() {
  TorrentStreamManager manager;
  manager.setOptions({});

  bool done = false;
  bool ok = true;
  QString error;
  manager.ensureRunning([&done, &ok, &error](bool success, const QString &message) {
    done = true;
    ok = success;
    error = message;
  });
  QVERIFY(done);
  QVERIFY(!ok);
  QVERIFY2(error.contains(QStringLiteral("No watchlistd address")), qPrintable(error));
}

void TorrentStreamTest::clientAddsTorrentOverHttp() {
  FakeWatchlistDaemon server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.handler = [](const FakeWatchlistDaemon::Request &request) -> QByteArray {
    if (request.method == "POST" && request.path == QStringLiteral("/api/torrents")) {
      return R"({"hash":"abc","title":"Show","torrent_size":10,"file_stats":[{"id":1,"path":"Show/E01.mkv","length":10}]})";
    }
    return "{}";
  };

  TorrentStreamClient client;
  client.setBaseUrl(QUrl(QStringLiteral("http://127.0.0.1:%1/api").arg(server.serverPort())));
  bool done = false;
  bool ok = false;
  QString error;
  QJsonObject status;
  client.addTorrent(QStringLiteral("magnet:?xt=urn:btih:abc"), QStringLiteral("Show"),
                    [&done, &ok, &error, &status](bool success, const QJsonObject &object,
                                                  const QString &message) {
                      done = true;
                      ok = success;
                      error = message;
                      status = object;
                    });
  QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
  QVERIFY2(ok, qPrintable(error));
  QCOMPARE(status.value(QStringLiteral("hash")).toString(), QStringLiteral("abc"));
  QCOMPARE(TorrentStreamClient::parseFileStats(status).size(), 1);

  QCOMPARE(server.requests.size(), 1);
  const QJsonObject body = QJsonDocument::fromJson(server.requests.at(0).body).object();
  QCOMPARE(body.value(QStringLiteral("source")).toString(),
           QStringLiteral("magnet:?xt=urn:btih:abc"));
  QCOMPARE(body.value(QStringLiteral("title")).toString(), QStringLiteral("Show"));
}

void TorrentStreamTest::clientDropsTorrentOverHttp() {
  FakeWatchlistDaemon server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.handler = [](const FakeWatchlistDaemon::Request &) -> QByteArray { return {}; };

  TorrentStreamClient client;
  client.setBaseUrl(QUrl(QStringLiteral("http://127.0.0.1:%1/api").arg(server.serverPort())));
  bool done = false;
  bool ok = false;
  client.dropTorrent(QStringLiteral("abc123"), [&done, &ok](bool success, const QString &) {
    done = true;
    ok = success;
  });
  QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
  QVERIFY(ok);
  QCOMPARE(server.requests.size(), 1);
  QCOMPARE(server.requests.at(0).method, QByteArray("DELETE"));
  QCOMPARE(server.requests.at(0).path, QByteArray("/api/torrents/abc123"));
}

void TorrentStreamTest::clientParsesTorrentArrays() {
  FakeWatchlistDaemon server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.handler = [](const FakeWatchlistDaemon::Request &) -> QByteArray {
    return R"({"torrents":[{"hash":"abc","title":"Show"}]})";
  };

  TorrentStreamClient client;
  client.setBaseUrl(QUrl(QStringLiteral("http://127.0.0.1:%1/api").arg(server.serverPort())));
  bool done = false;
  bool ok = false;
  QJsonArray torrents;
  client.listTorrents([&done, &ok, &torrents](bool success, const QJsonArray &array,
                                              const QString &) {
    done = true;
    ok = success;
    torrents = array;
  });
  QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
  QVERIFY(ok);
  QCOMPARE(torrents.size(), 1);
  QCOMPARE(torrents.at(0).toObject().value(QStringLiteral("hash")).toString(),
           QStringLiteral("abc"));
}

void TorrentStreamTest::clientParsesSearchResults() {
  const QJsonObject payload = QJsonDocument::fromJson(R"({
    "results": [
      {"name": "Show.S01E01.1080p", "size_bytes": 9007199254740993, "seeders": 42,
       "leechers": 3, "source": "magnet:?xt=urn:btih:aaaa", "engine": "jackett",
       "page_url": "https://indexer.test/1"},
      {"name": "", "source": "magnet:?xt=urn:btih:skip"},
      {"name": "No source release", "source": ""},
      {"name": "Show.S01E02.720p", "source": "https://indexer.test/2.torrent",
       "engine": "rutor", "seeders": -1}
    ],
    "warnings": ["rutor: HTTP 403"]
  })")
                                     .object();

  QStringList warnings;
  const QList<TorrentSearchResult> results =
      TorrentStreamClient::parseSearchResults(payload, &warnings);
  QCOMPARE(results.size(), 2);
  QCOMPARE(results.at(0).name, QStringLiteral("Show.S01E01.1080p"));
  QCOMPARE(results.at(0).sizeBytes, qint64(9007199254740993LL));
  QCOMPARE(results.at(0).seeders, 42);
  QCOMPARE(results.at(0).leechers, 3);
  QCOMPARE(results.at(0).engine, QStringLiteral("jackett"));
  QCOMPARE(results.at(0).pageUrl, QStringLiteral("https://indexer.test/1"));
  QCOMPARE(results.at(1).source, QStringLiteral("https://indexer.test/2.torrent"));
  QCOMPARE(results.at(1).seeders, -1);
  QCOMPARE(warnings, QStringList{QStringLiteral("rutor: HTTP 403")});
}

void TorrentStreamTest::clientSearchesTorrentsOverHttp() {
  FakeWatchlistDaemon server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.handler = [](const FakeWatchlistDaemon::Request &request) -> QByteArray {
    const QString path = QString::fromLatin1(request.path);
    if (path.startsWith(QStringLiteral("/api/torrents/search?")) &&
        path.contains(QStringLiteral("Show"))) {
      return R"({"results":[{"name":"Show.S01E01","source":"magnet:?xt=urn:btih:aa","seeders":9}],"warnings":[]})";
    }
    return "{}";
  };

  TorrentStreamClient client;
  client.setBaseUrl(QUrl(QStringLiteral("http://127.0.0.1:%1/api").arg(server.serverPort())));
  bool done = false;
  bool ok = false;
  QList<TorrentSearchResult> results;
  client.searchTorrents(QStringLiteral("Show"),
                        [&done, &ok, &results](bool success,
                                               const QList<TorrentSearchResult> &found,
                                               const QStringList &, const QString &) {
                          done = true;
                          ok = success;
                          results = found;
                        });
  QTRY_VERIFY_WITH_TIMEOUT(done, 5000);
  QVERIFY(ok);
  QCOMPARE(results.size(), 1);
  QCOMPARE(results.first().seeders, 9);
  QCOMPARE(server.requests.size(), 1);
  QVERIFY(server.requests.first().path.startsWith(QByteArray("/api/torrents/search?q=")));
}

void TorrentStreamTest::streamDialogSearchesAndLoadsRelease() {
  FakeWatchlistDaemon server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.handler = [](const FakeWatchlistDaemon::Request &request) -> QByteArray {
    if (request.path == QStringLiteral("/api/ping")) {
      return R"({"status":"ok"})";
    }
    if (QString::fromLatin1(request.path).startsWith(QStringLiteral("/api/torrents/search?"))) {
      return R"({"results":[
        {"name":"Show.S01E01.1080p","size_bytes":2400000000,"seeders":42,
         "leechers":3,"source":"magnet:?xt=urn:btih:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","engine":"jackett"},
        {"name":"Show.S01E02.720p","size_bytes":700000000,"seeders":7,
         "leechers":1,"source":"magnet:?xt=urn:btih:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","engine":"rutor"}
      ],"warnings":[]})";
    }
    if (request.method == "POST" && request.path == QStringLiteral("/api/torrents")) {
      return R"({"hash":"abc","title":"Show","torrent_size":10,"file_stats":[{"id":1,"path":"Show/E02.mkv","length":10}]})";
    }
    return "{}";
  };

  TorrentStreamManager manager;
  StreamController streamController(&manager);
  TorrentStreamManager::Options options;
  options.apiUrl = QStringLiteral("http://127.0.0.1:%1/api").arg(server.serverPort());
  manager.setOptions(options);

  StreamDialog dialog(&streamController);
  dialog.setSuggestion(QStringLiteral("Show"), QStringLiteral("tt1"));
  dialog.show();
  auto *searchEdit = dialog.findChild<QLineEdit *>(QStringLiteral("torrentStreamSearch"));
  auto *searchButton = dialog.findChild<QPushButton *>(QStringLiteral("torrentStreamSearchButton"));
  auto *results = dialog.findChild<QTreeWidget *>(QStringLiteral("torrentStreamSearchResults"));
  QVERIFY(searchEdit);
  QVERIFY(searchButton);
  QVERIFY(results);

  searchEdit->setText(QStringLiteral("Show S01"));
  searchButton->click();
  QTRY_COMPARE_WITH_TIMEOUT(results->topLevelItemCount(), 2, 5000);
  QVERIFY(!results->isHidden());
  QCOMPARE(results->topLevelItem(0)->text(0), QStringLiteral("Show.S01E01.1080p"));
  QCOMPARE(results->topLevelItem(0)->text(2), QStringLiteral("42"));
  QCOMPARE(results->topLevelItem(1)->text(3), QStringLiteral("rutor"));

  dialog.loadSearchResult(results->topLevelItem(1));

  // Loading a release is synchronous up to the add request: the previous
  // torrent's file rows must be gone immediately, so a click cannot map a
  // stale file id onto the new torrent.
  auto *fileTree = dialog.findChild<QTreeView *>(QStringLiteral("torrentStreamTree"));
  QVERIFY(fileTree);
  QCOMPARE(fileTree->model()->rowCount(), 0);

  auto *linkEdit = dialog.findChild<QLineEdit *>(QStringLiteral("torrentStreamLink"));
  QVERIFY(linkEdit);
  QTRY_COMPARE_WITH_TIMEOUT(
      linkEdit->text(),
      QStringLiteral("magnet:?xt=urn:btih:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"), 5000);

  bool posted = false;
  QTRY_VERIFY_WITH_TIMEOUT(
      (posted = std::any_of(server.requests.cbegin(), server.requests.cend(),
                            [](const FakeWatchlistDaemon::Request &request) {
                              return request.method == "POST" &&
                                     request.path == "/api/torrents";
                            })),
      5000);
  const auto post = std::find_if(server.requests.cbegin(), server.requests.cend(),
                                 [](const FakeWatchlistDaemon::Request &request) {
                                   return request.method == "POST" &&
                                          request.path == "/api/torrents";
                                 });
  QVERIFY(post != server.requests.cend());
  const QJsonObject body = QJsonDocument::fromJson(post->body).object();
  QCOMPARE(body.value(QStringLiteral("source")).toString(),
           QStringLiteral("magnet:?xt=urn:btih:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb"));
  // The release name, not the show name, identifies the loaded torrent.
  QCOMPARE(body.value(QStringLiteral("title")).toString(),
           QStringLiteral("Show.S01E02.720p"));

  // Release absorbs the extra width; the numeric columns stay minimal.
  QVERIFY(results->isSortingEnabled());
  QVERIFY(!results->header()->stretchLastSection());
  QCOMPARE(results->header()->sectionResizeMode(0), QHeaderView::Stretch);
  QCOMPARE(results->header()->sectionResizeMode(1), QHeaderView::ResizeToContents);
  QCOMPARE(results->header()->sectionResizeMode(2), QHeaderView::ResizeToContents);
  QCOMPARE(results->header()->sectionResizeMode(3), QHeaderView::ResizeToContents);

  // The default order is most seeders first; every column sorts numerically
  // or case-insensitively when clicked.
  QCOMPARE(results->header()->sortIndicatorSection(), 2);
  QCOMPARE(results->topLevelItem(0)->text(0), QStringLiteral("Show.S01E01.1080p"));
  results->sortItems(2, Qt::AscendingOrder);
  QCOMPARE(results->topLevelItem(0)->text(0), QStringLiteral("Show.S01E02.720p"));
  results->sortItems(1, Qt::DescendingOrder);
  QCOMPARE(results->topLevelItem(0)->text(0), QStringLiteral("Show.S01E01.1080p"));
  results->sortItems(0, Qt::AscendingOrder);
  QCOMPARE(results->topLevelItem(0)->text(0), QStringLiteral("Show.S01E01.1080p"));
}

void TorrentStreamTest::streamDialogIgnoresMetadataFromPreviousMagnet() {
  constexpr auto oldHash = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
  constexpr auto newHash = "bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb";
  const QByteArray oldPath = QByteArray("/api/torrents/") + oldHash;

  FakeWatchlistDaemon server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.deferredPaths.insert(oldPath);
  server.handler = [](const FakeWatchlistDaemon::Request &request) -> QByteArray {
    if (request.path == "/api/ping") {
      return R"({"status":"ok"})";
    }
    if (request.method == "POST" && request.path == "/api/torrents") {
      const auto payload = QJsonDocument::fromJson(request.body).object();
      const QString source = payload.value(QStringLiteral("source")).toString();
      const QString hash = source.contains(QStringLiteral("aaaaaaaa"))
                               ? QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa")
                               : QStringLiteral("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
      return QJsonDocument(QJsonObject{{QStringLiteral("hash"), hash},
                                       {QStringLiteral("title"), QStringLiteral("Show")},
                                       {QStringLiteral("torrent_size"), 100}})
          .toJson(QJsonDocument::Compact);
    }
    return R"({"hash":"bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb","file_stats":[]})";
  };

  TorrentStreamManager manager;
  StreamController streamController(&manager);
  TorrentStreamManager::Options options;
  options.apiUrl = QStringLiteral("http://127.0.0.1:%1/api").arg(server.serverPort());
  manager.setOptions(options);

  StreamDialog dialog(&streamController);
  dialog.setSuggestion(QStringLiteral("Show"), QStringLiteral("tt1"));
  dialog.show();
  QTreeWidgetItem oldItem;
  oldItem.setText(0, QStringLiteral("Old release"));
  oldItem.setData(0, streamdialog_detail::kSearchSourceRole,
                  QStringLiteral("magnet:?xt=urn:btih:%1").arg(QLatin1String(oldHash)));
  QTreeWidgetItem newItem;
  newItem.setText(0, QStringLiteral("New release"));
  newItem.setData(0, streamdialog_detail::kSearchSourceRole,
                  QStringLiteral("magnet:?xt=urn:btih:%1").arg(QLatin1String(newHash)));

  dialog.loadSearchResult(&oldItem);
  QTRY_VERIFY_WITH_TIMEOUT(server.deferredSockets.value(oldPath), 5000);
  dialog.loadSearchResult(&newItem);
  const QByteArray newPath = QByteArray("/api/torrents/") + newHash;
  QTRY_VERIFY_WITH_TIMEOUT(
      std::any_of(server.requests.cbegin(), server.requests.cend(), [&newPath](const auto &request) {
        return request.path == newPath;
      }),
      5000);

  const QByteArray oldMetadata = R"({"hash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
    "file_stats":[{"id":7,"path":"Stale/episode.mkv","length":10}]})";
  QVERIFY(server.respondTo(oldPath, oldMetadata));

  auto *fileTree = dialog.findChild<QTreeView *>(QStringLiteral("torrentStreamTree"));
  QVERIFY(fileTree);
  QTest::qWait(100);
  QCOMPARE(fileTree->model()->rowCount(), 0);
}

void TorrentStreamTest::streamDialogSearchHistoryUsesCtrlSpace() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString historyPath = dir.filePath(QStringLiteral("torrent_search_history.json"));

  FakeWatchlistDaemon server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.handler = [](const FakeWatchlistDaemon::Request &request) -> QByteArray {
    if (request.path == QStringLiteral("/api/ping")) {
      return R"({"status":"ok"})";
    }
    if (QString::fromLatin1(request.path).startsWith(QStringLiteral("/api/torrents/search?"))) {
      return R"({"results":[],"warnings":[]})";
    }
    return "{}";
  };

  TorrentStreamManager manager;
  StreamController streamController(&manager);
  TorrentStreamManager::Options options;
  options.apiUrl = QStringLiteral("http://127.0.0.1:%1/api").arg(server.serverPort());
  manager.setOptions(options);

  StreamDialog dialog(&streamController);
  dialog.setSearchHistoryStorePath(historyPath);
  auto *search = dialog.findChild<QLineEdit *>(QStringLiteral("torrentStreamSearch"));
  auto *button = dialog.findChild<QPushButton *>(QStringLiteral("torrentStreamSearchButton"));
  QVERIFY(search);
  QVERIFY(button);
  search->setText(QStringLiteral("Example Series B Season 2"));
  button->click();
  QTRY_VERIFY_WITH_TIMEOUT(
      std::any_of(server.requests.cbegin(), server.requests.cend(),
                  [](const FakeWatchlistDaemon::Request &request) {
                    return request.path.startsWith("/api/torrents/search?");
                  }),
      5000);

  StreamDialog reopened(&streamController);
  reopened.setSearchHistoryStorePath(historyPath);
  reopened.show();
  auto *reopenedSearch = reopened.findChild<QLineEdit *>(QStringLiteral("torrentStreamSearch"));
  auto *completer = reopened.findChild<CommonUi::HistoryCompleter *>();
  QVERIFY(reopenedSearch);
  QVERIFY(completer);
  QCOMPARE(completer->entries(), QStringList{QStringLiteral("Example Series B Season 2")});

  reopenedSearch->setText(QStringLiteral("monogatari"));
  reopenedSearch->setFocus();
  QTest::keyClick(reopenedSearch, Qt::Key_Space, Qt::ControlModifier);
  QVERIFY(completer->completionsVisible());
  QCOMPARE(completer->completionCount(), 1);
}

void TorrentStreamTest::streamDialogAutoLoadsRememberedTorrent() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString assignmentPath = dir.filePath(QStringLiteral("stream_assignments.json"));
  const QString hash = QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
  const QString source = QStringLiteral("magnet:?xt=urn:btih:%1").arg(hash);
  StreamAssignment assignment;
  assignment.itemID = QStringLiteral("tt1");
  assignment.targetKey = streamAssignmentSeasonKey(1);
  assignment.label = QStringLiteral("Season 1");
  assignment.source = source;
  assignment.hash = hash;
  assignment.title = QStringLiteral("Remembered release");
  StreamAssignmentStore(assignmentPath).save(assignment);

  FakeWatchlistDaemon server;
  QVERIFY(server.listen(QHostAddress::LocalHost, 0));
  server.handler = [hash](const FakeWatchlistDaemon::Request &request) -> QByteArray {
    if (request.path == QStringLiteral("/api/ping")) {
      return R"({"status":"ok"})";
    }
    if (request.method == "POST" && request.path == QStringLiteral("/api/torrents")) {
      return QStringLiteral(
                 R"({"hash":"%1","title":"Remembered release","file_stats":[{"id":1,"path":"Show/S01E01.mkv","length":10}]})")
          .arg(hash)
          .toUtf8();
    }
    return "{}";
  };

  TorrentStreamManager manager;
  StreamController streamController(&manager);
  TorrentStreamManager::Options options;
  options.apiUrl = QStringLiteral("http://127.0.0.1:%1/api").arg(server.serverPort());
  manager.setOptions(options);

  StreamDialog dialog(&streamController);
  dialog.setAssignmentStorePath(assignmentPath);
  const QList<StreamAssignmentTarget> targets = {
      {streamAssignmentSeasonKey(1), QStringLiteral("Season 1"), 1, 0},
  };
  dialog.setAssignmentContext(QStringLiteral("Show"), QStringLiteral("tt1"), targets);
  auto *recent = dialog.findChild<QComboBox *>(QStringLiteral("torrentStreamRecent"));
  auto *link = dialog.findChild<QLineEdit *>(QStringLiteral("torrentStreamLink"));
  QVERIFY(recent);
  QVERIFY(link);
  QCOMPARE(recent->currentData().toString(), source);

  dialog.preloadRemembered();

  QTRY_VERIFY_WITH_TIMEOUT(
      std::any_of(server.requests.cbegin(), server.requests.cend(),
                  [](const FakeWatchlistDaemon::Request &request) {
                    return request.method == "POST" && request.path == "/api/torrents";
                  }),
      5000);
  const auto post = std::find_if(server.requests.cbegin(), server.requests.cend(),
                                 [](const FakeWatchlistDaemon::Request &request) {
                                   return request.method == "POST" &&
                                          request.path == "/api/torrents";
                                 });
  QVERIFY(post != server.requests.cend());
  const QJsonObject body = QJsonDocument::fromJson(post->body).object();
  QCOMPARE(body.value(QStringLiteral("source")).toString(), source);
  QCOMPARE(link->text(), source);
  QTRY_VERIFY_WITH_TIMEOUT(
      dialog.findChild<QTreeView *>(QStringLiteral("torrentStreamTree"))->model()->rowCount() > 0,
      5000);
}

void TorrentStreamTest::historyStoreRoundTripsMetadata() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/torrent_history.json");

  TorrentHistoryEntry entry;
  entry.hash = QStringLiteral("ABC123");
  entry.title = QStringLiteral("Example Series B");
  entry.source = QStringLiteral("magnet:?xt=urn:btih:abc123");
  entry.itemID = QStringLiteral("tt123");
  entry.totalSize = 123456;
  entry.lastFileID = 7;
  entry.files = {{7, QStringLiteral("Show/S01E02.mkv"), 100000},
                 {8, QStringLiteral("Show/S01E03.mkv"), 20000}};

  TorrentHistory store(path);
  store.remember(entry);

  TorrentHistory reloaded(path);
  QCOMPARE(reloaded.entries().size(), 1);
  const TorrentHistoryEntry &restored = reloaded.entries().first();
  QCOMPARE(restored.hash, QStringLiteral("abc123"));
  QCOMPARE(restored.title, entry.title);
  QCOMPARE(restored.source, entry.source);
  QCOMPARE(restored.itemID, entry.itemID);
  QCOMPARE(restored.lastFileID, 7);
  QCOMPARE(restored.totalSize, qint64(123456));
  QCOMPARE(restored.files.size(), 2);
  QCOMPARE(restored.files.at(0).id, 7);
  QCOMPARE(restored.files.at(1).path, QStringLiteral("Show/S01E03.mkv"));
}

void TorrentStreamTest::historyStoreReplacesByHash() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  TorrentHistory store(dir.path() + QStringLiteral("/history.json"));

  TorrentHistoryEntry first;
  first.hash = QStringLiteral("abc");
  first.title = QStringLiteral("Old title");
  first.source = QStringLiteral("magnet:?xt=urn:btih:abc");
  store.remember(first);

  TorrentHistoryEntry second;
  second.hash = QStringLiteral("ABC");
  second.title = QStringLiteral("New title");
  second.source = QStringLiteral("magnet:?xt=urn:btih:abc");
  store.remember(second);

  QCOMPARE(store.entries().size(), 1);
  QCOMPARE(store.entries().first().title, QStringLiteral("New title"));
  store.remove(QStringLiteral("abc"));
  QVERIFY(store.entries().isEmpty());
}

void TorrentStreamTest::historyStoreMergesLatestAndOpaqueRows() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("history.json"));
  const QJsonObject existing{
      {QStringLiteral("hash"), QStringLiteral("abc")},
      {QStringLiteral("title"), QStringLiteral("Old title")},
      {QStringLiteral("source"), QStringLiteral("magnet:old")},
      {QStringLiteral("last_position"), 12.5},
      {QStringLiteral("future_entry"), QJsonObject{{QStringLiteral("keep"), true}}},
      {QStringLiteral("files"),
       QJsonArray{QJsonObject{{QStringLiteral("id"), 1},
                              {QStringLiteral("path"), QStringLiteral("old.mkv")},
                              {QStringLiteral("length"), 1},
                              {QStringLiteral("future_file"), QStringLiteral("keep")}},
                  QJsonObject{{QStringLiteral("provider_file"), QStringLiteral("keep")}}, 17}}};
  const QJsonArray entries{
      existing,
      QJsonObject{{QStringLiteral("provider_record"), QStringLiteral("keep")}},
      23};
  const QJsonObject initialRoot{
      {QStringLiteral("version"), 1},
      {QStringLiteral("plugin_data"), QJsonObject{{QStringLiteral("keep"), 1}}},
      {QStringLiteral("entries"), entries}};
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  const QByteArray initialBytes = QJsonDocument(initialRoot).toJson();
  QCOMPARE(file.write(initialBytes), qint64(initialBytes.size()));
  file.close();

  TorrentHistory first(path);
  TorrentHistory stale(path);
  TorrentHistoryEntry updated;
  updated.hash = QStringLiteral("ABC");
  updated.title = QStringLiteral("Updated title");
  updated.source = QStringLiteral("magnet:new");
  updated.totalSize = 100;
  updated.files = {{1, QStringLiteral("new.mkv"), 100}};
  QVERIFY(first.remember(updated));

  TorrentHistoryEntry second;
  second.hash = QStringLiteral("def");
  second.title = QStringLiteral("Second torrent");
  second.source = QStringLiteral("magnet:second");
  QVERIFY(stale.remember(second));

  const QJsonObject savedRoot = CommonUi::JsonStore::read(path);
  QCOMPARE(savedRoot.value(QStringLiteral("plugin_data")).toObject()
               .value(QStringLiteral("keep")).toInt(),
           1);
  const QJsonArray savedEntries = savedRoot.value(QStringLiteral("entries")).toArray();
  QCOMPARE(savedEntries.size(), 4);
  bool keptFutureEntry = false;
  bool keptFutureFile = false;
  bool keptOpaqueFile = false;
  bool keptOpaqueEntry = false;
  bool keptNonObjectEntry = false;
  bool keptFirstTorrent = false;
  bool keptSecondTorrent = false;
  bool clearedOldPosition = false;
  for (const QJsonValue &value : savedEntries) {
    if (!value.isObject()) {
      keptNonObjectEntry = value.toInt() == 23;
      continue;
    }
    const QJsonObject object = value.toObject();
    if (object.value(QStringLiteral("provider_record")).toString() == QStringLiteral("keep")) {
      keptOpaqueEntry = true;
    }
    if (object.value(QStringLiteral("hash")).toString() == QStringLiteral("abc")) {
      keptFirstTorrent = object.value(QStringLiteral("title")).toString() ==
                         QStringLiteral("Updated title");
      clearedOldPosition = !object.contains(QStringLiteral("last_position"));
      keptFutureEntry = object.value(QStringLiteral("future_entry")).toObject()
                            .value(QStringLiteral("keep")).toBool();
      const QJsonArray files = object.value(QStringLiteral("files")).toArray();
      for (const QJsonValue &fileValue : files) {
        if (!fileValue.isObject()) {
          keptOpaqueFile = fileValue.toInt() == 17;
          continue;
        }
        const QJsonObject fileObject = fileValue.toObject();
        if (fileObject.value(QStringLiteral("id")).toInt() == 1) {
          keptFutureFile =
              fileObject.value(QStringLiteral("future_file")).toString() == QStringLiteral("keep") &&
              fileObject.value(QStringLiteral("path")).toString() == QStringLiteral("new.mkv");
        }
        if (fileObject.value(QStringLiteral("provider_file")).toString() == QStringLiteral("keep")) {
          keptOpaqueFile = true;
        }
      }
    }
    if (object.value(QStringLiteral("hash")).toString() == QStringLiteral("def")) {
      keptSecondTorrent = true;
    }
  }
  QVERIFY(keptFutureEntry);
  QVERIFY(keptFutureFile);
  QVERIFY(keptOpaqueFile);
  QVERIFY(keptOpaqueEntry);
  QVERIFY(keptNonObjectEntry);
  QVERIFY(keptFirstTorrent);
  QVERIFY(keptSecondTorrent);
  QVERIFY(clearedOldPosition);

  QVERIFY(first.remove(QStringLiteral("def")));
  TorrentHistory reloaded(path);
  QCOMPARE(reloaded.entries().size(), 1);
  QCOMPARE(reloaded.entries().first().hash, QStringLiteral("abc"));
  QCOMPARE(CommonUi::JsonStore::read(path).value(QStringLiteral("entries")).toArray().size(), 3);

  QVERIFY(first.clear());
  const QJsonObject clearedRoot = CommonUi::JsonStore::read(path);
  QCOMPARE(clearedRoot.value(QStringLiteral("plugin_data")).toObject()
               .value(QStringLiteral("keep")).toInt(),
           1);
  QVERIFY(clearedRoot.value(QStringLiteral("entries")).toArray().isEmpty());
}

void TorrentStreamTest::historyStoreRefusesUnsupportedDocumentsAndCanRetry() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("history.json"));
  const QByteArray unsupported =
      "{\"version\":2,\"entries\":[],\"future\":9007199254740993}";
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  QCOMPARE(file.write(unsupported), qint64(unsupported.size()));
  file.close();

  TorrentHistory store(path);
  TorrentHistoryEntry entry;
  entry.hash = QStringLiteral("abc");
  entry.source = QStringLiteral("magnet:abc");
  QVERIFY(!store.remember(entry));
  QVERIFY(store.entries().isEmpty());
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), unsupported);
  file.close();

  const QByteArray malformed = "{\"version\":1,\"entries\":{\"bad\":true}}";
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QCOMPARE(file.write(malformed), qint64(malformed.size()));
  file.close();
  QVERIFY(!store.remember(entry));
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), malformed);
  file.close();

  const QByteArray repaired = "{\"version\":1,\"entries\":[]}";
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QCOMPARE(file.write(repaired), qint64(repaired.size()));
  file.close();
  QVERIFY(store.remember(entry));
  QCOMPARE(TorrentHistory(path).entries().size(), 1);
  QVERIFY(store.remove(QStringLiteral("abc")));
  QVERIFY(store.entries().isEmpty());
}

void TorrentStreamTest::historyStoreKeepsOpaqueRowsWhenApplyingEntryLimit() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("history.json"));
  QJsonArray entries;
  for (int index = 99; index >= 0; --index) {
    entries.append(QJsonObject{{QStringLiteral("hash"), QStringLiteral("hash-%1").arg(index)},
                               {QStringLiteral("source"), QStringLiteral("magnet:%1").arg(index)}});
  }
  entries.append(QJsonObject{{QStringLiteral("provider_record"), QStringLiteral("keep")}});
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  const QByteArray payload = QJsonDocument(QJsonObject{{QStringLiteral("version"), 1},
                                                       {QStringLiteral("entries"), entries}})
                                 .toJson();
  QCOMPARE(file.write(payload), qint64(payload.size()));
  file.close();

  TorrentHistory store(path);
  TorrentHistoryEntry newest;
  newest.hash = QStringLiteral("newest");
  newest.source = QStringLiteral("magnet:newest");
  QVERIFY(store.remember(newest));

  const QJsonArray savedEntries =
      CommonUi::JsonStore::read(path).value(QStringLiteral("entries")).toArray();
  QCOMPARE(store.entries().size(), 100);
  QCOMPARE(savedEntries.size(), 101);
  bool keptOpaqueRecord = false;
  bool keptNewest = false;
  bool keptOldest = false;
  for (const QJsonValue &value : savedEntries) {
    if (!value.isObject()) {
      continue;
    }
    const QJsonObject object = value.toObject();
    keptOpaqueRecord |= object.value(QStringLiteral("provider_record")).toString() ==
                        QStringLiteral("keep");
    const QString hash = object.value(QStringLiteral("hash")).toString();
    keptNewest |= hash == QStringLiteral("newest");
    keptOldest |= hash == QStringLiteral("hash-0");
  }
  QVERIFY(keptOpaqueRecord);
  QVERIFY(keptNewest);
  QVERIFY(!keptOldest);
}

void TorrentStreamTest::historyAndAssignmentsPreserveLargeIntegerSizes() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  constexpr qint64 largeSize = 9007199254740993LL;

  const QString historyPath = dir.filePath(QStringLiteral("history.json"));
  TorrentHistoryEntry historyEntry;
  historyEntry.hash = QStringLiteral("abc");
  historyEntry.totalSize = largeSize;
  historyEntry.files = {{1, QStringLiteral("video.mkv"), largeSize}};
  const QJsonObject status = streamdialog_detail::statusFromHistoryEntry(historyEntry);
  QCOMPARE(status.value(QStringLiteral("torrent_size")).toInteger(), largeSize);
  QCOMPARE(status.value(QStringLiteral("file_stats")).toArray().first().toObject()
               .value(QStringLiteral("length")).toInteger(),
           largeSize);
  TorrentHistory history(historyPath);
  history.remember(historyEntry);
  TorrentHistory reloadedHistory(historyPath);
  QCOMPARE(reloadedHistory.entries().first().totalSize, largeSize);
  QCOMPARE(reloadedHistory.entries().first().files.first().length, largeSize);

  const QString assignmentPath = dir.filePath(QStringLiteral("assignments.json"));
  StreamAssignment assignment;
  assignment.itemID = QStringLiteral("tt1");
  assignment.targetKey = QStringLiteral("season:1");
  assignment.source = QStringLiteral("magnet:abc");
  assignment.hash = QStringLiteral("abc");
  assignment.totalSize = largeSize;
  StreamAssignmentStore(assignmentPath).save(assignment);
  StreamAssignmentStore reloadedAssignments(assignmentPath);
  QCOMPARE(reloadedAssignments.entries().first().totalSize, largeSize);
}

void TorrentStreamTest::historyEntryPlayability() {
  TorrentHistoryEntry magnet;
  magnet.hash = QStringLiteral("abc");
  magnet.source = QStringLiteral("magnet:?xt=urn:btih:abc");
  QVERIFY(magnet.isPlayable());

  magnet.source = QStringLiteral("/nonexistent/release.torrent");
  QVERIFY(!magnet.isPlayable());

  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString torrentPath = dir.path() + QStringLiteral("/release.torrent");
  QFile file(torrentPath);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write("d4:infod4:name4:testee");
  file.close();
  magnet.source = torrentPath;
  QVERIFY(magnet.isPlayable());
}

void TorrentStreamTest::streamDialogStaysCompactWithoutFiles() {
  TorrentStreamManager manager;
  StreamController streamController(&manager);
  StreamDialog dialog(&streamController);
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  // Single-window layout sized for the two-pane tree and controls.
  QVERIFY2(!dialog.findChild<QTabWidget *>(), "the tabbed layout was replaced by one window");
  QTRY_VERIFY_WITH_TIMEOUT(dialog.width() >= 1000, 2000);

  auto *link = dialog.findChild<QLineEdit *>(QStringLiteral("torrentStreamLink"));
  auto *status = dialog.findChild<QLabel *>(QStringLiteral("torrentStreamStatus"));
  auto *play = dialog.findChild<QPushButton *>(QStringLiteral("torrentStreamPlay"));
  auto *recent = dialog.findChild<QComboBox *>(QStringLiteral("torrentStreamRecent"));
  auto *tree = dialog.findChild<QTreeWidget *>(QStringLiteral("torrentAssignmentTree"));
  QVERIFY(link);
  QVERIFY(status);
  QVERIFY(play);
  QVERIFY(recent);
  QVERIFY(tree);
  const int gap = status->mapTo(&dialog, QPoint(0, 0)).y() -
                  (link->mapTo(&dialog, QPoint(0, 0)).y() + link->height());
  QVERIFY2(gap < 48, qPrintable(QStringLiteral("gap between input and status: %1 px").arg(gap)));
  QVERIFY2(dialog.height() >= 600,
           qPrintable(QStringLiteral("dialog height: %1 px").arg(dialog.height())));
}

void TorrentStreamTest::streamDialogUsesEightyFivePercentOfHostHeight() {
  QWidget host;
  host.resize(800, 1000);

  TorrentStreamManager manager;
  StreamController streamController(&manager);
  StreamDialog dialog(&streamController, &host);
  QCOMPARE(dialog.height(), 850);

  const QList<StreamAssignmentTarget> targets = {
      {streamAssignmentSeasonKey(1), QStringLiteral("Season 1"), 1, 0},
  };
  dialog.setAssignmentContext(QStringLiteral("Example Series B"), QStringLiteral("tt1"), targets);
  QCOMPARE(dialog.height(), 850);
}

void TorrentStreamTest::streamDialogShowsTorrentFilesAsTree() {
  TorrentStreamManager manager;
  StreamController streamController(&manager);
  StreamDialog dialog(&streamController);
  const QJsonObject status = QJsonDocument::fromJson(R"({
    "hash": "abc123",
    "title": "Example Series B Complete",
    "file_stats": [
      {"id": 1, "path": "Show/Season 1/E01.mkv", "length": 1000},
      {"id": 2, "path": "Show/Movies/Kizu I.mkv", "length": 2000},
      {"id": 3, "path": "Show/Movies/Kizu II.mkv", "length": 3000}
    ]
  })")
                                   .object();
  dialog.setLoadedTorrent(QStringLiteral("magnet:?xt=urn:btih:abc123"),
                          QStringLiteral("abc123"), QStringLiteral("Example Series B Complete"),
                          status);

  auto *tree = dialog.findChild<QTreeView *>(QStringLiteral("torrentStreamTree"));
  QVERIFY(tree);
  QVERIFY(!tree->isHidden());
  QVERIFY2(!dialog.findChild<QTableWidget *>(QStringLiteral("torrentStreamFiles")),
           "the flat File/Size table was replaced by the media tree");

  QAbstractItemModel *model = tree->model();
  QVERIFY(model);
  QCOMPARE(model->rowCount(), 1);
  const QModelIndex show = model->index(0, 0);
  QCOMPARE(show.data(Qt::DisplayRole).toString(), QStringLiteral("Show"));
  QCOMPARE(model->rowCount(show), 2);

  QStringList folders;
  for (int row = 0; row < model->rowCount(show); ++row) {
    folders << model->index(row, 0, show).data(Qt::DisplayRole).toString();
  }
  QCOMPARE(folders, QStringList({QStringLiteral("Movies"), QStringLiteral("Season 1")}));

  const QModelIndex movies = model->index(0, 0, show);
  QCOMPARE(model->rowCount(movies), 2);
  QCOMPARE(model->index(1, 0, movies).data(Qt::DisplayRole).toString(),
           QStringLiteral("Kizu II.mkv"));
  QCOMPARE(model->index(1, 1, movies).data(Qt::DisplayRole).toString(),
           QStringLiteral("2.9 KB"));

  // The largest video is the opening selection, with its ancestors expanded.
  QCOMPARE(tree->currentIndex().data(Qt::DisplayRole).toString(),
           QStringLiteral("Kizu II.mkv"));
  QVERIFY(tree->isExpanded(show));
  QVERIFY(tree->isExpanded(movies));
}

void TorrentStreamTest::playbackFeedbackShowsTorrentProgressAndPlayerState() {
  streamdialog_detail::PlaybackFeedback waiting;
  waiting.title = QStringLiteral("28 Days Later 2002 2160p");
  waiting.resumeAt = QStringLiteral("12:34");
  QVERIFY(streamdialog_detail::playbackFeedbackText(waiting).contains(
      QStringLiteral("Resuming “28 Days Later 2002 2160p” at 12:34 in mpv")));
  QVERIFY(streamdialog_detail::playbackFeedbackText(waiting).contains(
      QStringLiteral("waiting for torrent status")));

  streamdialog_detail::PlaybackFeedback downloading;
  downloading.title = QStringLiteral("28 Days Later 2002 2160p");
  downloading.statusKnown = true;
  downloading.progressSupported = true;
  downloading.bytesTotal = 20LL * 1024 * 1024 * 1024;
  downloading.bytesCompleted = 2LL * 1024 * 1024 * 1024;
  downloading.activePeers = 3;
  downloading.totalPeers = 9;
  downloading.readers = 1;
  downloading.bytesPerSecond = 5.0 * 1024 * 1024;
  const QString text = streamdialog_detail::playbackFeedbackText(downloading);
  QVERIFY(text.contains(QStringLiteral("10.0%")));
  QVERIFY(text.contains(QStringLiteral("mpv connected to stream")));
  QVERIFY(text.contains(QStringLiteral("3 active peers")));
  QVERIFY(text.contains(QStringLiteral("/s")));

  streamdialog_detail::PlaybackFeedback waitingForPlayer = downloading;
  waitingForPlayer.bytesCompleted = 0;
  waitingForPlayer.readers = 0;
  waitingForPlayer.activePeers = 0;
  waitingForPlayer.totalPeers = 0;
  waitingForPlayer.bytesPerSecond = 0.0;
  const QString waitingText = streamdialog_detail::playbackFeedbackText(waitingForPlayer);
  QVERIFY(waitingText.contains(QStringLiteral("0.0%")));
  QVERIFY(waitingText.contains(QStringLiteral("waiting for mpv")));
  QVERIFY(waitingText.contains(QStringLiteral("no peers yet")));

  streamdialog_detail::PlaybackFeedback legacy;
  legacy.title = QStringLiteral("Old daemon release");
  legacy.statusKnown = true;
  legacy.progressSupported = false;
  QVERIFY(streamdialog_detail::playbackFeedbackText(legacy).contains(
      QStringLiteral("does not report download progress")));

  const QJsonObject status = QJsonDocument::fromJson(
      R"({"bytes_completed": 2147483648, "active_peers": 3, "readers": 1})")
                                 .object();
  QCOMPARE(streamdialog_detail::playbackStatusInt(status, QStringLiteral("bytes_completed")),
           qint64(2147483648LL));
  QCOMPARE(streamdialog_detail::playbackStatusInt(status, QStringLiteral("readers")), qint64(1));
  QCOMPARE(streamdialog_detail::playbackStatusInt(status, QStringLiteral("missing")), qint64(0));
}

void TorrentStreamTest::streamDialogAssignmentPageKeepsRowsCompact() {
  TorrentStreamManager manager;
  StreamController streamController(&manager);
  StreamDialog dialog(&streamController);
  const QList<StreamAssignmentTarget> targets = {
      {streamAssignmentSeasonKey(1), QStringLiteral("Season 1"), 1, 0},
      {streamAssignmentAniListKey(55), QStringLiteral("Movie — Kizu"), 0, 55},
  };
  dialog.setAssignmentContext(QStringLiteral("Example Series B"), QStringLiteral("tt1"), targets);
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  auto *page = dialog.findChild<QWidget *>(QStringLiteral("torrentAssignmentPage"));
  auto *tree = dialog.findChild<QTreeWidget *>(QStringLiteral("torrentAssignmentTree"));
  auto *assign = dialog.findChild<QPushButton *>(QStringLiteral("torrentAssignmentAssign"));
  auto *folder = dialog.findChild<QComboBox *>(QStringLiteral("torrentAssignmentFolder"));
  QVERIFY(page && tree && assign && folder);
  QCOMPARE(tree->topLevelItemCount(), 2);
  QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("Season 1"));
  QCOMPARE(tree->topLevelItem(1)->text(0), QStringLiteral("Movie — Kizu"));
  QVERIFY(page->isVisibleTo(&dialog));
  QVERIFY(tree->height() >= 200);
  QVERIFY(!assign->isEnabled());
  QCOMPARE(folder->count(), 0);
  // The editor keeps its size hint instead of stretching over the empty pane.
  QVERIFY2(page->height() <= page->sizeHint().height() + 8,
           qPrintable(QStringLiteral("editor height %1 vs hint %2")
                          .arg(page->height())
                          .arg(page->sizeHint().height())));
  auto *hint = dialog.findChild<QLabel *>(QStringLiteral("torrentAssignmentHint"));
  QVERIFY(hint);
  const int gap = page->mapTo(&dialog, QPoint(0, 0)).y() -
                  (hint->mapTo(&dialog, QPoint(0, 0)).y() + hint->height());
  QVERIFY2(gap <= 16,
           qPrintable(QStringLiteral("hint/editor gap: %1 px, hint h=%2 y=%3, page h=%4 y=%5")
                          .arg(gap)
                          .arg(hint->height())
                          .arg(hint->mapTo(&dialog, QPoint(0, 0)).y())
                          .arg(page->height())
                          .arg(page->mapTo(&dialog, QPoint(0, 0)).y())));
}

void TorrentStreamTest::streamTargetsCoverSeasonsAndWatchOrderMovies() {
  MediaItem show;
  show.type = QStringLiteral("tv");
  show.title = QStringLiteral("Example Series B");
  show.totalUnits = 2;
  show.progress = 1;

  const auto entry = [](quint64 id, const QString &title, const QString &format) {
    WatchOrderStoredEntry value;
    value.node.id = id;
    value.node.titleEnglish = title;
    value.node.format = format;
    return value;
  };

  WatchOrderRecord record;
  record.entries.append(entry(101, QStringLiteral("Example Series B Movie"),
                              QStringLiteral("MOVIE")));
  // The same AniList entry listed twice must not offer two identical targets.
  record.entries.append(entry(101, QStringLiteral("Example Series B Movie"),
                              QStringLiteral("MOVIE")));
  record.entries.append(entry(102, QStringLiteral("Example Series B Special"),
                              QStringLiteral("SPECIAL")));
  record.entries.append(entry(103, QStringLiteral("Second Season"), QStringLiteral("TV")));
  record.entries.append(entry(105, QStringLiteral("Example Series B Final"),
                              QStringLiteral("OVA")));
  WatchOrderStoredEntry ignored = entry(104, QStringLiteral("Ignored Movie"),
                                        QStringLiteral("MOVIE"));
  ignored.ignored = true;
  record.entries.append(ignored);

  const QList<StreamAssignmentTarget> targets = streamAssignmentTargets(show, record);
  QCOMPARE(targets.size(), 5);
  QCOMPARE(targets.at(0).key, streamAssignmentSeasonKey(1));
  QCOMPARE(targets.at(0).label, QStringLiteral("Season 1"));
  QCOMPARE(targets.at(0).season, 1);
  QVERIFY(!targets.at(0).allowsFileSelection());
  QCOMPARE(targets.at(1).key, streamAssignmentSeasonKey(2));
  QCOMPARE(targets.at(1).label, QStringLiteral("Season 2"));
  QVERIFY(!targets.at(1).allowsFileSelection());
  QCOMPARE(targets.at(2).key, streamAssignmentAniListKey(101));
  QCOMPARE(targets.at(2).label, QStringLiteral("Movie — Example Series B Movie"));
  QCOMPARE(targets.at(2).anilistId, quint64(101));
  QVERIFY(targets.at(2).allowsFileSelection());
  QCOMPARE(targets.at(3).key, streamAssignmentAniListKey(102));
  QCOMPARE(targets.at(3).label, QStringLiteral("Special — Example Series B Special"));
  QVERIFY(targets.at(3).allowsFileSelection());
  QCOMPARE(targets.at(4).key, streamAssignmentAniListKey(105));
  QCOMPARE(targets.at(4).label, QStringLiteral("OVA — Example Series B Final"));
  QVERIFY(targets.at(4).allowsFileSelection());
}

void TorrentStreamTest::streamTargetsForMovieAndNonVideo() {
  MediaItem movie;
  movie.type = QStringLiteral("movie");
  movie.title = QStringLiteral("Example Series B Movie");
  const QList<StreamAssignmentTarget> movieTargets =
      streamAssignmentTargets(movie, WatchOrderRecord());
  QCOMPARE(movieTargets.size(), 1);
  QCOMPARE(movieTargets.first().key, QStringLiteral("movie"));
  QCOMPARE(movieTargets.first().label, QStringLiteral("Movie"));
  QVERIFY(movieTargets.first().allowsFileSelection());

  MediaItem book;
  book.type = QStringLiteral("book");
  book.title = QStringLiteral("Example Novel C");
  QVERIFY(streamAssignmentTargets(book, WatchOrderRecord()).isEmpty());
}

void TorrentStreamTest::streamTargetsFollowProgressAndPremiere() {
  MediaItem show;
  show.type = QStringLiteral("tv");
  show.progress = 2;
  show.nextReleaseUnit = 4;
  show.premiereStartedSeason = 3;
  QList<StreamAssignmentTarget> targets =
      streamAssignmentTargets(show, WatchOrderRecord());
  QCOMPARE(targets.size(), 4);
  QCOMPARE(targets.last().key, streamAssignmentSeasonKey(4));

  show.progress.reset();
  show.nextReleaseUnit.reset();
  show.premiereStartedSeason = 1;
  targets = streamAssignmentTargets(show, WatchOrderRecord());
  QCOMPARE(targets.size(), 1);
  QCOMPARE(targets.first().label, QStringLiteral("Season 1"));
}

void TorrentStreamTest::streamTargetsHonourPinnedSeasonOverrides() {
  MediaItem show;
  show.type = QStringLiteral("tv");
  show.totalUnits = 1;
  WatchOrderRecord record;
  WatchOrderStoredEntry entry;
  entry.node.id = 42;
  entry.node.titleEnglish = QStringLiteral("Example Series B");
  entry.node.format = QStringLiteral("TV");
  // The daemon sends the pinned season already applied.
  entry.season = 4;
  entry.hasSeasonOverride = true;
  record.entries.append(entry);

  const QList<StreamAssignmentTarget> targets = streamAssignmentTargets(show, record);
  QCOMPARE(targets.size(), 4);
  QCOMPARE(targets.last().key, streamAssignmentSeasonKey(4));
  QCOMPARE(targets.last().label, QStringLiteral("Season 4"));
}

void TorrentStreamTest::streamFoldersListVideoParentsRootFirst() {
  const QList<TorrentFileInfo> files = {
      {1, QStringLiteral("Show.mkv"), 100},
      {2, QStringLiteral("Show/Season 1/E01.mkv"), 200},
      {3, QStringLiteral("Show/Season 1/E02.mkv"), 200},
      {4, QStringLiteral("Show/Season 1/E02.srt"), 10},
      {5, QStringLiteral("Show/Season 2/E01.mp4"), 300},
      {6, QStringLiteral("Show/readme.nfo"), 1},
  };
  const QStringList folders = streamAssignmentFolders(files);
  QCOMPARE(folders.size(), 3);
  QCOMPARE(folders.at(0), QString());
  QCOMPARE(folders.at(1), QStringLiteral("Show/Season 1"));
  QCOMPARE(folders.at(2), QStringLiteral("Show/Season 2"));
}

void TorrentStreamTest::streamFolderMatchingHonoursPathBoundary() {
  QVERIFY(streamAssignmentFolderContains(QString(), QStringLiteral("anything.mkv")));
  QVERIFY(streamAssignmentFolderContains(QStringLiteral("Show/Season 1"),
                                         QStringLiteral("Show/Season 1/E01.mkv")));
  QVERIFY(streamAssignmentFolderContains(QStringLiteral("Show/Season 1/"),
                                         QStringLiteral("Show/Season 1/E01.mkv")));
  QVERIFY(!streamAssignmentFolderContains(QStringLiteral("Show/Season 1"),
                                          QStringLiteral("Show/Season 10/E01.mkv")));
  QVERIFY(!streamAssignmentFolderContains(QStringLiteral("Show/Season 1"),
                                          QStringLiteral("Other/Show/Season 1/E01.mkv")));
}

void TorrentStreamTest::streamAssignmentFromFolderSelectsOnlyVideo() {
  const QList<TorrentFileInfo> files = {
      {1, QStringLiteral("Show/Season 2/E01.mkv"), 100},
      {2, QStringLiteral("Show/Season 2/E01.srt"), 5},
      {3, QStringLiteral("Show/Season 1/E01.mkv"), 90},
      {4, QStringLiteral("Show/Season 1/E02.mkv"), 95},
  };
  const StreamAssignmentTarget season2{streamAssignmentSeasonKey(2),
                                       QStringLiteral("Season 2"), 2, 0};
  const StreamAssignment assignment = streamAssignmentFromFolder(
      QStringLiteral("tt1"), season2, QStringLiteral("magnet:?xt=urn:btih:abc"),
      QStringLiteral("abc"), QStringLiteral("Release"), QStringLiteral("Show/Season 2"),
      files);
  QVERIFY(assignment.isValid());
  QCOMPARE(assignment.fileID, 1);
  QCOMPARE(assignment.fileName, QStringLiteral("Show/Season 2/E01.mkv"));
  QCOMPARE(assignment.totalSize, qint64(105));
  QCOMPARE(assignment.label, QStringLiteral("Season 2"));

  const StreamAssignmentTarget missing{streamAssignmentSeasonKey(9),
                                       QStringLiteral("Season 9"), 9, 0};
  QVERIFY(!streamAssignmentFromFolder(QStringLiteral("tt1"), missing, QStringLiteral("abc"),
                                      QStringLiteral("abc"), QStringLiteral("Release"),
                                      QStringLiteral("Show/Season 9"), files)
               .isValid());
}

void TorrentStreamTest::streamAssignmentFromFolderKeepsEpisodesTogether() {
  const QList<TorrentFileInfo> files = {
      {1, QStringLiteral("Show/Season 1/E01.mkv"), 100},
      {2, QStringLiteral("Show/Season 1/E02.mkv"), 110},
      {3, QStringLiteral("Show/Season 1/E02.srt"), 5},
      {4, QStringLiteral("Show/Season 2/E01.mkv"), 90},
  };
  const StreamAssignmentTarget season1{streamAssignmentSeasonKey(1),
                                       QStringLiteral("Season 1"), 1, 0};
  const StreamAssignment assignment = streamAssignmentFromFolder(
      QStringLiteral("tt1"), season1, QStringLiteral("abc"), QStringLiteral("abc"),
      QStringLiteral("Release"), QStringLiteral("Show/Season 1"), files);
  QVERIFY(assignment.isValid());
  QCOMPARE(assignment.fileID, 0);
  QVERIFY(assignment.isFolderAssignment());
  QCOMPARE(assignment.totalSize, qint64(215));

  const StreamAssignment root = streamAssignmentFromFolder(
      QStringLiteral("tt1"), season1, QStringLiteral("abc"), QStringLiteral("abc"),
      QStringLiteral("Release"), QString(), files);
  QCOMPARE(root.fileID, 0);
  QCOMPARE(root.totalSize, qint64(305));
}

void TorrentStreamTest::streamAssignmentFromFileSelectsSpecificVideo() {
  const QList<TorrentFileInfo> files = {
      {1, QStringLiteral("Show/Movies/Kizu I.mkv"), 1000},
      {2, QStringLiteral("Show/Movies/Kizu II.mkv"), 2000},
      {3, QStringLiteral("Show/Movies/Kizu I.srt"), 10},
      {4, QStringLiteral("Show/Season 1/E01.mkv"), 500},
  };
  const QList<TorrentFileInfo> movieFiles =
      streamAssignmentFiles(QStringLiteral("Show/Movies"), files);
  QCOMPARE(movieFiles.size(), 2);
  QCOMPARE(movieFiles.at(0).id, 1);
  QCOMPARE(movieFiles.at(1).id, 2);

  const StreamAssignmentTarget assignment2{streamAssignmentAniListKey(55),
                                     QStringLiteral("Movie — Kizu II"), 0, 55, true};
  const StreamAssignment assignment = streamAssignmentFromFile(
      QStringLiteral("tt1"), assignment2, QStringLiteral("magnet:?xt=urn:btih:abc"),
      QStringLiteral("abc"), QStringLiteral("Release"), QStringLiteral("Show/Movies"), 2,
      files);
  QVERIFY(assignment.isValid());
  QVERIFY(!assignment.isFolderAssignment());
  QCOMPARE(assignment.fileID, 2);
  QCOMPARE(assignment.fileName, QStringLiteral("Show/Movies/Kizu II.mkv"));
  QCOMPARE(assignment.totalSize, qint64(2000));
  QCOMPARE(assignment.folder, QStringLiteral("Show/Movies"));

  // A subtitle file, missing id, or file outside the selected folder is refused.
  QVERIFY(!streamAssignmentFromFile(QStringLiteral("tt1"), assignment2, QStringLiteral("abc"),
                                    QStringLiteral("abc"), QStringLiteral("Release"),
                                    QStringLiteral("Show/Movies"), 3, files)
               .isValid());
  QVERIFY(!streamAssignmentFromFile(QStringLiteral("tt1"), assignment2, QStringLiteral("abc"),
                                    QStringLiteral("abc"), QStringLiteral("Release"),
                                    QStringLiteral("Show/Movies"), 4, files)
               .isValid());
  QVERIFY(!streamAssignmentFromFile(QStringLiteral("tt1"), assignment2, QStringLiteral("abc"),
                                    QStringLiteral("abc"), QStringLiteral("Release"),
                                    QStringLiteral("Show/Movies"), 99, files)
               .isValid());
}

void TorrentStreamTest::streamAssignmentStoreRoundTripsAndUpserts() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/stream_assignments.json");

  StreamAssignment assignment;
  assignment.itemID = QStringLiteral("tt1");
  assignment.targetKey = streamAssignmentSeasonKey(2);
  assignment.label = QStringLiteral("Season 2");
  assignment.source = QStringLiteral("magnet:?xt=urn:btih:ABC");
  assignment.hash = QStringLiteral("abc");
  assignment.title = QStringLiteral("Example Series B BD");
  assignment.folder = QStringLiteral("Show/Season 2");
  assignment.fileID = 7;
  assignment.fileName = QStringLiteral("Show/Season 2/E01.mkv");
  assignment.totalSize = 1234;
  StreamAssignmentStore(path).save(assignment);

  StreamAssignmentStore reloaded(path);
  QCOMPARE(reloaded.entries().size(), 1);
  const StreamAssignment stored = reloaded.entries().first();
  QCOMPARE(stored.itemID, assignment.itemID);
  QCOMPARE(stored.targetKey, assignment.targetKey);
  QCOMPARE(stored.label, assignment.label);
  QCOMPARE(stored.source, assignment.source);
  QCOMPARE(stored.hash, assignment.hash);
  QCOMPARE(stored.title, assignment.title);
  QCOMPARE(stored.folder, assignment.folder);
  QCOMPARE(stored.fileID, 7);
  QCOMPARE(stored.fileName, assignment.fileName);
  QCOMPARE(stored.totalSize, qint64(1234));
  QVERIFY(stored.updatedAt.isValid());

  StreamAssignment updated = assignment;
  updated.title = QStringLiteral("Remux");
  updated.folder = QStringLiteral("/Show/Season 2/");
  updated.fileID = 0;
  reloaded.save(updated);
  QCOMPARE(reloaded.entries().size(), 1);
  QCOMPARE(reloaded.entries().first().title, QStringLiteral("Remux"));
  QCOMPARE(reloaded.entries().first().folder, QStringLiteral("Show/Season 2"));

  StreamAssignment other = assignment;
  other.itemID = QStringLiteral("tt2");
  reloaded.save(other);
  QCOMPARE(reloaded.entries().size(), 2);
  QCOMPARE(reloaded.forItem(QStringLiteral("tt1")).size(), 1);
  QCOMPARE(reloaded.forItem(QStringLiteral("tt2")).size(), 1);

  reloaded.remove(QStringLiteral("tt1"), streamAssignmentSeasonKey(2));
  QVERIFY(!reloaded.find(QStringLiteral("tt1"), streamAssignmentSeasonKey(2)));
  QCOMPARE(reloaded.entries().size(), 1);
}

void TorrentStreamTest::streamAssignmentServiceSharesSnapshotAndNotifies() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("stream_assignments.json"));

  StreamAssignmentService service(path);
  QSignalSpy changed(&service, &StreamAssignmentService::changed);

  StreamAssignment first;
  first.itemID = QStringLiteral("tt_service");
  first.targetKey = streamAssignmentSeasonKey(1);
  first.label = QStringLiteral("Season 1");
  first.source = QStringLiteral("magnet:?xt=urn:btih:service1");
  first.hash = QStringLiteral("service1");
  first.title = QStringLiteral("Service Release");
  first.folder = QStringLiteral("Show/Season 1");
  QVERIFY(service.save(first));
  QCOMPARE(changed.count(), 1);
  QCOMPARE(service.forItem(QStringLiteral("tt_service")).size(), 1);
  const StreamAssignment *found =
      service.find(QStringLiteral("tt_service"), streamAssignmentSeasonKey(1));
  QVERIFY(found);
  QCOMPARE(found->title, QStringLiteral("Service Release"));

  // Another writer adds a season: the service notices the file stamp change
  // and exposes the new snapshot and revision without reconstructing the view.
  StreamAssignment second = first;
  second.targetKey = streamAssignmentSeasonKey(2);
  second.label = QStringLiteral("Season 2");
  second.folder = QStringLiteral("Show/Season 2");
  const quint64 beforeReload = service.revision();
  QVERIFY(StreamAssignmentStore(path).save(second));
  QCOMPARE(service.forItem(QStringLiteral("tt_service")).size(), 2);
  QVERIFY(service.revision() != beforeReload);

  // A controller constructed with the shared service observes and writes the
  // same data, and writes notify every attached view through the service.
  StreamController controller(nullptr, nullptr, &service);
  QCOMPARE(controller.assignmentsForItem(QStringLiteral("tt_service")).size(), 2);
  QVERIFY(controller.removeAssignment(QStringLiteral("tt_service"),
                                      streamAssignmentSeasonKey(1)));
  QCOMPARE(changed.count(), 2);
  QVERIFY(!StreamAssignmentStore(path).find(QStringLiteral("tt_service"),
                                            streamAssignmentSeasonKey(1)));
  QCOMPARE(controller.assignmentsForItem(QStringLiteral("tt_service")).size(), 1);
}

void TorrentStreamTest::streamAssignmentStoreKeepsMoreThanFiveHundredEntries() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("stream_assignments.json"));

  QJsonArray entries;
  for (int index = 0; index < 500; ++index) {
    const QString itemID = QStringLiteral("tt%1").arg(index);
    entries.append(QJsonObject{{QStringLiteral("item_id"), itemID},
                               {QStringLiteral("target"), QStringLiteral("season:1")},
                               {QStringLiteral("source"), QStringLiteral("magnet:%1").arg(itemID)},
                               {QStringLiteral("hash"), itemID}});
  }
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  const QByteArray payload =
      QJsonDocument(QJsonObject{{QStringLiteral("version"), 1},
                                {QStringLiteral("entries"), entries}})
          .toJson();
  QCOMPARE(file.write(payload), qint64(payload.size()));
  file.close();

  StreamAssignmentStore store(path);
  QCOMPARE(store.entries().size(), 500);

  StreamAssignment newest;
  newest.itemID = QStringLiteral("tt500");
  newest.targetKey = QStringLiteral("season:1");
  newest.source = QStringLiteral("magnet:tt500");
  newest.hash = QStringLiteral("tt500");
  store.save(newest);

  QCOMPARE(store.entries().size(), 501);
  QVERIFY(store.find(QStringLiteral("tt0"), QStringLiteral("season:1")));
  StreamAssignmentStore reloaded(path);
  QCOMPARE(reloaded.entries().size(), 501);
  QVERIFY(reloaded.find(QStringLiteral("tt0"), QStringLiteral("season:1")));
}

void TorrentStreamTest::streamAssignmentStoreMergesLatestAndOpaqueRows() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("stream_assignments.json"));
  QJsonObject existing{{QStringLiteral("item_id"), QStringLiteral("tt1")},
                       {QStringLiteral("target"), QStringLiteral("season:1")},
                       {QStringLiteral("source"), QStringLiteral("magnet:old")},
                       {QStringLiteral("hash"), QStringLiteral("old")},
                       {QStringLiteral("future_field"), QJsonObject{{QStringLiteral("keep"), true}}}};
  QJsonArray entries{existing,
                     QJsonObject{{QStringLiteral("provider_record"), QStringLiteral("keep")}},
                     17};
  QJsonObject initialRoot{{QStringLiteral("version"), 1},
                          {QStringLiteral("plugin_data"), QJsonObject{{QStringLiteral("keep"), 1}}},
                          {QStringLiteral("entries"), entries}};
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  const QByteArray initialBytes = QJsonDocument(initialRoot).toJson();
  QCOMPARE(file.write(initialBytes), qint64(initialBytes.size()));
  file.close();

  StreamAssignmentStore first(path);
  StreamAssignmentStore stale(path);
  StreamAssignment updated;
  updated.itemID = QStringLiteral("tt1");
  updated.targetKey = QStringLiteral("season:1");
  updated.source = QStringLiteral("magnet:new");
  updated.hash = QStringLiteral("new");
  updated.title = QStringLiteral("Updated release");
  QVERIFY(first.save(updated));

  StreamAssignment second;
  second.itemID = QStringLiteral("tt2");
  second.targetKey = QStringLiteral("season:2");
  second.source = QStringLiteral("magnet:second");
  second.hash = QStringLiteral("second");
  QVERIFY(stale.save(second));

  const QJsonObject savedRoot = CommonUi::JsonStore::read(path);
  QCOMPARE(savedRoot.value(QStringLiteral("plugin_data")).toObject()
               .value(QStringLiteral("keep")).toInt(),
           1);
  const QJsonArray savedEntries = savedRoot.value(QStringLiteral("entries")).toArray();
  QCOMPARE(savedEntries.size(), 4);
  bool keptFutureField = false;
  bool keptOpaqueRecord = false;
  bool keptNonObjectRow = false;
  bool keptFirstAssignment = false;
  bool keptSecondAssignment = false;
  for (const QJsonValue &value : savedEntries) {
    if (!value.isObject()) {
      keptNonObjectRow = value.toInt() == 17;
      continue;
    }
    const QJsonObject object = value.toObject();
    if (object.value(QStringLiteral("provider_record")).toString() == QStringLiteral("keep")) {
      keptOpaqueRecord = true;
    }
    if (object.value(QStringLiteral("item_id")).toString() == QStringLiteral("tt1")) {
      keptFirstAssignment = object.value(QStringLiteral("title")).toString() ==
                            QStringLiteral("Updated release");
      keptFutureField = object.value(QStringLiteral("future_field")).toObject()
                            .value(QStringLiteral("keep")).toBool();
    }
    if (object.value(QStringLiteral("item_id")).toString() == QStringLiteral("tt2")) {
      keptSecondAssignment = true;
    }
  }
  QVERIFY(keptFutureField);
  QVERIFY(keptOpaqueRecord);
  QVERIFY(keptNonObjectRow);
  QVERIFY(keptFirstAssignment);
  QVERIFY(keptSecondAssignment);

  QVERIFY(first.remove(QStringLiteral("tt2"), QStringLiteral("season:2")));
  StreamAssignmentStore reloaded(path);
  QVERIFY(reloaded.find(QStringLiteral("tt1"), QStringLiteral("season:1")));
  QVERIFY(!reloaded.find(QStringLiteral("tt2"), QStringLiteral("season:2")));
  QCOMPARE(CommonUi::JsonStore::read(path).value(QStringLiteral("entries")).toArray().size(), 3);
}

void TorrentStreamTest::streamAssignmentStoreRefusesUnsupportedDocumentsAndCanRetry() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath(QStringLiteral("stream_assignments.json"));
  const QByteArray unsupported =
      "{\"version\":2,\"entries\":[],\"future\":9007199254740993}";
  QFile file(path);
  QVERIFY(file.open(QIODevice::WriteOnly));
  QCOMPARE(file.write(unsupported), qint64(unsupported.size()));
  file.close();

  StreamAssignmentStore store(path);
  StreamAssignment assignment;
  assignment.itemID = QStringLiteral("tt1");
  assignment.targetKey = QStringLiteral("season:1");
  assignment.source = QStringLiteral("magnet:abc");
  assignment.hash = QStringLiteral("abc");
  QVERIFY(!store.save(assignment));
  QVERIFY(store.entries().isEmpty());
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), unsupported);
  file.close();

  const QByteArray malformed =
      "{\"version\":1,\"entries\":{\"not\":\"an array\"}}";
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QCOMPARE(file.write(malformed), qint64(malformed.size()));
  file.close();
  QVERIFY(!store.save(assignment));
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), malformed);
  file.close();

  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  const QByteArray repaired = "{\"version\":1,\"entries\":[]}";
  QCOMPARE(file.write(repaired), qint64(repaired.size()));
  file.close();
  QVERIFY(store.save(assignment));
  QCOMPARE(StreamAssignmentStore(path).entries().size(), 1);
}

void TorrentStreamTest::streamDialogListsEveryAssignmentWithoutLoading() {
  TorrentStreamManager manager;
  StreamController streamController(&manager);
  StreamDialog dialog(&streamController);
  QVERIFY2(!dialog.findChild<QTabWidget *>(), "assignments share the single window");

  const QList<StreamAssignmentTarget> targets = {
      {streamAssignmentSeasonKey(1), QStringLiteral("Season 1"), 1, 0},
      {streamAssignmentAniListKey(55), QStringLiteral("Movie — Kizu"), 0, 55},
  };
  dialog.setAssignmentContext(QStringLiteral("Example Series B"), QStringLiteral("tt1"), targets);

  auto *tree = dialog.findChild<QTreeWidget *>(QStringLiteral("torrentAssignmentTree"));
  auto *folderCombo =
      dialog.findChild<QComboBox *>(QStringLiteral("torrentAssignmentFolder"));
  auto *assign = dialog.findChild<QPushButton *>(QStringLiteral("torrentAssignmentAssign"));
  auto *play = dialog.findChild<QPushButton *>(QStringLiteral("torrentAssignmentPlay"));
  QVERIFY(tree);
  QVERIFY(folderCombo);
  QVERIFY(assign);
  QVERIFY(play);
  QCOMPARE(tree->topLevelItemCount(), 2);
  QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("Season 1"));
  QCOMPARE(tree->topLevelItem(1)->text(0), QStringLiteral("Movie — Kizu"));
  QCOMPARE(tree->currentItem(), tree->topLevelItem(0));
  QVERIFY(!assign->isEnabled());
  QVERIFY(!play->isEnabled());
  QCOMPARE(folderCombo->count(), 0);

  auto *hint = dialog.findChild<QLabel *>(QStringLiteral("torrentAssignmentHint"));
  QVERIFY(hint);
  QVERIFY2(hint->text().contains(QStringLiteral("Season 1")), qPrintable(hint->text()));
}

void TorrentStreamTest::streamDialogRememberedFollowsAssignedShow() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/stream_assignments.json");
  StreamAssignment saved;
  saved.itemID = QStringLiteral("tt1");
  saved.targetKey = streamAssignmentSeasonKey(1);
  saved.label = QStringLiteral("Season 1");
  saved.source = QStringLiteral("magnet:?xt=urn:btih:abc");
  saved.hash = QStringLiteral("abc");
  saved.title = QStringLiteral("Example Series B BD");
  StreamAssignmentStore(path).save(saved);

  // A newer history row from another show is what the dialog sees before it
  // knows which item it belongs to; the assignment must still win.
  TorrentHistory history;
  TorrentHistoryEntry other;
  other.hash = QStringLiteral("ffff");
  other.title = QStringLiteral("Other Show");
  other.source = QStringLiteral("magnet:?xt=urn:btih:ffff");
  other.lastUsed = QDateTime::currentDateTimeUtc().addSecs(60);
  history.remember(other);

  TorrentStreamManager manager;
  StreamController streamController(&manager);
  StreamDialog dialog(&streamController);
  dialog.setAssignmentStorePath(path);
  const QList<StreamAssignmentTarget> targets = {
      {streamAssignmentSeasonKey(1), QStringLiteral("Season 1"), 1, 0},
      {streamAssignmentAniListKey(55), QStringLiteral("Movie — Kizu"), 0, 55},
  };
  dialog.setAssignmentContext(QStringLiteral("Example Series B"), QStringLiteral("tt1"), targets);

  auto *recent = dialog.findChild<QComboBox *>(QStringLiteral("torrentStreamRecent"));
  QVERIFY(recent);
  QCOMPARE(recent->currentData().toString(), QStringLiteral("magnet:?xt=urn:btih:abc"));
  QVERIFY2(recent->currentText().contains(QStringLiteral("Example Series B BD")),
           qPrintable(recent->currentText()));
}

void TorrentStreamTest::streamDialogPreloadsShowAndLastRemembered() {
  const QString showHash = QStringLiteral("1111111111111111111111111111111111111111");
  const QString lastHash = QStringLiteral("2222222222222222222222222222222222222222");
  const QString showHistoryHash = QStringLiteral("3333333333333333333333333333333333333333");

  StreamAssignment show;
  show.itemID = QStringLiteral("tt1");
  show.targetKey = streamAssignmentSeasonKey(1);
  show.label = QStringLiteral("Season 1");
  show.source = QStringLiteral("magnet:?xt=urn:btih:%1").arg(showHash);
  show.hash = showHash;
  show.title = QStringLiteral("Show BD");
  show.updatedAt = QDateTime::currentDateTimeUtc();

  TorrentHistoryEntry last;
  last.hash = lastHash;
  last.source = QStringLiteral("magnet:?xt=urn:btih:%1").arg(lastHash);
  last.title = QStringLiteral("Other Show");

  const QList<StreamDialog::PreloadSource> both = StreamDialog::rememberedPreloadSources(
      QStringLiteral("tt1"), {show}, {last}, QString(), QString(), QStringLiteral("Show"));
  QCOMPARE(both.size(), 2);
  QCOMPARE(both.at(0).source, show.source);
  QCOMPARE(both.at(0).hash, showHash);
  QCOMPARE(both.at(0).title, QStringLiteral("Show BD"));
  QCOMPARE(both.at(1).hash, lastHash);
  QCOMPARE(both.at(1).title, QStringLiteral("Other Show"));

  TorrentHistoryEntry sameAsShow = last;
  sameAsShow.hash = showHash;
  sameAsShow.source = show.source;
  const QList<StreamDialog::PreloadSource> alreadyLatest =
      StreamDialog::rememberedPreloadSources(QStringLiteral("tt1"), {show},
                                             {sameAsShow, last}, QString(), QString(),
                                             QStringLiteral("Show"));
  QCOMPARE(alreadyLatest.size(), 1);
  QCOMPARE(alreadyLatest.first().hash, showHash);

  StreamAssignment laterSeason = show;
  laterSeason.targetKey = streamAssignmentSeasonKey(2);
  laterSeason.hash = QStringLiteral("5555555555555555555555555555555555555555");
  laterSeason.source = QStringLiteral("magnet:?xt=urn:btih:%1").arg(laterSeason.hash);
  laterSeason.title = QStringLiteral("Show Season 2");
  // A direct Stream button for Season 2 loads that assignment for playback;
  // preloadRemembered() queues only the distinct global recent release.
  const QList<StreamDialog::PreloadSource> selectedTarget =
      StreamDialog::rememberedPreloadSources(
          QStringLiteral("tt1"), {show, laterSeason}, {last}, QString(), QString(),
          QStringLiteral("Show"), laterSeason.targetKey);
  QCOMPARE(selectedTarget.size(), 1);
  QCOMPARE(selectedTarget.first().hash, lastHash);
  const QList<StreamDialog::PreloadSource> targetOnly =
      StreamDialog::rememberedPreloadSources(QStringLiteral("tt1"), {show, laterSeason}, {},
                                             QString(), QString(), QStringLiteral("Show"),
                                             laterSeason.targetKey);
  QVERIFY(targetOnly.isEmpty());

  // A moved .torrent file falls back to the saved infohash rather than
  // sending the stale path to watchlistd.
  StreamAssignment movedTorrent = show;
  movedTorrent.source = QStringLiteral("/missing/releases/show.torrent");
  const QList<StreamDialog::PreloadSource> movedSource =
      StreamDialog::rememberedPreloadSources(QStringLiteral("tt1"), {movedTorrent}, {},
                                             QString(), QString(), QStringLiteral("Show"));
  QCOMPARE(movedSource.size(), 1);
  QCOMPARE(movedSource.first().source, showHash);
  QCOMPARE(movedSource.first().hash, showHash);

  // A resume context for the same release must not add a third torrent.
  const QList<StreamDialog::PreloadSource> resumed = StreamDialog::rememberedPreloadSources(
      QStringLiteral("tt1"), {show}, {last}, show.source, showHash, QStringLiteral("Show"));
  QCOMPARE(resumed.size(), 2);
  QCOMPARE(resumed.at(0).hash, showHash);
  QCOMPARE(resumed.at(1).hash, lastHash);

  // A different resumed release still fills the show slot, so at most two
  // torrents are warmed (the resumed release and the last one).
  const QString resumeHash = QStringLiteral("4444444444444444444444444444444444444444");
  const QList<StreamDialog::PreloadSource> otherResume =
      StreamDialog::rememberedPreloadSources(
          QStringLiteral("tt1"), {show}, {last},
          QStringLiteral("magnet:?xt=urn:btih:%1").arg(resumeHash), resumeHash,
          QStringLiteral("Show"));
  QCOMPARE(otherResume.size(), 2);
  QCOMPARE(otherResume.at(0).hash, resumeHash);
  QCOMPARE(otherResume.at(1).hash, lastHash);

  // The plain Stream window has no show, so only the last release is warmed.
  const QList<StreamDialog::PreloadSource> generic = StreamDialog::rememberedPreloadSources(
      QString(), {}, {last}, QString(), QString(), QString());
  QCOMPARE(generic.size(), 1);
  QCOMPARE(generic.first().hash, lastHash);

  TorrentHistoryEntry missingFile = last;
  missingFile.hash = QStringLiteral("6666666666666666666666666666666666666666");
  missingFile.source = QStringLiteral("/missing/releases/removed.torrent");
  const QList<StreamDialog::PreloadSource> skipsMissingLast =
      StreamDialog::rememberedPreloadSources(QString(), {}, {missingFile, last}, QString(),
                                             QString(), QString());
  QCOMPARE(skipsMissingLast.size(), 1);
  QCOMPARE(skipsMissingLast.first().hash, lastHash);

  // Without an assignment, the newest history row belonging to the show wins.
  TorrentHistoryEntry showHistory = last;
  showHistory.hash = showHistoryHash;
  showHistory.source = QStringLiteral("magnet:?xt=urn:btih:%1").arg(showHistoryHash);
  showHistory.itemID = QStringLiteral("tt1");
  showHistory.title = QStringLiteral("Show release");
  const QList<StreamDialog::PreloadSource> historyOnly =
      StreamDialog::rememberedPreloadSources(QStringLiteral("tt1"), {},
                                             {last, showHistory}, QString(), QString(),
                                             QStringLiteral("Show"));
  QCOMPARE(historyOnly.size(), 2);
  QCOMPARE(historyOnly.at(0).hash, showHistoryHash);
  QCOMPARE(historyOnly.at(1).hash, lastHash);

  // A magnet and its bare infohash are the same torrent.
  TorrentHistoryEntry bareHash = last;
  bareHash.source = lastHash;
  const QList<StreamDialog::PreloadSource> deduped = StreamDialog::rememberedPreloadSources(
      QString(), {}, {last, bareHash}, QString(), QString(), QString());
  QCOMPARE(deduped.size(), 1);
  QCOMPARE(deduped.first().hash, lastHash);
}

void TorrentStreamTest::streamDialogShowsAndRemovesSavedAssignment() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/stream_assignments.json");
  StreamAssignment saved;
  saved.itemID = QStringLiteral("tt1");
  saved.targetKey = streamAssignmentSeasonKey(1);
  saved.label = QStringLiteral("Season 1");
  saved.source = QStringLiteral("magnet:?xt=urn:btih:abc");
  saved.hash = QStringLiteral("abc");
  saved.title = QStringLiteral("Example Series B BD");
  saved.folder = QStringLiteral("Show/Season 1");
  StreamAssignmentStore(path).save(saved);

  TorrentStreamManager manager;
  StreamController streamController(&manager);
  StreamDialog dialog(&streamController);
  dialog.setAssignmentStorePath(path);
  const QList<StreamAssignmentTarget> targets = {
      {streamAssignmentSeasonKey(1), QStringLiteral("Season 1"), 1, 0},
      {streamAssignmentAniListKey(55), QStringLiteral("Movie — Kizu"), 0, 55},
  };
  dialog.setAssignmentContext(QStringLiteral("Example Series B"), QStringLiteral("tt1"), targets);

  auto *tree = dialog.findChild<QTreeWidget *>(QStringLiteral("torrentAssignmentTree"));
  auto *linkEdit = dialog.findChild<QLineEdit *>(QStringLiteral("torrentStreamLink"));
  auto *status = dialog.findChild<QLabel *>(QStringLiteral("torrentAssignmentStatus"));
  auto *play = dialog.findChild<QPushButton *>(QStringLiteral("torrentAssignmentPlay"));
  auto *assign = dialog.findChild<QPushButton *>(QStringLiteral("torrentAssignmentAssign"));
  QVERIFY(tree);
  QVERIFY(linkEdit);
  QVERIFY(status);
  QVERIFY(play);
  QVERIFY(assign);
  QCOMPARE(tree->currentItem(), tree->topLevelItem(0));
  QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("✓ Season 1"));
  QCOMPARE(linkEdit->text(), QStringLiteral("magnet:?xt=urn:btih:abc"));
  QVERIFY2(status->text().contains(QStringLiteral("Example Series B BD")), qPrintable(status->text()));
  QVERIFY2(status->text().contains(QStringLiteral("Show/Season 1")), qPrintable(status->text()));
  QVERIFY(play->isEnabled());
  QCOMPARE(assign->text(), QStringLiteral("Unassign"));
  QVERIFY(CommonUi::styleVariant(assign) == CommonUi::StyleVariant::Danger);
  QVERIFY(assign->isEnabled());

  tree->setCurrentItem(tree->topLevelItem(1));
  QVERIFY2(status->text().contains(QStringLiteral("Not assigned")), qPrintable(status->text()));
  QVERIFY(!play->isEnabled());
  QCOMPARE(assign->text(), QStringLiteral("Assign"));
  QVERIFY(CommonUi::styleVariant(assign) == CommonUi::StyleVariant::Accent);

  tree->setCurrentItem(tree->topLevelItem(0));
  QCOMPARE(assign->text(), QStringLiteral("Unassign"));
  assign->click();
  QVERIFY(!StreamAssignmentStore(path).find(QStringLiteral("tt1"),
                                             streamAssignmentSeasonKey(1)));
  QVERIFY2(status->text().contains(QStringLiteral("Removed")), qPrintable(status->text()));
  QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("Season 1"));
}

void TorrentStreamTest::streamDialogAllowsFileOrFolderSelectionForSingleReleases() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/stream_assignments.json");

  TorrentStreamManager manager;
  StreamController streamController(&manager);
  StreamDialog dialog(&streamController);
  dialog.setAssignmentStorePath(path);
  const QList<StreamAssignmentTarget> targets = {
      {streamAssignmentSeasonKey(1), QStringLiteral("Season 1"), 1, 0, false},
      {streamAssignmentAniListKey(55), QStringLiteral("Movie — Kizu II"), 0, 55, true},
      {streamAssignmentAniListKey(56), QStringLiteral("OVA — Example Series B Special"), 0, 56, true},
      {streamAssignmentAniListKey(57), QStringLiteral("Special — Example Series B Extra"), 0, 57, true},
  };
  dialog.setAssignmentContext(QStringLiteral("Example Series B"), QStringLiteral("tt1"), targets);
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  auto *tree = dialog.findChild<QTreeWidget *>(QStringLiteral("torrentAssignmentTree"));
  auto *linkEdit = dialog.findChild<QLineEdit *>(QStringLiteral("torrentStreamLink"));
  auto *folderCombo =
      dialog.findChild<QComboBox *>(QStringLiteral("torrentAssignmentFolder"));
  auto *fileRow = dialog.findChild<QWidget *>(QStringLiteral("torrentAssignmentFileRow"));
  auto *fileCombo = dialog.findChild<QComboBox *>(QStringLiteral("torrentAssignmentFile"));
  auto *assign = dialog.findChild<QPushButton *>(QStringLiteral("torrentAssignmentAssign"));
  auto *status = dialog.findChild<QLabel *>(QStringLiteral("torrentAssignmentStatus"));
  QVERIFY(tree && folderCombo && fileRow && fileCombo && assign && status);
  const auto selectTarget = [tree](int index) {
    tree->setCurrentItem(tree->topLevelItem(index));
  };

  // Season targets only allow folder selection.
  QCOMPARE(tree->currentItem(), tree->topLevelItem(0));
  QVERIFY(!fileRow->isVisibleTo(&dialog));

  // Movie, OVA and Special targets expose the file selector.
  for (int index : {1, 2, 3}) {
    selectTarget(index);
    QVERIFY(fileRow->isVisibleTo(&dialog));
    QVERIFY(!fileCombo->isEnabled());
  }

  const QJsonObject loadedStatus = QJsonDocument::fromJson(R"({
    "hash": "abc123",
    "title": "Example Series B Complete",
    "file_stats": [
      {"id": 1, "path": "Show/Season 1/E01.mkv", "length": 1000},
      {"id": 2, "path": "Show/Movies/Kizu I.mkv", "length": 2000},
      {"id": 3, "path": "Show/Movies/Kizu II.mkv", "length": 3000},
      {"id": 4, "path": "Show/Movies/Kizu II.srt", "length": 50}
    ]
  })")
                                       .object();
  dialog.setLoadedTorrent(QStringLiteral("magnet:?xt=urn:btih:abc123"),
                          QStringLiteral("abc123"), QStringLiteral("Example Series B Complete"),
                          loadedStatus);

  selectTarget(1);
  QVERIFY(fileRow->isVisibleTo(&dialog));
  QVERIFY(fileCombo->isEnabled());
  QVERIFY(assign->isEnabled());

  // Selecting Whole torrent offers every video file across the torrent.
  const int wholeTorrentIndex = folderCombo->findData(QString());
  QVERIFY(wholeTorrentIndex >= 0);
  folderCombo->setCurrentIndex(wholeTorrentIndex);
  QCOMPARE(fileCombo->count(), 4);
  QCOMPARE(fileCombo->itemText(0), QStringLiteral("Whole folder"));
  QCOMPARE(fileCombo->itemData(0).toInt(), 0);

  // Narrowing to Show/Movies lists only the movies inside it (excluding .srt).
  const int moviesIndex = folderCombo->findData(QStringLiteral("Show/Movies"));
  QVERIFY(moviesIndex >= 0);
  folderCombo->setCurrentIndex(moviesIndex);
  QCOMPARE(fileCombo->count(), 3);
  QCOMPARE(fileCombo->itemText(0), QStringLiteral("Whole folder"));
  QCOMPARE(fileCombo->itemText(1), QStringLiteral("Kizu I.mkv"));
  QCOMPARE(fileCombo->itemText(2), QStringLiteral("Kizu II.mkv"));

  // Assigning a specific file persists fileID and fileName.
  const int assignment2Index = fileCombo->findData(3);
  QVERIFY(assignment2Index >= 0);
  fileCombo->setCurrentIndex(assignment2Index);
  assign->click();

  const StreamAssignmentStore store(path);
  const StreamAssignment *saved =
      store.find(QStringLiteral("tt1"), streamAssignmentAniListKey(55));
  QVERIFY(saved);
  QCOMPARE(saved->folder, QStringLiteral("Show/Movies"));
  QCOMPARE(saved->fileID, 3);
  QCOMPARE(saved->fileName, QStringLiteral("Show/Movies/Kizu II.mkv"));
  QVERIFY(!saved->isFolderAssignment());
  QVERIFY2(status->text().contains(QStringLiteral("Show/Movies/Kizu II.mkv")),
           qPrintable(status->text()));

  // A child row keeps its parent's release, whether clicked or double-clicked.
  QTreeWidgetItem *child = tree->topLevelItem(1)->child(0);
  QVERIFY(child);
  tree->setCurrentItem(child);
  QCOMPARE(linkEdit->text(), QStringLiteral("magnet:?xt=urn:btih:abc123"));
  QCOMPARE(folderCombo->currentData().toString(), QStringLiteral("Show/Movies"));
  QCOMPARE(assign->text(), QStringLiteral("Unassign"));
  QTest::mouseDClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier,
                     tree->visualItemRect(child).center());
  QTRY_VERIFY_WITH_TIMEOUT(tree->currentItem() == child ||
                               tree->currentItem() == tree->topLevelItem(1),
                           1000);
  QCOMPARE(linkEdit->text(), QStringLiteral("magnet:?xt=urn:btih:abc123"));
  QVERIFY(child->font(0).bold());

  // Switching to a Season target hides the file row; switching back restores the saved file.
  selectTarget(0);
  QVERIFY(!fileRow->isVisibleTo(&dialog));
  selectTarget(1);
  QVERIFY(fileRow->isVisibleTo(&dialog));
  QCOMPARE(folderCombo->currentData().toString(), QStringLiteral("Show/Movies"));
  QCOMPARE(fileCombo->currentData().toInt(), 3);

  // Reopening the dialog remembers the magnet and hydrates the folder/file from history.
  StreamDialog reopened(&streamController);
  reopened.setAssignmentStorePath(path);
  reopened.setAssignmentContext(QStringLiteral("Example Series B"), QStringLiteral("tt1"), targets);
  auto *reopenedTree =
      reopened.findChild<QTreeWidget *>(QStringLiteral("torrentAssignmentTree"));
  auto *reopenedLink =
      reopened.findChild<QLineEdit *>(QStringLiteral("torrentStreamLink"));
  auto *reopenedFolder =
      reopened.findChild<QComboBox *>(QStringLiteral("torrentAssignmentFolder"));
  auto *reopenedFile =
      reopened.findChild<QComboBox *>(QStringLiteral("torrentAssignmentFile"));
  QVERIFY(reopenedTree && reopenedLink && reopenedFolder && reopenedFile);
  // The saved target is selected on open, so the magnet and folder are ready.
  QCOMPARE(reopenedTree->currentItem(), reopenedTree->topLevelItem(1));
  QCOMPARE(reopenedLink->text(), QStringLiteral("magnet:?xt=urn:btih:abc123"));
  QCOMPARE(reopenedFolder->currentData().toString(), QStringLiteral("Show/Movies"));
  QCOMPARE(reopenedFile->currentData().toInt(), 3);

  QCOMPARE(assign->text(), QStringLiteral("Unassign"));
  assign->click();
  QVERIFY(!StreamAssignmentStore(path).find(QStringLiteral("tt1"),
                                             streamAssignmentAniListKey(55)));
  QCOMPARE(assign->text(), QStringLiteral("Assign"));
  fileCombo->setCurrentIndex(0);
  assign->click();
  const StreamAssignmentStore reloaded(path);
  const StreamAssignment *folderSaved =
      reloaded.find(QStringLiteral("tt1"), streamAssignmentAniListKey(55));
  QVERIFY(folderSaved);
  QCOMPARE(folderSaved->folder, QStringLiteral("Show/Movies"));
  QCOMPARE(folderSaved->fileID, 0);
  QVERIFY(folderSaved->isFolderAssignment());
}

void TorrentStreamTest::streamDialogDoubleClickMovesPlayMarkerToClickedEpisode() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.path() + QStringLiteral("/stream_assignments.json");
  StreamAssignment saved;
  saved.itemID = QStringLiteral("tt1");
  saved.targetKey = streamAssignmentSeasonKey(1);
  saved.label = QStringLiteral("Season 1");
  saved.source = QStringLiteral("magnet:?xt=urn:btih:abc123");
  saved.hash = QStringLiteral("abc123");
  saved.title = QStringLiteral("Example Series B Complete");
  saved.folder = QStringLiteral("Show/Season 1");
  StreamAssignmentStore(path).save(saved);

  TorrentStreamManager manager;
  StreamController streamController(&manager);
  StreamDialog dialog(&streamController);
  dialog.setAssignmentStorePath(path);
  const QList<StreamAssignmentTarget> targets = {
      {streamAssignmentSeasonKey(1), QStringLiteral("Season 1"), 1, 0},
  };
  dialog.setAssignmentContext(QStringLiteral("Example Series B"), QStringLiteral("tt1"), targets);
  const QJsonObject status = QJsonDocument::fromJson(R"({
    "hash": "abc123",
    "title": "Example Series B Complete",
    "file_stats": [
      {"id": 1, "path": "Show/Season 1/Show.S01E01.mkv", "length": 3000},
      {"id": 2, "path": "Show/Season 1/Show.S01E02.mkv", "length": 1000}
    ]
  })")
                                   .object();
  dialog.setLoadedTorrent(QStringLiteral("magnet:?xt=urn:btih:abc123"),
                          QStringLiteral("abc123"), QStringLiteral("Example Series B Complete"),
                          status);
  dialog.show();
  QVERIFY(QTest::qWaitForWindowExposed(&dialog));

  auto *tree = dialog.findChild<QTreeWidget *>(QStringLiteral("torrentAssignmentTree"));
  QVERIFY(tree);
  QVERIFY(tree->topLevelItemCount() == 1);
  QTreeWidgetItem *season = tree->topLevelItem(0);
  QCOMPARE(season->childCount(), 2);

  // The largest file is the initial current episode.
  QVERIFY2(season->child(0)->text(0).startsWith(QStringLiteral("▶ ")),
           qPrintable(season->child(0)->text(0)));
  QVERIFY(season->child(0)->font(0).bold());
  QVERIFY(!season->child(1)->text(0).startsWith(QStringLiteral("▶ ")));
  QVERIFY(!season->child(1)->font(0).bold());

  // A double-click needs a press on the row first: the view only emits
  // itemDoubleClicked when the double-clicked index is the pressed one.
  const QPoint episodePoint = tree->visualItemRect(season->child(1)).center();
  QTest::mousePress(tree->viewport(), Qt::LeftButton, Qt::NoModifier, episodePoint);
  QTest::mouseDClick(tree->viewport(), Qt::LeftButton, Qt::NoModifier, episodePoint);
  QTest::mouseRelease(tree->viewport(), Qt::LeftButton, Qt::NoModifier, episodePoint);
  QTRY_VERIFY_WITH_TIMEOUT(tree->currentItem() != nullptr &&
                               tree->currentItem()->text(0).startsWith(QStringLiteral("▶ ")),
                           1000);

  // The tree is rebuilt, so re-fetch the season row before checking it.
  season = tree->topLevelItem(0);
  QVERIFY(season);
  QCOMPARE(season->childCount(), 2);
  QCOMPARE(tree->currentItem(), season->child(1));
  QVERIFY2(season->child(1)->text(0).startsWith(QStringLiteral("▶ ")),
           qPrintable(season->child(1)->text(0)));
  QVERIFY(season->child(1)->font(0).bold());
  QVERIFY(!season->child(0)->text(0).startsWith(QStringLiteral("▶ ")));
  QVERIFY(!season->child(0)->font(0).bold());
}

QTEST_MAIN(TorrentStreamTest)
#include "torrent_stream_test.moc"
