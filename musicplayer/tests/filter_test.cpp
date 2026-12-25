#include "models/library_filter_proxy.h"
#include "models/playlist_manager.h"
#include "models/track_model.h"
#include "playlist/xspf_handler.h"
#include <common-qt/file_mtime_guard.h>
#include <common-qt/theme.h>
#include <common-qt/widgets.h>
#include <QTest>
#include "support/playlist_test_support.h"

using namespace musicplayer_test;

/// Model columns, dates, search and hidden-folder visibility.
class TrackFilterTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void testTrackModelColumns();
  void testDateLabels();
  void testDateSortingAndDisplay();
  void testPlayingRowHighlight();
  void testHiddenFoldersFiltering();
  void testHiddenFoldersHighlightInPlaylist();
  void testSearchFilteringAcrossFields();
  void testSearchFieldFiltersNarrowOneColumn();
  void testQuotedAuthorSearchKeepsArtistNamesInTheAuthorField();
  void testAuthorSearchMatchesArtistAliases();

private:
  // The sync state and the backup copies live under the XDG directories, so no
  // test may reach the developer's real ones.
  QTemporaryDir m_xdgRoot;
};

void TrackFilterTest::initTestCase() {
  QVERIFY(m_xdgRoot.isValid());
  qputenv("XDG_CONFIG_HOME", QDir(m_xdgRoot.path()).filePath("config").toUtf8());
  qputenv("XDG_DATA_HOME", QDir(m_xdgRoot.path()).filePath("share").toUtf8());
}

void TrackFilterTest::testTrackModelColumns() {
  TrackModel model;
  TrackItem t;
  t.filePath = "/music/artist/song.mp3";
  t.title = "Test Title";
  t.artist = "Test Artist";
  t.album = "Test Album";
  t.durationMs = 150000;
  t.trackNumber = 2;
  t.year = 2024;
  t.lastModifiedTime = 1710000000000LL;
  t.isInPlaylist = true;

  model.setTracks({t});
  QCOMPARE(model.rowCount(), 1);
  QCOMPARE(model.columnCount(), TrackModel::ColumnCount);

  // Membership is a role here, not a character: the view paints the mark, so the
  // cell has no text for the style to draw.
  QCOMPARE(model.data(model.index(0, TrackModel::ColPlaylistCheck)).toString(), QString());
  QVERIFY(model.data(model.index(0, TrackModel::ColPlaylistCheck), TrackModel::IsInPlaylistRole)
              .toBool());
  QCOMPARE(model.data(model.index(0, TrackModel::ColTitle)).toString(),
           QStringLiteral("Test Title"));
  QCOMPARE(model.data(model.index(0, TrackModel::ColArtist)).toString(),
           QStringLiteral("Test Artist"));
  QCOMPARE(model.data(model.index(0, TrackModel::ColDuration)).toString(), QStringLiteral("2:30"));
  QCOMPARE(model.data(model.index(0, TrackModel::ColTrackNumber)).toString(), QStringLiteral("2"));
  QCOMPARE(model.data(model.index(0, TrackModel::ColYear)).toString(), QStringLiteral("2024"));
  QVERIFY(!model.data(model.index(0, TrackModel::ColDate)).toString().isEmpty());
  QCOMPARE(model.data(model.index(0, TrackModel::ColDate), Qt::ToolTipRole).toString(),
           TrackItem::formatDateTime(t.lastModifiedTime));

  // The names the header shows, and the ones the column toggles in the settings
  // dialog and the header context menu use, are meant to agree.
  QCOMPARE(model.headerData(TrackModel::ColDuration, Qt::Horizontal).toString(),
           QStringLiteral("Length"));
  QCOMPARE(model.headerData(TrackModel::ColDate, Qt::Horizontal).toString(),
           QStringLiteral("Date"));
}

void TrackFilterTest::testDateLabels() {
  const QDateTime now = QDateTime::currentDateTime();
  const QDateTime older(QDate(2020, 1, 2), QTime(12, 0));

  const struct {
    qint64 ms;
    const char *date;
    const char *dateTime;
  } cases[] = {{now.toMSecsSinceEpoch(), "Today", nullptr},
               {now.addDays(-1).toMSecsSinceEpoch(), "Yesterday", nullptr},
               {older.toMSecsSinceEpoch(), "2020-01-02", "2020-01-02 12:00"}};
  for (const auto &c : cases) {
    QCOMPARE(TrackItem::formatDate(c.ms), QString::fromUtf8(c.date));
    if (c.dateTime) {
      QCOMPARE(TrackItem::formatDateTime(c.ms), QString::fromUtf8(c.dateTime));
    }
  }
}

