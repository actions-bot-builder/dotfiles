#include "core/settingsmanager.h"
#include "media/playback/foldermanager.h"
#include "media/history/historyentry.h"
#include "media/history/historyloader.h"
#include "media/history/historymodel.h"
#include "media/tree/mediatreemodel.h"
#include "media/tree/mediatreepopup.h"
#include "media/tree/mediatreewidget.h"
#include "media/history/mpvbrowserwidget.h"
#include "media/playback/playbackresolver.h"
#include "api/watchlistrepository.h"
#include "media/playback/remoteplayback.h"
#include "support/test_support.h"
#include "test_environment.h"

#include <common-qt/media_artwork.h>
#include <common-qt/theme.h>
#include <common-qt/thumbnail_manager.h>

#include <QFileInfo>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QUrl>
#include <QtTest>
#include <common-qt/widgets.h>

#include <algorithm>

class MediaTest : public QObject, public TestEnvironment {
  Q_OBJECT

private slots:
  void initTestCase() { init(); }
  void loadsHistoryNewestFirstWithoutDuplicates();
  void parsesTimestampsAndTitlesCorrectly();
  void filtersHistoryCaseInsensitively();
  void completedHistoryEntryAppearsUnderActiveFilters();
  void marksAndPrunesFolders();
  void buildsMediaTreeHierarchy();
  void detectsIncompleteQBittorrentFiles();
  void updatesCompletedQBittorrentFiles();
  void ignoresFoldersInHistory();
  void settingsManagerPersistence();
  void settingsManagerKeepsIgnoresAddedSinceLoad();
  void settingsManagerReportsWriteFailure();
  void folderManagerSetAllFolders();
  void folderManagerKeepsFoldersAddedSinceLoad();
  void folderManagerPreservesUnreadableState();
  void folderManagerPreservesMissingFoldersAcrossReloads();
  void nearestMarkedDirectoryWalksUpToMarkedFolder();
  void revealTargetPrefersFileThenMarkedFolder();
  void filtersMediaTreeWithSeeAllFilesInFolder();
  void filtersMediaTreeRespectsSeeAllToggle();
  void thumbnailCacheEvictsToByteBudget();
  void mediaTreeExpandsFoldersOnSingleClick();
  void mediaTreeFocusesNestedPathAndMarksLastPlayed();
  void mediaTreeDeleteRequiresConfirmationAndRefreshes();
  void mediaTreeDeletePreservesTrailingWhitespaceInPath();
  void mediaTreeDeleteFocusesNextFileThenNextFolder();
  void mediaTreeLabelsOnlyTopLevelChildren();
  void mediaTreeDeletionOnlyRemovesTheChosenFile();
  void mediaHistoryTabKeepsFolderNames();
  void mediaHistoryHidesTorrentRowsWithoutStreamIdentity();
  void mediaTreePopupFocusesTargetAndClosesOnOutsideClick();
  void mediaTreePopupDoesNotAddUnmarkedTargetAsRoot();
  void mediaTreePopupDrawsOneRoundedFrame();
  void mediaHistoryTabUsesSharedSingleClickTree();
  void mediaHistorySelectionFocusesMatchingTreePath();
  void filtersHistoryWithExcludeMissing();
  void markedMediaFoldersSortedByCreationDate();
  void playbackResolverReadsLatestPosition();
  void playbackResolverClassifiesCreditsChapters();
  void playbackResolverDetectsPositionInsideCreditsChapter();
  void playbackResolverParsesSeasonEpisodeFromName();
  void playbackResolverBuildsMpvTitleFromFile();
  void playbackResolverPassesNextEpisodeToMpv();
  void playbackResolverFindsNextEpisodeFile();
  void playbackResolverFindsNextEpisodeForEpisodeOnlySeasonFolder();
  void playbackResolverFindsNextEpisodeForDashedReleaseNames_data();
  void playbackResolverFindsNextEpisodeForDashedReleaseNames();
  void playbackResolverFindsNextEpisodeForTaggedReleaseNames();
  void playbackResolverAdvancesPastEdAndPreview_data();
  void playbackResolverAdvancesPastEdAndPreview();
  void playbackResolverRelocatesRecordedPathAfterRename();
  void playbackResolverKeepsRelocationWithinRecordedShow();
  void playbackResolverChoosesNextEpisodeAtCredits();
  void playbackResolverProbesChaptersAndResolvesPlayTarget();
  void playbackResolverParsesDurationJson_data();
  void playbackResolverParsesDurationJson();
  void playbackResolverDetectsPositionInsideShortFinalChapter();
  void remotePlaybackMapsRecordedPathIntoThePeerFolder();
  void remotePlaybackFindsThePeersNameForTheRecordedFile();
  void remotePlaybackEscapesServedUrls();
  void remotePlaybackReadsDavListingAndNextEpisode();
  void remotePlaybackUsesTheCreditsAndEndOfFileRules();
  void playbackResolverAdvancesFromAShortFinalChapter();
  void playbackResolverAdvancesWhenStoppedWithinOneSecondOfEnd_data();
  void playbackResolverAdvancesWhenStoppedWithinOneSecondOfEnd();
  void drawRoundedPixmapClipsWithoutImageConversion();
};

void MediaTest::loadsHistoryNewestFirstWithoutDuplicates() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString historyFile = tempDir.filePath("mpvHistory.log");

  QFile file(historyFile);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write("/path/to/oldest_video.mp4\n");
  file.write("[2020-10-01 10:00:00] /path/to/middle_video.mkv\n");
  file.write("[2020-10-01 11:00:00] /path/to/oldest_video.mp4\n");
  file.write("\"/path/to/newest_video.webm\"\n");
  file.close();

  const QList<HistoryEntry> loaded = HistoryLoader::load(historyFile);

  QStringList names;
  for (const HistoryEntry &entry : loaded) {
    names << entry.fileName;
  }
  QCOMPARE(names, QStringList({"newest_video.webm", "oldest_video.mp4",
                               "middle_video.mkv"}));

  HistoryModel model;
  installModelTester(&model);
  model.setEntries(loaded);
  QCOMPARE(model.totalCount(), 3);
}

void MediaTest::parsesTimestampsAndTitlesCorrectly() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString realVideo = tempDir.filePath("movie.mkv");

  QFile vf(realVideo);
  QVERIFY(vf.open(QIODevice::WriteOnly));
  vf.write("dummy");
  vf.close();

  const QString historyFile = tempDir.filePath("mpvHistory.log");
  QFile file(historyFile);
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
  file.write(QString("[02/Oct/26 12:05:00] %1 (My Movie Title)\n")
                 .arg(realVideo)
                 .toUtf8());
  file.close();

  const QList<HistoryEntry> loaded = HistoryLoader::load(historyFile);

  QCOMPARE(loaded.size(), 1);
  QCOMPARE(loaded[0].rawPath, realVideo);
  QCOMPARE(loaded[0].fileName, QStringLiteral("movie.mkv"));
  QVERIFY(loaded[0].exists);
  QVERIFY(!loaded[0].isIncomplete);
}

void MediaTest::completedHistoryEntryAppearsUnderActiveFilters() {
  QTemporaryDir dir;
  QVERIFY(dir.isValid());
  const QString path = dir.filePath("Episode.mkv");
  const HistoryEntry partial{path + ".!qB", "Episode.mkv", dir.path(), false,
                             true};
  const HistoryEntry other{dir.filePath("Other.mkv"), "Other.mkv", dir.path(),
                           true, false};
  HistoryModel model;
  installModelTester(&model);
  model.setEntries({other, partial, partial});
  model.setExcludeMissing(true);
  model.setFilter("episode");
  QCOMPARE(model.totalCount(), 1);
  QCOMPARE(model.rowCount(), 0);

  QFile completed(path);
  QVERIFY(completed.open(QIODevice::WriteOnly));
  completed.close();
  QVERIFY(model.checkIncompleteFiles());
  QCOMPARE(model.totalCount(), 2);
  QCOMPARE(model.rowCount(), 1);
  QCOMPARE(model.index(0, 0).data(HistoryModel::PathRole).toString(), path);
  QVERIFY(model.index(0, 0).data(HistoryModel::ExistsRole).toBool());
  QVERIFY(!model.index(0, 0).data(HistoryModel::IsIncompleteRole).toBool());
  QVERIFY(model.entryAt(0));
  QCOMPARE(model.entryAt(0)->fileName, partial.fileName);
  QVERIFY(!model.entryAt(1));
  QVERIFY(!model.checkIncompleteFiles());
}

void MediaTest::filtersHistoryCaseInsensitively() {
  HistoryModel model;
  installModelTester(&model);
  QList<HistoryEntry> entries = {
      // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks): QObject parent owns tester.
      {"/media/Action/MadMax.mp4", "MadMax.mp4", "/media/Action", false, false},
      {"/media/Anime/AttackOnTitan.mkv", "AttackOnTitan.mkv", "/media/Anime",
       false, false},
      {"/media/Action/Matrix.mp4", "Matrix.mp4", "/media/Action", false,
       false}};
  model.setEntries(entries);

  model.setFilter("ACTION");
  QCOMPARE(model.rowCount(), 2);

  model.setFilter("action matrix");
  QCOMPARE(model.rowCount(), 1);
  QCOMPARE(model.data(model.index(0, 0), HistoryModel::FileNameRole).toString(),
           QStringLiteral("Matrix.mp4"));

  model.setFilter("notfound");
  QCOMPARE(model.rowCount(), 0);
}

void MediaTest::marksAndPrunesFolders() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString stateDir = tempDir.filePath("state");
  QDir().mkpath(stateDir);
  qputenv("XDG_CONFIG_HOME", stateDir.toUtf8());

  FolderManager mgr;
  mgr.setAllFolders({});

  const QString existingSub = tempDir.filePath("media_folder");
  QDir().mkpath(existingSub);
  const QString missingSub = tempDir.filePath("missing_folder");

  mgr.addFolder(existingSub);
  mgr.addFolder(missingSub);

  QCOMPARE(mgr.allFolders().size(), 2);
  QCOMPARE(mgr.existingFolders().size(), 1);
  QCOMPARE(mgr.existingFolders().first(), existingSub);
  QCOMPARE(mgr.missingFolders().size(), 1);
  QCOMPARE(mgr.missingFolders().first(), missingSub);

  mgr.removeFolder(missingSub);
  QCOMPARE(mgr.missingFolders().size(), 0);
  QCOMPARE(mgr.allFolders().size(), 1);
}

void MediaTest::buildsMediaTreeHierarchy() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString rootMedia = tempDir.filePath("Movies");
  const QString subDir = rootMedia + "/SciFi";
  QDir().mkpath(subDir);

  const QString movieFile = subDir + "/Example Movie B.mkv";
  QFile file1(movieFile);
  QVERIFY(file1.open(QIODevice::WriteOnly));
  file1.write("dummy");
  file1.close();

  QFile file2(subDir + "/Notes.txt");
  QVERIFY(file2.open(QIODevice::WriteOnly));
  file2.write("ignore");
  file2.close();

  MediaTreeModel model(nullptr);
  installModelTester(&model);
  model.setRootFolders({rootMedia});

  QCOMPARE(model.rowCount(QModelIndex()), 1);
  const QModelIndex topIndex = model.index(0, 0);
  QCOMPARE(model.data(topIndex, Qt::DisplayRole).toString(),
           QStringLiteral("Movies"));

  QCOMPARE(model.rowCount(topIndex), 1);
  const QModelIndex subIndex = model.index(0, 0, topIndex);
  QCOMPARE(model.data(subIndex, Qt::DisplayRole).toString(),
           QStringLiteral("SciFi"));

  QCOMPARE(model.rowCount(subIndex), 1);
  const QModelIndex fileIndex = model.index(0, 0, subIndex);
  QCOMPARE(model.data(fileIndex, Qt::DisplayRole).toString(),
           QStringLiteral("Example Movie B.mkv"));
  QVERIFY(model.data(fileIndex, MediaTreeModel::IsMediaRole).toBool());
  QVERIFY(!model.data(fileIndex, MediaTreeModel::IsIncompleteRole).toBool());

  QCOMPARE(MediaTreeModel::findFirstMediaFile(rootMedia), movieFile);
  QCOMPARE(MediaTreeModel::findFirstMediaFile(subDir), movieFile);
}

void MediaTest::detectsIncompleteQBittorrentFiles() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString rootMedia = tempDir.filePath("Torrents");
  const QString seriesDir = rootMedia + "/TheWire";
  QDir().mkpath(seriesDir);

  const QString downloadingFile = seriesDir + "/Episode1.mkv.!qB";
  QFile df(downloadingFile);
  QVERIFY(df.open(QIODevice::WriteOnly));
  df.write("streaming chunks");
  df.close();

  QVERIFY(MediaTreeModel::isMediaFile("Episode1.mkv.!qB"));

  MediaTreeModel model(nullptr);
  installModelTester(&model);
  model.setRootFolders({rootMedia});

  const QModelIndex topIndex = model.index(0, 0);
  QVERIFY(
      model.data(topIndex, MediaTreeModel::HasIncompleteMediaRole).toBool());

  const QModelIndex seriesIndex = model.index(0, 0, topIndex);
  QCOMPARE(model.rowCount(seriesIndex), 1);

  const QModelIndex fileIndex = model.index(0, 0, seriesIndex);
  QCOMPARE(model.data(fileIndex, Qt::DisplayRole).toString(),
           QStringLiteral("Episode1.mkv"));
  QCOMPARE(model.data(fileIndex, MediaTreeModel::FullPathRole).toString(),
           downloadingFile);
  QVERIFY(model.data(fileIndex, MediaTreeModel::IsIncompleteRole).toBool());
}

