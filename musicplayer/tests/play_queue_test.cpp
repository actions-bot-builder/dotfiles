#include "metadata/tag_reader.h"
#include "playlist/xspf_handler.h"
#include "ui/artist_alias_dialog.h"
#include "ui/mainwindow.h"
#include "ui/mainwindow_helpers.h"
using CommonUi::PlaybackState;
using CommonUi::RepeatMode;

#include "ui/settings_dialog.h"

#include <common-qt/json_store.h>
#include <common-qt/popover_card.h>
#include <common-qt/search_bar.h>

#include <common-qt/table_widget.h>
#include <common-qt/widgets.h>
#include <QAction>
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QStandardPaths>
#include <QTableView>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QUndoStack>
#include <QtTest>

namespace {

QByteArray mp3Frames() {
  QByteArray frames;
  for (int frame = 0; frame < 4; ++frame) {
    frames += QByteArray::fromHex("fffb90c0") + QByteArray(413, '\0');
  }
  return frames;
}

bool writeFile(const QString &path, const QByteArray &data) {
  QFile f(path);
  if (!f.open(QIODevice::WriteOnly)) {
    return false;
  }
  return f.write(data) == data.size();
}

QByteArray readFile(const QString &path) {
  QFile f(path);
  return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
}

/// Starts the real app with `env`, waits until it has written the session that
/// MainWindow's constructor saves once the session is restored, then SIGTERMs it
/// exactly like `make install` does (pkill). Returns what the killed process left
/// on disk, or an empty object with `error` set.
QJsonObject runAppUntilStartupSaveAndKill(const QProcessEnvironment &env, const QString &configPath,
                                          QString *error, bool expectStartupSave = true) {
  QProcess process;
  process.setProcessEnvironment(env);
  process.setProgram(QStringLiteral(MUSICPLAYER_BINARY));
  const QByteArray before = readFile(configPath);
  process.start();
  if (!process.waitForStarted(15000)) {
    *error = QStringLiteral("could not start %1").arg(QStringLiteral(MUSICPLAYER_BINARY));
    return {};
  }

  QElapsedTimer timer;
  timer.start();
  while (expectStartupSave && readFile(configPath) == before) {
    if (process.state() != QProcess::Running) {
      *error = QStringLiteral("app exited before restoring its session: %1")
                   .arg(QString::fromLocal8Bit(process.readAllStandardError()));
      return {};
    }
    if (timer.elapsed() > 30000) {
      *error = QStringLiteral("app did not write its session within 30 s");
      process.kill();
      process.waitForFinished(5000);
      return {};
    }
    process.waitForFinished(50);
  }
  if (!expectStartupSave) {
    QTest::qWait(1000);
    if (process.state() != QProcess::Running) {
      *error = QStringLiteral("app exited while reopening its saved session: %1")
                   .arg(QString::fromLocal8Bit(process.readAllStandardError()));
      return {};
    }
  }

  process.terminate();
  // Generous but bounded: a loaded machine can starve the child, while an app
  // that truly ignores SIGTERM must still fail the suite.
  if (!process.waitForFinished(30000)) {
    process.kill();
    process.waitForFinished(5000);
    *error = QStringLiteral("app did not exit after SIGTERM: %1")
                 .arg(QString::fromLocal8Bit(process.readAllStandardError()));
    return {};
  }

  const QJsonObject restored = QJsonDocument::fromJson(readFile(configPath)).object();
  if (restored.isEmpty()) {
    *error = QStringLiteral("the app left no readable session config");
  }
  return restored;
}

void resetMachineConfig() {
  MachineConfig mc = MachineConfig::load();
  mc.lastPlaylistName.clear();
  mc.lastPlayedFilePath.clear();
  mc.lastPlayedPositionMs = 0;
  mc.searchQuery.clear();
  mc.loopAMs = -1;
  mc.loopBMs = -1;
  mc.repeatMode = static_cast<int>(RepeatMode::Off);
  mc.shuffleEnabled = false;
  mc.save();
}

} // namespace

class PlayQueueTest : public QObject {
  Q_OBJECT

private:
  QTemporaryDir m_temp;
  QString m_musicDir;
  QString m_playlistDir;
  QString m_songA;
  QString m_songB;
  QString m_songC;

private slots:
  void initTestCase();
  void testSpotifyBridgeUsesCustomXdgDataHome();
  void testStartupDoesNotQueueSpotifyArtistSearches();
  void testMinimizedStartupStateIsSetBeforeTheFirstShow();
  void testPlasmoidCommandsAreExportedDBusSlots();
  void testPlasmoidTrackSnapshotMirrorsTheSortedTable();
  void testPlasmoidArtworkAndPlayingRowDoNotRebroadcastTracks();
  void testPlaylistSelectionFollowsPlaylistOrder();
  void testRestoredSessionFollowsPlaylistOrder();
  void testPlayResumesRestoredTrackOutsideSelectedPlaylist();
  void testStartPlaybackIsIdempotentAndResumesPausedTrack();
  void testFocusSongSwitchesToOriginalPlaylist();
  void testRestoredSessionReachesTheWidgets_data();
  void testRestoredSessionReachesTheWidgets();
  void testSearchAndLoopAreCheckpointedOnChange();
  void testCleanCloseKeepsSongButDropsTransientSession();
  void testSessionSurvivesSignalKillOfTheRunningApp();
  void testClickingNowPlayingTitleFocusesSongInList();
  void testTrashedSongMenuOnlyOffersRestoreAndUndoRedoWorks();
  void testViewHistoryNavigation();
  void testHistorySwitchesToOriginalPlaylistAndPlays();
  void testHistoryEntryPlayedFromLibraryReturnsToLibrary();
  void testArrowsMoveBetweenSearchAndResultTable();
  void testSearchBarShowsTheFilterGrammarAndHelp();
  void testShufflePlaysEveryTrackOnce();
  void testArtistColumnContextMenuAndAddPopover();
  void testSingleArtistTextColumnUsesTrackContextMenu();
  void testArtistAliasDialogUsesLibraryArtistsAndFilters();
  void testArtistLinkClickFiltersByAuthor();
  void testSpotifyPreviewStopsMainPlayback();
};


void PlayQueueTest::initTestCase() {
  QVERIFY(m_temp.isValid());
  qputenv("XDG_CONFIG_HOME", QDir(m_temp.path()).filePath("config").toUtf8());
  qputenv("XDG_DATA_HOME", QDir(m_temp.path()).filePath("share").toUtf8());
  qputenv("XDG_CACHE_HOME", QDir(m_temp.path()).filePath("cache").toUtf8());

  m_musicDir = m_temp.filePath(QStringLiteral("music"));
  m_playlistDir = m_temp.filePath(QStringLiteral("playlists"));
  QVERIFY(QDir().mkpath(m_musicDir));
  QVERIFY(QDir().mkpath(m_playlistDir));

  m_songA = QDir(m_musicDir).filePath(QStringLiteral("a.mp3"));
  m_songB = QDir(m_musicDir).filePath(QStringLiteral("b.mp3"));
  m_songC = QDir(m_musicDir).filePath(QStringLiteral("c.mp3"));

  const QByteArray frames = mp3Frames();
  QVERIFY(writeFile(m_songA, frames));
  QVERIFY(writeFile(m_songB, frames));
  QVERIFY(writeFile(m_songC, frames));

  PlayerConfig cfg;
  cfg.musicFolders = {m_musicDir};
  cfg.playlistsDirectory = m_playlistDir;
  cfg.save();

  TrackItem tC;
  tC.filePath = m_songC;
  tC.title = QStringLiteral("Song C");
  TrackItem tA;
  tA.filePath = m_songA;
  tA.title = QStringLiteral("Song A");
  TrackItem tB;
  tB.filePath = m_songB;
  tB.title = QStringLiteral("Song B");
  const QString plPath = QDir(m_playlistDir).filePath(QStringLiteral("CustomOrder.xspf"));
  QVERIFY(XspfHandler::writePlaylist(plPath, QStringLiteral("CustomOrder"), {tC, tA, tB}));

  // A second playlist whose order differs from CustomOrder, so a view switch
  // that resets the queue is visible in the next track.
  const QString otherPath = QDir(m_playlistDir).filePath(QStringLiteral("Other.xspf"));
  QVERIFY(XspfHandler::writePlaylist(otherPath, QStringLiteral("Other"), {tA, tB, tC}));

  const QString withoutSongCPath =
      QDir(m_playlistDir).filePath(QStringLiteral("WithoutSongC.xspf"));
  QVERIFY(XspfHandler::writePlaylist(withoutSongCPath, QStringLiteral("WithoutSongC"), {tA, tB}));
}

