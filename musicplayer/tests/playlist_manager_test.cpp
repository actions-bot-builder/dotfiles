#include "models/library_filter_proxy.h"
#include "models/playlist_manager.h"
#include "models/track_model.h"
#include "playlist/xspf_handler.h"
#include <common-qt/file_mtime_guard.h>
#include <common-qt/theme.h>
#include <common-qt/widgets.h>
#include <QtTest>
#include "support/playlist_test_support.h"

using namespace musicplayer_test;

/// Playlist storage, shared sync, imports and reordering.
class PlaylistManagerTest : public QObject {
  Q_OBJECT

private slots:
  void initTestCase();
  void testPlaylistManagerOperations();
  void trackDurationUpdateReachesTheXspfOnlyWhenPersisted();
  void playlistEditsStayConsistentWhenSavingFails();
  void testExternalM3uIsImportedWithoutOverwrite();
  void testM3uSyncImportsDeviceChanges();
  void testM3uSyncReportsConflicts();
  void testM3uSyncAsksWithoutABaseline();
  void testM3uSyncRefusesDestructiveDeviceEdits();
  void testStaleRepoPlaylistDoesNotClobberDeviceEdits();
  void testRewrittenMtimesAreNotEdits();
  void testExportOnlyWritesTheNamedPlaylist();
  void testOverwrittenDeviceCopyIsBackedUp();
  void testSyncStateSurvivesARestart();
  void testPlaylistDedupeAndUndo();
  void damagedPlaylistSurvivesScanAndSync();
  void testPercentEncodedPlaylistName();
  void playlistWrittenByANewerBuildIsLeftUntouched();
  void renameLeavesANewerBuildsPlaylistAlone();
  void playlistWithoutAMarkerIsUpgradedOnSave();
  void deviceSyncKeepsItsLibrarySnapshotDuringRescan();
  void testPlaylistRowsShowTheLibraryFileDate();
  void testClearingSortRestoresStoredOrder();
  void testPlaylistHidesMissingTracks();
  void testTrackModelDragCarriesRowIdentities();
  void testReorderRefusesABlockThatIsNotAStoredRun();
  void testPlaylistReorderMovesStoredTracks();
  void testPlaylistReorderFollowsIdentitiesNotRows();
  void testMultiSelectionEditsOnePlaylistOnce();
  void addingAnExactSongPathAlreadyInPlaylistIsRefused();
  void testPlaylistReorderReachesTheDeviceCopy();

private:
  // The sync state and the backup copies live under the XDG directories, so no
  // test may reach the developer's real ones.
  QTemporaryDir m_xdgRoot;
};

void PlaylistManagerTest::initTestCase() {
  QVERIFY(m_xdgRoot.isValid());
  qputenv("XDG_CONFIG_HOME", QDir(m_xdgRoot.path()).filePath("config").toUtf8());
  qputenv("XDG_DATA_HOME", QDir(m_xdgRoot.path()).filePath("share").toUtf8());
}

void PlaylistManagerTest::testPlaylistManagerOperations() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());

  PlaylistManager pm;
  pm.setStorageDirectory(temp.path());

  QVERIFY(pm.createPlaylist("Favorites"));
  QCOMPARE(pm.playlists().size(), 1);
  QCOMPARE(pm.playlists().first().name, QStringLiteral("Favorites"));

  TrackItem t;
  t.filePath = "/music/fav.mp3";
  t.title = "Favorite Song";

  QVERIFY(pm.addTrackToPlaylist("Favorites", t));
  QVERIFY(pm.isTrackInAnyPlaylist("/music/fav.mp3"));

  TrackItem second;
  second.filePath = "/music/second.mp3";
  second.title = "Second Song";
  QVERIFY(pm.addTrackToPlaylist("Favorites", second));
  QCOMPARE(pm.getPlaylist("Favorites")->tracks.first().filePath, t.filePath);
  QCOMPARE(pm.getPlaylist("Favorites")->tracks.last().filePath, second.filePath);

  QVERIFY(pm.removeTrackFromPlaylist("Favorites", "/music/fav.mp3"));
  QVERIFY(!pm.isTrackInAnyPlaylist("/music/fav.mp3"));

  QVERIFY(pm.deletePlaylist("Favorites"));
  QCOMPARE(pm.playlists().size(), 0);
}

void PlaylistManagerTest::trackDurationUpdateReachesTheXspfOnlyWhenPersisted() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  PlaylistManager pm;
  pm.setStorageDirectory(temp.path());
  QVERIFY(pm.createPlaylist(QStringLiteral("Favorites")));
  QVERIFY(pm.createPlaylist(QStringLiteral("Other")));

  TrackItem trimmed;
  trimmed.filePath = QStringLiteral("/music/trimmed.mp3");
  trimmed.title = QStringLiteral("Trimmed");
  trimmed.durationMs = 210000;
  QVERIFY(pm.addTrackToPlaylist(QStringLiteral("Favorites"), trimmed));

  TrackItem untouched;
  untouched.filePath = QStringLiteral("/music/untouched.mp3");
  untouched.title = QStringLiteral("Untouched");
  untouched.durationMs = 90000;
  QVERIFY(pm.addTrackToPlaylist(QStringLiteral("Other"), untouched));

  const QString playlistPath = pm.getPlaylist(QStringLiteral("Favorites"))->filePath;
  const QString otherPath = pm.getPlaylist(QStringLiteral("Other"))->filePath;
  QVERIFY(fileText(playlistPath).contains(QStringLiteral("<duration>210000</duration>")));
  const QByteArray otherBefore = readAllBytes(otherPath);

  QSignalSpy changedSpy(&pm, &PlaylistManager::playlistsChanged);
  // A preview (an unsaved edit or a playing temp file) only updates memory.
  pm.updateTrackDuration(trimmed.filePath, 180000);
  QCOMPARE(pm.getPlaylist(QStringLiteral("Favorites"))->tracks.first().durationMs, 180000);
  QVERIFY(fileText(playlistPath).contains(QStringLiteral("<duration>210000</duration>")));

  // Saving the edit writes the duration even though memory already matches:
  // the XSPF is what the export and the other checkout read.
  pm.updateTrackDuration(trimmed.filePath, 180000, true);
  QVERIFY(fileText(playlistPath).contains(QStringLiteral("<duration>180000</duration>")));
  const auto reread = XspfHandler::readPlaylist(playlistPath);
  QVERIFY(reread);
  QCOMPARE(reread->first().durationMs, 180000);
  QCOMPARE(readAllBytes(otherPath), otherBefore);
  QCOMPARE(changedSpy.count(), 0);
}