void MediaTest::updatesCompletedQBittorrentFiles() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString rootMedia = tempDir.filePath("Torrents");
  const QString seriesDir = rootMedia + "/TheWire";
  QDir().mkpath(seriesDir);

  const QString downloadingFile = seriesDir + "/Episode1.mkv.!qB";
  const QString completedFile = seriesDir + "/Episode1.mkv";
  QFile df(downloadingFile);
  QVERIFY(df.open(QIODevice::WriteOnly));
  df.write("streaming chunks");
  df.close();

  MediaTreeModel model(nullptr);
  installModelTester(&model);
  model.setRootFolders({rootMedia});

  const QModelIndex topIndex = model.index(0, 0);
  QVERIFY(
      model.data(topIndex, MediaTreeModel::HasIncompleteMediaRole).toBool());

  const QModelIndex seriesIndex = model.index(0, 0, topIndex);
  const QModelIndex fileIndex = model.index(0, 0, seriesIndex);
  QVERIFY(model.data(fileIndex, MediaTreeModel::IsIncompleteRole).toBool());
  QCOMPARE(model.data(fileIndex, MediaTreeModel::FullPathRole).toString(),
           downloadingFile);

  QVERIFY(QFile::rename(downloadingFile, completedFile));

  QVERIFY(model.checkIncompleteFiles());

  QVERIFY(!model.data(fileIndex, MediaTreeModel::IsIncompleteRole).toBool());
  QCOMPARE(model.data(fileIndex, MediaTreeModel::FullPathRole).toString(),
           completedFile);
  QCOMPARE(model.data(fileIndex, Qt::DisplayRole).toString(),
           QStringLiteral("Episode1.mkv"));
  QVERIFY(
      !model.data(topIndex, MediaTreeModel::HasIncompleteMediaRole).toBool());

  QVERIFY(!model.checkIncompleteFiles());
}

void MediaTest::ignoresFoldersInHistory() {
  HistoryModel model;
  installModelTester(&model);
  QList<HistoryEntry> entries = {
      // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks): QObject parent owns tester.
      {"/media/ignored_folder/vid1.mp4", "vid1.mp4", "/media/ignored_folder",
       false, false},
      {"/media/ignored_folder/sub/vid2.mp4", "vid2.mp4",
       "/media/ignored_folder/sub", false, false},
      {"/media/keep_folder/vid3.mp4", "vid3.mp4", "/media/keep_folder", false,
       false}};
  model.setEntries(entries);
  QCOMPARE(model.totalCount(), 3);

  model.setIgnoredFolders({"/media/ignored_folder"});
  QCOMPARE(model.totalCount(), 1);
  QCOMPARE(model.data(model.index(0, 0), HistoryModel::FileNameRole).toString(),
           QStringLiteral("vid3.mp4"));
}

void MediaTest::settingsManagerPersistence() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString stateDir = tempDir.filePath("state");
  QDir().mkpath(stateDir);
  qputenv("XDG_CONFIG_HOME", stateDir.toUtf8());

  SettingsManager mgr;
  mgr.addIgnoredFolder("/home/user/ignore1");
  mgr.addIgnoredFolder("/home/user/ignore2");
  QCOMPARE(mgr.ignoredFolders().size(), 2);

  SettingsManager mgr2;
  QCOMPARE(mgr2.ignoredFolders().size(), 2);
  QVERIFY(mgr2.isIgnored("/home/user/ignore1/sub/vid.mkv",
                         "/home/user/ignore1/sub"));
  QVERIFY(!mgr2.isIgnored("/home/user/other/vid.mkv", "/home/user/other"));
}

void MediaTest::settingsManagerKeepsIgnoresAddedSinceLoad() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString stateDir = tempDir.filePath("state");
  QDir().mkpath(stateDir);
  qputenv("XDG_CONFIG_HOME", stateDir.toUtf8());

  SettingsManager first;
  QVERIFY(first.addIgnoredFolder("/media/first"));
  // Two dialogs open before either saves.
  SettingsManager stale;
  SettingsManager current;
  QVERIFY(current.addIgnoredFolder("/media/current"));

  // The stale dialog clears the list it saw; the value added meanwhile stays.
  QVERIFY(stale.setIgnoredFolders({}));
  QCOMPARE(stale.ignoredFolders(), QStringList{"/media/current"});

  SettingsManager reloaded;
  QCOMPARE(reloaded.ignoredFolders(), QStringList{"/media/current"});
}

void MediaTest::settingsManagerReportsWriteFailure() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString stateDir = tempDir.filePath("state");
  QDir().mkpath(stateDir);
  qputenv("XDG_CONFIG_HOME", stateDir.toUtf8());

  SettingsManager manager;
  QVERIFY(manager.addIgnoredFolder("/media/kept"));

  // A directory where the JSON file belongs makes the atomic writer fail.
  const QString path = SettingsManager::settingsFilePath();
  QFile::remove(path);
  QVERIFY(QDir().mkpath(path));

  QVERIFY(!manager.addIgnoredFolder("/media/rejected"));
  QCOMPARE(manager.ignoredFolders(), QStringList{"/media/kept"});
}

void MediaTest::folderManagerSetAllFolders() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString stateDir = tempDir.filePath("state");
  QDir().mkpath(stateDir);
  qputenv("XDG_CONFIG_HOME", stateDir.toUtf8());

  FolderManager mgr;
  const QString p1 = tempDir.filePath("folder1");
  const QString p2 = tempDir.filePath("folder2");
  QDir().mkpath(p1);
  QDir().mkpath(p2);

  mgr.setAllFolders({p1, p2});
  QCOMPARE(mgr.allFolders().size(), 2);
  QCOMPARE(mgr.existingFolders().size(), 2);

  const QString p3 = tempDir.filePath("folder3_missing");
  mgr.setAllFolders({p2, p3});
  QCOMPARE(mgr.allFolders().size(), 2);
  QCOMPARE(mgr.existingFolders().size(), 1);
  QCOMPARE(mgr.missingFolders().size(), 1);
  QCOMPARE(mgr.missingFolders().first(), p3);
}

void MediaTest::folderManagerKeepsFoldersAddedSinceLoad() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString stateDir = tempDir.filePath("state");
  QDir().mkpath(stateDir);
  qputenv("XDG_CONFIG_HOME", stateDir.toUtf8());

  const QString p1 = tempDir.filePath(QStringLiteral("folder1"));
  const QString p2 = tempDir.filePath(QStringLiteral("folder2"));
  const QString p3 = tempDir.filePath(QStringLiteral("folder3"));
  for (const QString &path : {p1, p2, p3}) {
    QVERIFY(QDir().mkpath(path));
  }

  FolderManager first;
  QVERIFY(first.setAllFolders({p1}));
  // The settings dialog is opened from this stale copy...
  FolderManager stale;
  // ...then another writer adds p2 before the dialog saves.
  FolderManager other;
  QVERIFY(other.addFolder(p2));
  QVERIFY(other.removeFolder(p1));

  // The stale editor adds p3 and still lists p1, which another writer removed.
  QVERIFY(stale.setAllFolders({p1, p3}));
  QCOMPARE(stale.allFolders(), (QList<QString>{p2, p3}));

  FolderManager reloaded;
  QCOMPARE(reloaded.allFolders(), (QList<QString>{p2, p3}));
}

void MediaTest::folderManagerPreservesUnreadableState() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QByteArray previous = qgetenv("XDG_CONFIG_HOME");
  const bool hadConfig = qEnvironmentVariableIsSet("XDG_CONFIG_HOME");
  qputenv("XDG_CONFIG_HOME", tempDir.path().toUtf8());
  const auto restoreEnvironment = qScopeGuard([previous, hadConfig]() {
    hadConfig ? qputenv("XDG_CONFIG_HOME", previous)
              : qunsetenv("XDG_CONFIG_HOME");
  });

  const QString path = FolderManager::stateFilePath();
  QDir().mkpath(QFileInfo(path).absolutePath());
  const QByteArray corrupt = "{ broken";
  {
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    QCOMPARE(file.write(corrupt), static_cast<qint64>(corrupt.size()));
  }

  FolderManager manager;
  const QString mediaDir = tempDir.filePath(QStringLiteral("media"));
  QVERIFY(QDir().mkpath(mediaDir));
  QVERIFY(!manager.setAllFolders({mediaDir}));
  QVERIFY(manager.allFolders().isEmpty());

  QFile file(path);
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), corrupt);
  file.close();

  const QByteArray invalidElement = "[\"valid\", 7]";
  QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
  QCOMPARE(file.write(invalidElement),
           static_cast<qint64>(invalidElement.size()));
  file.close();
  FolderManager invalidArrayManager;
  QVERIFY(!invalidArrayManager.setAllFolders({mediaDir}));
  QVERIFY(file.open(QIODevice::ReadOnly));
  QCOMPARE(file.readAll(), invalidElement);
}

void MediaTest::folderManagerPreservesMissingFoldersAcrossReloads() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString stateDir = tempDir.filePath("state");
  QDir().mkpath(stateDir);
  qputenv("XDG_CONFIG_HOME", stateDir.toUtf8());

  const QString activeDir = tempDir.filePath("active_media");
  QDir().mkpath(activeDir);
  const QString unmountedDir = tempDir.filePath("unmounted_drive/shows");

  FolderManager mgr1;
  mgr1.setAllFolders({activeDir, unmountedDir});
  QCOMPARE(mgr1.allFolders().size(), 2);
  QCOMPARE(mgr1.existingFolders().size(), 1);
  QCOMPARE(mgr1.missingFolders().size(), 1);

  FolderManager mgr2;
  QCOMPARE(mgr2.allFolders().size(), 2);
  QCOMPARE(mgr2.existingFolders().size(), 1);
  QCOMPARE(mgr2.missingFolders().size(), 1);
  QVERIFY(mgr2.allFolders().contains(unmountedDir));
}

void MediaTest::nearestMarkedDirectoryWalksUpToMarkedFolder() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString seriesRoot = tempDir.filePath("series");
  const QString showDir = seriesRoot + "/Horimiya";
  QDir().mkpath(showDir);

  QCOMPARE(
      nearestMarkedDirectory(showDir + "/Horimiya S01E01.mkv", {seriesRoot}),
      QFileInfo(showDir).canonicalFilePath());

  const QString missingShow =
      seriesRoot + "/Example Series N/Example Series N S01E03.mkv";
  QVERIFY(nearestMarkedDirectory(missingShow, {seriesRoot}).isEmpty());

  QVERIFY(
      nearestMarkedDirectory(seriesRoot + "/gone.mkv", {seriesRoot}).isEmpty());

  QDir().mkpath(seriesRoot + "/Dandadan/Season 2");
  QCOMPARE(nearestMarkedDirectory(
               seriesRoot + "/Dandadan/Season 2/Extras/clip.mkv", {seriesRoot}),
           QFileInfo(seriesRoot + "/Dandadan/Season 2").canonicalFilePath());

  QDir().mkpath(tempDir.filePath("series-old/Bleach"));
  QVERIFY(nearestMarkedDirectory(tempDir.filePath("series-old/Bleach/ep.mkv"),
                                 {seriesRoot})
              .isEmpty());
  QVERIFY(
      nearestMarkedDirectory(tempDir.filePath("elsewhere/ep.mkv"), {seriesRoot})
          .isEmpty());

  QVERIFY(nearestMarkedDirectory(showDir + "/gone.mkv", {}).isEmpty());
  QVERIFY(nearestMarkedDirectory(QString(), {seriesRoot}).isEmpty());

  const QString linkRoot = tempDir.filePath("series-link");
  QVERIFY(QFile::link(seriesRoot, linkRoot));
  QCOMPARE(
      nearestMarkedDirectory(linkRoot + "/Horimiya/gone.mkv", {seriesRoot}),
      QFileInfo(showDir).canonicalFilePath());
  QCOMPARE(nearestMarkedDirectory(showDir + "/gone.mkv", {linkRoot}),
           QFileInfo(showDir).canonicalFilePath());
}

void MediaTest::revealTargetPrefersFileThenMarkedFolder() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString seriesRoot = tempDir.filePath("series");
  const QString showDir = seriesRoot + "/Horimiya";
  QDir().mkpath(showDir);
  const QString episode = showDir + "/Horimiya S01E01.mkv";
  QFile file(episode);
  QVERIFY(file.open(QIODevice::WriteOnly));
  file.write("episode");
  file.close();

  QCOMPARE(revealTargetForPath(episode, {seriesRoot}), episode);

  const QString deleted = showDir + "/Horimiya S01E02.mkv";
  QVERIFY(!QFileInfo::exists(deleted));
  QCOMPARE(revealTargetForPath(deleted, {seriesRoot}),
           QFileInfo(showDir).canonicalFilePath());

  const QString deletedShow =
      seriesRoot + "/Example Series N/Example Series N S01E03.mkv";
  QVERIFY(revealTargetForPath(deletedShow, {seriesRoot}).isEmpty());

  const QString unmarked = tempDir.filePath("downloads/gone.mkv");
  QDir().mkpath(tempDir.filePath("downloads"));
  QVERIFY(revealTargetForPath(unmarked, {seriesRoot}).isEmpty());
  QVERIFY(revealTargetForPath(QString(), {seriesRoot}).isEmpty());
}

void MediaTest::filtersMediaTreeWithSeeAllFilesInFolder() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString rootMedia = tempDir.filePath("Anime");
  const QString showDir = rootMedia + "/AttackOnTitan";
  const QString otherDir = rootMedia + "/Bleach";
  QDir().mkpath(showDir);
  QDir().mkpath(otherDir);

  const QString ep1 = showDir + "/S01E01.mkv";
  const QString ep2 = showDir + "/S01E02.mkv";
  const QString bleachEp = otherDir + "/Ep01.mkv";

  for (const QString &path : {ep1, ep2, bleachEp}) {
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("dummy");
    f.close();
  }

  MediaTreeModel model(nullptr);
  installModelTester(&model);
  model.setRootFolders({rootMedia});
  QVERIFY(model.seeAllFilesInFolder());

  model.setFilter("AttackOnTitan");

  QCOMPARE(model.rowCount(QModelIndex()), 1);
  const QModelIndex animeIndex = model.index(0, 0);
  QCOMPARE(model.data(animeIndex, Qt::DisplayRole).toString(),
           QStringLiteral("Anime"));

  QCOMPARE(model.rowCount(animeIndex), 1);
  const QModelIndex aotIndex = model.index(0, 0, animeIndex);
  QCOMPARE(model.data(aotIndex, Qt::DisplayRole).toString(),
           QStringLiteral("AttackOnTitan"));

  QCOMPARE(model.rowCount(aotIndex), 2);
  QCOMPARE(model.data(model.index(0, 0, aotIndex), Qt::DisplayRole).toString(),
           QStringLiteral("S01E01.mkv"));
  QCOMPARE(model.data(model.index(1, 0, aotIndex), Qt::DisplayRole).toString(),
           QStringLiteral("S01E02.mkv"));
}