void PlayQueueTest::testSpotifyBridgeUsesCustomXdgDataHome() {
  struct EnvironmentRestore {
    QByteArray dataHome = qgetenv("XDG_DATA_HOME");
    bool hadDataHome = qEnvironmentVariableIsSet("XDG_DATA_HOME");
    QByteArray bridgeOverride = qgetenv("MUSICPLAYER_SPOTIFY_BRIDGE");
    bool hadBridgeOverride = qEnvironmentVariableIsSet("MUSICPLAYER_SPOTIFY_BRIDGE");
    bool testMode = QStandardPaths::isTestModeEnabled();

    ~EnvironmentRestore() {
      if (hadDataHome) {
        qputenv("XDG_DATA_HOME", dataHome);
      } else {
        qunsetenv("XDG_DATA_HOME");
      }
      if (hadBridgeOverride) {
        qputenv("MUSICPLAYER_SPOTIFY_BRIDGE", bridgeOverride);
      } else {
        qunsetenv("MUSICPLAYER_SPOTIFY_BRIDGE");
      }
      QStandardPaths::setTestModeEnabled(testMode);
    }
  } restoreEnvironment;

  const QString customDataHome = QDir(m_temp.path()).filePath(QStringLiteral("custom-data"));
  const QString expected =
      QDir(customDataHome).filePath(QStringLiteral("musicplayer/spotify_bridge.py"));
  QVERIFY(QDir().mkpath(QFileInfo(expected).absolutePath()));
  QVERIFY(writeFile(expected, "# test bridge\n"));
  QStandardPaths::setTestModeEnabled(false);
  qputenv("XDG_DATA_HOME", customDataHome.toUtf8());
  qunsetenv("MUSICPLAYER_SPOTIFY_BRIDGE");

  QCOMPARE(QStandardPaths::locate(QStandardPaths::GenericDataLocation,
                                  QStringLiteral("musicplayer/spotify_bridge.py")),
           expected);
  QVERIFY(!qEnvironmentVariableIsSet("MUSICPLAYER_SPOTIFY_BRIDGE"));
  QCOMPARE(spotifyBridgePathForApplication(
               QDir(m_temp.path()).filePath(QStringLiteral("isolated-bin"))),
           expected);
}

void PlayQueueTest::testPlasmoidCommandsAreExportedDBusSlots() {
  // MainWindow is registered with ExportAllSlots; a public non-slot method is
  // invisible to qdbus/dbus-send, which broke playlist switching in the widget.
  QVERIFY(MainWindow::staticMetaObject.indexOfSlot("selectPlaylist(QString)") >= 0);
  QVERIFY(MainWindow::staticMetaObject.indexOfSlot("playRow(int)") >= 0);
  QVERIFY(MainWindow::staticMetaObject.indexOfSlot("playTrackByPath(QString)") >= 0);
  QVERIFY(MainWindow::staticMetaObject.indexOfSlot("seekMs(qlonglong)") >= 0);
  QVERIFY(MainWindow::staticMetaObject.indexOfSlot("seekRelative(qlonglong)") >= 0);
  QVERIFY(MainWindow::staticMetaObject.indexOfSlot("plasmoidStatusJson()") >= 0);
  QVERIFY(MainWindow::staticMetaObject.indexOfSlot("startPlayback()") >= 0);
  QVERIFY(MainWindow::staticMetaObject.indexOfSlot("plasmoidTracksJson(QString)") >= 0);
  QVERIFY(MainWindow::staticMetaObject.indexOfSlot("setPlasmoidLibrarySort(int,int)") >= 0);
  QVERIFY(MainWindow::staticMetaObject.indexOfSlot("setPlasmoidSearchQuery(QString)") >= 0);
}

void PlayQueueTest::testMinimizedStartupStateIsSetBeforeTheFirstShow() {
  MainWindow window;
  window.prepareMinimizedStartup();
  QVERIFY(window.isMinimized());
  window.show();
  QTRY_VERIFY(window.isVisible());
  QVERIFY(window.isMinimized());
}

void PlayQueueTest::testPlasmoidTrackSnapshotMirrorsTheSortedTable() {
  QVERIFY(TagReader::writeMetadata(m_songA, QStringLiteral("Alpha"), QStringLiteral("Artist"),
                                  QString(), QString(), 0, 0));
  QVERIFY(TagReader::writeMetadata(m_songB, QStringLiteral("Bravo"), QStringLiteral("Artist"),
                                  QString(), QString(), 0, 0));
  QVERIFY(TagReader::writeMetadata(m_songC, QStringLiteral("Charlie"), QStringLiteral("Artist"),
                                  QString(), QString(), 0, 0));

  MainWindow window;
  window.setPlasmoidLibrarySort(TrackModel::ColTitle,
                                static_cast<int>(Qt::DescendingOrder));

  const QJsonDocument tracks =
      QJsonDocument::fromJson(window.plasmoidTracksJson(QString()).toUtf8());
  QVERIFY(tracks.isArray());
  QCOMPARE(tracks.array().size(), 3);
  QCOMPARE(tracks.array().at(0).toObject().value(QStringLiteral("p")).toString(), m_songC);
  QCOMPARE(tracks.array().at(1).toObject().value(QStringLiteral("p")).toString(), m_songB);
  QCOMPARE(tracks.array().at(2).toObject().value(QStringLiteral("p")).toString(), m_songA);

  const QJsonObject status =
      QJsonDocument::fromJson(window.plasmoidStatusJson().toUtf8()).object();
  QCOMPARE(status.value(QStringLiteral("sortColumn")).toInt(), TrackModel::ColTitle);
  QCOMPARE(status.value(QStringLiteral("sortOrder")).toInt(),
           static_cast<int>(Qt::DescendingOrder));
  QCOMPARE(status.value(QStringLiteral("viewPlaylistName")).toString(), QString());
}

void PlayQueueTest::testPlasmoidArtworkAndPlayingRowDoNotRebroadcastTracks() {
  MainWindow window;
  QCoreApplication::processEvents();

  QSignalSpy tracksSpy(&window, &MainWindow::plasmoidTracksChanged);
  QSignalSpy artSpy(&window, &MainWindow::plasmoidArtworkReady);

  window.requestPlasmoidArtwork(m_songA);
  QTRY_COMPARE_WITH_TIMEOUT(artSpy.count(), 1, 5000);
  QTest::qWait(50);
  QCOMPARE(tracksSpy.count(), 0);

  window.m_libraryModel->setPlayingFilePath(m_songB);
  QTest::qWait(50);
  QCOMPARE(tracksSpy.count(), 0);
}

void PlayQueueTest::testStartupDoesNotQueueSpotifyArtistSearches() {
  const QString taggedTrack = QDir(m_musicDir).filePath(QStringLiteral("spotify-index.mp3"));
  auto removeTaggedTrack = qScopeGuard([&]() { QFile::remove(taggedTrack); });
  QVERIFY(writeFile(taggedTrack, mp3Frames()));
  QVERIFY(TagReader::writeMetadata(taggedTrack, QStringLiteral("Local Track"),
                                  QStringLiteral("Local Artist"), QString(), QString(), 0, 0));

  {
    MainWindow window;
    QVERIFY2(window.m_autoIndexQueue.isEmpty(),
             "library startup must not queue Spotify searches for local artists");
    QVERIFY(!window.m_autoIndexInFlight);
  }
  removeTaggedTrack.dismiss();
  QVERIFY(QFile::remove(taggedTrack));
}