void PlaylistManagerTest::playlistEditsStayConsistentWhenSavingFails() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());

  PlaylistManager pm;
  pm.setStorageDirectory(temp.path());
  QVERIFY(pm.createPlaylist(QStringLiteral("Favorites")));
  TrackItem existing;
  existing.filePath = QStringLiteral("/music/existing.mp3");
  existing.title = QStringLiteral("Existing");
  QVERIFY(pm.addTrackToPlaylist(QStringLiteral("Favorites"), existing));

  const QString playlistPath = pm.getPlaylist(QStringLiteral("Favorites"))->filePath;
  QVERIFY(QFile::remove(playlistPath));
  QVERIFY(QDir().mkdir(playlistPath));

  QSignalSpy changedSpy(&pm, &PlaylistManager::playlistsChanged);
  const int undoCountBefore = pm.undoStack()->count();
  TrackItem incoming;
  incoming.filePath = QStringLiteral("/music/incoming.mp3");
  incoming.title = QStringLiteral("Incoming");

  // A failed save must not report success or expose a phantom track in memory.
  QVERIFY(!pm.addTrackToPlaylist(QStringLiteral("Favorites"), incoming));
  QCOMPARE(pm.getPlaylist(QStringLiteral("Favorites"))->tracks.size(), 1);
  QCOMPARE(pm.getPlaylist(QStringLiteral("Favorites"))->tracks.first().filePath,
           existing.filePath);
  QVERIFY(!pm.isTrackInAnyPlaylist(incoming.filePath));

  // The same invariant applies to removals: keep the in-memory row and don't
  // create an undo step when the durable edit could not be written.
  QVERIFY(!pm.removeTrackFromPlaylist(QStringLiteral("Favorites"), existing.filePath));
  QCOMPARE(pm.getPlaylist(QStringLiteral("Favorites"))->tracks.size(), 1);
  QVERIFY(pm.isTrackInAnyPlaylist(existing.filePath));
  QCOMPARE(pm.undoStack()->count(), undoCountBefore);
  QCOMPARE(changedSpy.count(), 0);

  // Duplicate cleanup also uses the same durable-edit path and must not claim
  // that duplicates were removed when the replacement cannot be saved.
  const QString duplicateStorage = temp.filePath(QStringLiteral("duplicate-playlists"));
  QVERIFY(QDir().mkpath(duplicateStorage));
  const QString duplicatePath = QDir(duplicateStorage).filePath(QStringLiteral("Mix.xspf"));
  const TrackItem duplicate = existing;
  QVERIFY(XspfHandler::writePlaylist(duplicatePath, QStringLiteral("Mix"),
                                    {duplicate, duplicate}));
  PlaylistManager duplicateManager;
  duplicateManager.setStorageDirectory(duplicateStorage);
  duplicateManager.scanPlaylists();
  QCOMPARE(duplicateManager.duplicateTrackCount(QStringLiteral("Mix")), 1);
  QVERIFY(QFile::remove(duplicatePath));
  QVERIFY(QDir().mkdir(duplicatePath));
  const int duplicateUndoCount = duplicateManager.undoStack()->count();
  QCOMPARE(duplicateManager.removeDuplicateTracks(QStringLiteral("Mix")), 0);
  QCOMPARE(duplicateManager.duplicateTrackCount(QStringLiteral("Mix")), 1);
  QCOMPARE(duplicateManager.undoStack()->count(), duplicateUndoCount);
}

void PlaylistManagerTest::testExternalM3uIsImportedWithoutOverwrite() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  const QByteArray oldHome = qgetenv("HOME");
  qputenv("HOME", temp.path().toUtf8());

  const QString m3uPath = temp.filePath("Mobile Mix.m3u8");
  {
    QFile m3u(m3uPath);
    QVERIFY(m3u.open(QIODevice::WriteOnly | QIODevice::Text));
    m3u.write("#EXTM3U\n/music/from-device.mp3\n");
  }

  PlaylistManager pm;
  pm.setStorageDirectory(temp.path());
  pm.scanPlaylists();

  const PlaylistData *imported = pm.getPlaylist("Mobile Mix");
  QVERIFY(imported);
  QCOMPARE(imported->tracks.size(), 1);
  QCOMPARE(imported->filePath, temp.filePath("Mobile Mix.xspf"));
  QVERIFY(QFile::exists(imported->filePath));

  TrackItem extra;
  extra.filePath = "/music/added-here.mp3";
  QVERIFY(pm.addTrackToPlaylist("Mobile Mix", extra));

  // The synced M3U remains the device's file; edits go to the internal XSPF.
  QFile m3u(m3uPath);
  QVERIFY(m3u.open(QIODevice::ReadOnly | QIODevice::Text));
  const QByteArray original = m3u.readAll();
  QVERIFY(original.startsWith("#EXTM3U"));
  QVERIFY(!original.contains("<playlist"));

  qputenv("HOME", oldHome);
}

void PlaylistManagerTest::testM3uSyncImportsDeviceChanges() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  useTempXdgDirs(temp.path());

  PlaylistManager pm;
  pm.setStorageDirectory(temp.filePath("playlists"));
  pm.setExportDirectory(temp.filePath("export"));
  pm.setExportRelative(false);

  QVERIFY(pm.createPlaylist("Mix"));
  TrackItem a;
  a.filePath = "/music/a.mp3";
  a.title = "A";
  QVERIFY(pm.addTrackToPlaylist("Mix", a));

  const QString xspfPath = pm.getPlaylist("Mix")->filePath;
  const qint64 t0 = QDateTime::currentMSecsSinceEpoch() - 60000;
  QVERIFY(setFileMtime(xspfPath, t0));
  QVERIFY(pm.exportPlaylistM3u8("Mix"));

  const QString m3uPath = temp.filePath("export/Mix.m3u8");
  QVERIFY(QFile::exists(m3uPath));
  QVERIFY(appendLine(m3uPath, QStringLiteral("/music/device-added.mp3")));
  QVERIFY(setFileMtime(m3uPath, t0 + 5000));

  const QList<PlaylistSyncChange> conflicts = pm.syncWithM3u8();
  QVERIFY(conflicts.isEmpty());
  const PlaylistData *pl = pm.getPlaylist("Mix");
  QVERIFY(pl);
  QCOMPARE(pl->tracks.size(), 2);
  QCOMPARE(pl->tracks[1].filePath, QStringLiteral("/music/device-added.mp3"));
}