void MediaTest::filtersMediaTreeRespectsSeeAllToggle() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString rootMedia = tempDir.filePath("Shows");
  const QString seasonDir = rootMedia + "/Season 01";
  QDir().mkpath(seasonDir);

  const QString ep1 = seasonDir + "/Episode 01.mkv";
  const QString ep2 = seasonDir + "/Episode 02.mkv";

  for (const QString &path : {ep1, ep2}) {
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly));
    f.write("dummy");
    f.close();
  }

  MediaTreeModel model(nullptr);
  installModelTester(&model);
  model.setRootFolders({rootMedia});

  model.setSeeAllFilesInFolder(false);

  model.setFilter("02");
  const QModelIndex showsIndex = model.index(0, 0);
  const QModelIndex seasonIndex = model.index(0, 0, showsIndex);
  QCOMPARE(model.rowCount(seasonIndex), 1);
  QCOMPARE(
      model.data(model.index(0, 0, seasonIndex), Qt::DisplayRole).toString(),
      QStringLiteral("Episode 02.mkv"));

  model.setFilter("Season");
  QCOMPARE(model.rowCount(QModelIndex()), 0);

  model.setSeeAllFilesInFolder(true);
  model.setFilter("Season");
  QCOMPARE(model.rowCount(QModelIndex()), 1);
  const QModelIndex showsIndex2 = model.index(0, 0);
  const QModelIndex seasonIndex2 = model.index(0, 0, showsIndex2);
  QCOMPARE(model.rowCount(seasonIndex2), 2);
}

void MediaTest::filtersHistoryWithExcludeMissing() {
  HistoryModel model;
  installModelTester(&model);
  QList<HistoryEntry> entries = {
      // NOLINTNEXTLINE(clang-analyzer-cplusplus.NewDeleteLeaks): QObject parent owns tester.
      {"/media/Action/Existing1.mp4", "Existing1.mp4", "/media/Action", true,
       false},
      {"/media/Action/Missing.mp4", "Missing.mp4", "/media/Action", false,
       false},
      {"/media/Action/Existing2.mp4", "Existing2.mp4", "/media/Action", true,
       false}};
  model.setEntries(entries);

  QCOMPARE(model.rowCount(), 3);
  QVERIFY(!model.excludeMissing());

  model.setExcludeMissing(true);
  QCOMPARE(model.rowCount(), 2);
  QCOMPARE(model.data(model.index(0, 0), HistoryModel::FileNameRole).toString(),
           QStringLiteral("Existing1.mp4"));
  QCOMPARE(model.data(model.index(1, 0), HistoryModel::FileNameRole).toString(),
           QStringLiteral("Existing2.mp4"));

  model.setExcludeMissing(false);
  QCOMPARE(model.rowCount(), 3);
}

namespace {
QDateTime getFolderCreationDate(const QString &path) {
  const QFileInfo fi(path);
  QDateTime dt = fi.birthTime();
  if (dt.isValid())
    return dt;
  dt = fi.metadataChangeTime();
  if (dt.isValid())
    return dt;
  return fi.lastModified();
}
} // namespace

void MediaTest::markedMediaFoldersSortedByCreationDate() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  const QString folderOld = tempDir.filePath("OldFolder");
  QDir().mkpath(folderOld);
  const QDateTime t0 = getFolderCreationDate(folderOld);
  while (t0.isValid() && getFolderCreationDate(folderOld) == t0 &&
         t0.msecsTo(QDateTime::currentDateTimeUtc()) < 20) {
    QThread::msleep(2);
  }
  const QString folderNew = tempDir.filePath("NewFolder");
  QDir().mkpath(folderNew);

  MediaTreeModel model(nullptr);
  installModelTester(&model);
  model.setRootFolders({folderOld, folderNew});

  QCOMPARE(model.rowCount(QModelIndex()), 2);
  QCOMPARE(model.data(model.index(0, 0), Qt::DisplayRole).toString(),
           QStringLiteral("NewFolder"));
  QCOMPARE(model.data(model.index(1, 0), Qt::DisplayRole).toString(),
           QStringLiteral("OldFolder"));

  model.setRootFolders({folderNew, folderOld});
  QCOMPARE(model.data(model.index(0, 0), Qt::DisplayRole).toString(),
           QStringLiteral("NewFolder"));
  QCOMPARE(model.data(model.index(1, 0), Qt::DisplayRole).toString(),
           QStringLiteral("OldFolder"));
}

namespace {

bool writeDummyFile(const QString &path) { return writeTestFile(path); }

} // namespace

void MediaTest::thumbnailCacheEvictsToByteBudget() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  // Per-test directory: a shared QDir::tempPath() subdirectory collided with
  // any other suite (or a parallel run) touching the same thumbnail cache.
  const QString cacheDir = tempDir.filePath(QStringLiteral("common-qt-thumbs"));
  QStringList cleanupPaths;
  QScopeGuard cleanup([&cleanupPaths]() {
    for (const QString &path : cleanupPaths) {
      QFile::remove(path);
    }
  });

  const auto makeCachedThumbnail = [&](const QString &name) {
    const QString mediaPath = tempDir.filePath(name + ".mkv");
    if (!writeDummyFile(mediaPath)) {
      return QString();
    }

    // ThumbnailManager reads an existing on-disk thumbnail before spawning a
    // decoder, which keeps the test independent of ffmpeg being installed.
    const QString hash = QString::fromLatin1(
        QCryptographicHash::hash(mediaPath.toUtf8(), QCryptographicHash::Sha1)
            .toHex());
    const QString cachePath = cacheDir + "/" + hash + ".jpg";
    cleanupPaths << cachePath;
    QDir().mkpath(cacheDir);
    QImage image(32, 32, QImage::Format_RGB32);
    image.fill(Qt::red);
    if (!image.save(cachePath, "JPG")) {
      return QString();
    }
    return mediaPath;
  };

  const QString first = makeCachedThumbnail("first");
  const QString second = makeCachedThumbnail("second");
  QVERIFY(!first.isEmpty());
  QVERIFY(!second.isEmpty());

  CommonUi::ThumbnailManager manager;
  manager.setCacheDir(cacheDir);
  QCOMPARE(manager.cacheDir(), cacheDir);
  QVERIFY(!manager.getThumbnail(first).isNull());
  const qint64 perImage = manager.bytesUsed();
  QVERIFY(perImage > 0);

  // Room for one decoded thumbnail only: the older one is evicted.
  manager.setByteBudget(perImage);
  QVERIFY(!manager.getThumbnail(second).isNull());
  QVERIFY(manager.bytesUsed() <= manager.byteBudget());

  // An evicted thumbnail is re-read from disk instead of staying blank.
  QVERIFY(!manager.getThumbnail(first).isNull());
  QVERIFY(manager.bytesUsed() <= manager.byteBudget());

  // A non-positive budget disables eviction entirely.
  manager.setByteBudget(0);
  QVERIFY(!manager.getThumbnail(second).isNull());
  QCOMPARE(manager.bytesUsed(), 2 * perImage);
}

void MediaTest::mediaTreeExpandsFoldersOnSingleClick() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString rootMedia = tempDir.filePath("Movies");
  const QString subDir = rootMedia + "/SciFi";
  QVERIFY(writeDummyFile(subDir + "/Example Movie B.mkv"));

  MediaTreeWidget tree(nullptr);
  tree.resize(640, 420);
  tree.setRootFolders({rootMedia});
  tree.show();
  QCoreApplication::processEvents();

  QTreeView *view = tree.treeView();
  const QModelIndex top = tree.model()->index(0, 0);
  QVERIFY(top.isValid());
  QVERIFY(!view->isExpanded(top));

  const QRect row = view->visualRect(top);
  QVERIFY(row.isValid());
  const QPoint label(row.left() + row.width() / 2, row.center().y());
  QCOMPARE(view->indexAt(label), top);

  const int origInterval = QApplication::doubleClickInterval();
  QApplication::setDoubleClickInterval(15);
  const auto restoreInterval = qScopeGuard(
      [origInterval]() { QApplication::setDoubleClickInterval(origInterval); });

  QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, label);
  QVERIFY(view->isExpanded(top));
  // Separate clicks, so the second one is not delivered as a double click.
  // Qt's double-click window is the behavior under test, so this wait is the
  // fixture rather than synchronization.
  QTest::qWait(25);
  QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, label);
  QVERIFY(!view->isExpanded(top));

  // Clicking again within the double-click interval must not be dropped: Qt
  // reports that press as a double-click, and every press toggles.
  QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, label);
  QVERIFY(view->isExpanded(top));
  QTest::mouseDClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, label);
  QVERIFY(!view->isExpanded(top));
  QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, label);
  QVERIFY(view->isExpanded(top));
}

void MediaTest::mediaTreeFocusesNestedPathAndMarksLastPlayed() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString rootMedia = tempDir.filePath("Series");
  const QString seasonDir = rootMedia + "/Season 01";
  const QString played = seasonDir + "/S01E02.mkv";
  const QString older = seasonDir + "/S01E01.mkv";
  QVERIFY(writeDummyFile(played));
  QVERIFY(writeDummyFile(older));

  MediaTreeWidget tree(nullptr);
  tree.resize(640, 420);
  tree.setRootFolders({rootMedia});
  tree.show();
  QCoreApplication::processEvents();

  QVERIFY(tree.focusPath(played));
  QCOMPARE(tree.currentPath(), played);
  QVERIFY(tree.treeView()->isExpanded(tree.model()->index(0, 0)));
  QVERIFY(tree.treeView()->isExpanded(tree.model()->indexForPath(seasonDir)));

  tree.setLastPlayedPath(played);
  QCOMPARE(tree.lastPlayedPath(), played);
  QVERIFY(tree.model()
              ->data(tree.model()->indexForPath(played),
                     MediaTreeModel::IsLastPlayedRole)
              .toBool());
  QVERIFY(!tree.model()
               ->data(tree.model()->indexForPath(older),
                      MediaTreeModel::IsLastPlayedRole)
               .toBool());

  tree.setLastPlayedPath(older);
  QVERIFY(!tree.model()
               ->data(tree.model()->indexForPath(played),
                      MediaTreeModel::IsLastPlayedRole)
               .toBool());
  QVERIFY(tree.model()
              ->data(tree.model()->indexForPath(older),
                     MediaTreeModel::IsLastPlayedRole)
              .toBool());

  QVERIFY(tree.focusPath(seasonDir + "/S01E03.mkv"));
  QCOMPARE(tree.currentPath(), seasonDir);
  QVERIFY(tree.focusPath(rootMedia + "/Vanished/Vanished S01E01.mkv"));
  QCOMPARE(tree.currentPath(), rootMedia);
  QVERIFY(!tree.focusPath(tempDir.filePath("NotMarked/whatever.mkv")));

  QLineEdit *elsewhere = new QLineEdit(&tree);
  elsewhere->show();
  elsewhere->setFocus();
  QCoreApplication::processEvents();
  QVERIFY(elsewhere->hasFocus());
  QVERIFY(tree.focusPath(seasonDir, /*takeFocus=*/false));
  QCOMPARE(tree.currentPath(), seasonDir);
  QVERIFY(elsewhere->hasFocus());
  QVERIFY(!tree.treeView()->hasFocus());
}

void MediaTest::mediaTreeDeleteRequiresConfirmationAndRefreshes() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString rootMedia = tempDir.filePath("Downloads");
  const QString first = rootMedia + "/first.mkv";
  const QString second = rootMedia + "/second.mkv";
  QVERIFY(writeDummyFile(first));
  QVERIFY(writeDummyFile(second));

  MediaTreeWidget tree(nullptr);
  tree.setRootFolders({rootMedia});
  QVERIFY(tree.model()->indexForPath(first).isValid());

  QStringList asked;
  tree.setDeleteConfirmation([&asked](const QString &path) {
    asked.append(path);
    return false;
  });
  QVERIFY(!tree.deleteFile(first));
  QCOMPARE(asked.size(), 1);
  QCOMPARE(asked.first(), first);
  QVERIFY(QFileInfo::exists(first));
  QVERIFY(tree.model()->indexForPath(first).isValid());

  tree.setDeleteConfirmation([&asked](const QString &path) {
    asked.append(path);
    return true;
  });
  QSignalSpy deletedSpy(&tree, &MediaTreeWidget::fileDeleted);
  QVERIFY(tree.deleteFile(first));
  QCOMPARE(asked.size(), 2);
  QVERIFY(!QFileInfo::exists(first));
  QCOMPARE(deletedSpy.count(), 1);
  QCOMPARE(deletedSpy.first().at(0).toString(), first);
  QVERIFY(!tree.model()->indexForPath(first).isValid());

  tree.resize(640, 420);
  tree.show();
  QCoreApplication::processEvents();
  QVERIFY(tree.focusPath(second));
  QTest::keyClick(tree.treeView(), Qt::Key_Delete);
  QCOMPARE(asked.size(), 3);
  QVERIFY(!QFileInfo::exists(second));
  QCOMPARE(deletedSpy.count(), 2);
}

void MediaTest::mediaTreeDeletePreservesTrailingWhitespaceInPath() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString ordinary = tempDir.filePath("movie.mkv");
  const QString trailingSpace = ordinary + QLatin1Char(' ');
  QVERIFY(writeDummyFile(ordinary));
  QVERIFY(writeDummyFile(trailingSpace));

  MediaTreeWidget tree(nullptr);
  tree.setDeleteConfirmation([](const QString &) { return true; });
  QVERIFY(tree.deleteFile(trailingSpace));
  QVERIFY(QFileInfo::exists(ordinary));
  QVERIFY(!QFileInfo::exists(trailingSpace));
}

