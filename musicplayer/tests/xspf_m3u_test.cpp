#include "playlist/m3u_sync.h"
#include "playlist/xspf_handler.h"
#include <common-qt/prelude.h>
#include <QtTest>

class XspfM3uTest : public QObject {
  Q_OBJECT

private slots:
  void testXspfRoundtrip();
  void xspfDeclaresTheDataRevisionItWasWrittenWith();
  void xspfWithoutAMarkerReadsAsTheOldestRevision();
  void xspfWithAnUnreadableRevisionIsTreatedAsNewer();
  void relativeXspfLocationsResolveFromPlaylistDirectory();
  void malformedXspfDoesNotReturnPartialTracks();
  void testM3uSanitizePath();
  void testM3uExportAndImport();
  void testM3uRelativePathExport();
  void testM3uMetadataHeaders();
};

void XspfM3uTest::testXspfRoundtrip() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString xspfPath = temp.filePath("test_playlist.xspf");

  QList<TrackItem> original;
  TrackItem t1;
  t1.filePath = "/music/rock/song1.mp3";
  t1.title = "Song One";
  t1.artist = "The Rockers";
  t1.album = "Greatest Hits";
  t1.durationMs = 210000;
  original.append(t1);

  TrackItem t2;
  t2.filePath = "/music/rock/song2.flac";
  t2.title = "Song Two";
  t2.artist = "The Rockers";
  t2.durationMs = 180000;
  original.append(t2);

  QVERIFY(XspfHandler::writePlaylist(xspfPath, "Rock Favorites", original));
  QVERIFY(QFile::exists(xspfPath));

  const auto parsed = XspfHandler::readPlaylist(xspfPath);
  QVERIFY(parsed);
  const auto &loaded = *parsed;
  QCOMPARE(loaded.size(), 2);
  QCOMPARE(loaded[0].filePath, QStringLiteral("/music/rock/song1.mp3"));
  QCOMPARE(loaded[0].title, QStringLiteral("Song One"));
  QCOMPARE(loaded[0].artist, QStringLiteral("The Rockers"));
  QCOMPARE(loaded[0].album, QStringLiteral("Greatest Hits"));
  QCOMPARE(loaded[0].durationMs, 210000);

  QCOMPARE(loaded[1].filePath, QStringLiteral("/music/rock/song2.flac"));
  QCOMPARE(loaded[1].title, QStringLiteral("Song Two"));
  QCOMPARE(loaded[1].durationMs, 180000);
}

void XspfM3uTest::xspfDeclaresTheDataRevisionItWasWrittenWith() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString xspfPath = temp.filePath("revision.xspf");

  TrackItem track;
  track.filePath = "/music/song.mp3";
  track.title = "Song";
  QVERIFY(XspfHandler::writePlaylist(xspfPath, "Revision", {track}));

  const auto document = XspfHandler::readDocument(xspfPath);
  QVERIFY(document);
  QCOMPARE(document->dataRevision, XspfHandler::kDataRevision);
  QCOMPARE(document->tracks.size(), 1);
  QCOMPARE(XspfHandler::declaredDataRevision(xspfPath), XspfHandler::kDataRevision);

  QFile file(xspfPath);
  QVERIFY(file.open(QIODevice::ReadOnly));
  const QString text = QString::fromUtf8(file.readAll());
  QVERIFY2(text.contains(XspfHandler::dataRevisionRel()), qPrintable(text));
}

void XspfM3uTest::xspfWithoutAMarkerReadsAsTheOldestRevision() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString xspfPath = temp.filePath("legacy.xspf");
  QFile file(xspfPath);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write("<playlist version=\"1\" xmlns=\"http://xspf.org/ns/0/\"><title>Legacy</title>"
             "<trackList><track><location>/music/a.mp3</location></track></trackList>"
             "</playlist>");
  file.close();

  const auto document = XspfHandler::readDocument(xspfPath);
  QVERIFY(document);
  QCOMPARE(document->dataRevision, 0);
  QCOMPARE(document->tracks.size(), 1);
}

void XspfM3uTest::xspfWithAnUnreadableRevisionIsTreatedAsNewer() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString xspfPath = temp.filePath("corrupt-revision.xspf");
  QFile file(xspfPath);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write("<playlist version=\"1\" xmlns=\"http://xspf.org/ns/0/\"><title>Odd</title>"
             "<meta rel=\"");
  file.write(XspfHandler::dataRevisionRel().toUtf8());
  file.write("\">soon</meta>"
             "<trackList><track><location>/music/a.mp3</location></track></trackList>"
             "</playlist>");
  file.close();

  // A corrupt marker must not read as "old enough to overwrite".
  QVERIFY(XspfHandler::declaredDataRevision(xspfPath) > XspfHandler::kDataRevision);
}