void PlayQueueTest::testPlaylistSelectionFollowsPlaylistOrder() {
  MainWindow window;
  window.selectPlaylist(QStringLiteral("CustomOrder"));

  const QList<TrackItem> queue = window.activePlayQueue();
  QCOMPARE(queue.size(), 3);
  QCOMPARE(queue.at(0).filePath, m_songC);
  QCOMPARE(queue.at(1).filePath, m_songA);
  QCOMPARE(queue.at(2).filePath, m_songB);

  // Starting playback with playlist selected starts from track 0 of the playlist
  window.onPlayPauseClicked();
  QCOMPARE(window.audioEngine()->currentFilePath(), m_songC);
  QCOMPARE(window.activeQueueIndex(), 0);

  // Browsing another playlist must not replace the queue that is playing.
  window.selectPlaylist(QStringLiteral("Other"));
  QCOMPARE(window.activePlayQueue().size(), 3);
  QCOMPARE(window.activePlayQueue().at(0).filePath, m_songC);
  QCOMPARE(window.activePlayQueue().at(1).filePath, m_songA);
  QCOMPARE(window.activeQueueIndex(), 0);

  // Ctrl+1 (library view) must leave the queue alone as well.
  QVERIFY(QMetaObject::invokeMethod(&window, "onLibraryViewRequested"));
  QCOMPARE(window.activePlayQueue().size(), 3);
  QCOMPARE(window.activePlayQueue().at(2).filePath, m_songB);
  QCOMPARE(window.activeQueueIndex(), 0);

  // Advancing should play Song A next (the playlist order, not Ctrl+1 alphabetical order)
  window.onNextClicked();
  QCOMPARE(window.audioEngine()->currentFilePath(), m_songA);
  QCOMPARE(window.activeQueueIndex(), 1);

  window.onNextClicked();
  QCOMPARE(window.audioEngine()->currentFilePath(), m_songB);
  QCOMPARE(window.activeQueueIndex(), 2);
}

void PlayQueueTest::testRestoredSessionFollowsPlaylistOrder() {
  MachineConfig mc = MachineConfig::load();
  mc.lastPlaylistName = QStringLiteral("CustomOrder");
  mc.lastPlayedFilePath = m_songC;
  mc.lastPlayedPositionMs = 500;
  mc.save();

  MainWindow window;
  const QList<TrackItem> queue = window.activePlayQueue();
  QCOMPARE(queue.size(), 3);
  QCOMPARE(queue.at(0).filePath, m_songC);
  QCOMPARE(queue.at(1).filePath, m_songA);
  QCOMPARE(queue.at(2).filePath, m_songB);
  QCOMPARE(window.activeQueueIndex(), 0);

  window.onNextClicked();
  QCOMPARE(window.audioEngine()->currentFilePath(), m_songA);
  QCOMPARE(window.activeQueueIndex(), 1);
}

void PlayQueueTest::testPlayResumesRestoredTrackOutsideSelectedPlaylist() {
  MachineConfig mc = MachineConfig::load();
  mc.lastPlaylistName = QStringLiteral("WithoutSongC");
  mc.lastPlayedFilePath = m_songC;
  mc.lastPlayedPositionMs = 500;
  mc.save();

  MainWindow window;
  QCOMPARE(window.audioEngine()->currentFilePath(), m_songC);
  QCOMPARE(window.activeQueueIndex(), -1);

  window.onPlayPauseClicked();

  QCOMPARE(window.audioEngine()->currentFilePath(), m_songC);
  QCOMPARE(window.audioEngine()->state(), PlaybackState::Playing);
}

void PlayQueueTest::testStartPlaybackIsIdempotentAndResumesPausedTrack() {
  resetMachineConfig();

  MainWindow window;
  window.selectPlaylist(QStringLiteral("CustomOrder"));
  window.startPlayback();
  QCOMPARE(window.audioEngine()->currentFilePath(), m_songC);
  QCOMPARE(window.audioEngine()->state(), PlaybackState::Playing);

  // A second play request must not toggle an already playing track back to
  // paused, as the old --play handoff did with togglePlayPause().
  window.startPlayback();
  QCOMPARE(window.audioEngine()->state(), PlaybackState::Playing);
  QCOMPARE(window.audioEngine()->currentFilePath(), m_songC);

  window.audioEngine()->pause();
  QCOMPARE(window.audioEngine()->state(), PlaybackState::Paused);

  window.startPlayback();
  QCOMPARE(window.audioEngine()->state(), PlaybackState::Playing);
  QCOMPARE(window.audioEngine()->currentFilePath(), m_songC);
}

void PlayQueueTest::testRestoredSessionReachesTheWidgets_data() {
  QTest::addColumn<QString>("lastPlayedPath");
  QTest::newRow("track still on disk") << m_songC;
  // The A-B range and the query belong to the session, not to that one file.
  QTest::newRow("nothing was ever played") << QString();
  QTest::newRow("last played file was deleted") << m_temp.path() + QStringLiteral("/gone.flac");
}

void PlayQueueTest::testRestoredSessionReachesTheWidgets() {
  QFETCH(QString, lastPlayedPath);

  MachineConfig mc = MachineConfig::load();
  mc.lastPlayedFilePath = lastPlayedPath;
  mc.lastPlayedPositionMs = 750;
  mc.lastPlaylistName = QStringLiteral("CustomOrder");
  mc.searchQuery = QStringLiteral("Song A");
  mc.loopAMs = 300;
  mc.loopBMs = 900;
  mc.save();

  MainWindow window;

  QCOMPARE(window.audioEngine()->loopAMs(), 300);
  QCOMPARE(window.audioEngine()->loopBMs(), 900);
  auto *abBtn = window.findChild<QPushButton *>(QStringLiteral("abButton"));
  QVERIFY(abBtn);
  QVERIFY(abBtn->isChecked());
  QCOMPARE(abBtn->text(), QStringLiteral("A-B"));

  auto *search = window.findChild<QLineEdit *>(QStringLiteral("searchEdit"));
  QVERIFY(search);
  QCOMPARE(search->text(), QStringLiteral("Song A"));

  // The session is also written back, so the next launch (and a kill right
  // after this one) finds it again rather than the defaults.
  const MachineConfig onDisk = MachineConfig::load();
  QCOMPARE(onDisk.loopAMs, 300);
  QCOMPARE(onDisk.loopBMs, 900);
  QCOMPARE(onDisk.searchQuery, QStringLiteral("Song A"));
  QCOMPARE(onDisk.lastPlaylistName, QStringLiteral("CustomOrder"));
}

void PlayQueueTest::testSearchAndLoopAreCheckpointedOnChange() {
  MachineConfig mc = MachineConfig::load();
  mc.lastPlayedFilePath = m_songC;
  mc.lastPlayedPositionMs = 0;
  mc.searchQuery.clear();
  mc.loopAMs = -1;
  mc.loopBMs = -1;
  mc.save();

  MainWindow window;
  window.selectPlaylist(QStringLiteral("CustomOrder"));
  window.onPlayPauseClicked();
  window.audioEngine()->pause();
  auto *search = window.findChild<QLineEdit *>(QStringLiteral("searchEdit"));
  QVERIFY(search);

  // A SIGKILL runs no exit handler and waits for no debounce, so every change
  // has to be on disk by the time the setter returns. Clearing counts too: a
  // stale query or A-B range must not return with the next launch.
  struct Step {
    const char *label;
    std::function<void()> change;
    std::function<QString(const MachineConfig &)> checkpointed;
    const char *expected;
  } steps[] = {
      {"query", [search]() { search->setText(QStringLiteral("Song A")); },
       [](const MachineConfig &mc) { return mc.searchQuery; }, "Song A"},
      {"query cleared", [search]() { search->clear(); },
       [](const MachineConfig &mc) { return mc.searchQuery; }, ""},
      {"loop A", [&window]() { window.audioEngine()->setLoopA(300); },
       [](const MachineConfig &mc) { return QString::number(mc.loopAMs); }, "300"},
      {"loop B", [&window]() { window.audioEngine()->setLoopB(900); },
       [](const MachineConfig &mc) {
         return QStringLiteral("%1/%2").arg(mc.loopAMs).arg(mc.loopBMs);
       },
       "300/900"},
      {"loop cleared", [&window]() { window.audioEngine()->clearLoop(); },
       [](const MachineConfig &mc) {
         return QStringLiteral("%1/%2").arg(mc.loopAMs).arg(mc.loopBMs);
       },
       "-1/-1"},
  };

  for (const Step &step : steps) {
    step.change();
    QVERIFY2(step.checkpointed(MachineConfig::load()) == QString::fromLatin1(step.expected),
             step.label);
  }
}