void MediaTest::mediaTreeDeleteFocusesNextFileThenNextFolder() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString rootMedia = tempDir.filePath("Series");
  const QString showA = rootMedia + "/Show A";
  const QString showB = rootMedia + "/Show B";
  const QString showC = rootMedia + "/Show C";
  QVERIFY(writeDummyFile(showA + "/a1.mkv"));
  QVERIFY(writeDummyFile(showA + "/a2.mkv"));
  QVERIFY(writeDummyFile(showB + "/b1.mkv"));
  QVERIFY(writeDummyFile(showC + "/c1.mkv"));

  MediaTreeWidget tree(nullptr);
  tree.resize(640, 420);
  tree.setRootFolders({rootMedia});
  tree.setDeleteConfirmation([](const QString &) { return true; });
  tree.show();
  QCoreApplication::processEvents();

  QTreeView *view = tree.treeView();
  QVERIFY(tree.focusPath(showA + "/a1.mkv"));
  QVERIFY(view->isExpanded(tree.model()->indexForPath(showA)));

  QTest::keyClick(view, Qt::Key_Delete);
  QVERIFY(!QFileInfo::exists(showA + "/a1.mkv"));
  QCOMPARE(tree.currentPath(), showA + "/a2.mkv");
  QVERIFY(view->isExpanded(tree.model()->indexForPath(showA)));
  QVERIFY(view->hasFocus());

  QTest::keyClick(view, Qt::Key_Delete);
  QVERIFY(!QFileInfo::exists(showA + "/a2.mkv"));
  QCOMPARE(tree.currentPath(), showB);

  QVERIFY(tree.focusPath(showB + "/b1.mkv"));
  QTest::keyClick(view, Qt::Key_Delete);
  QCOMPARE(tree.currentPath(), showC);

  QVERIFY(tree.focusPath(showC + "/c1.mkv"));
  QTest::keyClick(view, Qt::Key_Delete);
  QCOMPARE(tree.currentPath(), showC);
}

void MediaTest::mediaTreeLabelsOnlyTopLevelChildren() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString rootMedia = tempDir.filePath("Downloads");
  const QString markedRoot = rootMedia + "/Movies";
  const QString release =
      markedRoot + "/[Group] Example Series D (2025) S01 1080p";
  const QString season = release + "/Season 01";
  QVERIFY(writeDummyFile(release + "/Example Series D S01E01.mkv"));
  QVERIFY(writeDummyFile(season + "/Example Series D S01E02.mkv"));

  MediaTreeWidget tree(nullptr);
  installModelTester(tree.model(), &tree);
  tree.setRootFolders({markedRoot});
  // Labels arrive after the tree is built, as they do when the Watchlist popup
  // resolves the tracked titles of its marked folders.
  tree.setChildDisplayNames({{release, QStringLiteral("Example Series D")},
                             {season, QStringLiteral("Nested")}});

  const QModelIndex releaseIndex = tree.model()->indexForPath(release);
  QVERIFY(releaseIndex.isValid());
  QCOMPARE(releaseIndex.data(Qt::DisplayRole).toString(),
           QStringLiteral("Example Series D"));
  QCOMPARE(releaseIndex.data(MediaTreeModel::FullPathRole).toString(), release);
  QCOMPARE(tree.model()
               ->indexForPath(release + "/Example Series D S01E01.mkv")
               .data(Qt::DisplayRole)
               .toString(),
           QStringLiteral("Example Series D S01E01.mkv"));

  QCOMPARE(tree.model()->index(0, 0).data(Qt::DisplayRole).toString(),
           QStringLiteral("Movies"));
  QCOMPARE(tree.model()->indexForPath(season).data(Qt::DisplayRole).toString(),
           QStringLiteral("Season 01"));

  tree.setChildDisplayNames({});
  QCOMPARE(tree.model()->indexForPath(release).data(Qt::DisplayRole).toString(),
           QStringLiteral("[Group] Example Series D (2025) S01 1080p"));
}

void MediaTest::mediaTreeDeletionOnlyRemovesTheChosenFile() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString rootMedia = tempDir.filePath("Downloads");
  const QString showA =
      rootMedia + "/[Group] Example Series D (2025) S01 1080p";
  const QString showB = rootMedia + "/Other Show";
  const QString first = showA + "/one.mkv";
  const QString second = showA + "/two.mkv";
  QVERIFY(writeDummyFile(first));
  QVERIFY(writeDummyFile(second));
  QVERIFY(writeDummyFile(showB + "/one.mkv"));
  QVERIFY(writeDummyFile(rootMedia + "/loose.mkv"));

  MediaTreeWidget tree(nullptr);
  installModelTester(tree.model(), &tree);
  tree.resize(640, 420);
  tree.setRootFolders({rootMedia});
  tree.setChildDisplayNames({{showA, QStringLiteral("Example Series D")}});
  tree.setDeleteConfirmation([](const QString &) { return true; });
  tree.show();
  QCoreApplication::processEvents();

  QSignalSpy deletedSpy(&tree, &MediaTreeWidget::fileDeleted);
  QVERIFY(tree.focusPath(first));
  QTest::keyClick(tree.treeView(), Qt::Key_Delete);

  QVERIFY(!QFileInfo::exists(first));
  QVERIFY(QFileInfo::exists(second));
  QVERIFY(QFileInfo::exists(showB + "/one.mkv"));
  QVERIFY(QFileInfo::exists(rootMedia + "/loose.mkv"));
  QCOMPARE(deletedSpy.count(), 1);
  QCOMPARE(deletedSpy.first().at(0).toString(), first);
  QVERIFY(!tree.model()->indexForPath(first).isValid());
  QCOMPARE(tree.currentPath(), second);
  QCOMPARE(tree.model()->indexForPath(showA).data(Qt::DisplayRole).toString(),
           QStringLiteral("Example Series D"));

  QTest::keyClick(tree.treeView(), Qt::Key_Delete);
  QVERIFY(!QFileInfo::exists(second));
  QCOMPARE(deletedSpy.count(), 2);
  QCOMPARE(deletedSpy.last().at(0).toString(), second);
  QVERIFY(QFileInfo::exists(showB + "/one.mkv"));
  QVERIFY(QFileInfo::exists(rootMedia + "/loose.mkv"));
  QCOMPARE(tree.currentPath(), rootMedia + "/loose.mkv");

  QVERIFY(!tree.deleteFile(rootMedia + "/Example Series D"));
  QVERIFY(QFileInfo::exists(showB + "/one.mkv"));
  QVERIFY(QFileInfo::exists(rootMedia + "/loose.mkv"));
  QCOMPARE(deletedSpy.count(), 2);
}

void MediaTest::mediaHistoryTabKeepsFolderNames() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString rootMedia = tempDir.filePath("Series");
  const QString release =
      rootMedia + "/[Group] Example Series D (2025) S01 1080p";
  QVERIFY(writeDummyFile(release + "/Example Series D S01E02.mkv"));

  FolderManager folderMgr;
  folderMgr.setAllFolders({rootMedia});
  SettingsManager settingsMgr;
  CommonUi::ThumbnailManager thumbMgr;
  // The Media & History tab shares the tree widget but never maps titles, so a
  // release folder keeps its real name there.
  MpvBrowserWidget widget(&folderMgr, &settingsMgr, &thumbMgr);
  widget.initialize();
  auto *tree = widget.findChild<MediaTreeWidget *>("mediaHistoryTree");
  QVERIFY(tree);
  const QModelIndex top = tree->model()->index(0, 0);
  QVERIFY(top.isValid());
  const QModelIndex child = tree->model()->index(0, 0, top);
  QVERIFY(child.isValid());
  QCOMPARE(child.data(Qt::DisplayRole).toString(),
           QStringLiteral("[Group] Example Series D (2025) S01 1080p"));
}

void MediaTest::mediaHistoryHidesTorrentRowsWithoutStreamIdentity() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  // The tab reads mpv's history log from $HOME; point it at an empty scratch
  // one.
  const QString fakeHome = tempDir.filePath("home");
  QVERIFY(QDir().mkpath(fakeHome + "/.config/mpv"));
  const QByteArray previousHome = qgetenv("HOME");
  const auto restoreHome =
      qScopeGuard([&previousHome]() { qputenv("HOME", previousHome); });
  qputenv("HOME", fakeHome.toUtf8());
  const WatchlistCacheFileGuard cacheGuard;

  // The daemon recorded a peer's stream URL under a title but kept no torrent
  // identity for it, so resuming from this row would stream nothing.
  MediaItem identityless;
  identityless.id = QStringLiteral("tt100");
  identityless.title = QStringLiteral("Identity-less Show");
  identityless.torrentLastWatchedAt =
      QDateTime::currentDateTimeUtc().addSecs(-60);
  identityless.torrentLastWatchedPath =
      QStringLiteral("Season 1/Identity-less S01E02.mkv");
  identityless.torrentLastWatchedPosition = 42.0;

  MediaItem resumable;
  resumable.id = QStringLiteral("tt200");
  resumable.title = QStringLiteral("Resumable Show");
  resumable.torrentLastWatchedAt = QDateTime::currentDateTimeUtc();
  resumable.torrentLastWatchedPath =
      QStringLiteral("Season 1/Resumable S01E03.mkv");
  resumable.torrentLastWatchedHash = QString(40, QLatin1Char('b'));
  resumable.torrentLastWatchedSource =
      QStringLiteral("magnet:?xt=urn:btih:%1")
          .arg(resumable.torrentLastWatchedHash);
  resumable.torrentLastWatchedFileID = 3;
  resumable.torrentLastWatchedPosition = 12.0;
  QVERIFY(WatchlistCache::save({identityless, resumable}));

  FolderManager folderMgr;
  SettingsManager settingsMgr;
  CommonUi::ThumbnailManager thumbMgr;
  MpvBrowserWidget widget(&folderMgr, &settingsMgr, &thumbMgr, nullptr, nullptr,
                          [] { return WatchlistRepository::loadCachedSnapshot(); });
  widget.resize(900, 600);
  widget.show();
  widget.initialize();

  auto *historyView = widget.findChild<QListView *>();
  QVERIFY(historyView);
  QTRY_COMPARE(historyView->model()->rowCount(), 1);
  qputenv("HOME", previousHome);
  QCOMPARE(
      historyView->model()->index(0, 0).data(HistoryModel::PathRole).toString(),
      QStringLiteral("torrent:%1:3").arg(resumable.torrentLastWatchedHash));
}

void MediaTest::mediaTreePopupFocusesTargetAndClosesOnOutsideClick() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString rootMedia = tempDir.filePath("Movies");
  const QString movie = rootMedia + "/Example Novel C Part Two.mkv";
  QVERIFY(writeDummyFile(movie));

  QWidget host;
  host.resize(900, 640);
  host.show();
  QCoreApplication::processEvents();

  MediaTreePopup popup(nullptr, &host);
  popup.showAtPath({rootMedia}, movie, movie);
  QVERIFY(popup.isVisible());
  QCOMPARE(popup.treeWidget()->currentPath(), movie);
  QCOMPARE(popup.treeWidget()->lastPlayedPath(), movie);
  QVERIFY(popup.headerLabel()->text().contains("Example Novel C Part Two.mkv"));

  QTest::mouseClick(&popup, Qt::LeftButton, Qt::NoModifier, QPoint(4, 4));
  QVERIFY(!popup.isVisible());
}

void MediaTest::mediaTreePopupDoesNotAddUnmarkedTargetAsRoot() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString markedRoot = tempDir.filePath("Movies");
  const QString unmarkedRoot = tempDir.filePath("Downloads");
  const QString target = unmarkedRoot + "/episode.mkv";
  QVERIFY(QDir().mkpath(markedRoot));
  QVERIFY(writeDummyFile(target));

  QWidget host;
  host.resize(900, 640);
  host.show();
  QCoreApplication::processEvents();

  MediaTreePopup popup(nullptr, &host);
  popup.showAtPath({markedRoot}, target);
  QVERIFY(popup.isVisible());
  QCOMPARE(popup.treeWidget()->model()->rowCount(), 1);
  QCOMPARE(popup.treeWidget()
               ->model()
               ->index(0, 0)
               .data(MediaTreeModel::FullPathRole)
               .toString(),
           markedRoot);
  QVERIFY(!popup.treeWidget()->model()->indexForPath(target).isValid());
}

void MediaTest::mediaTreePopupDrawsOneRoundedFrame() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString rootMedia = tempDir.filePath("Movies");
  const QString movie = rootMedia + "/Example Novel C Part Two.mkv";
  QVERIFY(writeDummyFile(movie));

  CommonUi::applyTheme(qApp);

  QWidget host;
  host.resize(900, 640);
  host.show();
  QCoreApplication::processEvents();

  MediaTreePopup popup(nullptr, &host);
  popup.showAtPath({rootMedia}, movie, movie);
  QVERIFY(popup.isVisible());

  auto *tree = popup.treeWidget()->treeView();
  QVERIFY(tree);
  tree->clearSelection();
  QCoreApplication::processEvents();

  const QPixmap shot = popup.grab();
  const QImage image = shot.toImage();
  const qreal dpr = shot.devicePixelRatio();
  const auto colorAt = [&image, dpr](const QPoint &point) {
    return image.pixelColor(
        QPoint(qRound(point.x() * dpr), qRound(point.y() * dpr)));
  };
  const QColor surface = CommonUi::themeColor(CommonUi::ColorRole::Surface);

  const QRect panelRect(popup.panel()->mapTo(&popup, QPoint(0, 0)),
                        popup.panel()->size());
  QVERIFY(panelRect.width() > 40);
  const QColor panelTop =
      colorAt(QPoint(panelRect.center().x(), panelRect.top()));
  QVERIFY(panelTop != CommonUi::themeColor(CommonUi::ColorRole::Border));
  QVERIFY(panelTop != surface);
  QCOMPARE(colorAt(panelRect.center()), surface);

  const QRect treeRect(tree->mapTo(&popup, QPoint(0, 0)), tree->size());
  QVERIFY(treeRect.width() > 40);
  int edgePixels = 0;
  for (int x = treeRect.left() + 8; x < treeRect.right() - 8; x += 13) {
    ++edgePixels;
    QVERIFY(colorAt(QPoint(x, treeRect.top())) == surface);
    QVERIFY(colorAt(QPoint(x, treeRect.bottom())) == surface);
  }
  QVERIFY(edgePixels > 3);

  // A selected row is one bar too: it starts at the viewport's left edge, so
  // the branch strip is part of it instead of a second rounded box beside it.
  const QModelIndex folder = tree->model()->index(0, 0);
  QVERIFY(folder.isValid());
  const QModelIndex file = tree->model()->index(0, 0, folder);
  QVERIFY(file.isValid());
  tree->selectionModel()->select(file, QItemSelectionModel::ClearAndSelect |
                                           QItemSelectionModel::Rows);
  QCoreApplication::processEvents();

  const QImage rowShot = tree->viewport()->grab().toImage();
  const QRect rowRect = tree->visualRect(file);
  const QColor selection = CommonUi::themeColor(CommonUi::ColorRole::Selection);
  QCOMPARE(rowShot.pixelColor(0, rowRect.center().y()), selection);
  QCOMPARE(rowShot.pixelColor(rowRect.left() + 1, rowRect.center().y()),
           selection);
  // Rounded ends: the outer corner pixels stay the surface colour.
  QVERIFY(rowShot.pixelColor(0, rowRect.top()) != selection);
  QVERIFY(rowShot.pixelColor(0, rowRect.bottom()) != selection);
}