void TrackFilterTest::testDateSortingAndDisplay() {
  TrackModel model;
  TrackItem t1;
  t1.title = "Older";
  t1.lastModifiedTime = 1600000000000LL;
  TrackItem t2;
  t2.title = "Newer";
  t2.lastModifiedTime = 1700000000000LL;

  model.setTracks({t1, t2});

  LibraryFilterProxy proxy;
  proxy.setSourceModel(&model);
  proxy.sort(TrackModel::ColDate, Qt::DescendingOrder);

  QCOMPARE(proxy.data(proxy.index(0, TrackModel::ColTitle)).toString(), QStringLiteral("Newer"));
  QCOMPARE(proxy.data(proxy.index(1, TrackModel::ColTitle)).toString(), QStringLiteral("Older"));
}

void TrackFilterTest::testPlayingRowHighlight() {
  TrackModel model;
  TrackItem t1;
  t1.filePath = "/music/song1.mp3";
  t1.title = "Song 1";
  TrackItem t2;
  t2.filePath = "/music/song2.mp3";
  t2.title = "Song 2";
  model.setTracks({t1, t2});

  model.setPlayingFilePath("/music/song2.mp3");

  const QVariant bg1 = model.data(model.index(0, 0), Qt::BackgroundRole);
  const QVariant bg2 = model.data(model.index(1, 0), Qt::BackgroundRole);

  QVERIFY(!bg1.isValid());
  QVERIFY(bg2.isValid());
}

void TrackFilterTest::testHiddenFoldersFiltering() {
  TrackModel model;
  TrackItem normal;
  normal.filePath = "/music/normal/song1.mp3";
  normal.canonicalPath = "/music/normal/song1.mp3";
  normal.title = "Normal Song";

  TrackItem hidden;
  hidden.filePath = "/music/hidden_folder/song2.mp3";
  hidden.canonicalPath = "/music/hidden_folder/song2.mp3";
  hidden.title = "Hidden Song";
  hidden.isFolderHidden = true;

  model.setTracks({normal, hidden});

  LibraryFilterProxy proxy;
  proxy.setSourceModel(&model);
  proxy.setViewMode(LibraryFilterProxy::LibraryView);
  proxy.setHiddenFolders({"/music/hidden_folder"});

  // Main library view hides items from hidden folders
  QCOMPARE(proxy.rowCount(), 1);
  QCOMPARE(proxy.data(proxy.index(0, TrackModel::ColTitle)).toString(),
           QStringLiteral("Normal Song"));

  // Playlist view keeps them visible
  proxy.setViewMode(LibraryFilterProxy::PlaylistView);
  QCOMPARE(proxy.rowCount(), 2);

  // A transient file-manager selection is shown exactly as opened, even from a
  // folder the library view hides.
  proxy.setViewMode(LibraryFilterProxy::TransientView);
  QCOMPARE(proxy.rowCount(), 2);
}

void TrackFilterTest::testHiddenFoldersHighlightInPlaylist() {
  TrackModel model;
  TrackItem normal;
  normal.filePath = "/music/normal.mp3";
  normal.canonicalPath = "/music/normal.mp3";
  normal.title = "Normal Song";
  TrackItem hidden;
  hidden.filePath = "/music/hidden_folder/song2.mp3";
  hidden.canonicalPath = "/music/hidden_folder/song2.mp3";
  hidden.title = "Hidden Song";
  hidden.isFolderHidden = true;

  model.setTracks({normal, hidden});

  LibraryFilterProxy proxy;
  proxy.setSourceModel(&model);
  proxy.setViewMode(LibraryFilterProxy::PlaylistView);

  const QColor hiddenColor =
      proxy.data(proxy.index(1, TrackModel::ColTitle), Qt::ForegroundRole).value<QColor>();
  QVERIFY(hiddenColor.isValid());
  const QVariant normalFg = proxy.data(proxy.index(0, TrackModel::ColTitle), Qt::ForegroundRole);
  if (normalFg.isValid()) {
    QVERIFY(hiddenColor != normalFg.value<QColor>());
  }
}