void PlayQueueTest::testCleanCloseKeepsSongButDropsTransientSession() {
  MachineConfig mc = MachineConfig::load();
  mc.lastPlaylistName.clear();
  mc.lastPlayedFilePath.clear();
  mc.lastPlayedPositionMs = 0;
  mc.searchQuery.clear();
  mc.loopAMs = -1;
  mc.loopBMs = -1;
  mc.save();

  MainWindow window;
  window.selectPlaylist(QStringLiteral("CustomOrder"));
  window.onPlayPauseClicked();
  window.audioEngine()->pause();
  window.audioEngine()->setLoopA(300);
  window.audioEngine()->setLoopB(900);
  window.audioEngine()->seek(50);
  const qint64 position = window.audioEngine()->positionMs();
  auto *search = window.findChild<QLineEdit *>(QStringLiteral("searchEdit"));
  QVERIFY(search);
  search->setText(QStringLiteral("Song A"));

  // While running, this is what a crash would leave behind.
  QCOMPARE(MachineConfig::load().loopAMs, 300);
  QCOMPARE(MachineConfig::load().searchQuery, QStringLiteral("Song A"));

  QVERIFY(window.close());

  // A session the user ended is over: song, position and playlist stay.
  const MachineConfig closed = MachineConfig::load();
  QCOMPARE(closed.lastPlayedFilePath, m_songC);
  QCOMPARE(closed.lastPlayedPositionMs, position);
  QCOMPARE(closed.lastPlaylistName, QStringLiteral("CustomOrder"));
  QCOMPARE(closed.searchQuery, QString());
  QCOMPARE(closed.loopAMs, -1);
  QCOMPARE(closed.loopBMs, -1);

  MainWindow reopened;
  QCOMPARE(reopened.audioEngine()->currentFilePath(), m_songC);
  QCOMPARE(reopened.audioEngine()->positionMs(), position);
  QCOMPARE(reopened.audioEngine()->loopAMs(), -1);
  auto *reopenedSearch = reopened.findChild<QLineEdit *>(QStringLiteral("searchEdit"));
  QVERIFY(reopenedSearch);
  QVERIFY(reopenedSearch->text().isEmpty());
  QCOMPARE(reopened.currentPlaylistName(), QStringLiteral("CustomOrder"));
}

void PlayQueueTest::testSessionSurvivesSignalKillOfTheRunningApp() {
  // The user's "force close" is `make install`, which SIGTERMs the running app
  // and replaces the binary. Only a real child process can prove that the app
  // restores the session instead of wiping it: the previous in-process tests
  // reconstructed MainWindow from a checkpoint they had just written by hand
  // and could not see a restore that never ran.
  const QString root = m_temp.filePath(QStringLiteral("kill-session"));
  const QString configDir = root + QStringLiteral("/config");
  const QString runtimeDir = root + QStringLiteral("/run");
  QVERIFY(QDir().mkpath(configDir));
  QVERIFY(QDir().mkpath(runtimeDir));
  QVERIFY(QDir().mkpath(root + QStringLiteral("/tmp")));
  QVERIFY(QFile::setPermissions(runtimeDir, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));

  const QString configPath =
      QDir(configDir).filePath(QStringLiteral("musicplayer/") + CommonUi::JsonStore::hostName() +
                               QStringLiteral("_config.json"));
  QVERIFY(QDir().mkpath(QFileInfo(configPath).absolutePath()));

  // Long enough to hold a 750 ms position: the shared fixtures are ~100 ms and
  // mpv clamps a seek past the end, which would hide a lost position mark.
  const QString song = m_temp.filePath(QStringLiteral("session-song.mp3"));
  QVERIFY(writeFile(song, mp3Frames().repeated(40)));

  // The child must scan this test's library and playlists, not the real
  // ~/Music tree: PlayerConfig::defaults() points there.
  const QJsonObject shared{
      {"music_folders", QJsonArray{m_musicDir}},
      {"playlists_directory", m_playlistDir},
      {"playlist_export_directory", root + QStringLiteral("/export")},
  };
  QVERIFY(writeFile(QDir(configDir).filePath(QStringLiteral("musicplayer/config.json")),
                    QJsonDocument(shared).toJson()));

  const QJsonObject session{
      {"last_played_file", song},
      {"last_played_position_ms", 750},
      {"last_playlist", "CustomOrder"},
      {"search_query", "Song A"},
      {"loop_a_ms", 300},
      {"loop_b_ms", 900},
  };
  QVERIFY(writeFile(configPath, QJsonDocument(session).toJson()));

  QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
  env.insert("QT_QPA_PLATFORM", "offscreen");
  env.insert("XDG_CONFIG_HOME", configDir);
  env.insert("XDG_DATA_HOME", root + QStringLiteral("/share"));
  env.insert("XDG_CACHE_HOME", root + QStringLiteral("/cache"));
  env.insert("XDG_RUNTIME_DIR", runtimeDir);
  // The single-instance socket is named, not pathed (QLocalServer uses
  // QDir::tempPath()), so an unrelated running player would otherwise answer
  // this launch and the child would exit before doing anything.
  env.insert("TMPDIR", root + QStringLiteral("/tmp"));

  QString error;
  QJsonObject restored = runAppUntilStartupSaveAndKill(env, configPath, &error);
  QVERIFY2(!restored.isEmpty(), qPrintable(error));

  QCOMPARE(restored.value("last_played_file").toString(), song);
  QCOMPARE(restored.value("last_played_position_ms").toInt(), 750);
  QCOMPARE(restored.value("last_playlist").toString(), QStringLiteral("CustomOrder"));
  QCOMPARE(restored.value("search_query").toString(), QStringLiteral("Song A"));
  QCOMPARE(restored.value("loop_a_ms").toInt(), 300);
  QCOMPARE(restored.value("loop_b_ms").toInt(), 900);

  // A second launch proves the first one left a session a new process can
  // read back, which is all the next `make install` leaves behind.
  QJsonObject again = runAppUntilStartupSaveAndKill(env, configPath, &error, false);
  QVERIFY2(!again.isEmpty(), qPrintable(error));
  QCOMPARE(again.value("search_query").toString(), QStringLiteral("Song A"));
  QCOMPARE(again.value("loop_a_ms").toInt(), 300);
  QCOMPARE(again.value("loop_b_ms").toInt(), 900);
}

void PlayQueueTest::testFocusSongSwitchesToOriginalPlaylist() {
  resetMachineConfig();

  MainWindow window;
  window.selectPlaylist(QStringLiteral("CustomOrder"));
  window.onPlayPauseClicked();
  QCOMPARE(window.audioEngine()->currentFilePath(), m_songC);

  // Switch to another playlist
  window.selectPlaylist(QStringLiteral("Other"));
  QCOMPARE(window.currentPlaylistName(), QStringLiteral("Other"));

  // Focus song in list must switch back to CustomOrder and select Song C
  window.focusCurrentTrackInList();
  QCOMPARE(window.currentPlaylistName(), QStringLiteral("CustomOrder"));
  QCOMPARE(window.selectedTrackPath(), m_songC);

  // Switch to library view
  window.onLibraryViewRequested();
  QVERIFY(window.currentPlaylistName().isEmpty());

  // Focus song in list must switch back to CustomOrder again and select Song C
  window.focusCurrentTrackInList();
  QCOMPARE(window.currentPlaylistName(), QStringLiteral("CustomOrder"));
  QCOMPARE(window.selectedTrackPath(), m_songC);
}