void MediaTest::mediaHistorySelectionFocusesMatchingTreePath() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString rootMedia = tempDir.filePath("Series");
  const QString kept = rootMedia + "/Show/Show S01E01.mkv";
  QVERIFY(writeDummyFile(kept));
  const QString gone = rootMedia + "/Vanished/Vanished S01E01.mkv";
  QVERIFY(!QFileInfo::exists(rootMedia + "/Vanished"));

  // The tab reads mpv's history log from $HOME; point HOME at a scratch one.
  const QString fakeHome = tempDir.filePath("home");
  QVERIFY(QDir().mkpath(fakeHome + "/.config/mpv"));
  QFile log(fakeHome + "/.config/mpv/mpvHistory.log");
  QVERIFY(log.open(QIODevice::WriteOnly));
  log.write(QStringLiteral("2020-10-24 10:00:00 %1\n").arg(gone).toUtf8());
  log.write(QStringLiteral("2020-10-23 10:00:00 %1\n").arg(kept).toUtf8());
  log.close();

  const QByteArray previousHome = qgetenv("HOME");
  const auto restoreHome =
      qScopeGuard([&previousHome]() { qputenv("HOME", previousHome); });
  qputenv("HOME", fakeHome.toUtf8());

  FolderManager folderMgr;
  folderMgr.setAllFolders({rootMedia});
  SettingsManager settingsMgr;
  CommonUi::ThumbnailManager thumbMgr;
  MpvBrowserWidget widget(&folderMgr, &settingsMgr, &thumbMgr);
  widget.resize(900, 600);
  widget.show();
  widget.initialize();

  auto *historyView = widget.findChild<QListView *>();
  auto *tree = widget.findChild<MediaTreeWidget *>("mediaHistoryTree");
  QVERIFY(historyView);
  QVERIFY(tree);
  QTRY_COMPARE(historyView->model()->rowCount(), 2);
  qputenv("HOME", previousHome);

  const auto rowForPath = [&](const QString &path) {
    for (int row = 0; row < historyView->model()->rowCount(); ++row) {
      const QModelIndex index = historyView->model()->index(row, 0);
      if (index.data(HistoryModel::PathRole).toString() == path) {
        return row;
      }
    }
    return -1;
  };
  const int keptRow = rowForPath(kept);
  const int goneRow = rowForPath(gone);
  QVERIFY(keptRow >= 0);
  QVERIFY(goneRow >= 0);

  historyView->setCurrentIndex(historyView->model()->index(goneRow, 0));
  QCoreApplication::processEvents();
  QCOMPARE(tree->currentPath(), rootMedia);
  historyView->setCurrentIndex(historyView->model()->index(keptRow, 0));
  QCoreApplication::processEvents();
  QCOMPARE(tree->currentPath(), kept);
}

void MediaTest::mediaHistoryTabUsesSharedSingleClickTree() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString rootMedia = tempDir.filePath("Series");
  QVERIFY(writeDummyFile(rootMedia + "/Show/Show S01E01.mkv"));

  FolderManager folderMgr;
  folderMgr.setAllFolders({rootMedia});
  SettingsManager settingsMgr;
  CommonUi::ThumbnailManager thumbMgr;

  // Constructing the tab must not depend on the media tree existing yet: its
  // history view filters events from the moment it is built. Opening the tab
  // (initialize) is what builds the tree.
  MpvBrowserWidget widget(&folderMgr, &settingsMgr, &thumbMgr);
  widget.resize(900, 600);
  widget.show();
  auto *tree = widget.findChild<MediaTreeWidget *>("mediaHistoryTree");
  QVERIFY(tree);
  QCOMPARE(tree->model()->rowCount(), 0);
  widget.initialize();
  QCoreApplication::processEvents();

  QVERIFY(tree->model()->rowCount() > 0);
  const QModelIndex top = tree->model()->index(0, 0);
  QCOMPARE(top.data(Qt::DisplayRole).toString(), QStringLiteral("Series"));
  QVERIFY(!tree->treeView()->isExpanded(top));

  const QRect row = tree->treeView()->visualRect(top);
  QVERIFY(row.isValid());
  QTest::mouseClick(tree->treeView()->viewport(), Qt::LeftButton,
                    Qt::NoModifier, row.center());
  QVERIFY(tree->treeView()->isExpanded(top));
}

void MediaTest::playbackResolverReadsLatestPosition() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString episode =
      tempDir.filePath("series/Example Series I/Season 1/"
                       "[ExampleGroup] Example Series E - S01E07.mkv");
  const QString other = tempDir.filePath("series/Other S01E01.mkv");
  QVERIFY(writeDummyFile(episode));
  QVERIFY(writeDummyFile(other));

  const QString logPath = tempDir.filePath("mpvHistory.log");
  QFile log(logPath);
  QVERIFY(log.open(QIODevice::WriteOnly | QIODevice::Text));
  log.write(QStringLiteral(
                "[Thursday/January 02/01/2020 22:00:00] %1 | length=1433.62 | "
                "time=120.5\n")
                .arg(episode)
                .toUtf8());
  log.write(
      QStringLiteral("[Thursday/January 02/01/2020 23:00:00] %1 | length=900 | "
                     "time=42\n")
          .arg(other)
          .toUtf8());
  log.write(QStringLiteral(
                "[Thursday/January 02/01/2020 23:44:55] %1 | length=1433.62 | "
                "time=493.159\n")
                .arg(episode)
                .toUtf8());
  log.close();

  const PlaybackPosition position =
      PlaybackResolver::latestPositionForPath(logPath, episode);
  QVERIFY(position.found);
  QCOMPARE(position.timeSeconds, 493.159);
  QCOMPARE(position.lengthSeconds, 1433.62);

  const PlaybackPosition otherPosition =
      PlaybackResolver::latestPositionForPath(logPath, other);
  QVERIFY(otherPosition.found);
  QCOMPARE(otherPosition.timeSeconds, 42.0);

  const PlaybackPosition missing = PlaybackResolver::latestPositionForPath(
      logPath, tempDir.filePath("nope.mkv"));
  QVERIFY(!missing.found);
  QCOMPARE(missing.timeSeconds, 0.0);

  QVERIFY(!PlaybackResolver::latestPositionForPath(
               tempDir.filePath("absent.log"), episode)
               .found);

  // The final stop has no newline. The preceding UTF-8 path spans a read
  // boundary.
  const QString accented = tempDir.filePath(QStringLiteral("Épisode.mkv"));
  QVERIFY(writeDummyFile(accented));
  const QByteArray first = accented.toUtf8() + " time=17.5 length=99\r\n";
  const QByteArray last = other.toUtf8() + " time=8 length=12";
  const qsizetype split = first.indexOf(QStringLiteral("É").toUtf8()) + 1;
  const QByteArray padding(65536 - (first.size() - split) - last.size() - 1,
                           ' ');
  QVERIFY(log.open(QIODevice::WriteOnly | QIODevice::Truncate));
  const QByteArray contents = first + padding + '\n' + last;
  QCOMPARE(log.write(contents), contents.size());
  log.close();
  QCOMPARE(
      PlaybackResolver::latestPositionForPath(logPath, accented).timeSeconds,
      17.5);
  QCOMPARE(PlaybackResolver::latestPositionForPath(logPath, other).timeSeconds,
           8.0);
}

void MediaTest::playbackResolverClassifiesCreditsChapters() {
  struct ChapterCase {
    const char *title;
    bool isCredits;
  };
  const QList<ChapterCase> cases = {
      {"Credits", true},        {"End Credits", true},
      {"ENDING", true},         {"Ending Theme", true},
      {"Outro", true},          {"ED", true},
      {"ED 2", true},           {"Staff Roll", true},
      {"The End", true},        {"Closing Credits", true},
      {"Endcard", true},        {"Credits start", true},
      {"credits_end", true},    {"EndingScene", true},
      {"Outro Theme", true},    {"End Credits Part 2", true},
      {"Opening", false},       {"Chapter 01", false},
      {"Part A", false},        {"EDIT", false},
      {"Edited", false},        {"Endgame", false},
      {"Preview", false},       {"", false},
      {"Episode 12", false},    {"Post-credits scene", false},
      {"After Credits", false}, {"Mid-credits stinger", false},
      {"Next", false},          {"Next Episode", false},
      {"Next time on", false}};

  for (const auto &tc : cases) {
    const QString s = QString::fromLatin1(tc.title);
    QVERIFY2(PlaybackResolver::isCreditsChapterTitle(s) == tc.isCredits,
             tc.title);
  }
}

void MediaTest::playbackResolverDetectsPositionInsideCreditsChapter() {
  const QList<MediaChapter> chapters = {
      MediaChapter{0.0, 1300.0, QStringLiteral("Chapter 01")},
      MediaChapter{1300.0, 1433.62, QStringLiteral("ENDING")},
  };

  QVERIFY(!PlaybackResolver::isInsideCreditsChapter(chapters, 100.0));
  QVERIFY(PlaybackResolver::isInsideCreditsChapter(chapters, 1300.0));
  QVERIFY(PlaybackResolver::isInsideCreditsChapter(chapters, 1400.0));
  QVERIFY(PlaybackResolver::isInsideCreditsChapter(chapters, 1433.62));
  QVERIFY(!PlaybackResolver::isInsideCreditsChapter({}, 1400.0));

  const QList<MediaChapter> openingCredits = {
      MediaChapter{0.0, 90.0, QStringLiteral("Opening")},
      MediaChapter{90.0, 1400.0, QStringLiteral("Episode")},
  };
  QVERIFY(!PlaybackResolver::isInsideCreditsChapter(openingCredits, 40.0));

  const QList<MediaChapter> openEnded = {
      MediaChapter{1200.0, 0.0, QStringLiteral("Outro")},
  };
  QVERIFY(PlaybackResolver::isInsideCreditsChapter(openEnded, 5000.0));

  const QList<MediaChapter> postCreditsScene = {
      MediaChapter{0.0, 1200.0, QStringLiteral("Chapter 01")},
      MediaChapter{1200.0, 1300.0, QStringLiteral("Credits")},
      MediaChapter{1300.0, 1400.0, QStringLiteral("After credits scene")},
  };
  QVERIFY(!PlaybackResolver::isInsideCreditsChapter(postCreditsScene, 1250.0));
  QVERIFY(!PlaybackResolver::isInsideCreditsChapter(postCreditsScene, 1350.0));

  const QList<MediaChapter> trailingOutro = {
      MediaChapter{0.0, 1200.0, QStringLiteral("Chapter 01")},
      MediaChapter{1200.0, 1300.0, QStringLiteral("Credits start")},
      MediaChapter{1300.0, 1400.0, QStringLiteral("Outro")},
  };
  QVERIFY(PlaybackResolver::isInsideCreditsChapter(trailingOutro, 1250.0));
  QVERIFY(PlaybackResolver::isInsideCreditsChapter(trailingOutro, 1350.0));

  // A chapter named "Epilogue" is not a credits title: what marks the end there
  // is the shortness of the final chapter (see
  // playbackResolverDetectsPositionInsideShortFinalChapter).
  const QList<MediaChapter> endingThenEpilogue = {
      MediaChapter{0.0, 1200.0, QStringLiteral("Chapter 01")},
      MediaChapter{1200.0, 1350.0, QStringLiteral("Ending")},
      MediaChapter{1350.0, 1414.0, QStringLiteral("Epilogue")},
  };
  QVERIFY(
      !PlaybackResolver::isInsideCreditsChapter(endingThenEpilogue, 1300.0));
  QVERIFY(
      !PlaybackResolver::isInsideCreditsChapter(endingThenEpilogue, 1380.0));

  for (const QString &previewTitle :
       {QStringLiteral("Preview"), QStringLiteral("Next"),
        QStringLiteral("Next Episode")}) {
    const QList<MediaChapter> edThenPreview = {
        MediaChapter{0.0, 1300.0, QStringLiteral("Chapter 01")},
        MediaChapter{1300.0, 1400.0, QStringLiteral("ED")},
        MediaChapter{1400.0, 1450.0, previewTitle},
    };
    QVERIFY2(PlaybackResolver::isInsideCreditsChapter(edThenPreview, 1350.0),
             qPrintable(previewTitle));
    QVERIFY2(PlaybackResolver::isInsideCreditsChapter(edThenPreview, 1420.0),
             qPrintable(previewTitle));
    QVERIFY2(!PlaybackResolver::isInsideCreditsChapter(edThenPreview, 1200.0),
             qPrintable(previewTitle));
  }

  const QList<MediaChapter> earlyPreview = {
      MediaChapter{0.0, 600.0, QStringLiteral("Chapter 01")},
      MediaChapter{600.0, 700.0, QStringLiteral("Preview")},
      MediaChapter{700.0, 1400.0, QStringLiteral("Chapter 02")},
  };
  QVERIFY(!PlaybackResolver::isInsideCreditsChapter(earlyPreview, 650.0));

  const QList<MediaChapter> previewThenScene = {
      MediaChapter{0.0, 1200.0, QStringLiteral("Chapter 01")},
      MediaChapter{1200.0, 1300.0, QStringLiteral("Credits")},
      MediaChapter{1300.0, 1350.0, QStringLiteral("Preview")},
      MediaChapter{1350.0, 1400.0, QStringLiteral("After credits scene")},
  };
  QVERIFY(!PlaybackResolver::isInsideCreditsChapter(previewThenScene, 1250.0));
}

