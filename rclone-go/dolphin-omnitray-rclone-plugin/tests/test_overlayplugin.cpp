// SPDX-License-Identifier: GPL-3.0-or-later
#include <KFilePlacesModel>
#include <QDir>
#include <QFile>
#include <QFileDevice>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

#include "../overlayiconomnitrayrcloneplugin.h"
#include "../rclonelinks.h"

class TestOverlayPlugin : public QObject {
  Q_OBJECT

  static void writeTextFile(const QString &path, const QByteArray &content) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate),
             qPrintable(file.errorString()));
    QCOMPARE(file.write(content), content.size());
  }

  static void writeJsonFile(const QString &path, const QJsonObject &obj) {
    writeTextFile(path, QJsonDocument(obj).toJson(QJsonDocument::Indented));
  }

  static void writeJsonArrayFile(const QString &path, const QJsonArray &arr) {
    writeTextFile(path, QJsonDocument(arr).toJson(QJsonDocument::Indented));
  }

  static void writeMatchingSnapshot(const QString &snapshotPath,
                                    const QString &relativePath,
                                    const QString &localPath) {
    const QFileInfo info(localPath);
    const QByteArray encodedPath =
        relativePath.toUtf8().toBase64(QByteArray::Base64Encoding);
    const QByteArray line =
        QByteArrayLiteral("f\t") + QByteArray::number(info.size()) + '\t' +
        QByteArray::number(info.lastModified().toMSecsSinceEpoch()) + '\t' +
        QByteArray::number(info.fileTime(QFileDevice::FileMetadataChangeTime)
                               .toMSecsSinceEpoch()) +
        '\t' + encodedPath + '\n';
    writeTextFile(snapshotPath, line);
  }