void PlaylistManagerTest::testM3uSyncReportsConflicts() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());
  useTempXdgDirs(temp.path());

  PlaylistManager pm;
  pm.setStorageDirectory(temp.filePath("playlists"));
  pm.setExportDirectory(temp.filePath("export"));
  pm.setExportRelative(false);

  QVERIFY(pm.createPlaylist("Mix"));
  TrackItem a;
  a.filePath = "/music/a.mp3";
  a.title = "A";
  QVERIFY(pm.addTrackToPlaylist("Mix", a));

  const QString xspfPath = pm.getPlaylist("Mix")->filePath;
  const qint64 t0 = QDateTime::currentMSecsSinceEpoch() - 60000;
  QVERIFY(setFileMtime(xspfPath, t0));
  QVERIFY(pm.exportPlaylistM3u8("Mix"));

  const QString m3uPath = temp.filePath("export/Mix.m3u8");
  QVERIFY(appendLine(m3uPath, QStringLiteral("/music/device-added.mp3")));
  const qint64 changedAt = t0 + 5000;
  QVERIFY(setFileMtime(m3uPath, changedAt));

  TrackItem localAdded;
  localAdded.filePath = "/music/local-added.mp3";
  localAdded.title = "Local";
  QVERIFY(pm.addTrackToPlaylist("Mix", localAdded));
  QVERIFY(setFileMtime(xspfPath, changedAt));

  const QList<PlaylistSyncChange> conflicts = pm.syncWithM3u8();
  QCOMPARE(conflicts.size(), 1);
  QCOMPARE(conflicts.first().playlistName, QStringLiteral("Mix"));
  QCOMPARE(conflicts.first().added.size(), 1);
  QCOMPARE(conflicts.first().added.first().filePath, QStringLiteral("/music/device-added.mp3"));
  QCOMPARE(conflicts.first().removed.size(), 1);
  QCOMPARE(conflicts.first().removed.first().filePath, QStringLiteral("/music/local-added.mp3"));

  // Applying the device change removes the local addition and adds the device
  // track, then writes the merged state back to the M3U8.
  QVERIFY(pm.applyExternalChanges(conflicts));
  const PlaylistData *pl = pm.getPlaylist("Mix");
  QVERIFY(pl);
  QCOMPARE(pl->tracks.size(), 2);
  QCOMPARE(pl->tracks[0].filePath, QStringLiteral("/music/a.mp3"));
  QCOMPARE(pl->tracks[1].filePath, QStringLiteral("/music/device-added.mp3"));

  QFile m3u(m3uPath);
  QVERIFY(m3u.open(QIODevice::ReadOnly | QIODevice::Text));
  const QString contents = m3u.readAll();
  QVERIFY(contents.contains(QStringLiteral("/music/device-added.mp3")));
  QVERIFY(!contents.contains(QStringLiteral("/music/local-added.mp3")));
}

void PlaylistManagerTest::testM3uSyncAsksWithoutABaseline() {
  SyncFixture fx;

  const TrackItem a = makeTrack(QStringLiteral("/music/a.mp3"), QStringLiteral("A"));
  const TrackItem b = makeTrack(QStringLiteral("/music/b.mp3"), QStringLiteral("B"));
  QVERIFY(XspfHandler::writePlaylist(fx.xspfPath("Mix"), "Mix", {a, b}));
  QVERIFY(writeText(fx.m3uPath("Mix"), "#EXTM3U\n/music/a.mp3\n/music/device-only.mp3\n"));
  fx.manager.scanPlaylists();

  const QByteArray xspfBefore = readAllBytes(fx.xspfPath("Mix"));
  const QByteArray m3uBefore = readAllBytes(fx.m3uPath("Mix"));

  // Nothing has ever been synced, so neither hash can be compared with a
  // baseline: the divergence is reported and both files stay untouched.
  const QList<PlaylistSyncChange> conflicts = fx.manager.syncWithM3u8();
  QCOMPARE(conflicts.size(), 1);
  QCOMPARE(conflicts.first().playlistName, QStringLiteral("Mix"));
  QCOMPARE(conflicts.first().added.size(), 1);
  QCOMPARE(conflicts.first().removed.size(), 1);
  QVERIFY(!conflicts.first().externalDigest.isEmpty());
  QVERIFY(!conflicts.first().internalDigest.isEmpty());

  QCOMPARE(readAllBytes(fx.xspfPath("Mix")), xspfBefore);
  QCOMPARE(readAllBytes(fx.m3uPath("Mix")), m3uBefore);
}

void PlaylistManagerTest::testM3uSyncRefusesDestructiveDeviceEdits() {
  SyncFixture fx;

  QVERIFY(fx.manager.createPlaylist("Mix"));
  const QStringList paths = {QStringLiteral("/music/a.mp3"), QStringLiteral("/music/b.mp3"),
                             QStringLiteral("/music/c.mp3"), QStringLiteral("/music/d.mp3")};
  for (const QString &path : paths) {
    QVERIFY(fx.manager.addTrackToPlaylist("Mix", makeTrack(path, path)));
  }
  QVERIFY(fx.manager.exportPlaylistM3u8("Mix"));

  const QByteArray xspfBefore = readAllBytes(fx.xspfPath("Mix"));

  // Three of four tracks gone: this is what a partial Box download or a player
  // that rewrote a list it could not read looks like, not like an edit.
  QVERIFY(writeText(fx.m3uPath("Mix"), "#EXTM3U\n/music/a.mp3\n/music/device-only.mp3\n"));
  QList<PlaylistSyncChange> conflicts = fx.manager.syncWithM3u8();
  QCOMPARE(conflicts.size(), 1);
  QCOMPARE(conflicts.first().removed.size(), 3);
  QCOMPARE(readAllBytes(fx.xspfPath("Mix")), xspfBefore);

  // An emptied shared copy cannot delete the internal playlist either.
  QVERIFY(writeText(fx.m3uPath("Mix"), "#EXTM3U\n"));
  conflicts = fx.manager.syncWithM3u8();
  QCOMPARE(conflicts.size(), 1);
  QCOMPARE(readAllBytes(fx.xspfPath("Mix")), xspfBefore);
}

void PlaylistManagerTest::testStaleRepoPlaylistDoesNotClobberDeviceEdits() {
  SyncFixture fx;

  const TrackItem a = makeTrack(QStringLiteral("/music/a.mp3"), QStringLiteral("A"));
  const TrackItem b = makeTrack(QStringLiteral("/music/b.mp3"), QStringLiteral("B"));
  QVERIFY(fx.manager.createPlaylist("Mix"));
  QVERIFY(fx.manager.addTrackToPlaylist("Mix", a));
  QVERIFY(fx.manager.addTrackToPlaylist("Mix", b));
  QVERIFY(fx.manager.exportPlaylistM3u8("Mix"));

  // Added on the device while out and about, then synced here through Box.
  QVERIFY(appendLine(fx.m3uPath("Mix"), QStringLiteral("/music/device-added.mp3")));

  // dotfiles-sync still holds the playlist as it was before B existed, and a
  // pull writes it back with a fresh timestamp.
  QVERIFY(XspfHandler::writePlaylist(fx.xspfPath("Mix"), "Mix", {a}));
  fx.manager.scanPlaylists();

  const QByteArray m3uBefore = readAllBytes(fx.m3uPath("Mix"));
  const QByteArray xspfBefore = readAllBytes(fx.xspfPath("Mix"));

  const QList<PlaylistSyncChange> conflicts = fx.manager.syncWithM3u8();
  QCOMPARE(conflicts.size(), 1);
  // From the old repo copy's point of view the device list gained B back and the
  // device-only track; nothing was removed, so answering adopts both.
  QCOMPARE(conflicts.first().added.size(), 2);
  QVERIFY(conflicts.first().removed.isEmpty());

  // The newer shared copy is not overwritten by the older repo playlist, and the
  // repo playlist is not silently rewritten from it either: the user decides.
  QCOMPARE(readAllBytes(fx.m3uPath("Mix")), m3uBefore);
  QVERIFY(fileText(fx.m3uPath("Mix")).contains(QStringLiteral("/music/device-added.mp3")));
  QCOMPARE(readAllBytes(fx.xspfPath("Mix")), xspfBefore);
}