void PlayQueueTest::testClickingNowPlayingTitleFocusesSongInList() {
  resetMachineConfig();

  MainWindow window;
  auto *titleLabel = window.findChild<QLabel *>(QStringLiteral("nowPlayingLabel"));
  QVERIFY(titleLabel);

  window.selectPlaylist(QStringLiteral("CustomOrder"));
  window.onPlayPauseClicked();
  QCOMPARE(window.audioEngine()->currentFilePath(), m_songC);
  QCOMPARE(titleLabel->cursor().shape(), Qt::PointingHandCursor);

  window.selectPlaylist(QStringLiteral("Other"));
  QCOMPARE(window.currentPlaylistName(), QStringLiteral("Other"));

  QTest::mouseClick(titleLabel, Qt::LeftButton);
  QCOMPARE(window.currentPlaylistName(), QStringLiteral("CustomOrder"));
  QCOMPARE(window.selectedTrackPath(), m_songC);

  window.onLibraryViewRequested();
  QVERIFY(window.currentPlaylistName().isEmpty());

  QTest::mouseClick(titleLabel, Qt::LeftButton);
  QCOMPARE(window.currentPlaylistName(), QStringLiteral("CustomOrder"));
  QCOMPARE(window.selectedTrackPath(), m_songC);
}

void PlayQueueTest::testTrashedSongMenuOnlyOffersRestoreAndUndoRedoWorks() {
  resetMachineConfig();

  MainWindow window;
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *table = window.findChild<TrackTable *>(QStringLiteral("trackTable"));
  QVERIFY(table);
  const QString songA = m_songA;
  const auto rowForSongA = [table, songA]() {
    for (int row = 0; row < table->model()->rowCount(); ++row) {
      const QModelIndex path = table->model()->index(row, TrackModel::ColPath);
      if (path.data(TrackModel::FilePathRole).toString() == songA) {
        return row;
      }
    }
    return -1;
  };

  int row = rowForSongA();
  QVERIFY(row >= 0);
  auto *proxy = qobject_cast<LibraryFilterProxy *>(table->model());
  QVERIFY(proxy);
  auto *source = qobject_cast<TrackModel *>(proxy->sourceModel());
  QVERIFY(source);
  const int sourceRow = proxy->mapToSource(table->model()->index(row, TrackModel::ColTitle)).row();
  TrackItem *track = source->trackAt(sourceRow);
  QVERIFY(track);

  const QString trashPath = m_temp.filePath(QStringLiteral("trash-files/a.mp3"));
  QVERIFY(QDir().mkpath(QFileInfo(trashPath).absolutePath()));
  QVERIFY(QFile::rename(m_songA, trashPath));
  track->isTrashed = true;
  track->trashPath = trashPath;
  source->updateTrack(sourceRow, *track);
  QVERIFY(!QFile::exists(m_songA));

  row = rowForSongA();
  QVERIFY(row >= 0);
  QModelIndex index = table->model()->index(row, TrackModel::ColTitle);
  QVERIFY(index.data(TrackModel::IsTrashedRole).toBool());

  auto *undoStack = window.findChild<QUndoStack *>();
  QVERIFY(undoStack);

  QStringList menuActions;
  bool menuOpened = false;
  QTimer::singleShot(0, &window, [&]() {
    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!menu) {
      menu = window.findChild<QMenu *>();
    }
    if (!menu) {
      return;
    }
    menuOpened = true;
    for (QAction *action : menu->actions()) {
      if (!action->isSeparator()) {
        menuActions.append(action->text());
      }
    }
    if (menuActions == QStringList{QStringLiteral("Restore")}) {
      menu->actions().first()->trigger();
    }
    menu->close();
  });
  QVERIFY(QMetaObject::invokeMethod(
      &window, "onTrackContextMenu", Qt::DirectConnection,
      Q_ARG(QPoint, table->visualRect(index).center())));

  QVERIFY(menuOpened);
  QCOMPARE(menuActions, QStringList{QStringLiteral("Restore")});
  QVERIFY(QFile::exists(m_songA));
  row = rowForSongA();
  QVERIFY(row >= 0);
  QVERIFY(!table->model()->index(row, TrackModel::ColTitle)
               .data(TrackModel::IsTrashedRole)
               .toBool());
  QCOMPARE(undoStack->undoText(), QStringLiteral("Restore from trash"));

  undoStack->undo();
  QVERIFY(!QFile::exists(m_songA));
  QVERIFY(QFile::exists(trashPath));
  row = rowForSongA();
  QVERIFY(row >= 0);
  QVERIFY(table->model()->index(row, TrackModel::ColTitle)
              .data(TrackModel::IsTrashedRole)
              .toBool());

  QCOMPARE(undoStack->canUndo(), false);
  undoStack->redo();
  QVERIFY(QFile::exists(m_songA));
  row = rowForSongA();
  QVERIFY(row >= 0);
  QVERIFY(!table->model()->index(row, TrackModel::ColTitle)
               .data(TrackModel::IsTrashedRole)
               .toBool());
}

void PlayQueueTest::testHistorySwitchesToOriginalPlaylistAndPlays() {
  resetMachineConfig();

  MainWindow window;
  window.selectPlaylist(QStringLiteral("CustomOrder"));
  window.onPlayPauseClicked();
  window.onNextClicked();
  window.onNextClicked();

  const QList<PlayHistoryEntry> &history = window.playHistory();
  QCOMPARE(history.size(), 3);
  QCOMPARE(history.at(0).track.filePath, m_songB);
  QCOMPARE(history.at(1).track.filePath, m_songA);
  QCOMPARE(history.at(2).track.filePath, m_songC);
  QCOMPARE(history.at(2).playlistName, QStringLiteral("CustomOrder"));

  // Browse elsewhere, then pick the oldest entry.
  window.selectPlaylist(QStringLiteral("Other"));
  QCOMPARE(window.currentPlaylistName(), QStringLiteral("Other"));

  QVERIFY(QMetaObject::invokeMethod(&window, "playHistoryEntry", Qt::DirectConnection,
                                    Q_ARG(int, 2)));
  QCOMPARE(window.currentPlaylistName(), QStringLiteral("CustomOrder"));
  QCOMPARE(window.audioEngine()->currentFilePath(), m_songC);
  QCOMPARE(window.selectedTrackPath(), m_songC);
  QCOMPARE(window.activeQueueIndex(), 0);

  QCOMPARE(window.playHistory().size(), 3);
  QCOMPARE(window.playHistory().at(0).track.filePath, m_songC);
}

void PlayQueueTest::testHistoryEntryPlayedFromLibraryReturnsToLibrary() {
  resetMachineConfig();

  MainWindow window;
  window.onLibraryViewRequested();
  window.onPlayPauseClicked();
  const QString played = window.audioEngine()->currentFilePath();
  QVERIFY(!played.isEmpty());
  QCOMPARE(window.playHistory().size(), 1);
  QVERIFY(window.playHistory().at(0).playlistName.isEmpty());

  window.selectPlaylist(QStringLiteral("CustomOrder"));
  QCOMPARE(window.currentPlaylistName(), QStringLiteral("CustomOrder"));

  QVERIFY(QMetaObject::invokeMethod(&window, "playHistoryEntry", Qt::DirectConnection,
                                    Q_ARG(int, 0)));
  QVERIFY(window.currentPlaylistName().isEmpty());
  QCOMPARE(window.audioEngine()->currentFilePath(), played);
  QCOMPARE(window.selectedTrackPath(), played);
}