void MediaTest::playbackResolverParsesSeasonEpisodeFromName() {
  struct TestCase {
    QString path;
    int season;
    int episode;
    bool valid;
  };
  const QList<TestCase> cases = {
      {"[ExampleGroup] Example Series E - S01E07.mkv", 1, 7, true},
      {"S01E01-I Hate This World [9787AFBA].mkv", 1, 1, true},
      {"/media/Show/show.s02e13.1080p.mkv", 2, 13, true},
      {"/media/Show/Show 1x04.mkv", 1, 4, true},
      {"/media/Show/Show Season 3 Episode 2.mkv", 3, 2, true},
      {"/media/Show/Show Season.1.Episode.1.mkv", 1, 1, true},
      {"/media/Show/S1.Episode.1.mkv", 1, 1, true},
      {"/media/Show/Season.1.E.2.mkv", 1, 2, true},
      {"/media/Show/Season.1/E09.mkv", 1, 9, true},
      {"/media/Show/Season 2 (random string)/Show E12.mkv", 2, 12, true},
      // Episode-only names in a season folder may spell out the marker.
      {"/media/Show/Season 1/Show Episode 12.mkv", 1, 12, true},
      {"/media/Show/Season 2/Show Ep. 4.mkv", 2, 4, true},
      {"/media/Show/Season 3/Show EP03.mkv", 3, 3, true},
      // ... but with no season anywhere the contract cannot be met.
      {"/media/Show/Show Ep02.mkv", 0, 0, false},
      {"Example Series J Ep01.mp4", 0, 0, false},
      // Aspect ratios are tags, not episode codes.
      {"Show 16x9.mkv", 0, 0, false},
      {"Show 4x3.1080p.mkv", 0, 0, false},
      {"Show 21x9.2160p.mkv", 0, 0, false},
      // ... and the real token after one still decodes.
      {"Show 16x9 1x02.mkv", 1, 2, true},
      {"Show [4x3] S03E04.mkv", 3, 4, true},
      {"/media/Show/Season 1/Episode 123.mkv", 0, 0, false},
      {"/media/Films/Example Novel C Part Two.mkv", 0, 0, false},
      {QString(), 0, 0, false},
  };

  for (const TestCase &testCase : cases) {
    const SeasonEpisodeNumber actual =
        PlaybackResolver::seasonEpisodeFromPath(testCase.path);
    QVERIFY2(actual.isValid() == testCase.valid, qPrintable(testCase.path));
    QCOMPARE(actual.season, testCase.season);
    QCOMPARE(actual.episode, testCase.episode);
  }
}

void MediaTest::playbackResolverBuildsMpvTitleFromFile() {
  struct TestCase {
    QString path;
    QString expected;
  };
  const QList<TestCase> cases = {
      {"/media/Show/Show S01E02 1080p.mkv",
       QStringLiteral("S01E02 · Show S01E02 1080p.mkv")},
      // The season comes from the folder when the file name omits it.
      {"/media/Show/Season 3/E04.mkv", QStringLiteral("S03E04 · E04.mkv")},
      {"/media/Show/show.s02e13.1080p.mkv",
       QStringLiteral("S02E13 · show.s02e13.1080p.mkv")},
      // No season code means no episode prefix, just the file name.
      {"/media/Show/Show - 07.mkv", QStringLiteral("Show - 07.mkv")},
      {"/media/Show/Show Ep02.mkv", QStringLiteral("Show Ep02.mkv")},
      {"/media/Films/Example Novel C Part Two.mkv",
       QStringLiteral("Example Novel C Part Two.mkv")},
      {QString(), QString()},
  };

  for (const TestCase &testCase : cases) {
    QCOMPARE(PlaybackResolver::mpvTitleForFile(testCase.path),
             testCase.expected);
  }
}

void MediaTest::playbackResolverPassesNextEpisodeToMpv() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString seasonDir = tempDir.filePath("Example Series H, Season 2");
  const QString current = seasonDir + "/Example Series H S02E03.mkv";
  const QString next = seasonDir + "/Example Series H S02E04.mkv";
  QVERIFY(writeDummyFile(seasonDir + "/Example Series H S02E02.mkv"));
  QVERIFY(writeDummyFile(current));
  QVERIFY(writeDummyFile(next));

  QTemporaryDir scriptDir;
  QVERIFY(scriptDir.isValid());
  const QString scriptPath = scriptDir.filePath("mymedia_next_episode.lua");
  QFile scriptFile(scriptPath);
  QVERIFY(scriptFile.open(QIODevice::WriteOnly));
  scriptFile.write("-- test script\n");
  scriptFile.close();
  const bool hadScriptOverride = qEnvironmentVariableIsSet("MYMEDIA_NEXT_EPISODE_SCRIPT");
  const QByteArray previousScriptOverride = qgetenv("MYMEDIA_NEXT_EPISODE_SCRIPT");
  QScopeGuard restoreScriptOverride([hadScriptOverride, previousScriptOverride] {
    hadScriptOverride ? qputenv("MYMEDIA_NEXT_EPISODE_SCRIPT", previousScriptOverride)
                      : qunsetenv("MYMEDIA_NEXT_EPISODE_SCRIPT");
  });
  qputenv("MYMEDIA_NEXT_EPISODE_SCRIPT", scriptPath.toUtf8());

  const QStringList arguments = PlaybackResolver::mpvArgumentsForFile(
      current, QStringLiteral("tt7000005"), 0.0);
  QVERIFY(arguments.contains(QStringLiteral("--script=") + scriptPath));
  const QString optionPrefix =
      QStringLiteral("--script-opt=mymedia_next_episode-next_up=");
  const auto option = std::find_if(arguments.cbegin(), arguments.cend(),
                                   [&optionPrefix](const QString &argument) {
                                     return argument.startsWith(optionPrefix);
                                   });
  QVERIFY(option != arguments.cend());
  const QByteArray encodedPath = option->mid(optionPrefix.size()).toLatin1();
  QCOMPARE(QByteArray::fromPercentEncoding(encodedPath),
           QFileInfo(next).absoluteFilePath().toUtf8());
  QVERIFY(encodedPath.contains("%2C"));
  QVERIFY(encodedPath.contains("%20"));
  QCOMPARE(arguments.at(arguments.size() - 2), QFileInfo(current).absoluteFilePath());
  QCOMPARE(arguments.last(), QStringLiteral("--}"));

  qunsetenv("MYMEDIA_NEXT_EPISODE_SCRIPT");
  const QString dataScriptPath =
      QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
      QStringLiteral("/mymedia/mpv/scripts/mymedia_next_episode.lua");
  QVERIFY(QDir().mkpath(QFileInfo(dataScriptPath).absolutePath()));
  QFile dataScript(dataScriptPath);
  QVERIFY(dataScript.open(QIODevice::WriteOnly));
  dataScript.write("-- packaged test script\n");
  dataScript.close();
  const QStringList packagedArguments = PlaybackResolver::mpvArgumentsForFile(
      current, QStringLiteral("tt7000005"), 0.0);
  QVERIFY(packagedArguments.contains(QStringLiteral("--script=") + dataScriptPath));

  const QStringList finalEpisodeArguments =
      PlaybackResolver::mpvArgumentsForFile(next, QStringLiteral("tt7000005"),
                                            0.0);
  QVERIFY(std::none_of(finalEpisodeArguments.cbegin(),
                       finalEpisodeArguments.cend(),
                       [&optionPrefix](const QString &argument) {
                         return argument.startsWith(optionPrefix);
                       }));
}

void MediaTest::playbackResolverFindsNextEpisodeFile() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString seasonDir = tempDir.filePath("Show/Season 1");
  const QString current = seasonDir + "/Show S01E07.mkv";
  QVERIFY(writeDummyFile(seasonDir + "/Show S01E06.mkv"));
  QVERIFY(writeDummyFile(current));
  QVERIFY(writeDummyFile(seasonDir + "/show s01e08 1080p.mkv"));
  QVERIFY(writeDummyFile(seasonDir + "/Show S02E01.mkv"));
  QVERIFY(writeDummyFile(seasonDir + "/Show S01E08.srt"));

  const QString next = PlaybackResolver::findNextEpisodeFile(
      current, PlaybackResolver::seasonEpisodeFromPath(current));
  QCOMPARE(next,
           QFileInfo(seasonDir + "/show s01e08 1080p.mkv").absoluteFilePath());

  const QString finale = seasonDir + "/Show S01E08.mkv";
  QVERIFY(writeDummyFile(finale));
  QVERIFY(PlaybackResolver::findNextEpisodeFile(
              finale, PlaybackResolver::seasonEpisodeFromPath(finale))
              .isEmpty());
  QVERIFY(PlaybackResolver::findNextEpisodeFile(
              tempDir.filePath("Films/Example Novel C Part Two.mkv"),
              SeasonEpisodeNumber{})
              .isEmpty());
}

void MediaTest::playbackResolverFindsNextEpisodeForEpisodeOnlySeasonFolder() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString seasonDir = tempDir.filePath("Show/Season 1");
  const QString current = seasonDir + "/Show E05.mkv";
  QVERIFY(writeDummyFile(current));
  QVERIFY(writeDummyFile(seasonDir + "/Show E04.mkv"));
  QVERIFY(writeDummyFile(seasonDir + "/Show E06.mkv"));
  QVERIFY(writeDummyFile(seasonDir + "/Show E07.srt"));

  // The sibling names carry no season of their own; it has to come from the
  // folder the current episode was resolved from.
  QCOMPARE(PlaybackResolver::findNextEpisodeFile(
               current, PlaybackResolver::seasonEpisodeFromPath(current)),
           QFileInfo(seasonDir + "/Show E06.mkv").absoluteFilePath());

  // The same with a spelled-out marker and a subtitle file that is skipped.
  const QString spelled = seasonDir + "/Show Episode 11.mkv";
  QVERIFY(writeDummyFile(spelled));
  QVERIFY(writeDummyFile(seasonDir + "/Show Episode 12.srt"));
  QVERIFY(writeDummyFile(seasonDir + "/Show Episode 12.mkv"));
  QCOMPARE(PlaybackResolver::findNextEpisodeFile(
               spelled, PlaybackResolver::seasonEpisodeFromPath(spelled)),
           QFileInfo(seasonDir + "/Show Episode 12.mkv").absoluteFilePath());

  // A dashed current name has no season but still advances onto an explicitly
  // season-coded sibling in the same folder.
  const QString dashed = seasonDir + "/Show - 07.mkv";
  QVERIFY(writeDummyFile(dashed));
  QVERIFY(writeDummyFile(seasonDir + "/Show S01E08.mkv"));
  QCOMPARE(PlaybackResolver::findNextEpisodeFile(
               dashed, PlaybackResolver::seasonEpisodeFromPath(dashed)),
           QFileInfo(seasonDir + "/Show S01E08.mkv").absoluteFilePath());
}

void MediaTest::playbackResolverFindsNextEpisodeForDashedReleaseNames_data() {
  QTest::addColumn<QString>("currentName");
  QTest::addColumn<QStringList>("folderFiles");
  QTest::addColumn<QString>("expectedName");

  QTest::newRow("batched release")
      << QStringLiteral("[ExampleGroup] Example Series B - 01v2 [346DABB1].mkv")
      << QStringList{QStringLiteral(
             "[ExampleGroup] Example Series B - 02 [346DABB1].mkv")}
      << QStringLiteral("[ExampleGroup] Example Series B - 02 [346DABB1].mkv");
  QTest::newRow("plain dashed name")
      << QStringLiteral("Show - 07 (1080p).mkv")
      << QStringList{QStringLiteral("Show - 08 (1080p).mkv")}
      << QStringLiteral("Show - 08 (1080p).mkv");
  QTest::newRow("gap") << QStringLiteral("Show - 07.mkv")
                       << QStringList{QStringLiteral("Show - 09.mkv")}
                       << QString();
  // A dashed name has no season, but an explicitly coded sibling with the next
  // episode number still belongs to the same folder (and show).
  QTest::newRow("season-coded sibling")
      << QStringLiteral("Show - 07.mkv")
      << QStringList{QStringLiteral("Show S01E08.mkv")}
      << QStringLiteral("Show S01E08.mkv");
  QTest::newRow("resolution tag")
      << QStringLiteral("Show - 07.mkv")
      << QStringList{QStringLiteral("Show - 1080p.mkv")} << QString();
  QTest::newRow("year in the title")
      << QStringLiteral("Blade Runner - 2049.mkv")
      << QStringList{QStringLiteral("Blade Runner - 2050.mkv")} << QString();
}

void MediaTest::playbackResolverFindsNextEpisodeForDashedReleaseNames() {
  QFETCH(QString, currentName);
  QFETCH(QStringList, folderFiles);
  QFETCH(QString, expectedName);

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString folder =
      tempDir.filePath(QStringLiteral("01 - Example Series B"));
  const QString current = folder + QLatin1Char('/') + currentName;
  QVERIFY(writeDummyFile(current));
  for (const QString &name : folderFiles) {
    QVERIFY(writeDummyFile(folder + QLatin1Char('/') + name));
  }

  const QString next = PlaybackResolver::findNextEpisodeFile(
      current, PlaybackResolver::seasonEpisodeFromPath(current));
  QCOMPARE(next, expectedName.isEmpty()
                     ? QString()
                     : QFileInfo(folder + QLatin1Char('/') + expectedName)
                           .absoluteFilePath());
}

void MediaTest::playbackResolverFindsNextEpisodeForTaggedReleaseNames() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString folder = tempDir.filePath(
      QStringLiteral("[BD]Otome Game Sekai wa Mob ni Kibishii Sekai desu"));
  const QString stem =
      QStringLiteral("[DB]Otome Game Sekai wa Mob ni Kibishii Sekai desu_-_%1_"
                     "(Dual Audio_10bit_BD1080p_x265).mkv");
  const QString current =
      folder + QLatin1Char('/') + stem.arg(QStringLiteral("01"));
  QVERIFY(writeDummyFile(current));
  QVERIFY(writeDummyFile(folder + QLatin1Char('/') +
                         stem.arg(QStringLiteral("02"))));
  QVERIFY(writeDummyFile(folder + QLatin1Char('/') +
                         stem.arg(QStringLiteral("03"))));

  // The name carries no SxxExx code, so the next episode comes from the
  // underscore-separated number that the tags in parentheses hide.
  QCOMPARE(PlaybackResolver::findNextEpisodeFile(
               current, PlaybackResolver::seasonEpisodeFromPath(current)),
           QFileInfo(folder + QLatin1Char('/') + stem.arg(QStringLiteral("02")))
               .absoluteFilePath());
}