void TrackFilterTest::testSearchFilteringAcrossFields() {
  TrackModel model;
  TrackItem t1;
  t1.title = "Stairway to Heaven";
  t1.artist = "Led Zeppelin";
  t1.album = "IV";
  t1.filePath = "/music/lz.mp3";

  TrackItem t2;
  t2.title = "Hotel California";
  t2.artist = "Eagles";
  t2.album = "Hotel California";
  t2.filePath = "/music/eagles.mp3";

  model.setTracks({t1, t2});

  LibraryFilterProxy proxy;
  proxy.setSourceModel(&model);

  proxy.setSearchText("zepp");
  QCOMPARE(proxy.rowCount(), 1);
  QCOMPARE(proxy.data(proxy.index(0, TrackModel::ColTitle)).toString(),
           QStringLiteral("Stairway to Heaven"));

  proxy.setSearchText("hotel");
  QCOMPARE(proxy.rowCount(), 1);
  QCOMPARE(proxy.data(proxy.index(0, TrackModel::ColArtist)).toString(), QStringLiteral("Eagles"));

  proxy.setSearchText("nonexistent");
  QCOMPARE(proxy.rowCount(), 0);
}

void TrackFilterTest::testSearchFieldFiltersNarrowOneColumn() {
  TrackModel model;
  TrackItem t1;
  t1.title = "Stairway to Heaven";
  t1.artist = "Led Zeppelin";
  t1.album = "IV";
  t1.filePath = "/music/led/stairs.mp3";
  t1.lastModifiedTime = QDateTime(QDate(2020, 1, 2), QTime(3, 4)).toMSecsSinceEpoch();

  TrackItem t2;
  t2.title = "Hotel California";
  t2.artist = "Eagles";
  t2.album = "Hotel California";
  t2.filePath = "/music/eagles.mp3";
  t2.lastModifiedTime = QDateTime(QDate(2021, 5, 6), QTime(7, 8)).toMSecsSinceEpoch();

  model.setTracks({t1, t2});

  LibraryFilterProxy proxy;
  proxy.setSourceModel(&model);

  // A plain token keeps matching every field, path included.
  QCOMPARE(LibraryFilterProxy::grammarPrefixes().contains(QStringLiteral("title:")), true);
  proxy.setSearchText(QStringLiteral("music"));
  QCOMPARE(proxy.rowCount(), 2);

  proxy.setSearchText(QStringLiteral("title:hotel"));
  QCOMPARE(proxy.rowCount(), 1);
  QCOMPARE(proxy.data(proxy.index(0, TrackModel::ColArtist)).toString(), QStringLiteral("Eagles"));

  // A field filter only looks at its own column, so a title term cannot match
  // the author any more.
  proxy.setSearchText(QStringLiteral("title:zeppelin"));
  QCOMPARE(proxy.rowCount(), 0);

  proxy.setSearchText(QStringLiteral("author:zeppelin"));
  QCOMPARE(proxy.rowCount(), 1);
  QCOMPARE(proxy.data(proxy.index(0, TrackModel::ColTitle)).toString(),
           QStringLiteral("Stairway to Heaven"));

  proxy.setSearchText(QStringLiteral("artist:eagles"));
  QCOMPARE(proxy.rowCount(), 1);

  proxy.setSearchText(QStringLiteral("album:IV"));
  QCOMPARE(proxy.rowCount(), 1);

  proxy.setSearchText(QStringLiteral("path:eagles"));
  QCOMPARE(proxy.rowCount(), 1);

  proxy.setSearchText(QStringLiteral("date:2020"));
  QCOMPARE(proxy.rowCount(), 1);
  QCOMPARE(proxy.data(proxy.index(0, TrackModel::ColAlbum)).toString(), QStringLiteral("IV"));

  // Every token must match: one field filter plus one plain token.
  proxy.setSearchText(QStringLiteral("title:hotel eagles"));
  QCOMPARE(proxy.rowCount(), 1);
  proxy.setSearchText(QStringLiteral("title:hotel zeppelin"));
  QCOMPARE(proxy.rowCount(), 0);

  proxy.setSearchText(QStringLiteral("EAGLES hotel"));
  QCOMPARE(proxy.rowCount(), 1);
  proxy.setSearchText(QStringLiteral("title:hotel EAGLES"));
  QCOMPARE(proxy.rowCount(), 1);
  TrackItem renamed = t2;
  renamed.title = QStringLiteral("New title");
  model.updateTrack(1, renamed);
  QCOMPARE(proxy.rowCount(), 0);

  // A filter name being typed must not hide the library before its term.
  proxy.setSearchText(QStringLiteral("title:"));
  QCOMPARE(proxy.rowCount(), 2);
}