void PlaylistManagerTest::testRewrittenMtimesAreNotEdits() {
  SyncFixture fx;

  QVERIFY(fx.manager.createPlaylist("Mix"));
  QVERIFY(fx.manager.addTrackToPlaylist(
      "Mix", makeTrack(QStringLiteral("/music/a.mp3"), QStringLiteral("A"))));
  QVERIFY(fx.manager.exportPlaylistM3u8("Mix"));
  QVERIFY(fx.manager.syncWithM3u8().isEmpty());

  const QByteArray m3uBefore = readAllBytes(fx.m3uPath("Mix"));
  const qint64 stamped = QDateTime::currentMSecsSinceEpoch() - 3600000;
  QVERIFY(setFileMtime(fx.m3uPath("Mix"), stamped));

  // A git checkout (or a Box copy) touching timestamps only must not read as a
  // local edit: the old mtime comparison answered it with an export that also
  // re-aligned the shared copy's timestamp.
  QVERIFY(setFileMtime(fx.xspfPath("Mix"), QDateTime::currentMSecsSinceEpoch() + 600000));

  QVERIFY(fx.manager.syncWithM3u8().isEmpty());
  QCOMPARE(readAllBytes(fx.m3uPath("Mix")), m3uBefore);
  QCOMPARE(QFileInfo(fx.m3uPath("Mix")).lastModified().toMSecsSinceEpoch(), stamped);
  for (const QString &name : backupFileNames()) {
    QVERIFY2(!name.startsWith(QStringLiteral("Mix.m3u8.")),
             qPrintable(QStringLiteral("unexpected backup %1").arg(name)));
  }
}

void PlaylistManagerTest::testExportOnlyWritesTheNamedPlaylist() {
  SyncFixture fx;

  for (const QString &name : {QStringLiteral("Mix"), QStringLiteral("Other")}) {
    QVERIFY(fx.manager.createPlaylist(name));
    QVERIFY(fx.manager.addTrackToPlaylist(
        name, makeTrack(QStringLiteral("/music/%1.mp3").arg(name.toLower()), name)));
  }
  QVERIFY(fx.manager.exportPlaylistsM3u8({QStringLiteral("Mix"), QStringLiteral("Other")}));

  // The device edited both copies; answering for one must not clobber the other.
  QVERIFY(appendLine(fx.m3uPath("Mix"), QStringLiteral("/music/mix-device.mp3")));
  QVERIFY(appendLine(fx.m3uPath("Other"), QStringLiteral("/music/other-device.mp3")));
  const QByteArray otherBefore = readAllBytes(fx.m3uPath("Other"));

  QVERIFY(fx.manager.exportPlaylistM3u8("Mix"));

  QVERIFY(!fileText(fx.m3uPath("Mix")).contains(QStringLiteral("/music/mix-device.mp3")));
  QCOMPARE(readAllBytes(fx.m3uPath("Other")), otherBefore);
  QVERIFY(fileText(fx.m3uPath("Other")).contains(QStringLiteral("/music/other-device.mp3")));
}

void PlaylistManagerTest::testOverwrittenDeviceCopyIsBackedUp() {
  SyncFixture fx;

  QVERIFY(fx.manager.createPlaylist("Mix"));
  QVERIFY(fx.manager.addTrackToPlaylist(
      "Mix", makeTrack(QStringLiteral("/music/a.mp3"), QStringLiteral("A"))));
  QVERIFY(fx.manager.exportPlaylistM3u8("Mix"));

  QVERIFY(appendLine(fx.m3uPath("Mix"), QStringLiteral("/music/device-only.mp3")));
  const QByteArray deviceCopy = readAllBytes(fx.m3uPath("Mix"));
  QVERIFY(fileText(fx.m3uPath("Mix")).contains(QStringLiteral("/music/device-only.mp3")));

  // An explicit export replaces the shared copy, which has no history in Box:
  // the copy taken here is the only way to get /music/device-only.mp3 back.
  QVERIFY(fx.manager.exportPlaylistM3u8("Mix"));

  QStringList mixBackups;
  for (const QString &name : backupFileNames()) {
    if (name.startsWith(QStringLiteral("Mix.m3u8."))) {
      mixBackups.append(name);
    }
  }
  QCOMPARE(mixBackups.size(), 1);
  const QString backupPath =
      QDir(qEnvironmentVariable("XDG_DATA_HOME") + QStringLiteral("/musicplayer/playlist-backups"))
          .filePath(mixBackups.first());
  QCOMPARE(readAllBytes(backupPath), deviceCopy);
}

void PlaylistManagerTest::testSyncStateSurvivesARestart() {
  SyncFixture fx;

  QVERIFY(fx.manager.createPlaylist("Mix"));
  QVERIFY(fx.manager.addTrackToPlaylist(
      "Mix", makeTrack(QStringLiteral("/music/a.mp3"), QStringLiteral("A"))));
  QVERIFY(fx.manager.exportPlaylistM3u8("Mix"));
  QVERIFY(appendLine(fx.m3uPath("Mix"), QStringLiteral("/music/device-added.mp3")));

  QCOMPARE(fx.manager.syncWithM3u8().size(), 0);
  QCOMPARE(fx.manager.getPlaylist("Mix")->tracks.size(), 2);

  // The same files seen by a fresh process: the remembered hashes say both
  // sides agree, so nothing is asked and nothing is written.
  PlaylistManager restarted;
  restarted.setStorageDirectory(fx.storage);
  restarted.setExportDirectory(fx.exportDir);
  restarted.setExportRelative(false);
  restarted.scanPlaylists();

  const QByteArray xspfBefore = readAllBytes(fx.xspfPath("Mix"));
  const QByteArray m3uBefore = readAllBytes(fx.m3uPath("Mix"));
  QVERIFY(restarted.syncWithM3u8().isEmpty());
  QCOMPARE(restarted.getPlaylist("Mix")->tracks.size(), 2);
  QCOMPARE(readAllBytes(fx.xspfPath("Mix")), xspfBefore);
  QCOMPARE(readAllBytes(fx.m3uPath("Mix")), m3uBefore);
}

void PlaylistManagerTest::testPlaylistDedupeAndUndo() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());

  const QString xspfPath = temp.filePath("Mix.xspf");
  TrackItem a;
  a.filePath = "/music/a.mp3";
  a.title = "A";
  TrackItem b;
  b.filePath = "/music/b.mp3";
  b.title = "B";
  QVERIFY(XspfHandler::writePlaylist(xspfPath, "Mix", {a, b, a}));

  PlaylistManager pm;
  pm.setStorageDirectory(temp.path());
  pm.scanPlaylists();
  QCOMPARE(pm.getPlaylist("Mix")->tracks.size(), 3);
  QCOMPARE(pm.duplicateTrackCount("Mix"), 1);

  QCOMPARE(pm.removeDuplicateTracks("Mix"), 1);
  QCOMPARE(pm.getPlaylist("Mix")->tracks.size(), 2);
  QCOMPARE(pm.undoStack()->undoText(), QStringLiteral("Remove duplicate tracks"));

  pm.undoStack()->undo();
  QCOMPARE(pm.getPlaylist("Mix")->tracks.size(), 3);

  pm.undoStack()->redo();
  QCOMPARE(pm.getPlaylist("Mix")->tracks.size(), 2);

  // Create/delete operations participate in the same undo stack.
  QVERIFY(pm.createPlaylist("Later"));
  QVERIFY(pm.getPlaylist("Later"));
  pm.undoStack()->undo();
  QVERIFY(!pm.getPlaylist("Later"));
  QVERIFY(!QFile::exists(temp.filePath("Later.xspf")));

  // Deleting a playlist is undoable too, including its file on disk.
  QVERIFY(pm.deletePlaylist("Mix"));
  QVERIFY(!pm.getPlaylist("Mix"));
  QVERIFY(!QFile::exists(xspfPath));
  QCOMPARE(pm.undoStack()->undoText(), QStringLiteral("Delete playlist"));
  pm.undoStack()->undo();
  QVERIFY(pm.getPlaylist("Mix"));
  QVERIFY(QFile::exists(xspfPath));
  QCOMPARE(pm.getPlaylist("Mix")->tracks.size(), 2);
}