private Q_SLOTS:
  void existingWatchDirectoryFallsBackToNearestAncestor() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString missingPath =
        dir.filePath(QStringLiteral("status/deep/dolphin_pending_state.json"));
    QCOMPARE(OverlayIconOmniTrayRclonePluginInternals::existingWatchDirectory(
                 missingPath),
             dir.path());
  }

  void pendingStateAppearanceBetweenQueriesRefreshesPluginState() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString appCacheDir = QDir(QStandardPaths::writableLocation(
        QStandardPaths::GenericCacheLocation))
                                    .filePath(QStringLiteral("omnitray-rclone-plugin"));

    const QString rootPath = dir.filePath(QStringLiteral("root"));
    QVERIFY(QDir().mkpath(rootPath));
    const QString filePath = dir.filePath(QStringLiteral("root/myfile.img"));
    writeTextFile(filePath, QByteArray(32, 'x'));

    const QString snapshotPath = QDir(appCacheDir).filePath(
        QStringLiteral("snapshots/root.txt"));
    writeMatchingSnapshot(snapshotPath, QStringLiteral("myfile.img"), filePath);

    const QString pendingStatePath =
        dir.filePath(QStringLiteral("status/deep/dolphin_pending_state.json"));
    const QString rootsPath = QDir(appCacheDir).filePath(
        QStringLiteral("dolphin_roots.json"));
    const QJsonObject rootConfig{
        {QStringLiteral("path"), rootPath},
        {QStringLiteral("excludes"), QJsonArray()},
        {QStringLiteral("conflicts"), QJsonArray()},
        {QStringLiteral("snapshot_path"), snapshotPath}};
    writeJsonFile(
        rootsPath,
        QJsonObject{{QStringLiteral("pending_state_path"), pendingStatePath},
                    {QStringLiteral("roots"), QJsonArray{rootConfig}}});

    OverlayIconOmniTrayRclonePlugin plugin;

    QCOMPARE(plugin.getOverlays(QUrl::fromLocalFile(filePath)),
             QStringList{QStringLiteral("omnitray-rclone-emblem-tracked")});

    const QJsonObject pendingRoot{
        {QStringLiteral("path"), rootPath},
        {QStringLiteral("pending"), QJsonArray{QStringLiteral("myfile.img")}}};
    writeJsonFile(pendingStatePath, QJsonObject{{QStringLiteral("roots"),
                                                 QJsonArray{pendingRoot}}});

    QCOMPARE(plugin.getOverlays(QUrl::fromLocalFile(filePath)),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});
  }

  void sharedFileShowsPaperclipInTheBottomLeftSlot() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString appCacheDir =
        QDir(QStandardPaths::writableLocation(
                 QStandardPaths::GenericCacheLocation))
            .filePath(QStringLiteral("omnitray-rclone-plugin"));

    const QString rootPath = dir.filePath(QStringLiteral("root"));
    QVERIFY(QDir().mkpath(rootPath));
    const QString sharedFile = dir.filePath(QStringLiteral("root/report.pdf"));
    const QString plainFile = dir.filePath(QStringLiteral("root/notes.txt"));
    writeTextFile(sharedFile, QByteArray(32, 'x'));
    writeTextFile(plainFile, QByteArray(32, 'y'));

    const QString snapshotPath = QDir(appCacheDir).filePath(
        QStringLiteral("snapshots/root.txt"));
    writeMatchingSnapshot(snapshotPath, QStringLiteral("report.pdf"),
                          sharedFile);
    QFile snapshots(snapshotPath);
    QVERIFY2(snapshots.open(QIODevice::Append),
             qPrintable(snapshots.errorString()));
    const QFileInfo plainInfo(plainFile);
    snapshots.write(QByteArrayLiteral("f\t") +
                    QByteArray::number(plainInfo.size()) + '\t' +
                    QByteArray::number(
                        plainInfo.lastModified().toMSecsSinceEpoch()) +
                    '\t' +
                    QByteArray::number(
                        plainInfo.fileTime(QFileDevice::FileMetadataChangeTime)
                            .toMSecsSinceEpoch()) +
                    '\t' +
                    QByteArrayLiteral("notes.txt").toBase64(
                        QByteArray::Base64Encoding) +
                    '\n');
    snapshots.close();

    const QString linksDir = dir.filePath(QStringLiteral("dotfiles/rclone-links"));
    QVERIFY(QDir().mkpath(linksDir));
    const QString id =
        RcloneLinks::entryId(QStringLiteral("pcloud:sync/report.pdf"));
    writeJsonFile(QDir(linksDir).filePath(id + QStringLiteral(".json")),
                  QJsonObject{{QStringLiteral("remote"), QStringLiteral("pcloud")},
                              {QStringLiteral("target"),
                               QStringLiteral("pcloud:sync/report.pdf")},
                              {QStringLiteral("url"),
                               QStringLiteral("https://example.invalid/report")}});

    const QString rootsPath =
        QDir(appCacheDir).filePath(QStringLiteral("dolphin_roots.json"));
    writeJsonFile(
        rootsPath,
        QJsonObject{{QStringLiteral("links_dir"), linksDir},
                    {QStringLiteral("roots"),
                     QJsonArray{QJsonObject{
                         {QStringLiteral("path"), rootPath},
                         {QStringLiteral("excludes"), QJsonArray()},
                         {QStringLiteral("conflicts"), QJsonArray()},
                         {QStringLiteral("snapshot_path"), snapshotPath},
                         {QStringLiteral("remote"), QStringLiteral("pcloud")},
                         {QStringLiteral("remote_root"),
                          QStringLiteral("pcloud:sync")},
                         {QStringLiteral("backend"), QStringLiteral("pcloud")},
                         {QStringLiteral("link"),
                          QJsonObject{{QStringLiteral("supported"), true}}}}}}});

    OverlayIconOmniTrayRclonePlugin plugin;

    // Dolphin fills corners in list order: shared first, then the sync state.
    const QStringList sharedOverlays{
        QStringLiteral("omnitray-rclone-emblem-shared"),
        QStringLiteral("omnitray-rclone-emblem-tracked")};
    QCOMPARE(plugin.getOverlays(QUrl::fromLocalFile(sharedFile)), sharedOverlays);
    const QStringList trackedOverlays{
        QStringLiteral("omnitray-rclone-emblem-tracked")};
    QCOMPARE(plugin.getOverlays(QUrl::fromLocalFile(plainFile)), trackedOverlays);

    // Unlink immediately, before the event loop can deliver a watcher signal;
    // the synchronous stale-state check must invalidate the cached badge.
    QVERIFY(QFile::remove(QDir(linksDir).filePath(id + QStringLiteral(".json"))));
    QCOMPARE(plugin.getOverlays(QUrl::fromLocalFile(sharedFile)),
             trackedOverlays);
  }

  void refreshIfStaleSchedulesOverlaysChangedSignal() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString appCacheDir = QDir(QStandardPaths::writableLocation(
        QStandardPaths::GenericCacheLocation))
                                    .filePath(QStringLiteral("omnitray-rclone-plugin"));

    const QString rootPath = dir.filePath(QStringLiteral("root"));
    QVERIFY(QDir().mkpath(rootPath));
    const QString filePath = dir.filePath(QStringLiteral("root/myfile.img"));
    writeTextFile(filePath, QByteArray(32, 'x'));

    const QString snapshotPath = QDir(appCacheDir).filePath(
        QStringLiteral("snapshots/root.txt"));
    writeMatchingSnapshot(snapshotPath, QStringLiteral("myfile.img"), filePath);

    const QString pendingStatePath =
        dir.filePath(QStringLiteral("status/deep/dolphin_pending_state.json"));
    const QString rootsPath = QDir(appCacheDir).filePath(
        QStringLiteral("dolphin_roots.json"));
    writeJsonFile(
        rootsPath,
        QJsonObject{{QStringLiteral("pending_state_path"), pendingStatePath},
                    {QStringLiteral("roots"),
                     QJsonArray{QJsonObject{
                         {QStringLiteral("path"), rootPath},
                         {QStringLiteral("excludes"), QJsonArray()},
                         {QStringLiteral("conflicts"), QJsonArray()},
                         {QStringLiteral("snapshot_path"), snapshotPath}}}}});

    OverlayIconOmniTrayRclonePlugin plugin;
    QSignalSpy spy(&plugin, &KOverlayIconPlugin::overlaysChanged);

    QCoreApplication::processEvents();
    const int countAfterInit = spy.count();

    QCOMPARE(plugin.getOverlays(QUrl::fromLocalFile(filePath)),
             QStringList{QStringLiteral("omnitray-rclone-emblem-tracked")});

    const QJsonObject pendingRoot{
        {QStringLiteral("path"), rootPath},
        {QStringLiteral("pending"), QJsonArray{QStringLiteral("myfile.img")}}};
    writeJsonFile(pendingStatePath, QJsonObject{{QStringLiteral("roots"),
                                                 QJsonArray{pendingRoot}}});

    QCOMPARE(plugin.getOverlays(QUrl::fromLocalFile(filePath)),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});

    QCoreApplication::processEvents();
    QVERIFY2(spy.count() > countAfterInit,
             "refreshIfStale must schedule overlaysChanged when state changes");
  }

  void updatesSavedPlacesIconsAndLeavesTransientStatesAlone() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QDir dataDir(QStandardPaths::writableLocation(
        QStandardPaths::GenericDataLocation));
    const QDir cacheDir(QStandardPaths::writableLocation(
        QStandardPaths::GenericCacheLocation));
    const QString rootsPath = cacheDir.filePath(
        QStringLiteral("omnitray-rclone-plugin/dolphin_roots.json"));
    if (QFile::exists(rootsPath)) {
      QVERIFY(QFile::remove(rootsPath));
    }
    const QString markedPath = QDir(QStandardPaths::writableLocation(
        QStandardPaths::GenericConfigLocation)).filePath(QStringLiteral("mymedia/marked_folders.json"));

    const QString theme = QStringLiteral("icons/Papirus/48x48/places/");
    writeTextFile(dataDir.filePath(theme + QStringLiteral("folder-blue.svg")),
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"48\" height=\"48\">"
        "<rect width=\"48\" height=\"48\" fill=\"blue\"/></svg>");
    writeTextFile(dataDir.filePath(theme + QStringLiteral("folder-music.svg")),
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 64 64\">"
        "<rect width=\"64\" height=\"64\" fill=\"purple\"/></svg>");

    const QUrl primary = QUrl::fromLocalFile(dir.filePath(QStringLiteral("primary/")));
    const QUrl secondary = QUrl::fromLocalFile(dir.filePath(QStringLiteral("secondary")));
    const QUrl unrelated = QUrl::fromLocalFile(dir.filePath(QStringLiteral("other")));
    KFilePlacesModel model;
    model.addPlace(QStringLiteral("Primary"), primary, QStringLiteral("inode-directory"));
    model.addPlace(QStringLiteral("Music"), secondary, QStringLiteral("folder-music"));
    model.addPlace(QStringLiteral("Other"), unrelated, QStringLiteral("inode-directory"));

    const auto setBadges = [&](const QString &first, const QString &second) {
      QJsonArray roots;
      if (!first.isEmpty()) {
        roots.append(QJsonObject{{QStringLiteral("path"), primary.toLocalFile().chopped(1)},
                                 {QStringLiteral("places_badge"), first}});
      }
      if (!second.isEmpty()) {
        roots.append(QJsonObject{{QStringLiteral("path"), secondary.toLocalFile()},
                                 {QStringLiteral("places_badge"), second}});
      }
      writeJsonFile(rootsPath, QJsonObject{{QStringLiteral("roots"), roots}});
    };
    const auto iconName = [&](const QUrl &url) {
      return model.closestItem(url).data(KFilePlacesModel::IconNameRole).toString();
    };
    const auto cornerContainsColor = [](const QImage &image, const QColor &color, bool left = false) {
      const int firstX = left ? 0 : image.width() * 2 / 3;
      const int lastX = left ? image.width() / 3 : image.width();
      for (int y = image.height() * 2 / 3; y < image.height(); ++y) {
        for (int x = firstX; x < lastX; ++x) {
          if (image.pixelColor(x, y) == color) {
            return true;
          }
        }
      }
      return false;
    };

    writeJsonArrayFile(markedPath, QJsonArray{unrelated.toLocalFile()});
    const QString previousName = QCoreApplication::applicationName();
    const auto restoreName = qScopeGuard([&] { QCoreApplication::setApplicationName(previousName); });
    QCoreApplication::setApplicationName(QStringLiteral("dolphin"));
    OverlayIconOmniTrayRclonePlugin plugin;

    const QColor mediaColor(QStringLiteral("#7b1fa2"));
    QTRY_VERIFY(iconName(unrelated).endsWith(QStringLiteral("folder-blue-mpv.svg")));
    QVERIFY(cornerContainsColor(model.icon(model.closestItem(unrelated)).pixmap(48).toImage(), mediaColor));
    QCOMPARE(iconName(primary), QStringLiteral("inode-directory"));
    QVERIFY(QFile::remove(markedPath));
    QTRY_COMPARE(iconName(unrelated), QStringLiteral("inode-directory"));

    setBadges(QStringLiteral("tracked"), QStringLiteral("tracked"));
    QTRY_VERIFY(iconName(primary).endsWith(QStringLiteral("folder-blue-tracked.svg")));
    QTRY_VERIFY(iconName(secondary).endsWith(QStringLiteral("folder-music-tracked.svg")));
    QCOMPARE(iconName(unrelated), QStringLiteral("inode-directory"));
    const QIcon icon = model.icon(model.closestItem(primary));
    for (qreal scale : {1.0, 2.0}) {
      const QImage image = icon.pixmap(QSize(24, 24), scale).toImage();
      QCOMPARE(image.size(), QSize(24, 24) * scale);
      QCOMPARE(image.pixelColor(3 * scale, 3 * scale), QColor(Qt::blue));
      QVERIFY(cornerContainsColor(image, QColor(QStringLiteral("#4caf50"))));
    }

    const QString previousIcon = iconName(primary);
    setBadges(QStringLiteral("hold"), QStringLiteral("error"));
    QTRY_VERIFY(iconName(secondary).endsWith(QStringLiteral("folder-music-error.svg")));
    QCOMPARE(iconName(primary), previousIcon);
    const QImage failure = model.icon(model.closestItem(secondary)).pixmap(48).toImage();
    QVERIFY(!failure.isNull());
    QVERIFY(cornerContainsColor(failure, QColor(QStringLiteral("#e53935"))));

    setBadges(QStringLiteral("error"), QStringLiteral("tracked"));
    QTRY_VERIFY(iconName(primary).endsWith(QStringLiteral("folder-blue-error.svg")));
    QTRY_VERIFY(iconName(secondary).endsWith(QStringLiteral("folder-music-tracked.svg")));

    setBadges(QStringLiteral("hold"), QStringLiteral("tracked"));
    writeJsonArrayFile(markedPath, QJsonArray{primary.toLocalFile(), secondary.toLocalFile()});
    QTRY_VERIFY(iconName(primary).endsWith(QStringLiteral("folder-blue-mpv-error.svg")));
    QTRY_VERIFY(iconName(secondary).endsWith(QStringLiteral("folder-music-mpv-tracked.svg")));
    const QImage combined = model.icon(model.closestItem(primary)).pixmap(48).toImage();
    QVERIFY(cornerContainsColor(combined, mediaColor, true));
    QVERIFY(cornerContainsColor(combined, QColor(QStringLiteral("#e53935"))));

    setBadges(QStringLiteral("paused"), QStringLiteral("tracked"));
    QTRY_VERIFY(iconName(primary).endsWith(QStringLiteral("folder-blue-mpv-paused-error.svg")));
    QVERIFY(iconName(secondary).endsWith(QStringLiteral("folder-music-mpv-tracked.svg")));
    const QImage paused = model.icon(model.closestItem(primary)).pixmap(48).toImage();
    QVERIFY(cornerContainsColor(paused, mediaColor, true));
    QVERIFY(cornerContainsColor(paused, QColor(QStringLiteral("#f9a825"))));

    setBadges(QStringLiteral("hold"), QStringLiteral("tracked"));
    QTRY_VERIFY(iconName(primary).endsWith(QStringLiteral("folder-blue-mpv-error.svg")));

    QVERIFY(QFile::remove(markedPath));
    QTRY_VERIFY(iconName(primary).endsWith(QStringLiteral("folder-blue-error.svg")));
    QTRY_VERIFY(iconName(secondary).endsWith(QStringLiteral("folder-music-tracked.svg")));

    setBadges({}, {});
    QTRY_COMPARE(iconName(primary), QStringLiteral("inode-directory"));
    QTRY_COMPARE(iconName(secondary), QStringLiteral("folder-music"));
  }

  void mpvMarkedFolderShowsMediaEmblem() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString dataHome =
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);

    const QString mediaDir = dir.filePath(QStringLiteral("series"));
    QVERIFY(QDir().mkpath(mediaDir));

    const QString markedJson = QDir(dataHome).filePath(
        QStringLiteral("mpv-browser/marked_folders.json"));
    writeJsonArrayFile(markedJson, QJsonArray{mediaDir});

    OverlayIconOmniTrayRclonePlugin plugin;
    QCOMPARE(plugin.getOverlays(QUrl::fromLocalFile(mediaDir)),
             QStringList{QStringLiteral("omnitray-rclone-emblem-media")});
  }

  void mpvMarkedFolderSymlinkShowsMediaEmblem() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString dataHome =
        QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);

    const QString targetDir = dir.filePath(QStringLiteral("real_series"));
    QVERIFY(QDir().mkpath(targetDir));

    const QString linkDir = dir.filePath(QStringLiteral("symlink_series"));
    QVERIFY(QFile::link(targetDir, linkDir));

    // marked_folders.json contains the symlink path
    const QString markedJson = QDir(dataHome).filePath(
        QStringLiteral("mpv-browser/marked_folders.json"));
    writeJsonArrayFile(markedJson, QJsonArray{linkDir});

    OverlayIconOmniTrayRclonePlugin plugin;

    // Both the symlink path and the real canonical path should show the emblem
    QCOMPARE(plugin.getOverlays(QUrl::fromLocalFile(linkDir)),
             QStringList{QStringLiteral("omnitray-rclone-emblem-media")});
    QCOMPARE(plugin.getOverlays(QUrl::fromLocalFile(targetDir)),
             QStringList{QStringLiteral("omnitray-rclone-emblem-media")});
  }

  void pendingStateDeleteThenRecreateDetectedByWatcher() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString appCacheDir = QDir(QStandardPaths::writableLocation(
        QStandardPaths::GenericCacheLocation))
                                    .filePath(QStringLiteral("omnitray-rclone-plugin"));

    const QString rootPath = dir.filePath(QStringLiteral("root"));
    QVERIFY(QDir().mkpath(rootPath));
    const QString filePath = dir.filePath(QStringLiteral("root/myfile.img"));
    writeTextFile(filePath, QByteArray(32, 'x'));

    const QString snapshotPath = QDir(appCacheDir).filePath(
        QStringLiteral("snapshots/root.txt"));
    writeMatchingSnapshot(snapshotPath, QStringLiteral("myfile.img"), filePath);

    const QString pendingDir = dir.filePath(QStringLiteral("status/deep"));
    QVERIFY(QDir().mkpath(pendingDir));
    const QString pendingStatePath =
        pendingDir + QStringLiteral("/dolphin_pending_state.json");

    const QString rootsPath = QDir(appCacheDir).filePath(
        QStringLiteral("dolphin_roots.json"));
    writeJsonFile(
        rootsPath,
        QJsonObject{{QStringLiteral("pending_state_path"), pendingStatePath},
                    {QStringLiteral("roots"),
                     QJsonArray{QJsonObject{
                         {QStringLiteral("path"), rootPath},
                         {QStringLiteral("excludes"), QJsonArray()},
                         {QStringLiteral("conflicts"), QJsonArray()},
                         {QStringLiteral("snapshot_path"), snapshotPath}}}}});

    const QJsonObject pendingRootObj{
        {QStringLiteral("path"), rootPath},
        {QStringLiteral("pending"), QJsonArray{QStringLiteral("myfile.img")}}};
    writeJsonFile(pendingStatePath, QJsonObject{{QStringLiteral("roots"),
                                                 QJsonArray{pendingRootObj}}});

    OverlayIconOmniTrayRclonePlugin plugin;
    QSignalSpy spy(&plugin, &KOverlayIconPlugin::overlaysChanged);
    QCoreApplication::processEvents();

    QCOMPARE(plugin.getOverlays(QUrl::fromLocalFile(filePath)),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});

    const int countBefore = spy.count();
    QVERIFY(QFile::remove(pendingStatePath));
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() > countBefore, 2000);
    QCOMPARE(plugin.getOverlays(QUrl::fromLocalFile(filePath)),
             QStringList{QStringLiteral("omnitray-rclone-emblem-tracked")});

    const int countAfterDelete = spy.count();
    writeJsonFile(pendingStatePath, QJsonObject{{QStringLiteral("roots"),
                                                 QJsonArray{pendingRootObj}}});
    QTRY_VERIFY_WITH_TIMEOUT(spy.count() > countAfterDelete, 2000);

    QCOMPARE(plugin.getOverlays(QUrl::fromLocalFile(filePath)),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});
  }
};

QTEST_MAIN(TestOverlayPlugin)

#include "test_overlayplugin.moc"