void TrackFilterTest::testQuotedAuthorSearchKeepsArtistNamesInTheAuthorField() {
  TrackModel model;
  TrackItem matching;
  matching.title = QStringLiteral("Stairway to Heaven");
  matching.artist = QStringLiteral("Led Zeppelin");

  TrackItem titleOnlyMatch;
  titleOnlyMatch.title = QStringLiteral("Led Zeppelin");
  titleOnlyMatch.artist = QStringLiteral("The Eagles");

  model.setTracks({matching, titleOnlyMatch});

  const QString query = LibraryFilterProxy::authorSearchQuery(QStringLiteral("Led Zeppelin"));
  QCOMPARE(query, QStringLiteral("author:\"Led Zeppelin\""));
  QCOMPARE(CommonUi::ModelUtils::searchTokens(query),
           QStringList({QStringLiteral("author:led zeppelin")}));

  LibraryFilterProxy proxy;
  proxy.setSourceModel(&model);
  proxy.setSearchText(query);
  QCOMPARE(proxy.rowCount(), 1);
  QCOMPARE(proxy.data(proxy.index(0, TrackModel::ColArtist)).toString(),
           QStringLiteral("Led Zeppelin"));
}

void TrackFilterTest::testAuthorSearchMatchesArtistAliases() {
  TrackModel model;
  TrackItem canonical;
  canonical.title = QStringLiteral("Canonical name");
  canonical.artist = QStringLiteral("Example Artist");

  TrackItem russianAlias;
  russianAlias.title = QStringLiteral("Russian name");
  russianAlias.artist = QStringLiteral("Пример Артист");

  TrackItem collaboration;
  collaboration.title = QStringLiteral("Collaboration");
  collaboration.artist = QStringLiteral("Guest; Пример Артист");

  TrackItem chainedAlias;
  chainedAlias.title = QStringLiteral("Chained alias");
  chainedAlias.artist = QStringLiteral("Russian stage name");

  TrackItem hujens;
  hujens.title = QStringLiteral("Hujens");
  hujens.artist = QStringLiteral("Cafe Artist");

  TrackItem huejens;
  huejens.title = QStringLiteral("Hüjens");
  huejens.artist = QStringLiteral("Café Artist");

  TrackItem titleOnlyMatch;
  titleOnlyMatch.title = QStringLiteral("Example Artist");
  titleOnlyMatch.artist = QStringLiteral("Unrelated artist");

  model.setTracks({canonical, russianAlias, collaboration, chainedAlias, hujens, huejens,
                   titleOnlyMatch});

  LibraryFilterProxy proxy;
  proxy.setSourceModel(&model);
  proxy.setSearchText(LibraryFilterProxy::authorSearchQuery(QStringLiteral("Example Artist")));
  QCOMPARE(proxy.rowCount(), 1);

  proxy.setArtistAliases({
      {QStringLiteral("пример артист"), QStringLiteral("Example Artist")},
      {QStringLiteral("russian stage name"), QStringLiteral("Пример Артист")},
      {QStringLiteral("café artist"), QStringLiteral("Cafe Artist")},
  });
  QCOMPARE(proxy.rowCount(), 4);

  proxy.setSearchText(LibraryFilterProxy::authorSearchQuery(QStringLiteral("Пример Артист")));
  QCOMPARE(proxy.rowCount(), 4);

  proxy.setSearchText(LibraryFilterProxy::authorSearchQuery(QStringLiteral("Cafe Artist")));
  QCOMPARE(proxy.rowCount(), 2);

  // Unqualified search still searches every field, with artist aliases treated
  // as equivalent artist text.
  proxy.setSearchText(QStringLiteral("Café Artist"));
  QCOMPARE(proxy.rowCount(), 2);
}

QTEST_GUILESS_MAIN(TrackFilterTest)
#include "filter_test.moc"