void PlaylistManagerTest::damagedPlaylistSurvivesScanAndSync() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  PlaylistManager manager;
  manager.setStorageDirectory(dir.path());
  manager.setExportDirectory(dir.filePath("device"));
  const QByteArray broken = "<playlist><trackList><track><location>song.mp3</location></track>";
  QFile local(dir.filePath("Mix.xspf"));
  QVERIFY(local.open(QIODevice::WriteOnly));
  QCOMPARE(local.write(broken), broken.size());
  local.close();
  QFile sibling(dir.filePath("Mix.m3u8"));
  QVERIFY(sibling.open(QIODevice::WriteOnly));
  QVERIFY(sibling.write("/music/other.mp3\n") > 0);
  sibling.close();
  QVERIFY(XspfHandler::writePlaylist(dir.filePath("Empty.xspf"), "Empty", {}));
  QVERIFY(QFile::copy(sibling.fileName(), dir.filePath("Other%2FMix.m3u8")));
  QVERIFY(QFile::copy(local.fileName(), dir.filePath("Other_Mix.xspf")));
  QVERIFY(QFile::link(dir.filePath("missing"), dir.filePath("Linked.xspf")));
  manager.scanPlaylists();
  QVERIFY(!manager.getPlaylist("Other/Mix"));
  QFile collision(dir.filePath("Other_Mix.xspf"));
  QVERIFY(collision.open(QIODevice::ReadOnly));
  QCOMPARE(collision.readAll(), broken);
  QVERIFY(!manager.createPlaylist("Linked"));
  QVERIFY(!QFileInfo::exists(dir.filePath("missing")));
  QVERIFY(manager.getPlaylist("Empty"));
  QVERIFY(!manager.getPlaylist("Mix"));
  QVERIFY(!manager.createPlaylist("Mix"));
  QVERIFY(!manager.renamePlaylist("Empty", "Mix"));
  QVERIFY(QFileInfo::exists(dir.filePath("Empty.xspf")));
  manager.syncWithM3u8();
  QVERIFY(local.open(QIODevice::ReadOnly));
  QCOMPARE(local.readAll(), broken);
  QVERIFY(!QFileInfo::exists(dir.filePath("device/Mix.m3u8")));
}

void PlaylistManagerTest::testPercentEncodedPlaylistName() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());

  const QString encodedPath = temp.filePath("Classical%2FMedieval.xspf");
  QVERIFY(XspfHandler::writePlaylist(encodedPath, "Classical/Medieval", {}));

  PlaylistManager pm;
  pm.setStorageDirectory(temp.path());
  pm.scanPlaylists();

  const PlaylistData *pl = pm.getPlaylist("Classical/Medieval");
  QVERIFY(pl);
  QCOMPARE(pl->filePath, encodedPath);

  // Creating a playlist with spaces keeps a proper, human-readable file name.
  QVERIFY(pm.createPlaylist("Top Mix"));
  const PlaylistData *spaced = pm.getPlaylist("Top Mix");
  QVERIFY(spaced);
  QCOMPARE(spaced->filePath, temp.filePath("Top Mix.xspf"));
}

void PlaylistManagerTest::playlistWrittenByANewerBuildIsLeftUntouched() {
  SyncFixture fx;
  QVERIFY(fx.manager.createPlaylist("Mix"));

  const int newerRevision = XspfHandler::kDataRevision + 1;
  const QByteArray future = playlistFromANewerBuild(QByteArray::number(newerRevision));
  writeWholeFile(fx.xspfPath("Mix"), future);

  fx.manager.scanPlaylists();
  const PlaylistData *loaded = fx.manager.getPlaylist("Mix");
  QVERIFY(loaded);
  QCOMPARE(loaded->dataRevision, newerRevision);
  QCOMPARE(loaded->tracks.size(), 1);

  QSignalSpy refused(&fx.manager, &PlaylistManager::playlistWriteRefused);
  const TrackItem added = makeTrack(fx.temp.filePath("b.mp3"), QStringLiteral("B"));
  QCOMPARE(fx.manager.setPlaylistMembership("Mix", {added}, true), 0);
  QCOMPARE(readAllBytes(fx.xspfPath("Mix")), future);
  QCOMPARE(refused.count(), 1);
  QCOMPARE(refused.first().at(0).toString(), QStringLiteral("Mix"));
  QCOMPARE(refused.first().at(1).toInt(), newerRevision);

  // The shared copy is built from the same truncated read.
  QVERIFY(!fx.manager.exportPlaylistM3u8("Mix"));
  QVERIFY(!QFile::exists(fx.m3uPath("Mix")));
  QCOMPARE(refused.count(), 1);

  fx.manager.scanPlaylists();
  QVERIFY(!fx.manager.exportPlaylistM3u8("Mix"));
  QCOMPARE(refused.count(), 2);
}

void PlaylistManagerTest::renameLeavesANewerBuildsPlaylistAlone() {
  SyncFixture fx;
  QVERIFY(fx.manager.createPlaylist("Mix"));

  const int newerRevision = XspfHandler::kDataRevision + 1;
  const QByteArray future = playlistFromANewerBuild(QByteArray::number(newerRevision));
  writeWholeFile(fx.xspfPath("Mix"), future);

  // Not rescanned: the file was replaced after the scan, so only reading it back
  // can stop a rename from deleting what this build cannot rewrite.
  QSignalSpy refused(&fx.manager, &PlaylistManager::playlistWriteRefused);
  QVERIFY(!fx.manager.renamePlaylist("Mix", "Renamed"));
  QCOMPARE(readAllBytes(fx.xspfPath("Mix")), future);
  QVERIFY(!QFileInfo::exists(fx.xspfPath("Renamed")));
  QVERIFY(fx.manager.getPlaylist("Mix"));
  QCOMPARE(refused.count(), 1);
  QCOMPARE(refused.first().at(1).toInt(), newerRevision);
}