void PlayQueueTest::testArrowsMoveBetweenSearchAndResultTable() {
  resetMachineConfig();

  MainWindow window;
  window.resize(1200, 750);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));
  window.selectPlaylist(QStringLiteral("CustomOrder"));

  auto *search = window.findChild<QLineEdit *>(QStringLiteral("searchEdit"));
  auto *table = window.findChild<QTableView *>(QStringLiteral("trackTable"));
  QVERIFY(search);
  QVERIFY(table);
  // The trailing clear affordance is part of the search box itself, so it only
  // appears while there is a query to clear.
  QVERIFY(search->isClearButtonEnabled());
  QTRY_VERIFY(table->model()->rowCount() >= 3);

  // Ctrl+F leaves the cursor in the query; Arrow Down then selects the first
  // result instead of moving the caret.
  search->setFocus();
  QVERIFY(search->hasFocus());
  QTest::keyClick(search, Qt::Key_Down);
  QTRY_VERIFY(table->hasFocus() || table->viewport()->hasFocus());
  QCOMPARE(table->currentIndex().row(), 0);
  QVERIFY(table->selectionModel()->isRowSelected(0, QModelIndex()));

  // Arrow Up on that first row goes back to the query.
  QWidget *focus = QApplication::focusWidget();
  QVERIFY(focus);
  QTest::keyClick(focus, Qt::Key_Up);
  QTRY_VERIFY(search->hasFocus());

  // From any other row Arrow Up keeps its normal meaning and only walks the list.
  QTest::keyClick(search, Qt::Key_Down);
  QTRY_VERIFY(table->hasFocus() || table->viewport()->hasFocus());
  QCOMPARE(table->currentIndex().row(), 0);
  QTest::keyClick(QApplication::focusWidget(), Qt::Key_Down);
  QCOMPARE(table->currentIndex().row(), 1);
  QTest::keyClick(QApplication::focusWidget(), Qt::Key_Up);
  QCOMPARE(table->currentIndex().row(), 0);
  QVERIFY(!search->hasFocus());

  // ...and one more Arrow Up from row 0 leaves the list.
  QTest::keyClick(QApplication::focusWidget(), Qt::Key_Up);
  QTRY_VERIFY(search->hasFocus());
}

void PlayQueueTest::testSearchBarShowsTheFilterGrammarAndHelp() {
  MainWindow window;
  auto *search = window.findChild<CommonUi::SearchBar *>(QStringLiteral("searchEdit"));
  QVERIFY(search);

  const QStringList prefixes = search->grammarPrefixes();
  QVERIFY(prefixes.contains(QStringLiteral("title:")));
  QVERIFY(prefixes.contains(QStringLiteral("author:")));
  QVERIFY(prefixes.contains(QStringLiteral("album:")));
  QVERIFY(prefixes.contains(QStringLiteral("path:")));

  // The question button is only shown once the app supplies filter help.
  QVERIFY(search->helpVisible());
  QVERIFY(search->helpAction());

  search->setText(QStringLiteral("title:heaven author:led"));
  QCOMPARE(search->highlightStringSpans().size(), 2);

  // Filter prefixes autocomplete after two matching characters, never after one,
  // and history completion stays disabled in musicplayer.
  QVERIFY(!search->historyCompletionEnabled());
  search->setFocus();
  search->setText(QStringLiteral("p"));
  QVERIFY(search->inlineCompletionSuffix().isEmpty());
  search->setText(QStringLiteral("pa"));
  QCOMPARE(search->inlineCompletionSuffix(), QStringLiteral("th:"));
  QTest::keyClick(search, Qt::Key_Tab);
  QCOMPARE(search->text(), QStringLiteral("path:"));
  search->setText(QStringLiteral("path:mypath a"));
  QVERIFY(search->inlineCompletionSuffix().isEmpty());
  search->setText(QStringLiteral("path:mypath au"));
  QCOMPARE(search->inlineCompletionSuffix(), QStringLiteral("thor:"));
  QTest::keyClick(search, Qt::Key_Tab);
  QCOMPARE(search->text(), QStringLiteral("path:mypath author:"));
}

void PlayQueueTest::testShufflePlaysEveryTrackOnce() {
  resetMachineConfig();

  MainWindow window;
  window.selectPlaylist(QStringLiteral("CustomOrder"));

  // Toggle before starting: the active track becomes the first entry in the
  // shuffle order, so the next two presses must visit the other two tracks.
  window.audioEngine()->setShuffleEnabled(true);
  QVERIFY(window.audioEngine()->shuffleEnabled());

  window.onPlayPauseClicked();
  QCOMPARE(window.audioEngine()->currentFilePath(), m_songC);
  QSet<QString> played{window.audioEngine()->currentFilePath()};

  window.onNextClicked();
  QCOMPARE(window.activePlayQueue().size(), 3);
  const QString second = window.audioEngine()->currentFilePath();
  QVERIFY(!played.contains(second));
  played.insert(second);

  window.onNextClicked();
  const QString third = window.audioEngine()->currentFilePath();
  QVERIFY(!played.contains(third));
  played.insert(third);

  QCOMPARE(played.size(), 3);

  // Repeat is off, so a shuffled queue is exhausted rather than looping.
  window.onNextClicked();
  QCOMPARE(window.audioEngine()->state(), PlaybackState::Stopped);
}

void PlayQueueTest::testViewHistoryNavigation() {
  resetMachineConfig();

  MainWindow window;
  window.onLibraryViewRequested();
  window.selectPlaylist(QStringLiteral("CustomOrder"));
  window.selectPlaylist(QStringLiteral("Other"));
  QCOMPARE(window.currentPlaylistName(), QStringLiteral("Other"));

  window.navigateHistoryBack();
  QCOMPARE(window.currentPlaylistName(), QStringLiteral("CustomOrder"));

  window.navigateHistoryBack();
  QVERIFY(window.currentPlaylistName().isEmpty());

  window.navigateHistoryForward();
  QCOMPARE(window.currentPlaylistName(), QStringLiteral("CustomOrder"));

  window.navigateHistoryForward();
  QCOMPARE(window.currentPlaylistName(), QStringLiteral("Other"));

  // Mouse back button event
  QTest::mouseClick(&window, Qt::BackButton);
  QCOMPARE(window.currentPlaylistName(), QStringLiteral("CustomOrder"));

  // Mouse forward button event
  QTest::mouseClick(&window, Qt::ForwardButton);
  QCOMPARE(window.currentPlaylistName(), QStringLiteral("Other"));
}

void PlayQueueTest::testArtistColumnContextMenuAndAddPopover() {
  resetMachineConfig();
  QVERIFY(TagReader::writeMetadata(m_songA, QStringLiteral("Song A"),
                                   QStringLiteral("ken\u00f8k; Missing Artist"),
                                   QStringLiteral("Album"), QString(), 2024, 1));
  ArtistLinksConfig links;
  links.urls.insert(spotifyArtistKey(QStringLiteral("ken\u00f8k")),
                    QStringLiteral("https://open.spotify.com/artist/4tGnFjmjmMdZZh7NxWjNaw"));
  links.save();

  MainWindow window;
  window.resize(1200, 750);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *table = window.findChild<TrackTable *>(QStringLiteral("trackTable"));
  QVERIFY(table);
  table->setColumnHidden(TrackModel::ColArtistCircles, false);
  table->setColumnWidth(TrackModel::ColArtistCircles, 90);
  QApplication::processEvents();

  int rowA = -1;
  for (int r = 0; r < table->model()->rowCount(); ++r) {
    if (table->model()->index(r, TrackModel::ColPath).data(TrackModel::FilePathRole).toString() ==
        m_songA) {
      rowA = r;
      break;
    }
  }
  QVERIFY(rowA >= 0);
  const QModelIndex artistIdx = table->model()->index(rowA, TrackModel::ColArtistCircles);
  const QRect cellRect = table->visualRect(artistIdx);
  const QList<TrackTable::ArtistCircleTarget> targets = TrackTable::artistTargetsForCell(
      cellRect, QStringLiteral("ken\u00f8k; Missing Artist"),
      [](const QString &name) -> TrackTable::ArtistLinkInfo {
        if (spotifyArtistKey(name) == QStringLiteral("ken\u00f8k")) {
          return {QStringLiteral("https://open.spotify.com/artist/4tGnFjmjmMdZZh7NxWjNaw")};
        }
        return {};
      });
  QCOMPARE(targets.size(), 2);
  QVERIFY(!targets.at(0).isAddButton);
  QVERIFY(targets.at(1).isAddButton);

  QStringList menuActions;
  QTimer::singleShot(0, &window, [&]() {
    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!menu) {
      menu = window.findChild<QMenu *>();
    }
    if (!menu) {
      return;
    }
    for (QAction *action : menu->actions()) {
      if (!action->isSeparator()) {
        menuActions.append(action->text());
      }
    }
    menu->close();
  });
  QVERIFY(QMetaObject::invokeMethod(&window, "onTrackContextMenu", Qt::DirectConnection,
                                    Q_ARG(QPoint, targets.at(0).rect.center())));
  QVERIFY(menuActions.contains(QStringLiteral("Change ken\u00f8k spotify artist URL")));
  QVERIFY(menuActions.contains(QStringLiteral("Alias for...")));

  QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier,
                    targets.at(1).rect.center());
  auto *popover = window.findChild<CommonUi::PopoverCard *>(QStringLiteral("artistLinkPopover"));
  QVERIFY(popover);
  QVERIFY(popover->isVisible());
  auto *popoverList = popover->findChild<QListWidget *>(QStringLiteral("artistLinkPopoverList"));
  QVERIFY(popoverList);
  QCOMPARE(popoverList->count(), 1);
  QCOMPARE(popoverList->item(0)->text(), QStringLiteral("Missing Artist"));

  // Hovering an avatar while the popover is open must not open the artist hint
  // over it, and must leave the popover alone.
  QTest::mouseMove(table->viewport(), targets.at(0).rect.center());
  QTest::qWait(600);
  QVERIFY(!table->isArtistHintVisible());
  QVERIFY(popover->isVisible());
  popover->close();
}