void MediaTest::playbackResolverAdvancesPastEdAndPreview_data() {
  QTest::addColumn<double>("stopSeconds");
  QTest::addColumn<bool>("advances");

  QTest::newRow("inside the ED") << 1350.0 << true;
  QTest::newRow("inside the preview that follows it") << 1420.0 << true;
  QTest::newRow("at the end of the file") << 1433.62 << true;
  QTest::newRow("before the ED") << 1200.0 << false;
}

void MediaTest::playbackResolverAdvancesPastEdAndPreview() {
  QFETCH(double, stopSeconds);
  QFETCH(bool, advances);

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString folder = tempDir.filePath(QStringLiteral(
      "[ExampleGroup] Example Series B (BD 1080p)/01 - Example Series B"));
  const QString current =
      folder +
      QStringLiteral("/[ExampleGroup] Example Series B - 01v2 [346DABB1].mkv");
  const QString next =
      folder +
      QStringLiteral("/[ExampleGroup] Example Series B - 02 [346DABB1].mkv");
  QVERIFY(writeDummyFile(current));
  QVERIFY(writeDummyFile(next));

  const QString binDir = tempDir.filePath(QStringLiteral("bin"));
  QVERIFY(QDir().mkpath(binDir));
  const QString ffprobe = binDir + QStringLiteral("/ffprobe");
  QVERIFY(writeTestFile(
      ffprobe, "#!/bin/sh\n"
               "cat <<'EOF'\n"
               "{\"chapters\":[{\"start_time\":\"0.000000\",\"end_time\":"
               "\"1300.000000\","
               "\"tags\":{\"title\":\"Chapter 01\"}},"
               "{\"start_time\":\"1300.000000\",\"end_time\":\"1400.000000\","
               "\"tags\":{\"title\":\"ED\"}},"
               "{\"start_time\":\"1400.000000\",\"end_time\":\"1433.620000\","
               "\"tags\":{\"title\":\"Preview\"}}]}\n"
               "EOF\n"));
  QFile script(ffprobe);
  QVERIFY(script.setPermissions(QFileDevice::ReadOwner |
                                QFileDevice::WriteOwner |
                                QFileDevice::ExeOwner));

  const QByteArray previousPath = qgetenv("PATH");
  qputenv("PATH", binDir.toUtf8() + ':' + previousPath);
  const QString target =
      PlaybackResolver::resolvePlayTarget(current, QString(), stopSeconds);
  qputenv("PATH", previousPath);

  QCOMPARE(target, advances ? QFileInfo(next).absoluteFilePath()
                            : QFileInfo(current).absoluteFilePath());
}

void MediaTest::playbackResolverRelocatesRecordedPathAfterRename() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  const QString recorded =
      tempDir.filePath("series/Old Show/Season 1/Old Show S01E09.mkv");
  const QString newShowDir = tempDir.filePath("series/Example Series I");
  const QString newSeasonDir = newShowDir + "/Season 1 (random string)";
  const QString relocated = newSeasonDir + "/S01E09.mkv";
  QVERIFY(writeDummyFile(
      tempDir.filePath("series/Old Show/Season 1/Episode 9 - S01E09.mkv")));
  QVERIFY(writeDummyFile(relocated));
  QVERIFY(writeDummyFile(newSeasonDir + "/S01E10.mkv"));

  QCOMPARE(PlaybackResolver::relocateRecordedPath(recorded, newShowDir),
           QFileInfo(relocated).absoluteFilePath());

  QCOMPARE(PlaybackResolver::relocateRecordedPath(relocated, newShowDir),
           QFileInfo(relocated).absoluteFilePath());

  const QString oldDir = tempDir.filePath("series/Only File Renamed");
  QVERIFY(QDir().mkpath(oldDir));
  const QString oldFileName = oldDir + "/Show S01E03.mkv";
  const QString renamedFile = oldDir + "/Episode 3 (S01E03).mkv";
  QVERIFY(writeDummyFile(renamedFile));
  QCOMPARE(PlaybackResolver::relocateRecordedPath(oldFileName, QString()),
           QFileInfo(renamedFile).absoluteFilePath());

  const QString film = tempDir.filePath("films/Gone Film.mkv");
  QVERIFY(
      PlaybackResolver::relocateRecordedPath(film, tempDir.filePath("films"))
          .isEmpty());
}

void MediaTest::playbackResolverKeepsRelocationWithinRecordedShow() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());

  const QString recorded = tempDir.filePath("Example Series A S02E06.mkv");
  const QString nestedOtherShow =
      tempDir.filePath("series/Haunted Hotel/Haunted Hotel S02E06.mkv");
  QVERIFY(writeDummyFile(nestedOtherShow));

  QVERIFY(
      PlaybackResolver::relocateRecordedPath(recorded, QString()).isEmpty());

  const QString flatOtherShow = tempDir.filePath("Haunted Hotel S02E06.mkv");
  QVERIFY(writeDummyFile(flatOtherShow));
  QVERIFY(
      PlaybackResolver::relocateRecordedPath(recorded, QString()).isEmpty());

  const QString sameShow =
      tempDir.filePath("Example Series A S02E06 1080p.mkv");
  QVERIFY(writeDummyFile(sameShow));
  QCOMPARE(PlaybackResolver::relocateRecordedPath(recorded, QString()),
           QFileInfo(sameShow).absoluteFilePath());
}

void MediaTest::playbackResolverChoosesNextEpisodeAtCredits() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString dir = tempDir.filePath("Show");
  const QString current = dir + "/Show S01E07.mkv";
  const QString next = dir + "/Show S01E08.mkv";
  QVERIFY(writeDummyFile(current));
  QVERIFY(writeDummyFile(next));

  const QList<MediaChapter> chapters = {
      MediaChapter{0.0, 1300.0, QStringLiteral("Chapter 01")},
      MediaChapter{1300.0, 1433.62, QStringLiteral("End Credits")},
  };
  PlaybackPosition position;
  position.found = true;
  position.lengthSeconds = 1433.62;

  position.timeSeconds = 120.0;
  QCOMPARE(PlaybackResolver::choosePlayTarget(current, position, chapters),
           current);

  position.timeSeconds = 1350.0;
  QCOMPARE(PlaybackResolver::choosePlayTarget(current, position, chapters),
           next);

  const QList<MediaChapter> edThenPreview = {
      MediaChapter{0.0, 1300.0, QStringLiteral("Chapter 01")},
      MediaChapter{1300.0, 1400.0, QStringLiteral("ED")},
      MediaChapter{1400.0, 1433.62, QStringLiteral("Preview")},
  };
  position.timeSeconds = 1380.0;
  QCOMPARE(PlaybackResolver::choosePlayTarget(current, position, edThenPreview),
           next);
  position.timeSeconds = 1420.0;
  QCOMPARE(PlaybackResolver::choosePlayTarget(current, position, edThenPreview),
           next);

  QCOMPARE(PlaybackResolver::choosePlayTarget(current, position, {}), current);

  const QString film = dir + "/Example Novel C Part Two.mkv";
  QVERIFY(writeDummyFile(film));
  QCOMPARE(PlaybackResolver::choosePlayTarget(film, position, chapters), film);

  PlaybackPosition neverPlayed;
  QCOMPARE(PlaybackResolver::choosePlayTarget(current, neverPlayed, chapters),
           current);

  // Example Series H S02E02 has a 65-second credits chapter. Stopping near its
  // start must advance even though the file is nowhere near the end-of-file
  // window.
  const QString creditsDir = tempDir.filePath("Example Series H Season 2");
  const QString creditsE02 =
      creditsDir + "/Example Series H S02E02 Episode Two.mkv";
  const QString creditsE03 =
      creditsDir + "/Example Series H S02E03 Episode Three.mkv";
  QVERIFY(writeDummyFile(creditsE02));
  QVERIFY(writeDummyFile(creditsE03));
  PlaybackPosition creditsPosition;
  creditsPosition.found = true;
  creditsPosition.timeSeconds = 2586.2;
  creditsPosition.lengthSeconds = 2651.456;
  const QList<MediaChapter> creditsChapters = {
      MediaChapter{2586.0, 2651.456, QStringLiteral("Credits")},
  };
  QVERIFY(creditsPosition.lengthSeconds - creditsPosition.timeSeconds > 60.0);
  QCOMPARE(PlaybackResolver::choosePlayTarget(creditsE02, creditsPosition,
                                              creditsChapters),
           creditsE03);
}

void MediaTest::playbackResolverProbesChaptersAndResolvesPlayTarget() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString dir = tempDir.filePath("Show");
  const QString current = dir + "/Show S01E07.mkv";
  const QString next = dir + "/Show S01E08.mkv";
  QVERIFY(writeDummyFile(current));
  QVERIFY(writeDummyFile(next));

  const QString binDir = installCreditsFfprobe(tempDir.filePath("bin"));
  QVERIFY(!binDir.isEmpty());

  const QByteArray previousPath = qgetenv("PATH");
  const auto restorePath =
      qScopeGuard([&previousPath]() { qputenv("PATH", previousPath); });
  qputenv("PATH", binDir.toUtf8() + ':' + previousPath);

  const QList<MediaChapter> chapters = PlaybackResolver::probeChapters(current);
  QCOMPARE(chapters.size(), 2);
  QCOMPARE(chapters.at(1).title, QStringLiteral("End Credits"));
  QCOMPARE(chapters.at(1).startSeconds, 1300.0);

  const QString logPath = tempDir.filePath("mpvHistory.log");
  QFile log(logPath);
  QVERIFY(log.open(QIODevice::WriteOnly | QIODevice::Text));
  log.write(QStringLiteral(
                "[Thursday/January 02/01/2020 23:44:55] %1 | length=1433.62 | "
                "time=493.159\n")
                .arg(current)
                .toUtf8());
  log.close();

  QCOMPARE(PlaybackResolver::resolvePlayTarget(current, logPath, std::nullopt),
           current);

  QVERIFY(
      log.open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text));
  log.write(QStringLiteral(
                "[Thursday/January 02/01/2020 23:59:55] %1 | length=1433.62 | "
                "time=1400\n")
                .arg(current)
                .toUtf8());
  log.close();

  QCOMPARE(PlaybackResolver::resolvePlayTarget(current, logPath, std::nullopt),
           next);
  QCOMPARE(PlaybackResolver::resolvePlayTarget(
               current, tempDir.filePath("none.log"), std::nullopt),
           current);

  QCOMPARE(PlaybackResolver::resolvePlayTarget(
               current, tempDir.filePath("none.log"), 1400.0),
           next);
  QCOMPARE(PlaybackResolver::resolvePlayTarget(
               current, tempDir.filePath("none.log"), 493.159),
           current);
}

void MediaTest::playbackResolverParsesDurationJson_data() {
  QTest::addColumn<QByteArray>("json");
  QTest::addColumn<double>("expected");

  QTest::newRow("string-duration")
      << QByteArrayLiteral(R"({"format":{"duration":"2142.000000"}})")
      << 2142.0;
  QTest::newRow("numeric-duration")
      << QByteArrayLiteral(R"({"format":{"duration":1433.62}})") << 1433.62;
  QTest::newRow("na-duration")
      << QByteArrayLiteral(R"({"format":{"duration":"N/A"}})") << 0.0;
  QTest::newRow("negative-duration")
      << QByteArrayLiteral(R"({"format":{"duration":"-1.5"}})") << 0.0;
  QTest::newRow("empty-object") << QByteArrayLiteral("{}") << 0.0;
  QTest::newRow("invalid-json") << QByteArrayLiteral("not json") << 0.0;
}

void MediaTest::playbackResolverDetectsPositionInsideShortFinalChapter() {
  // The real chapters of Example Series L S03E02 (BD 1080p): the Epilogue is
  // the last chapter and lasts under five seconds, so a stop in it is the end
  // of the episode whatever the chapter is called.
  const QList<MediaChapter> dateALive = {
      MediaChapter{0.0, 106.023, QStringLiteral("Prologue")},
      MediaChapter{106.023, 206.998, QStringLiteral("Opening")},
      MediaChapter{206.998, 747.914, QStringLiteral("Part A")},
      MediaChapter{747.914, 1324.990, QStringLiteral("Part B")},
      MediaChapter{1324.990, 1414.997, QStringLiteral("Ending")},
      MediaChapter{1414.997, 1419.960, QStringLiteral("Epilogue")},
  };
  QVERIFY(PlaybackResolver::isInsideShortFinalChapter(dateALive, 1416.0));
  QVERIFY(PlaybackResolver::isInsideShortFinalChapter(dateALive, 1419.96));
  // Past the chapter's end is the near-end-of-file rule's business.
  QVERIFY(!PlaybackResolver::isInsideShortFinalChapter(dateALive, 1421.084));
  QVERIFY(!PlaybackResolver::isInsideShortFinalChapter(dateALive, 1200.0));
  QVERIFY(!PlaybackResolver::isInsideShortFinalChapter({}, 10.0));

  // A long final chapter is ordinary content: no guessing there.
  const QList<MediaChapter> longFinale = {
      MediaChapter{0.0, 1200.0, QStringLiteral("Part A")},
      MediaChapter{1200.0, 1380.0, QStringLiteral("Finale")},
  };
  QVERIFY(!PlaybackResolver::isInsideShortFinalChapter(longFinale, 1300.0));

  // A single chapter covering the whole file is not a tail marker either.
  QVERIFY(!PlaybackResolver::isInsideShortFinalChapter(
      {MediaChapter{0.0, 1421.097, {}}}, 1420.0));

  // Chapters without an end time cannot be measured, so they do not count.
  QVERIFY(!PlaybackResolver::isInsideShortFinalChapter(
      {MediaChapter{0.0, 1000.0, QStringLiteral("Part A")},
       MediaChapter{1000.0, 0.0, QStringLiteral("Epilogue")}},
      1005.0));

  // The last chapter is chosen by start time, not by list order.
  const QList<MediaChapter> unsorted = {
      MediaChapter{1400.0, 1405.0, QStringLiteral("Epilogue")},
      MediaChapter{0.0, 1400.0, QStringLiteral("Part A")},
  };
  QVERIFY(PlaybackResolver::isInsideShortFinalChapter(unsorted, 1401.0));
  QVERIFY(!PlaybackResolver::isInsideShortFinalChapter(unsorted, 900.0));
}