void PlaylistManagerTest::playlistWithoutAMarkerIsUpgradedOnSave() {
  SyncFixture fx;
  // Predates the marker: nothing in it is unknown, so it may still be edited.
  writeWholeFile(fx.xspfPath("Mix"),
                 "<?xml version=\"1.0\"?>\n<playlist version=\"1\" "
                 "xmlns=\"http://xspf.org/ns/0/\"><title>Mix</title><trackList>"
                 "<track><location>/music/a.mp3</location><title>A</title></track>"
                 "</trackList></playlist>");
  QCOMPARE(XspfHandler::declaredDataRevision(fx.xspfPath("Mix")), 0);

  fx.manager.scanPlaylists();
  QVERIFY(fx.manager.getPlaylist("Mix"));
  QCOMPARE(fx.manager.getPlaylist("Mix")->dataRevision, 0);

  const TrackItem added = makeTrack(fx.temp.filePath("b.mp3"), QStringLiteral("B"));
  QCOMPARE(fx.manager.setPlaylistMembership("Mix", {added}, true), 1);
  QCOMPARE(XspfHandler::declaredDataRevision(fx.xspfPath("Mix")),
           XspfHandler::kDataRevision);
  QCOMPARE(fx.manager.getPlaylist("Mix")->tracks.size(), 2);
}

void PlaylistManagerTest::deviceSyncKeepsItsLibrarySnapshotDuringRescan() {
  SyncFixture fx;
  const QString raw = fx.temp.filePath("alias.flac");
  TrackItem track = makeTrack(raw, "Playlist title");
  QVERIFY(XspfHandler::writePlaylist(fx.xspfPath("Mix"), "Mix", {track}));
  track.canonicalPath = fx.temp.filePath("original.flac");
  track.title = "First scan";
  QList<TrackItem> tracks{track};
  fx.manager.setLibraryTracks(tracks);

  PlaylistManager worker;
  worker.setStorageDirectory(fx.storage);
  worker.setLibraryIndex(fx.manager.libraryIndex());
  tracks[0].title = "Second scan";
  fx.manager.setLibraryTracks(tracks);
  fx.manager.scanPlaylists();
  worker.scanPlaylists();

  QVERIFY(fx.manager.getPlaylist("Mix") && worker.getPlaylist("Mix"));
  QCOMPARE(fx.manager.getPlaylist("Mix")->tracks.value(0).title, QString("Second scan"));
  QCOMPARE(worker.getPlaylist("Mix")->tracks.value(0).title, QString("First scan"));

  // An emptied library must drop its path aliases so the XSPF wins again.
  fx.manager.setLibraryTracks({});
  fx.manager.scanPlaylists();
  QCOMPARE(fx.manager.getPlaylist("Mix")->tracks.value(0).title, QString("Playlist title"));
}

void PlaylistManagerTest::testPlaylistRowsShowTheLibraryFileDate() {
  SyncFixture fx;
  QVERIFY(fx.manager.createPlaylist("Mix"));

  TrackItem stored = makeTrack(QStringLiteral("/music/a.mp3"), QStringLiteral("A"));
  stored.canonicalPath = stored.filePath;
  QVERIFY(fx.manager.addTrackToPlaylist("Mix", stored));

  // A playlist file stores no file date, and the playlist view is built from the
  // playlist's own tracks, so the Date column stays empty unless the library
  // scan's item is carried over onto them.
  TrackItem scanned = stored;
  scanned.lastModifiedTime = 1710000000000LL;
  fx.manager.setLibraryTracks({scanned});
  fx.manager.resolveTracksInMemory();

  const PlaylistData *pl = fx.manager.getPlaylist("Mix");
  QVERIFY(pl);
  QCOMPARE(pl->tracks.size(), 1);
  QCOMPARE(pl->tracks.first().lastModifiedTime, scanned.lastModifiedTime);

  TrackModel model;
  model.setTracks(pl->tracks);
  QCOMPARE(model.data(model.index(0, TrackModel::ColDate)).toString(),
           TrackItem::formatDate(scanned.lastModifiedTime));
}

void PlaylistManagerTest::testClearingSortRestoresStoredOrder() {
  // Neither alphabetical nor by length: the order the user put the songs in, which is
  // the order the playlist stores.
  const QStringList stored = {QStringLiteral("C"), QStringLiteral("A"), QStringLiteral("B")};
  QList<TrackItem> tracks;
  for (int i = 0; i < stored.size(); ++i) {
    TrackItem track = makeTrack(QStringLiteral("/music/%1.mp3").arg(i), stored[i]);
    track.durationMs = (i + 1) * 60000;
    tracks.append(track);
  }

  TrackModel model;
  model.setTracks(tracks);
  LibraryFilterProxy proxy;
  proxy.setSourceModel(&model);
  proxy.setViewMode(LibraryFilterProxy::PlaylistView);

  auto titles = [&proxy](int row) {
    return proxy.data(proxy.index(row, TrackModel::ColTitle)).toString();
  };
  auto lengths = [&proxy](int row) {
    return proxy.data(proxy.index(row, TrackModel::ColDuration)).toString();
  };

  for (int i = 0; i < stored.size(); ++i) {
    QCOMPARE(titles(i), stored[i]);
  }

  proxy.sort(TrackModel::ColTitle, Qt::AscendingOrder);
  QCOMPARE(titles(0), QStringLiteral("A"));
  QCOMPARE(titles(2), QStringLiteral("C"));

  // Clearing the sort gives the stored order back, with the Length and Date
  // lessThan() cases still in place.
  proxy.sort(TrackModel::ColTitle, Qt::DescendingOrder);
  QCOMPARE(titles(0), QStringLiteral("C"));
  proxy.clearSort();
  for (int i = 0; i < stored.size(); ++i) {
    QCOMPARE(titles(i), stored[i]);
  }

  proxy.sort(TrackModel::ColDuration, Qt::DescendingOrder);
  QCOMPARE(lengths(0), QStringLiteral("3:00"));
  proxy.clearSort();
  QCOMPARE(lengths(0), QStringLiteral("1:00"));
  QCOMPARE(titles(0), QStringLiteral("C"));
}

void PlaylistManagerTest::testPlaylistHidesMissingTracks() {
  QTemporaryDir temp;
  QVERIFY(temp.isValid());

  TrackItem present = makeTrack(temp.filePath("present.mp3"), QStringLiteral("Present"));
  present.canonicalPath = present.filePath;
  TrackItem missing = makeTrack(temp.filePath("missing.mp3"), QStringLiteral("Missing"));
  missing.canonicalPath = missing.filePath;
  QFile presentFile(present.filePath);
  QVERIFY(presentFile.open(QIODevice::WriteOnly));
  QCOMPARE(presentFile.write("audio"), qint64(5));

  TrackModel model;
  model.setTracks({missing, present});
  LibraryFilterProxy proxy;
  proxy.setSourceModel(&model);
  proxy.setViewMode(LibraryFilterProxy::PlaylistView);

  QCOMPARE(proxy.rowCount(), 2);
  proxy.setHideMissingTracks(true);
  QCOMPARE(proxy.rowCount(), 1);
  QCOMPARE(proxy.data(proxy.index(0, TrackModel::ColTitle)).toString(), QStringLiteral("Present"));

  proxy.setHideMissingTracks(false);
  QCOMPARE(proxy.rowCount(), 2);
}