void PlayQueueTest::testSingleArtistTextColumnUsesTrackContextMenu() {
  resetMachineConfig();
  QVERIFY(TagReader::writeMetadata(m_songA, QStringLiteral("Song A"),
                                   QStringLiteral("Example Artist"), QStringLiteral("Album"),
                                   QString(), 2024, 1));

  MainWindow window;
  window.resize(1200, 750);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  auto *table = window.findChild<TrackTable *>(QStringLiteral("trackTable"));
  QVERIFY(table);
  int rowA = -1;
  for (int r = 0; r < table->model()->rowCount(); ++r) {
    if (table->model()->index(r, TrackModel::ColPath).data(TrackModel::FilePathRole).toString() ==
        m_songA) {
      rowA = r;
      break;
    }
  }
  QVERIFY(rowA >= 0);
  table->scrollTo(table->model()->index(rowA, TrackModel::ColArtist));
  QApplication::processEvents();

  const auto captureMenu = [&](int column) {
    QStringList actions;
    QTimer::singleShot(0, &window, [&]() {
      auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
      if (!menu) {
        menu = window.findChild<QMenu *>();
      }
      if (!menu) {
        return;
      }
      for (QAction *action : menu->actions()) {
        if (!action->isSeparator()) {
          actions.append(action->text());
        }
      }
      menu->close();
    });
    const QModelIndex index = table->model()->index(rowA, column);
    const bool invoked = QMetaObject::invokeMethod(&window, "onTrackContextMenu",
                                                   Qt::DirectConnection,
                                                   Q_ARG(QPoint, table->visualRect(index).center()));
    if (!invoked) {
      return QStringList();
    }
    return actions;
  };

  const QStringList titleMenu = captureMenu(TrackModel::ColTitle);
  const QStringList artistMenu = captureMenu(TrackModel::ColArtist);
  QVERIFY(titleMenu.contains(QStringLiteral("Play")));
  QVERIFY(titleMenu.contains(QStringLiteral("Edit Tags...")));
  QVERIFY(titleMenu.contains(QStringLiteral("Alias for...")));
  QCOMPARE(artistMenu, titleMenu);
  QVERIFY(!artistMenu.contains(
      QStringLiteral("Change Example Artist spotify artist URL")));
}

void PlayQueueTest::testArtistAliasDialogUsesLibraryArtistsAndFilters() {
  resetMachineConfig();
  const PlayerConfig previousConfig = PlayerConfig::load();
  auto restoreConfig = qScopeGuard([&]() { previousConfig.save(); });
  const ArtistLinksConfig linksBefore = ArtistLinksConfig::load();

  QTemporaryDir aliasTemp;
  QVERIFY(aliasTemp.isValid());
  const QString hiddenDir = aliasTemp.filePath(QStringLiteral("hidden"));
  const QString ignoredDir = aliasTemp.filePath(QStringLiteral("ignored"));
  QVERIFY(QDir().mkpath(hiddenDir));
  QVERIFY(QDir().mkpath(ignoredDir));
  const QString hiddenSong = QDir(hiddenDir).filePath(QStringLiteral("hidden.mp3"));
  const QString ignoredSong = QDir(ignoredDir).filePath(QStringLiteral("ignored.mp3"));
  QVERIFY(writeFile(hiddenSong, mp3Frames()));
  QVERIFY(writeFile(ignoredSong, mp3Frames()));
  QVERIFY(TagReader::writeMetadata(hiddenSong, QStringLiteral("Hidden Song"),
                                   QStringLiteral("Hidden Only Artist"), QStringLiteral("Album"),
                                   QString(), 2024, 1));
  QVERIFY(TagReader::writeMetadata(ignoredSong, QStringLiteral("Ignored Song"),
                                   QStringLiteral("Ignored Artist"), QStringLiteral("Album"),
                                   QString(), 2024, 1));
  QVERIFY(TagReader::writeMetadata(m_songA, QStringLiteral("Song A"),
                                   QStringLiteral("Примерный Артист"), QStringLiteral("Album"),
                                   QString(), 2024, 1));
  QVERIFY(TagReader::writeMetadata(m_songB, QStringLiteral("Song B"),
                                   QStringLiteral("Example Artist"), QStringLiteral("Album"),
                                   QString(), 2024, 2));
  QVERIFY(TagReader::writeMetadata(m_songC, QStringLiteral("Song C"),
                                   QStringLiteral("Other Artist"), QStringLiteral("Album"),
                                   QString(), 2024, 3));

  PlayerConfig cfg = previousConfig;
  cfg.musicFolders = {m_musicDir};
  cfg.hiddenFolders = {hiddenDir};
  cfg.ignoredFolders = {ignoredDir};
  cfg.artistAliases.clear();
  cfg.save();
  QVERIFY(!linksBefore.urls.contains(spotifyArtistKey(QStringLiteral("Example Artist"))));

  MainWindow window;
  window.resize(1200, 750);
  window.show();
  QVERIFY(QTest::qWaitForWindowExposed(&window));

  const QStringList libraryArtists = window.libraryArtistNames();
  QVERIFY(libraryArtists.contains(QStringLiteral("Example Artist")));
  QVERIFY(libraryArtists.contains(QStringLiteral("Hidden Only Artist")));
  QVERIFY(libraryArtists.contains(QStringLiteral("Примерный Артист")));
  QVERIFY(!libraryArtists.contains(QStringLiteral("Ignored Artist")));

  auto *table = window.findChild<TrackTable *>(QStringLiteral("trackTable"));
  QVERIFY(table);
  int rowA = -1;
  for (int row = 0; row < table->model()->rowCount(); ++row) {
    if (table->model()->index(row, TrackModel::ColPath).data(TrackModel::FilePathRole).toString() ==
        m_songA) {
      rowA = row;
      break;
    }
  }
  QVERIFY(rowA >= 0);
  const QModelIndex artistIndex = table->model()->index(rowA, TrackModel::ColArtist);
  table->scrollTo(artistIndex);
  QApplication::processEvents();

  QStringList menuActions;
  QTimer::singleShot(0, &window, [&]() {
    auto *menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
    if (!menu) {
      menu = window.findChild<QMenu *>();
    }
    if (!menu) {
      return;
    }
    for (QAction *action : menu->actions()) {
      if (!action->isSeparator()) {
        menuActions.append(action->text());
      }
    }
    menu->close();
  });
  QVERIFY(QMetaObject::invokeMethod(&window, "onTrackContextMenu", Qt::DirectConnection,
                                    Q_ARG(QPoint, table->visualRect(artistIndex).center())));
  QVERIFY(menuActions.contains(QStringLiteral("Alias for...")));

  QStringList dialogArtists;
  bool saveClicked = false;
  QTimer::singleShot(0, &window, [&]() {
    auto *dialog = qobject_cast<ArtistAliasDialog *>(QApplication::activeModalWidget());
    if (!dialog) {
      return;
    }
    auto *list = dialog->findChild<QListWidget *>(QStringLiteral("aliasArtistList"));
    if (!list) {
      return;
    }
    for (int index = 0; index < list->count(); ++index) {
      dialogArtists.append(list->item(index)->text());
    }
    const QList<QListWidgetItem *> matches =
        list->findItems(QStringLiteral("Example Artist"), Qt::MatchExactly);
    if (matches.isEmpty()) {
      return;
    }
    list->setCurrentItem(matches.first());
    auto *saveButton = dialog->findChild<QPushButton *>(QStringLiteral("saveArtistAliasButton"));
    if (!saveButton) {
      return;
    }
    saveClicked = true;
    saveButton->click();
  });
  window.onAliasArtistSelected(QStringLiteral("Примерный Артист"));
  QVERIFY(saveClicked);
  QVERIFY(dialogArtists.contains(QStringLiteral("Example Artist")));
  QVERIFY(dialogArtists.contains(QStringLiteral("Hidden Only Artist")));
  QVERIFY(!dialogArtists.contains(QStringLiteral("Ignored Artist")));
  QVERIFY(!dialogArtists.contains(QStringLiteral("Примерный Артист")));

  const PlayerConfig saved = PlayerConfig::load();
  QCOMPARE(saved.artistAliases.value(spotifyArtistKey(QStringLiteral("Примерный Артист"))),
           QStringLiteral("Example Artist"));

  window.setPlasmoidSearchQuery(QStringLiteral("author:\"Example Artist\""));
  QCOMPARE(table->model()->rowCount(), 2);
  QStringList filteredPaths;
  for (int row = 0; row < table->model()->rowCount(); ++row) {
    filteredPaths.append(table->model()
                             ->index(row, TrackModel::ColPath)
                             .data(TrackModel::FilePathRole)
                             .toString());
  }
  QVERIFY(filteredPaths.contains(m_songA));
  QVERIFY(filteredPaths.contains(m_songB));

  const QJsonArray plasmoidRows =
      QJsonDocument::fromJson(
          window.plasmoidTracksJson(window.currentPlaylistName()).toUtf8())
          .array();
  QStringList plasmoidTitles;
  for (const QJsonValue &value : plasmoidRows) {
    plasmoidTitles.append(value.toObject().value(QStringLiteral("t")).toString());
  }
  QCOMPARE(plasmoidRows.size(), 2);
  QVERIFY(plasmoidTitles.contains(QStringLiteral("Song A")));
  QVERIFY(plasmoidTitles.contains(QStringLiteral("Song B")));

  window.setPlasmoidSearchQuery(QStringLiteral("author:\"Примерный Артист\""));
  QCOMPARE(table->model()->rowCount(), 2);
  window.setPlasmoidSearchQuery(QString());
}