void MediaTest::playbackResolverAdvancesFromAShortFinalChapter() {
  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString dir = tempDir.filePath(
      QStringLiteral("[ExampleGroup] Example Series L Season 03"));
  const QString current =
      dir +
      QStringLiteral("/[ExampleGroup] Example Series L Season 03 - 02.mkv");
  const QString next =
      dir +
      QStringLiteral("/[ExampleGroup] Example Series L Season 03 - 03.mkv");
  QVERIFY(QDir().mkpath(dir));
  QVERIFY(writeDummyFile(current));
  QVERIFY(writeDummyFile(next));

  const QList<MediaChapter> chapters = {
      MediaChapter{0.0, 1324.990, QStringLiteral("Part A")},
      MediaChapter{1324.990, 1414.997, QStringLiteral("Ending")},
      MediaChapter{1414.997, 1419.960, QStringLiteral("Epilogue")},
  };

  PlaybackPosition position;
  position.found = true;
  position.lengthSeconds = 1421.097;

  // Inside the short final chapter: advance, even though the chapter is not
  // called "credits" or "ending".
  position.timeSeconds = 1416.0;
  QCOMPARE(PlaybackResolver::choosePlayTarget(current, position, chapters),
           next);

  // Stopped after it, thirteen milliseconds before the container ends: the
  // near-end-of-file rule still advances.
  position.timeSeconds = 1421.084;
  QCOMPARE(PlaybackResolver::choosePlayTarget(current, position, chapters),
           next);

  // Mid-episode stays put.
  position.timeSeconds = 1200.0;
  QCOMPARE(PlaybackResolver::choosePlayTarget(current, position, chapters),
           current);

  // A long final chapter is not a tail marker.
  const QList<MediaChapter> longFinale = {
      MediaChapter{0.0, 1324.990, QStringLiteral("Part A")},
      MediaChapter{1324.990, 1414.997, QStringLiteral("Finale")},
  };
  position.timeSeconds = 1380.0;
  QCOMPARE(PlaybackResolver::choosePlayTarget(current, position, longFinale),
           current);
}

void MediaTest::playbackResolverParsesDurationJson() {
  QFETCH(QByteArray, json);
  QFETCH(double, expected);
  QCOMPARE(PlaybackResolver::parseDurationJson(json), expected);
}

void MediaTest::playbackResolverAdvancesWhenStoppedWithinOneSecondOfEnd_data() {
  QTest::addColumn<double>("lengthSeconds");
  QTest::addColumn<double>("timeSeconds");
  QTest::addColumn<bool>("expectNext");

  QTest::newRow("past-duration") << 2142.0 << 2142.072 << true;
  QTest::newRow("within-one-second") << 2142.0 << 2141.5 << true;
  QTest::newRow("exactly-one-second-before-end") << 2142.0 << 2141.0 << false;
  QTest::newRow("earlier-in-file") << 2142.0 << 2140.0 << false;
  QTest::newRow("unknown-duration") << 0.0 << 2142.072 << false;
}

void MediaTest::playbackResolverAdvancesWhenStoppedWithinOneSecondOfEnd() {
  QFETCH(double, lengthSeconds);
  QFETCH(double, timeSeconds);
  QFETCH(bool, expectNext);

  QTemporaryDir tempDir;
  QVERIFY(tempDir.isValid());
  const QString dir = tempDir.filePath("Show/Season 01");
  const QString current = dir + "/Show S01E02.mkv";
  const QString next = dir + "/Show S01E03.mkv";
  QVERIFY(writeDummyFile(current));
  QVERIFY(writeDummyFile(next));

  PlaybackPosition position;
  position.found = true;
  position.lengthSeconds = lengthSeconds;
  position.timeSeconds = timeSeconds;
  QCOMPARE(PlaybackResolver::choosePlayTarget(current, position, {}),
           expectNext ? next : current);

  const QString binDir = tempDir.filePath(QStringLiteral("bin"));
  QVERIFY(QDir().mkpath(binDir));
  const QString ffprobe = binDir + QStringLiteral("/ffprobe");
  const QString durationField = lengthSeconds > 0.0
                                    ? QString::number(lengthSeconds, 'f', 6)
                                    : QStringLiteral("N/A");
  QVERIFY(writeTestFile(
      ffprobe,
      QStringLiteral(
          "#!/bin/sh\ncat "
          "<<'EOF'\n{\"format\":{\"duration\":\"%1\"},\"chapters\":[]}\nEOF\n")
          .arg(durationField)
          .toUtf8()));
  QFile script(ffprobe);
  QVERIFY(script.setPermissions(QFileDevice::ReadOwner |
                                QFileDevice::WriteOwner |
                                QFileDevice::ExeOwner));

  const QByteArray previousPath = qgetenv("PATH");
  const auto restorePath =
      qScopeGuard([&previousPath]() { qputenv("PATH", previousPath); });
  qputenv("PATH", binDir.toUtf8() + ':' + previousPath);

  QCOMPARE(PlaybackResolver::resolvePlayTarget(current, QString(), timeSeconds),
           expectNext ? next : current);
}

// The recording names the peer's own file; the served folder turns it into a
// URL.
void MediaTest::remotePlaybackMapsRecordedPathIntoThePeerFolder() {
  const QString folder = QStringLiteral("/mnt/media/Example Series L");
  QCOMPARE(RemotePlayback::relativePath(
               folder + QStringLiteral("/Season 03/S03E05.mkv"), folder),
           QStringLiteral("Season 03/S03E05.mkv"));
  QCOMPARE(RemotePlayback::relativePath(folder + QStringLiteral("/"), folder),
           QStringLiteral("Example Series L"));
  QCOMPARE(RemotePlayback::relativePath(
               QStringLiteral("/other/host/S03E05.mkv"), folder),
           QString());
  QCOMPARE(RemotePlayback::relativePath(
               folder + QStringLiteral(" Extra/S03E05.mkv"), folder),
           QString());
  QCOMPARE(RemotePlayback::relativePath(QString(), folder), QString());
  QCOMPARE(RemotePlayback::relativePath(folder + QStringLiteral("/ep.mkv"),
                                        QString()),
           QString());
}

// A peer's copy can lose the recorded episode, so the name to stream comes from
// the listing it serves, not only from this host's history.
void MediaTest::remotePlaybackFindsThePeersNameForTheRecordedFile() {
  const QStringList names{
      QStringLiteral("Season 1"),
      QStringLiteral("Kill La Kill - S01E08 - Wipe My Own Tears.mkv"),
      QStringLiteral("Kill La Kill - S01E09 - A Once In A Lifetime Chance.mkv"),
  };
  const QString recorded =
      QStringLiteral("Kill La Kill - S01E07 - A Loser I Can't Hate.mkv");

  // E07 is gone; the nearest episode the peer still lists is E08.
  QCOMPARE(RemotePlayback::listedName(recorded, names), names.at(1));
  QCOMPARE(RemotePlayback::listedName(
               QStringLiteral(
                   "kill la kill - s01e09 - a once in a lifetime chance.mkv"),
               names),
           names.at(2));
  // Nothing of that episode, or of another season, means the caller browses.
  QCOMPARE(RemotePlayback::listedName(QStringLiteral("Other Show S02E08.mkv"),
                                      names),
           QString());
  QCOMPARE(RemotePlayback::listedName(QStringLiteral("A Movie.mkv"), names),
           QString());
  QCOMPARE(RemotePlayback::listedName(recorded, {}), QString());

  // Subtitles beside the release share its episode code; only a playable file
  // is a candidate, and E07's sidecar must not shadow the next episode.
  const QStringList withSidecar{
      QStringLiteral("Season 1"),
      QStringLiteral("Kill La Kill - S01E07 - A Loser I Can't Hate.en.srt"),
      QStringLiteral("Kill La Kill - S01E08 - Wipe My Own Tears.mkv"),
  };
  QCOMPARE(RemotePlayback::listedName(recorded, withSidecar),
           withSidecar.at(2));
  QCOMPARE(RemotePlayback::listedName(
               recorded,
               {QStringLiteral(
                   "Kill La Kill - S01E07 - A Loser I Can't Hate.en.srt")}),
           QString());
}

void MediaTest::remotePlaybackEscapesServedUrls() {
  const RemoteMediaSource source{QStringLiteral("127.0.0.1"), 18086,
                                 QStringLiteral("tt7000004"),
                                 QStringLiteral("/mnt/media/Example Series L")};
  QVERIFY(source.isValid());
  QCOMPARE(RemotePlayback::streamBaseUrl(source),
           QStringLiteral("http://127.0.0.1:18086/media/tt7000004/"));
  QCOMPARE(
      RemotePlayback::fileUrl(
          source,
          QStringLiteral(
              "Season 03/[ExampleGroup] Example Series L S03E05 [1080p].mkv")),
      QStringLiteral("http://127.0.0.1:18086/media/tt7000004/Season%2003/"
                     "%5BExampleGroup%5D%20Example%20Series%20L%20S03E05%20%"
                     "5B1080p%5D.mkv"));
  QCOMPARE(
      RemotePlayback::folderUrl(source, QStringLiteral("Season 03")),
      QStringLiteral("http://127.0.0.1:18086/media/tt7000004/Season%2003/"));
  QCOMPARE(RemotePlayback::folderUrl(source, QString()),
           QStringLiteral("http://127.0.0.1:18086/media/tt7000004/"));
  QCOMPARE(RemotePlayback::peerPath(source, QStringLiteral("Season 03/ep.mkv")),
           QStringLiteral("/mnt/media/Example Series L/Season 03/ep.mkv"));

  const RemoteMediaSource invalid;
  QVERIFY(!invalid.isValid());
  QCOMPARE(RemotePlayback::streamBaseUrl(invalid), QString());
  QCOMPARE(RemotePlayback::fileUrl(invalid, QStringLiteral("ep.mkv")),
           QString());
}

void MediaTest::remotePlaybackReadsDavListingAndNextEpisode() {
  const QByteArray multistatus = QByteArrayLiteral(
      "<?xml version=\"1.0\"?>"
      "<D:multistatus xmlns:D=\"DAV:\">"
      "<D:response><D:href>/media/tt1/Season%2003/</D:href>"
      "<D:propstat><D:prop><D:displayname>Season 03</D:displayname>"
      "<D:resourcetype><D:collection/></D:resourcetype></D:prop>"
      "<D:status>HTTP/1.1 200 OK</D:status></D:propstat></D:response>"
      "<D:response><D:href>/media/tt1/Season%2003/e05.mkv</D:href>"
      "<D:propstat><D:prop><D:displayname>[ExampleGroup] Example Series L "
      "S03E05 [1080p].mkv"
      "</D:displayname></D:prop><D:status>HTTP/1.1 200 "
      "OK</D:status></D:propstat></D:response>"
      "<D:response><D:href>/media/tt1/Season%2003/e06.mkv</D:href>"
      "<D:propstat><D:prop><D:displayname>[ExampleGroup] Example Series L "
      "S03E06 [1080p].mkv"
      "</D:displayname></D:prop><D:status>HTTP/1.1 200 "
      "OK</D:status></D:propstat></D:response>"
      "</D:multistatus>");

  const QStringList names =
      RemotePlayback::namesFromDavMultistatus(multistatus);
  QCOMPARE(names.size(), 3);
  QVERIFY(names.contains(
      QStringLiteral("[ExampleGroup] Example Series L S03E06 [1080p].mkv")));
  QCOMPARE(
      RemotePlayback::nextEpisodeName(
          QStringLiteral("[ExampleGroup] Example Series L S03E05 [1080p].mkv"),
          names),
      QStringLiteral("[ExampleGroup] Example Series L S03E06 [1080p].mkv"));
  // The last episode of the folder has no successor to advance to.
  QCOMPARE(
      RemotePlayback::nextEpisodeName(
          QStringLiteral("[ExampleGroup] Example Series L S03E06 [1080p].mkv"),
          names),
      QString());
  QCOMPARE(RemotePlayback::nextEpisodeName(QString(), names), QString());
  // A sidecar names the successor too; the player still needs the video.
  QCOMPARE(
      RemotePlayback::nextEpisodeName(
          QStringLiteral("[ExampleGroup] Example Series L S03E05 [1080p].mkv"),
          {QStringLiteral(
               "[ExampleGroup] Example Series L S03E06 [1080p].en.srt"),
           QStringLiteral(
               "[ExampleGroup] Example Series L S03E06 [1080p].mkv")}),
      QStringLiteral("[ExampleGroup] Example Series L S03E06 [1080p].mkv"));
  QVERIFY(RemotePlayback::namesFromDavMultistatus(
              QByteArrayLiteral("not xml at all"))
              .isEmpty());
}

// The remote copy must advance on exactly the same evidence as a local file.
void MediaTest::remotePlaybackUsesTheCreditsAndEndOfFileRules() {
  const QList<MediaChapter> chapters =
      PlaybackResolver::parseChaptersJson(QByteArrayLiteral(
          "{\"chapters\":[{\"start_time\":\"1300.000000\",\"end_time\":\"1400."
          "000000\","
          "\"tags\":{\"title\":\"ED\"}},"
          "{\"start_time\":\"1400.000000\",\"end_time\":\"1433.620000\","
          "\"tags\":{\"title\":\"Preview\"}}]}"));
  QVERIFY(!chapters.isEmpty());

  QVERIFY(RemotePlayback::episodeFinished(1350.0, 1433.62, chapters));
  QVERIFY(!RemotePlayback::episodeFinished(600.0, 1433.62, chapters));
  QVERIFY(RemotePlayback::episodeFinished(1433.0, 1433.62, chapters));
  QVERIFY(!RemotePlayback::episodeFinished(0.0, 1433.62, chapters));
  // Nothing probed: a resume must stay on the file it knows.
  QVERIFY(!RemotePlayback::episodeFinished(400.0, 0.0, {}));
}

void MediaTest::drawRoundedPixmapClipsWithoutImageConversion() {
  QPixmap source(40, 40);
  source.fill(Qt::red);
  QImage canvas(40, 40, QImage::Format_ARGB32_Premultiplied);
  canvas.fill(Qt::transparent);
  {
    QPainter painter(&canvas);
    CommonUi::MediaArtwork::drawRoundedPixmap(&painter, QRect(0, 0, 40, 40), source, 12.0);
  }
  QCOMPARE(QColor(canvas.pixel(20, 20)), QColor(Qt::red));
  QCOMPARE(qAlpha(canvas.pixel(0, 0)), 0);
}

QTEST_MAIN(MediaTest)
#include "media_test.moc"