void PlaylistManagerTest::testTrackModelDragCarriesRowIdentities() {
  TrackModel model;
  TrackItem a = makeTrack(QStringLiteral("/music/a.mp3"), QStringLiteral("A"));
  a.canonicalPath = a.filePath;
  TrackItem b = makeTrack(QStringLiteral("/music/b.mp3"), QStringLiteral("B"));
  TrackItem c = makeTrack(QStringLiteral("/music/c.mp3"), QStringLiteral("C"));
  c.canonicalPath = c.filePath;
  model.setTracks({a, b, c});

  // The library has rows, but no order of its own to put back: drops and reordering are
  // disabled, but dragging items outside the app (URLs) is enabled.
  QVERIFY(!model.reorderable());
  QVERIFY(model.flags(model.index(0, TrackModel::ColTitle)) & Qt::ItemIsDragEnabled);
  QVERIFY(!(model.flags(model.index(0, TrackModel::ColTitle)) & Qt::ItemIsDropEnabled));
  QVERIFY(!model.canDropMimeData(nullptr, Qt::MoveAction, -1, -1, QModelIndex()));

  QMimeData *libData = model.mimeData({model.index(0, TrackModel::ColTitle)});
  QVERIFY(libData);
  QVERIFY(libData->hasUrls());
  QVERIFY(TrackModel::reorderPaths(libData).isEmpty());
  delete libData;

  model.setReorderable(true);
  QVERIFY(model.flags(model.index(0, TrackModel::ColTitle)) & Qt::ItemIsDragEnabled);
  QVERIFY(model.flags(model.index(0, TrackModel::ColTitle)) & Qt::ItemIsDropEnabled);

  // One row spans every column, so a drag of two rows carries two paths rather than
  // one per index.
  QMimeData *data =
      model.mimeData({model.index(1, TrackModel::ColTitle), model.index(1, TrackModel::ColArtist),
                      model.index(2, TrackModel::ColTitle)});
  QVERIFY(data);
  const QStringList expected{QStringLiteral("/music/b.mp3"), QStringLiteral("/music/c.mp3")};
  QCOMPARE(TrackModel::reorderPaths(data), expected);
  delete data;

  // Rows with a song between them are not a run of the stored order, and a run is
  // all a reorder can honestly move: anything else pushes songs nobody dragged.
  QVERIFY(!model.mimeData(
      {model.index(0, TrackModel::ColTitle), model.index(2, TrackModel::ColTitle)}));

  QMimeData foreign;
  foreign.setData(QStringLiteral("text/plain"), QByteArrayLiteral("/music/a.mp3"));
  QVERIFY(TrackModel::reorderPaths(&foreign).isEmpty());
  QVERIFY(!model.canDropMimeData(&foreign, Qt::MoveAction, -1, -1, QModelIndex()));
}

void PlaylistManagerTest::testReorderRefusesABlockThatIsNotAStoredRun() {
  SyncFixture fx;
  QVERIFY(fx.manager.createPlaylist("Mix"));
  const QList<TrackItem> stored = {makeTrack(QStringLiteral("/music/1.mp3"), QStringLiteral("1")),
                                   makeTrack(QStringLiteral("/music/2.mp3"), QStringLiteral("2")),
                                   makeTrack(QStringLiteral("/music/3.mp3"), QStringLiteral("3")),
                                   makeTrack(QStringLiteral("/music/4.mp3"), QStringLiteral("4"))};
  QCOMPARE(fx.manager.setPlaylistMembership("Mix", stored, true), 4);
  fx.manager.undoStack()->clear();

  const QByteArray xspfBefore = readAllBytes(fx.xspfPath("Mix"));

  // Songs stored apart are not a run, so this is not the list the drag started from:
  // nothing is written rather than an order nobody chose.
  QCOMPARE(fx.manager.movePlaylistTracks(
               "Mix", {QStringLiteral("/music/1.mp3"), QStringLiteral("/music/3.mp3")},
               QStringLiteral("/music/4.mp3"), false),
           0);
  // A song the drag did not carry: what a playlist reloaded underneath the drag looks
  // like.
  QCOMPARE(fx.manager.movePlaylistTracks(
               "Mix", {QStringLiteral("/music/1.mp3"), QStringLiteral("/music/gone.mp3")},
               QStringLiteral("/music/4.mp3"), false),
           0);
  QCOMPARE(readAllBytes(fx.xspfPath("Mix")), xspfBefore);
  QCOMPARE(fx.manager.undoStack()->count(), 0);

  // Neighbours of the stored order do move, and keep the order they were stored in.
  QCOMPARE(fx.manager.movePlaylistTracks(
               "Mix", {QStringLiteral("/music/2.mp3"), QStringLiteral("/music/3.mp3")},
               QStringLiteral("/music/1.mp3"), true),
           2);
  QStringList ordered;
  for (const TrackItem &track : fx.manager.getPlaylist("Mix")->tracks) {
    ordered.append(track.filePath);
  }
  QCOMPARE(ordered, QStringList({QStringLiteral("/music/2.mp3"), QStringLiteral("/music/3.mp3"),
                                 QStringLiteral("/music/1.mp3"), QStringLiteral("/music/4.mp3")}));
}

void PlaylistManagerTest::testPlaylistReorderMovesStoredTracks() {
  SyncFixture fx;
  QVERIFY(fx.manager.createPlaylist("Mix"));
  const QStringList paths = {QStringLiteral("/music/1.mp3"), QStringLiteral("/music/2.mp3"),
                             QStringLiteral("/music/3.mp3"), QStringLiteral("/music/4.mp3")};
  for (const QString &path : paths) {
    QVERIFY(fx.manager.addTrackToPlaylist("Mix", makeTrack(path, path)));
  }
  fx.manager.undoStack()->clear();

  auto order = [&fx]() {
    QStringList ordered;
    for (const TrackItem &track : fx.manager.getPlaylist("Mix")->tracks) {
      ordered.append(track.filePath);
    }
    return ordered;
  };

  QCOMPARE(fx.manager.movePlaylistTracks("Mix", {QStringLiteral("/music/2.mp3")},
                                         QStringLiteral("/music/4.mp3"), false),
           1);
  QCOMPARE(order(), QStringList({QStringLiteral("/music/1.mp3"), QStringLiteral("/music/3.mp3"),
                                 QStringLiteral("/music/4.mp3"), QStringLiteral("/music/2.mp3")}));

  // Two rows dragged together keep their relative order in the block.
  QCOMPARE(fx.manager.movePlaylistTracks(
               "Mix", {QStringLiteral("/music/4.mp3"), QStringLiteral("/music/2.mp3")},
               QStringLiteral("/music/1.mp3"), true),
           2);
  QCOMPARE(order(), QStringList({QStringLiteral("/music/4.mp3"), QStringLiteral("/music/2.mp3"),
                                 QStringLiteral("/music/1.mp3"), QStringLiteral("/music/3.mp3")}));

  const QByteArray xspfBefore = readAllBytes(fx.xspfPath("Mix"));

  // A drop into the gap the row already sits in moves nothing and writes nothing.
  QCOMPARE(fx.manager.movePlaylistTracks("Mix", {QStringLiteral("/music/4.mp3")},
                                         QStringLiteral("/music/2.mp3"), true),
           0);
  QCOMPARE(readAllBytes(fx.xspfPath("Mix")), xspfBefore);

  // Each reorder is one undo step, and the file the playlist is stored in holds it.
  QCOMPARE(fx.manager.undoStack()->count(), 2);
  const QString xspf = fileText(fx.xspfPath("Mix"));
  QVERIFY(xspf.indexOf(QStringLiteral("/music/4.mp3")) <
          xspf.indexOf(QStringLiteral("/music/2.mp3")));
  QVERIFY(xspf.indexOf(QStringLiteral("/music/2.mp3")) <
          xspf.indexOf(QStringLiteral("/music/1.mp3")));
  QVERIFY(xspf.indexOf(QStringLiteral("/music/1.mp3")) <
          xspf.indexOf(QStringLiteral("/music/3.mp3")));

  fx.manager.undoStack()->undo();
  QCOMPARE(order(), QStringList({QStringLiteral("/music/1.mp3"), QStringLiteral("/music/3.mp3"),
                                 QStringLiteral("/music/4.mp3"), QStringLiteral("/music/2.mp3")}));
}