void PlayQueueTest::testArtistLinkClickFiltersByAuthor() {
  resetMachineConfig();
  QVERIFY(TagReader::writeMetadata(m_songA, QStringLiteral("Song A"),
                                   QStringLiteral("Led Zeppelin"), QStringLiteral("Album"),
                                   QString(), 2024, 1));

  MainWindow window;
  auto *table = window.findChild<TrackTable *>(QStringLiteral("trackTable"));
  QVERIFY(table);
  auto *search = window.findChild<CommonUi::SearchBar *>(QStringLiteral("searchEdit"));
  QVERIFY(search);
  QCOMPARE(table->model()->rowCount(), 3);

  // TrackViewTest covers turning a click on the artist circle into this signal;
  // emitting it here puts MainWindow's own wiring under test.
  emit table->artistLinkClicked(
      QStringLiteral("Led Zeppelin"),
      QStringLiteral("https://open.spotify.com/artist/36QJpDe2go2KgaRleHCDTp"));

  QCOMPARE(search->text(), QStringLiteral("author:\"Led Zeppelin\""));
  QCOMPARE(table->model()->rowCount(), 1);
  QCOMPARE(table->model()
               ->index(0, TrackModel::ColPath)
               .data(TrackModel::FilePathRole)
               .toString(),
           m_songA);
}

void PlayQueueTest::testSpotifyPreviewStopsMainPlayback() {
  resetMachineConfig();
  const QString trackPath = QDir(m_musicDir).filePath(QStringLiteral("spotify-preview.mp3"));
  auto removeTrack = qScopeGuard([&]() { QFile::remove(trackPath); });
  QVERIFY(writeFile(trackPath, mp3Frames()));
  QVERIFY(TagReader::writeMetadata(trackPath, QStringLiteral("Preview Track"),
                                   QStringLiteral("Preview Artist"), QString(), QString(), 0, 0));
  ArtistLinksConfig links;
  links.urls.insert(spotifyArtistKey(QStringLiteral("Preview Artist")),
                    QStringLiteral("https://open.spotify.com/artist/0123456789abcdefghijkl"));
  links.save();

  MainWindow window;
  window.playTrackByPath(m_songA);
  QCOMPARE(window.audioEngine()->state(), PlaybackState::Playing);

  bool clickedPlay = false;
  bool previewVisible = false;
  bool separateEngine = false;
  bool mainStopped = false;
  QString previewPath;
  QString previewTitle;
  QTimer poll;
  poll.setInterval(10);
  QObject::connect(&poll, &QTimer::timeout, &window, [&]() {
    auto *dialog = qobject_cast<SettingsDialog *>(QApplication::activeModalWidget());
    if (!dialog) {
      return;
    }
    if (auto *tabs = dialog->findChild<QTabWidget *>()) {
      for (int index = 0; index < tabs->count(); ++index) {
        if (tabs->tabText(index).contains(QStringLiteral("Spotify"))) {
          tabs->setCurrentIndex(index);
          break;
        }
      }
      QApplication::processEvents();
    }
    auto *table =
        dialog->findChild<CommonUi::TableWidget *>(QStringLiteral("spotifyArtistsTable"));
    if (!table || table->rowCount() == 0) {
      return;
    }
    QPushButton *playButton = nullptr;
    for (int row = 0; row < table->rowCount(); ++row) {
      if (table->item(row, 1) && table->item(row, 1)->text() == QStringLiteral("Preview Artist")) {
        if (QWidget *cell = table->cellWidget(row, 2)) {
          playButton = cell->findChild<QPushButton *>(QStringLiteral("spotifySongPlayButton"));
        }
        break;
      }
    }
    if (!playButton) {
      return;
    }
    poll.stop();
    clickedPlay = true;
    playButton->click();
    mainStopped = window.audioEngine()->state() == PlaybackState::Stopped;
    auto *previewAudio =
        dialog->findChild<CommonUi::AudioEngine *>(QStringLiteral("spotifyPreviewAudio"));
    separateEngine = previewAudio && previewAudio != window.audioEngine();
    previewPath = previewAudio ? previewAudio->currentFilePath() : QString();
    auto *titleLabel = dialog->findChild<QLabel *>(QStringLiteral("spotifyPreviewTitle"));
    previewTitle = titleLabel ? titleLabel->text() : QString();
    auto *previewPlayer = dialog->findChild<QWidget *>(QStringLiteral("spotifyPreviewPlayer"));
    previewVisible = previewPlayer && !previewPlayer->isHidden();
    dialog->reject();
  });
  poll.start();
  window.onSettingsClicked();
  poll.stop();

  QVERIFY(clickedPlay);
  QVERIFY(mainStopped);
  QVERIFY(separateEngine);
  QVERIFY(previewVisible);
  QCOMPARE(previewPath, trackPath);
  QCOMPARE(previewTitle, QStringLiteral("Preview Track"));
  removeTrack.dismiss();
  QVERIFY(QFile::remove(trackPath));
}

QTEST_MAIN(PlayQueueTest)
#include "play_queue_test.moc"