void XspfM3uTest::relativeXspfLocationsResolveFromPlaylistDirectory() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString playlistDir = temp.filePath("lists");
  QVERIFY(QDir().mkpath(playlistDir));
  const QString playlistPath = QDir(playlistDir).filePath("mix.xspf");
  const QString expected = temp.filePath("music/Live Set/track one.flac");
  QVERIFY(QDir().mkpath(QFileInfo(expected).absolutePath()));

  QFile playlist(playlistPath);
  QVERIFY(playlist.open(QIODevice::WriteOnly));
  playlist.write("<?xml version=\"1.0\"?><playlist xmlns=\"http://xspf.org/ns/0/\"><trackList>"
                 "<track><location/></track><track><location>../music/Live%20Set/track%20one.flac</location>"
                 "</track></trackList></playlist>");
  playlist.close();

  const auto parsed = XspfHandler::readPlaylist(playlistPath);
  QVERIFY(parsed);
  const auto &loaded = *parsed;
  QCOMPARE(loaded.size(), 1);
  QCOMPARE(loaded.first().filePath, expected);
  QCOMPARE(loaded.first().canonicalPath, expected);
}

void XspfM3uTest::malformedXspfDoesNotReturnPartialTracks() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString playlistPath = temp.filePath("truncated.xspf");
  QFile playlist(playlistPath);
  QVERIFY(playlist.open(QIODevice::WriteOnly));
  playlist.write("<playlist><trackList><track><location>first.flac</location></track>"
                 "<track><location>second.flac</location>");
  playlist.close();

  QVERIFY(!XspfHandler::readPlaylist(playlistPath));
}

void XspfM3uTest::testM3uSanitizePath() {
  const struct {
    const char *input;
    const char *expected;
  } cases[] = {{"/storage/emulated/0/Music/track.mp3", "Music/track.mp3"},
               {"primary:Music/track.mp3", "Music/track.mp3"},
               {"/sdcard/Audio/track.mp3", "Audio/track.mp3"},
               {"C:\\Music\\Song.mp3", "C:/Music/Song.mp3"},
               {"file:///home/user/Music/Song.mp3", "/home/user/Music/Song.mp3"}};
  for (const auto &c : cases) {
    QCOMPARE(M3uSync::sanitizePath(QString::fromUtf8(c.input)), QString::fromUtf8(c.expected));
  }
}

void XspfM3uTest::testM3uExportAndImport() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString m3uPath = temp.filePath("playlist.m3u8");

  TrackItem item;
  item.filePath = "/home/user/Music/test.mp3";
  item.title = "Track";
  item.artist = "Artist";
  item.durationMs = 120000;

  QVERIFY(M3uSync::exportM3u8(m3uPath, {item}, QString(), false));
  QVERIFY(QFile::exists(m3uPath));

  const QList<QString> imported = M3uSync::importM3u8(m3uPath);
  QCOMPARE(imported.size(), 1);
  QCOMPARE(imported.first(), QStringLiteral("/home/user/Music/test.mp3"));
}

void XspfM3uTest::testM3uRelativePathExport() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString m3uPath = temp.filePath("playlists/summer.m3u8");
  const QString musicDir = temp.filePath("music");
  const QString trackPath = temp.filePath("music/chill/beat.mp3");

  TrackItem item;
  item.filePath = trackPath;
  item.title = "Beat";

  QVERIFY(M3uSync::exportM3u8(m3uPath, {item}, temp.filePath("playlists"), true));

  QFile file(m3uPath);
  QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
  const QString contents = file.readAll();
  QVERIFY(contents.contains("../music/chill/beat.mp3"));
}

void XspfM3uTest::testM3uMetadataHeaders() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QString m3uPath = temp.filePath("mix.m3u8");

  TrackItem item;
  item.filePath = "/home/user/Music/test.mp3";
  item.title = "Track";
  item.artist = "Artist";
  item.durationMs = 120000;

  const qint64 xspfMtime = 1700000000000LL;
  QVERIFY(M3uSync::exportM3u8(m3uPath, {item}, temp.path(), false, xspfMtime,
                              QStringLiteral("testhost")));

  const M3uSync::Metadata metadata = M3uSync::readMetadata(m3uPath);
  QCOMPARE(metadata.xspfMtimeMs, xspfMtime);
  QCOMPARE(metadata.hostname, QStringLiteral("testhost"));

  QFile file(m3uPath);
  QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
  const QString contents = file.readAll();
  QVERIFY(contents.contains(QStringLiteral("#QL_XSPF_MTIME:")));
  QVERIFY(contents.contains(QStringLiteral("#QL_EXPORT_HOSTNAME: testhost")));
  QCOMPARE(QFileInfo(m3uPath).lastModified().toMSecsSinceEpoch(), xspfMtime);
}

QTEST_GUILESS_MAIN(XspfM3uTest)
#include "xspf_m3u_test.moc"