void PlaylistManagerTest::testPlaylistReorderFollowsIdentitiesNotRows() {
  SyncFixture fx;
  QVERIFY(fx.manager.createPlaylist("Mix"));
  // Stored order and alphabetical order disagree, as under a transient view sort.
  const QList<TrackItem> stored = {makeTrack(QStringLiteral("/music/d.mp3"), QStringLiteral("D")),
                                   makeTrack(QStringLiteral("/music/c.mp3"), QStringLiteral("C")),
                                   makeTrack(QStringLiteral("/music/a.mp3"), QStringLiteral("A")),
                                   makeTrack(QStringLiteral("/music/b.mp3"), QStringLiteral("B"))};
  QCOMPARE(fx.manager.setPlaylistMembership("Mix", stored, true), 4);

  // Moving A in front of D is said in paths, whatever rows the two sit at.
  QCOMPARE(fx.manager.movePlaylistTracks("Mix", {QStringLiteral("/music/a.mp3")},
                                         QStringLiteral("/music/d.mp3"), true),
           1);

  QStringList ordered;
  for (const TrackItem &track : fx.manager.getPlaylist("Mix")->tracks) {
    ordered.append(track.filePath);
  }
  QCOMPARE(ordered, QStringList({QStringLiteral("/music/a.mp3"), QStringLiteral("/music/d.mp3"),
                                 QStringLiteral("/music/c.mp3"), QStringLiteral("/music/b.mp3")}));
}

void PlaylistManagerTest::testMultiSelectionEditsOnePlaylistOnce() {
  SyncFixture fx;
  QVERIFY(fx.manager.createPlaylist("Mix"));
  QVERIFY(fx.manager.createPlaylist("Other"));

  const QList<TrackItem> selection = {
      makeTrack(QStringLiteral("/music/a.mp3"), QStringLiteral("A")),
      makeTrack(QStringLiteral("/music/b.mp3"), QStringLiteral("B")),
      makeTrack(QStringLiteral("/music/c.mp3"), QStringLiteral("C"))};

  QCOMPARE(fx.manager.setPlaylistMembership("Mix", selection, true), 3);
  QCOMPARE(fx.manager.getPlaylist("Mix")->tracks.size(), 3);
  QCOMPARE(fx.manager.countTracksInPlaylist("Mix", selection), 3);
  QCOMPARE(fx.manager.countTracksInPlaylist("Other", selection), 0);

  // A whole multi-selection is one saved file and one undo step: the old per-track
  // calls left one undo entry (and one rewrite) per song.
  fx.manager.undoStack()->clear();
  QCOMPARE(fx.manager.setPlaylistMembership("Mix", {selection[0]}, true), 0);
  QCOMPARE(fx.manager.undoStack()->count(), 0);

  // Part of the selection goes back out and leaves the rest, which is the case that
  // used to touch only the last selected row.
  QCOMPARE(fx.manager.setPlaylistMembership("Mix", {selection[0], selection[2]}, false), 2);
  QCOMPARE(fx.manager.getPlaylist("Mix")->tracks.size(), 1);
  QCOMPARE(fx.manager.getPlaylist("Mix")->tracks.first().filePath, QStringLiteral("/music/b.mp3"));
  QCOMPARE(fx.manager.undoStack()->count(), 1);

  fx.manager.undoStack()->undo();
  QCOMPARE(fx.manager.countTracksInPlaylist("Mix", selection), 3);
}

void PlaylistManagerTest::addingAnExactSongPathAlreadyInPlaylistIsRefused() {
  SyncFixture fx;
  QVERIFY(fx.manager.createPlaylist(QStringLiteral("Mix")));
  TrackItem stored =
      makeTrack(QStringLiteral("/music/song.mp3"), QStringLiteral("Original title"));
  QVERIFY(fx.manager.addTrackToPlaylist(QStringLiteral("Mix"), stored));
  fx.manager.undoStack()->clear();

  // A drag payload may resolve to fresher metadata, but the same exact path is
  // still the same song and must not create another playlist entry or undo step.
  TrackItem dragged =
      makeTrack(QStringLiteral("/music/song.mp3"), QStringLiteral("Updated title"));
  QCOMPARE(fx.manager.setPlaylistMembership(QStringLiteral("Mix"), {dragged}, true), 0);
  QCOMPARE(fx.manager.getPlaylist(QStringLiteral("Mix"))->tracks.size(), 1);
  QCOMPARE(fx.manager.undoStack()->count(), 0);
}

void PlaylistManagerTest::testPlaylistReorderReachesTheDeviceCopy() {
  SyncFixture fx;
  QVERIFY(fx.manager.createPlaylist("Mix"));
  const QStringList paths = {QStringLiteral("/music/1.mp3"), QStringLiteral("/music/2.mp3"),
                             QStringLiteral("/music/3.mp3")};
  for (const QString &path : paths) {
    QVERIFY(fx.manager.addTrackToPlaylist("Mix", makeTrack(path, path)));
  }
  QVERIFY(fx.manager.exportPlaylistM3u8("Mix"));
  QVERIFY(fx.manager.syncWithM3u8().isEmpty());

  QCOMPARE(fx.manager.movePlaylistTracks("Mix", {QStringLiteral("/music/1.mp3")},
                                         QStringLiteral("/music/3.mp3"), false),
           1);

  // The shared copy still holds the old order. No track can be lost either way, so this
  // is not worth asking about, but leaving it would keep playing the pre-drag order.
  QList<PlaylistSyncChange> conflicts = fx.manager.syncWithM3u8();
  QVERIFY(conflicts.isEmpty());

  const QString m3u = fileText(fx.m3uPath("Mix"));
  QVERIFY(m3u.contains(QStringLiteral("/music/1.mp3")));
  QVERIFY(m3u.indexOf(QStringLiteral("/music/2.mp3")) <
          m3u.indexOf(QStringLiteral("/music/3.mp3")));
  QVERIFY(m3u.indexOf(QStringLiteral("/music/3.mp3")) <
          m3u.indexOf(QStringLiteral("/music/1.mp3")));

  // The new order is the agreed state, so the next pass finds nothing to do.
  QVERIFY(fx.manager.syncWithM3u8().isEmpty());
}

QTEST_GUILESS_MAIN(PlaylistManagerTest)
#include "playlist_manager_test.moc"
