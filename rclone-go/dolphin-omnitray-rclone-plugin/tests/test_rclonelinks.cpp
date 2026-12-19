// SPDX-License-Identifier: GPL-3.0-or-later
#include <QClipboard>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QtTest>

#include <KFileItem>
#include <KFileItemListProperties>

#include "../rclonehistory.h"
#include "../rcloneignore.h"
#include "../rclonelinkactionplugin.h"
#include "../rclonelinks.h"
#include "../recoverhistorydialog.h"
#include "../sharelinkdialog.h"

class TestRcloneLinks : public QObject {
  Q_OBJECT

  static void writeTextFile(const QString &path, const QByteArray &content) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate),
             qPrintable(file.errorString()));
    QCOMPARE(file.write(content), content.size());
  }

  static QJsonObject rootEntry(const QString &path, const QString &remote,
                               const QString &remoteRoot,
                               const QString &backend, const QString &webUrl,
                               bool expireSupported, bool unlinkSupported) {
    return QJsonObject{
        {QStringLiteral("path"), path},
        {QStringLiteral("config_index"), 0},
        {QStringLiteral("excludes"),
         QJsonArray{QStringLiteral("*.tmp"), QStringLiteral(".git/**")}},
        {QStringLiteral("remote"), remote},
        {QStringLiteral("remote_root"), remoteRoot},
        {QStringLiteral("backend"), backend},
        {QStringLiteral("web_url"), webUrl},
        {QStringLiteral("rclone_config"), QStringLiteral("/tmp/rclone.conf")},
        {QStringLiteral("link"),
         QJsonObject{{QStringLiteral("supported"), true},
                     {QStringLiteral("expire"), expireSupported},
                     {QStringLiteral("unlink"), unlinkSupported}}},
    };
  }

  static QString rootsConfigPath() {
    return QDir(QStandardPaths::writableLocation(
                    QStandardPaths::GenericCacheLocation))
        .filePath(QStringLiteral("omnitray-rclone-plugin/dolphin_roots.json"));
  }

  static void writeRootsConfig(const QString &linksDir, const QJsonArray &roots,
                               const QString &configPath = QString()) {
    QJsonObject object{{QStringLiteral("links_dir"), linksDir},
                       {QStringLiteral("roots"), roots}};
    if (!configPath.isEmpty()) {
      object.insert(QStringLiteral("config_path"), configPath);
    }
    writeTextFile(rootsConfigPath(),
                  QJsonDocument(object).toJson(QJsonDocument::Indented));
  }

  static QJsonObject
  historyCapability(const QString &directory = QStringLiteral(".history")) {
    return QJsonObject{
        {QStringLiteral("enabled"), true},
        {QStringLiteral("dir"), directory},
        {QStringLiteral("retention_ns"), qint64(604800000000000)},
        {QStringLiteral("timestamp_unit"), QStringLiteral("nanoseconds")}};
  }

  QList<QAction *> actionsFor(const QStringList &paths) {
    KFileItemList items;
    for (const QString &path : paths) {
      items.append(KFileItem(QUrl::fromLocalFile(path)));
    }
    KFileItemListProperties properties(items);
    return m_plugin.actions(properties, nullptr);
  }

  // Context-menu actions are connected to the plugin, which stays alive in
  // Dolphin for the whole session.
  RcloneLinkActionPlugin m_plugin{nullptr};

private Q_SLOTS:

  void initTestCase() { qunsetenv("DOTFILES_SYNC_REPO"); }

  void loadsRootsConfigIncludingUnsupportedRoots() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString configPath = dir.filePath(QStringLiteral("roots.json"));
    QJsonObject supported = rootEntry(
        dir.filePath(QStringLiteral("sync")) + QStringLiteral("/"),
        QStringLiteral("dropbox"), QStringLiteral("dropbox:sync/"),
        QStringLiteral("dropbox"),
        QStringLiteral("https://www.dropbox.com/home/sync/"), true, false);
    supported.insert(QStringLiteral("config_local_path"),
                     QStringLiteral("~/SyncRoot"));
    supported.insert(QStringLiteral("config_remote_path"),
                     QStringLiteral("dropbox:sync/"));
    const QJsonObject unsupported{
        {QStringLiteral("path"), dir.filePath(QStringLiteral("local"))},
        {QStringLiteral("remote"), QStringLiteral("local")},
        {QStringLiteral("remote_root"), QStringLiteral("/tmp/local")},
        {QStringLiteral("link"),
         QJsonObject{{QStringLiteral("supported"), false}}},
    };
    writeTextFile(
        configPath,
        QJsonDocument(QJsonObject{{QStringLiteral("config_path"),
                                   dir.filePath(QStringLiteral("config.yaml"))},
                                  {QStringLiteral("links_dir"),
                                   dir.filePath(QStringLiteral("links"))},
                                  {QStringLiteral("roots"),
                                   QJsonArray{supported, unsupported}}})
            .toJson());

    const RootsConfig config = SyncRoots::load(configPath);
    QVERIFY(config.isUsable());
    QCOMPARE(config.configPath, dir.filePath(QStringLiteral("config.yaml")));
    QCOMPARE(config.linksDir, dir.filePath(QStringLiteral("links")));
    QCOMPARE(config.roots.size(), 2);
    QVERIFY(!config.roots.at(1).linkSupported);
    const SyncRoot &root = config.roots.first();
    QCOMPARE(root.path, dir.filePath(QStringLiteral("sync")));
    QCOMPARE(root.configIndex, 0);
    QCOMPARE(root.configLocalPath, QStringLiteral("~/SyncRoot"));
    QCOMPARE(root.configRemotePath, QStringLiteral("dropbox:sync/"));
    QCOMPARE(root.remote, QStringLiteral("dropbox"));
    QCOMPARE(root.remoteRoot, QStringLiteral("dropbox:sync/"));
    QCOMPARE(root.backend, QStringLiteral("dropbox"));
    QCOMPARE(root.webUrl, QStringLiteral("https://www.dropbox.com/home/sync/"));
    QCOMPARE(root.rcloneConfig, QStringLiteral("/tmp/rclone.conf"));
    QVERIFY(root.linkSupported);
    QVERIFY(root.expireSupported);
    QVERIFY(!root.unlinkSupported);
    QCOMPARE(root.patterns.size(), 2);
  }

  void loadsRootsConfigToleratesMissingOrBrokenFiles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    QVERIFY(!SyncRoots::load(dir.filePath(QStringLiteral("missing.json")))
                 .isUsable());

    const QString brokenPath = dir.filePath(QStringLiteral("broken.json"));
    writeTextFile(brokenPath, "{not json");
    QVERIFY(!SyncRoots::load(brokenPath).isUsable());
  }

  void trackedTargetRejectsUntrackedAndExcludedPaths() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rootPath = dir.filePath(QStringLiteral("sync"));
    QVERIFY(QDir().mkpath(rootPath + QStringLiteral("/.git")));
    writeTextFile(rootPath + QStringLiteral("/a.txt"), "x");
    writeTextFile(rootPath + QStringLiteral("/a.tmp"), "x");
    writeTextFile(rootPath + QStringLiteral("/.git/config"), "x");

    RootsConfig config;
    config.linksDir = dir.filePath(QStringLiteral("links"));
    SyncRoot root;
    root.path = rootPath;
    root.canonicalPath = OverlayMatcher::canonicalPathNoTrailingSlash(rootPath);
    root.patterns = OverlayMatcher::compileExcludePatterns(
        {QStringLiteral("*.tmp"), QStringLiteral(".git/**")});
    root.remote = QStringLiteral("example-remote");
    root.remoteRoot = QStringLiteral("example-remote:sync/");
    root.linkSupported = true;
    config.roots.append(root);

    const RcloneLinkTarget file =
        RcloneLinks::trackedTarget(config, rootPath + QStringLiteral("/a.txt"));
    QVERIFY(file.isValid());
    QCOMPARE(file.relativePath, QStringLiteral("a.txt"));

    const RcloneLinkTarget rootItself =
        RcloneLinks::trackedTarget(config, rootPath);
    QVERIFY(rootItself.isValid());
    QVERIFY(rootItself.relativePath.isEmpty());

    QVERIFY(
        !RcloneLinks::trackedTarget(config, rootPath + QStringLiteral("/a.tmp"))
             .isValid());
    QVERIFY(!RcloneLinks::trackedTarget(
                 config, rootPath + QStringLiteral("/.git/config"))
                 .isValid());
    QVERIFY(!RcloneLinks::trackedTarget(
                 config, dir.filePath(QStringLiteral("other.txt")))
                 .isValid());
    QVERIFY(!RcloneLinks::trackedTarget(config, rootPath + QStringLiteral("2"))
                 .isValid());
  }

  void ignoreEditorPreservesYamlAndEditsOnlyTheSelectedRemote() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString configPath = dir.filePath(QStringLiteral("config.yaml"));
    const QByteArray initial = "version: 1\n"
                               "rclone_watcher:\n"
                               "  common_args:\n"
                               "    - \"--exclude\"\n"
                               "    - \"*.tmp\" # shared exclusion comment\n"
                               "  remotes:\n"
                               "    # first remote is left untouched\n"
                               "    - path: \"/sync/one\"\n"
                               "      remote: \"one:sync/\"\n"
                               "      args:\n"
                               "        - \"--exclude\"\n"
                               "        - \"*.bak\" # keep this comment\n"
                               "    - path: \"/sync/two\"\n"
                               "      remote: \"two:sync/\"\n"
                               "twitch_notifier:\n"
                               "  enabled: false\n";
    writeTextFile(configPath, initial);

    const QVector<RcloneExcludeEdit> edits{
        {1,
         {},
         {},
         {QStringLiteral("folder/**"), QStringLiteral("notes.txt")}}};
    QString error;
    QVERIFY2(RcloneIgnore::apply(configPath, edits, true, &error),
             qPrintable(error));

    QFile file(configPath);
    QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString edited = QString::fromUtf8(file.readAll());
    QVERIFY(
        edited.contains(QStringLiteral("*.tmp\" # shared exclusion comment")));
    QVERIFY(edited.contains(QStringLiteral("*.bak\" # keep this comment")));
    QVERIFY(edited.contains(QStringLiteral("- \"folder/**\"")));
    QVERIFY(edited.contains(QStringLiteral("- \"notes.txt\"")));
    QCOMPARE(edited.count(QStringLiteral("folder/**")), 1);
    QVERIFY(RcloneIgnore::hasRemoteExclude(configPath, 1, {}, {},
                                           QStringLiteral("folder/**")));
    QVERIFY(!RcloneIgnore::hasRemoteExclude(configPath, 0, {}, {},
                                            QStringLiteral("folder/**")));

    QVERIFY2(RcloneIgnore::apply(configPath,
                                 {{1, {}, {}, {QStringLiteral("folder/**")}}},
                                 false, &error),
             qPrintable(error));
    QVERIFY(!RcloneIgnore::hasRemoteExclude(configPath, 1, {}, {},
                                            QStringLiteral("folder/**")));
    QVERIFY(RcloneIgnore::hasRemoteExclude(configPath, 1, {}, {},
                                           QStringLiteral("notes.txt")));
    QVERIFY(!RcloneIgnore::apply(configPath,
                                 {{1,
                                   QStringLiteral("/stale/path"),
                                   QStringLiteral("two:sync/"),
                                   {QStringLiteral("wrong-target")}}},
                                 true, &error));
    QVERIFY(error.contains(QStringLiteral("Could not verify")));
  }

  void ignoreActionsSupportMultipleAndMixedSelections() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rootPath = dir.filePath(QStringLiteral("sync"));
    QVERIFY(QDir().mkpath(rootPath + QStringLiteral("/folder")));
    const QString fileA = rootPath + QStringLiteral("/a.txt");
    const QString fileB = rootPath + QStringLiteral("/folder/b.txt");
    const QString ignored = rootPath + QStringLiteral("/already.txt");
    writeTextFile(fileA, "a");
    writeTextFile(fileB, "b");
    writeTextFile(ignored, "ignored");

    const QString configPath = dir.filePath(QStringLiteral("config.yaml"));
    writeTextFile(configPath, "rclone_watcher:\n"
                              "  remotes:\n"
                              "    - path: \"/unused\"\n"
                              "      remote: \"example:sync/\"\n"
                              "      args:\n"
                              "        - \"--exclude\"\n"
                              "        - \"already.txt\"\n");
    QJsonObject root = rootEntry(
        rootPath, QStringLiteral("example"), QStringLiteral("example:sync/"),
        QStringLiteral("unknown"), QString(), false, false);
    root.insert(QStringLiteral("excludes"), QJsonArray());
    writeRootsConfig(QString(), QJsonArray{root}, configPath);

    const QList<QAction *> actions = actionsFor({fileA, fileB, ignored});
    QCOMPARE(actions.size(), 2);
    QCOMPARE(actions.at(0)->text(),
             QStringLiteral("Ignore selected for example"));
    QCOMPARE(actions.at(1)->text(),
             QStringLiteral("Unignore selected for example"));
    qDeleteAll(actions);
  }

  void ignoreSelectedFolderWritesRecursiveGlob() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rootPath = dir.filePath(QStringLiteral("sync"));
    const QString folder = rootPath + QStringLiteral("/nested/folder");
    QVERIFY(QDir().mkpath(folder));

    const QString configPath = dir.filePath(QStringLiteral("config.yaml"));
    writeTextFile(configPath, "rclone_watcher:\n"
                              "  remotes:\n"
                              "    - path: \"/unused\"\n"
                              "      remote: \"example:sync/\"\n"
                              "      args: []\n");
    writeRootsConfig(QString(),
                     QJsonArray{rootEntry(rootPath, QStringLiteral("example"),
                                          QStringLiteral("example:sync/"),
                                          QStringLiteral("unknown"), QString(),
                                          false, false)},
                     configPath);

    const QList<QAction *> actions = actionsFor({folder});
    QCOMPARE(actions.size(), 1);
    QCOMPARE(actions.first()->text(),
             QStringLiteral("Ignore selected for example"));
    QTimer::singleShot(0, [] {
      auto *dialog =
          qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
      if (dialog) {
        dialog->accept();
      }
    });
    actions.first()->trigger();

    QFile file(configPath);
    QVERIFY(file.open(QIODevice::ReadOnly | QIODevice::Text));
    QVERIFY(QString::fromUtf8(file.readAll())
                .contains(QStringLiteral("- \"nested/folder/**\"")));
    qDeleteAll(actions);
  }

  void configPathFallbackUsesDotfilesSyncEnvironment() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString configPath = dir.filePath(QStringLiteral("config.yaml"));
    writeTextFile(configPath, "version: 1\n");
    qputenv("DOTFILES_SYNC_REPO", QFile::encodeName(dir.path()));
    const auto restoreEnv =
        qScopeGuard([] { qunsetenv("DOTFILES_SYNC_REPO"); });

    RootsConfig config;
    QCOMPARE(RcloneIgnore::configPath(config), configPath);
  }

  void entryIdIsStableAcrossPathSpellings() {
    const QString a = RcloneLinks::entryId(
        QStringLiteral("example-remote:sync/Photos/a.jpg"));
    const QString b = RcloneLinks::entryId(
        QStringLiteral("example-remote:sync/Photos/a.jpg/"));
    QCOMPARE(a, b);
    QCOMPARE(a.size(), 64);
    QVERIFY(a !=
            RcloneLinks::entryId(QStringLiteral("dropbox:sync/Photos/a.jpg")));
    QVERIFY(a != RcloneLinks::entryId(
                     QStringLiteral("example-remote:sync/Photos/b.jpg")));
  }

  void remoteTargetJoinsRemoteRootAndRelativePath() {
    QCOMPARE(RcloneLinks::remoteTarget(QStringLiteral("example-remote:sync/"),
                                       QStringLiteral("a/b.jpg")),
             QStringLiteral("example-remote:sync/a/b.jpg"));
    QCOMPARE(RcloneLinks::remoteTarget(QStringLiteral("example-remote:sync"),
                                       QStringLiteral("a")),
             QStringLiteral("example-remote:sync/a"));
    QCOMPARE(RcloneLinks::remoteTarget(QStringLiteral("onedrive:"),
                                       QStringLiteral("a")),
             QStringLiteral("onedrive:/a"));
    QCOMPARE(RcloneLinks::remoteTarget(QStringLiteral("onedrive:"), QString()),
             QStringLiteral("onedrive:"));
    QCOMPARE(RcloneLinks::remoteTarget(QStringLiteral("example-remote:sync/"),
                                       QString()),
             QStringLiteral("example-remote:sync/"));
    QCOMPARE(RcloneLinks::remoteTarget(QString(), QStringLiteral("a")),
             QString());
  }

  void linkArgumentsMirrorRcloneLinkFlags() {
    QCOMPARE(RcloneLinks::linkArguments(QStringLiteral("/tmp/c.conf"),
                                        QStringLiteral("example-remote:sync/a"),
                                        QString(), false),
             QStringList({QStringLiteral("--config"),
                          QStringLiteral("/tmp/c.conf"), QStringLiteral("link"),
                          QStringLiteral("example-remote:sync/a")}));

    QCOMPARE(RcloneLinks::linkArguments(QString(),
                                        QStringLiteral("example-remote:sync/a"),
                                        QStringLiteral("7d"), true),
             QStringList({QStringLiteral("link"), QStringLiteral("--expire"),
                          QStringLiteral("7d"), QStringLiteral("--unlink"),
                          QStringLiteral("example-remote:sync/a")}));
  }

  void parseLinkOutputReturnsLastNonEmptyLine() {
    QString link;
    QVERIFY(RcloneLinks::parseLinkOutput(
        QStringLiteral("NOTICE: something\nhttps://mega.nz/file/abc\n\n"),
        &link));
    QCOMPARE(link, QStringLiteral("https://mega.nz/file/abc"));

    QVERIFY(!RcloneLinks::parseLinkOutput(QStringLiteral("\n  \n"), &link));
  }

  void webLocationUrlAppendsPathOnlyForPathAddressedBackends() {
    QCOMPARE(
        RcloneLinks::webLocationUrl(
            QStringLiteral("dropbox"),
            QStringLiteral("https://www.dropbox.com/home/sync/"),
            QStringLiteral("Photos/a b.jpg")),
        QStringLiteral("https://www.dropbox.com/home/sync/Photos/a%20b.jpg"));

    QCOMPARE(
        RcloneLinks::webLocationUrl(
            QStringLiteral("jottacloud"),
            QStringLiteral(
                "https://www.jottacloud.com/web/sync/list/name/sync"),
            QStringLiteral("docs/a.txt")),
        QStringLiteral(
            "https://www.jottacloud.com/web/sync/list/name/sync/docs/a.txt"));

    QCOMPARE(
        RcloneLinks::webLocationUrl(QStringLiteral("example-remote"),
                                    QStringLiteral("https://mega.nz/fm/abc"),
                                    QStringLiteral("docs/a.txt")),
        QStringLiteral("https://mega.nz/fm/abc"));
    QCOMPARE(RcloneLinks::webLocationUrl(QStringLiteral("dropbox"),
                                         QStringLiteral("https://x/home/"),
                                         QString()),
             QStringLiteral("https://x/home/"));
    QCOMPARE(RcloneLinks::webLocationUrl(QStringLiteral("dropbox"), QString(),
                                         QStringLiteral("a")),
             QString());
  }

  void storeRoundTripAndRemoval() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString linksDir =
        dir.filePath(QStringLiteral("nested/rclone-links"));

    RcloneLinkEntry entry;
    entry.remote = QStringLiteral("dropbox");
    entry.remoteRoot = QStringLiteral("dropbox:sync/");
    entry.remotePath = QStringLiteral("Photos/a.jpg");
    entry.target = QStringLiteral("dropbox:sync/Photos/a.jpg");
    entry.backend = QStringLiteral("dropbox");
    entry.hostname = QStringLiteral("host-a");
    entry.localPath =
        QStringLiteral("/home/testuser/Dropbox/sync/Photos/a.jpg");
    entry.url = QStringLiteral("https://www.dropbox.com/scl/fi/abc");
    entry.createdAt = QStringLiteral("2026-12-03T12:00:00Z");
    entry.expire = QStringLiteral("7d");

    QVERIFY(RcloneLinks::writeEntry(linksDir, entry));

    const QString id = RcloneLinks::entryId(entry.target);
    QFile stored(RcloneLinks::entryPath(linksDir, id));
    QVERIFY(stored.exists());

    RcloneLinkEntry read;
    QVERIFY(RcloneLinks::readEntry(linksDir, id, &read));
    QCOMPARE(read.remote, entry.remote);
    QCOMPARE(read.remoteRoot, entry.remoteRoot);
    QCOMPARE(read.remotePath, entry.remotePath);
    QCOMPARE(read.target, entry.target);
    QCOMPARE(read.backend, entry.backend);
    QCOMPARE(read.hostname, entry.hostname);
    QCOMPARE(read.localPath, entry.localPath);
    QCOMPARE(read.url, entry.url);
    QCOMPARE(read.createdAt, entry.createdAt);
    QCOMPARE(read.expire, entry.expire);

    QVERIFY(RcloneLinks::removeEntry(linksDir, id));
    QVERIFY(!QFile::exists(RcloneLinks::entryPath(linksDir, id)));
    QVERIFY(!RcloneLinks::readEntry(linksDir, id, &read));
    QVERIFY(!RcloneLinks::removeEntry(linksDir, id));

    RcloneLinkEntry incomplete;
    incomplete.remote = entry.remote;
    QVERIFY(!RcloneLinks::writeEntry(linksDir, incomplete));
  }

  void corruptStoreEntryIsTreatedAsMissing() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString id =
        RcloneLinks::entryId(QStringLiteral("example-remote:sync/a.txt"));
    writeTextFile(RcloneLinks::entryPath(dir.path(), id), "{not json");

    RcloneLinkEntry entry;
    QVERIFY(!RcloneLinks::readEntry(dir.path(), id, &entry));
  }

  void contextMenuAppearsOnlyForTrackedSupportedFiles() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString rootPath = dir.filePath(QStringLiteral("sync"));
    QVERIFY(QDir().mkpath(rootPath));
    const QString trackedFile = rootPath + QStringLiteral("/a.txt");
    const QString excludedFile = rootPath + QStringLiteral("/a.tmp");
    const QString outsideFile = dir.filePath(QStringLiteral("other.txt"));
    writeTextFile(trackedFile, "x");
    writeTextFile(excludedFile, "x");
    writeTextFile(outsideFile, "x");

    writeRootsConfig(
        dir.filePath(QStringLiteral("rclone-links")),
        QJsonArray{
            rootEntry(rootPath, QStringLiteral("mega"),
                      QStringLiteral("mega:sync/"), QStringLiteral("mega"),
                      QStringLiteral("https://mega.nz/fm/abc"), false, false)});

    const QList<QAction *> tracked = actionsFor({trackedFile});
    QCOMPARE(tracked.size(), 1);
    QCOMPARE(tracked.first()->text(), QStringLiteral("Share mega link"));
    QVERIFY(tracked.first()->menu() == nullptr);
    qDeleteAll(tracked);

    QVERIFY(actionsFor({excludedFile}).isEmpty());
    QVERIFY(actionsFor({outsideFile}).isEmpty());
    QVERIFY(actionsFor({trackedFile, outsideFile}).isEmpty());
  }

  void existingLinkOffersCopyAndUnlinkInBrowser() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString rootPath = dir.filePath(QStringLiteral("sync"));
    QVERIFY(QDir().mkpath(rootPath));
    const QString filePath = rootPath + QStringLiteral("/a.txt");
    writeTextFile(filePath, "x");

    const QString linksDir = dir.filePath(QStringLiteral("rclone-links"));
    const QString webUrl = QStringLiteral("https://www.dropbox.com/home/sync/");
    writeRootsConfig(
        linksDir,
        QJsonArray{rootEntry(rootPath, QStringLiteral("dropbox"),
                             QStringLiteral("dropbox:sync/"),
                             QStringLiteral("dropbox"), webUrl, true, false)});

    RcloneLinkEntry entry;
    entry.remote = QStringLiteral("dropbox");
    entry.remoteRoot = QStringLiteral("dropbox:sync/");
    entry.remotePath = QStringLiteral("a.txt");
    entry.target = QStringLiteral("dropbox:sync/a.txt");
    entry.url = QStringLiteral("https://www.dropbox.com/scl/fi/abc");
    QVERIFY(RcloneLinks::writeEntry(linksDir, entry));

    const QList<QAction *> actions = actionsFor({filePath});
    QCOMPARE(actions.size(), 1);
    QAction *action = actions.first();
    QCOMPARE(action->text(), QStringLiteral("Share dropbox link"));
    QVERIFY(action->menu() != nullptr);

    const QList<QAction *> items = action->menu()->actions();
    QCOMPARE(items.size(), 2);
    QCOMPARE(items.at(0)->text(), QStringLiteral("Copy link"));
    QCOMPARE(items.at(1)->text(), QStringLiteral("Unlink in browser"));

    items.at(0)->trigger();
    QCOMPARE(QGuiApplication::clipboard()->text(), entry.url);
  }

  void realisticConfigShapeMatchesExistingLinkAndIgnoreActions() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString rootPath = dir.filePath(QStringLiteral("PcloudSync"));
    const QString relativePath =
        QStringLiteral("3d-print/baseplate-3x4.3mf");
    const QString filePath = rootPath + QLatin1Char('/') + relativePath;
    writeTextFile(filePath, "model");

    const QString linksDir = dir.filePath(QStringLiteral("rclone-links"));
    const QString configPath = dir.filePath(QStringLiteral("config.yaml"));
    writeTextFile(
        configPath,
        "version: 1\n"
        "\n"
        "rclone_watcher:\n"
        "  enabled: true\n"
        "  min_sync_delay: 10s\n"
        "  common_args:\n"
        "    - \"--exclude\"\n"
        "    - \"*.tmp\"\n"
        "  remotes:\n"
        "    - path: \"~/MegaSync\"\n"
        "      remote: \"mega:sync/\"\n"
        "      url: \"https://mega.nz/fm/abc\"\n"
        "      hostnames:\n"
        "        - \"host-a\"\n"
        "      args:\n"
        "        - \"--exclude\"\n"
        "        - \"*.partial\"\n"
        "    - path: \"~/PcloudSync\"\n"
        "      remote: \"pcloud:sync/\"\n"
        "      # comment between fields\n"
        "      url: \"https://my.pcloud.com/#/filemanager?folder=123\"\n"
        "      host_overrides:\n"
        "        host-a:\n"
        "          backup_dir_local: \"/tmp/backups\"\n"
        "    - path: \"~/Dropbox/sync\"\n"
        "      remote: \"dropbox:sync/\"\n"
        "      args:\n"
        "        - \"--exclude\"\n"
        "        - \"*.bak\"\n"
        "\n"
        "twitch_notifier:\n"
        "  enabled: true\n");

    QJsonObject root = rootEntry(
        rootPath, QStringLiteral("pcloud"), QStringLiteral("pcloud:sync/"),
        QStringLiteral("pcloud"),
        QStringLiteral("https://my.pcloud.com/#/filemanager?folder=123"),
        false, false);
    root.insert(QStringLiteral("config_index"), 1);
    root.insert(QStringLiteral("config_local_path"),
                QStringLiteral("~/PcloudSync"));
    root.insert(QStringLiteral("config_remote_path"),
                QStringLiteral("pcloud:sync/"));
    writeRootsConfig(linksDir, QJsonArray{root}, configPath);

    RcloneLinkEntry entry;
    entry.remote = QStringLiteral("pcloud");
    entry.remoteRoot = QStringLiteral("pcloud:sync/");
    entry.remotePath = relativePath;
    entry.target = QStringLiteral("pcloud:sync/") + relativePath;
    entry.backend = QStringLiteral("pcloud");
    entry.hostname = QStringLiteral("host-a");
    entry.localPath = filePath;
    entry.url = QStringLiteral("https://e.pcloud.link/publink/show?code=abc");
    entry.createdAt = QStringLiteral("2026-12-03T11:43:18Z");
    QVERIFY(RcloneLinks::writeEntry(linksDir, entry));

    QList<QAction *> actions = actionsFor({filePath});
    QCOMPARE(actions.size(), 2);
    QCOMPARE(actions.at(0)->text(),
             QStringLiteral("Ignore selected for pcloud"));
    QAction *share = actions.at(1);
    QCOMPARE(share->text(), QStringLiteral("Share pcloud link"));
    QVERIFY(share->menu() != nullptr);
    const QList<QAction *> menuItems = share->menu()->actions();
    QCOMPARE(menuItems.size(), 2);
    QCOMPARE(menuItems.at(0)->text(), QStringLiteral("Copy link"));
    QCOMPARE(menuItems.at(1)->text(), QStringLiteral("Unlink in browser"));
    menuItems.at(0)->trigger();
    QCOMPARE(QGuiApplication::clipboard()->text(), entry.url);
    qDeleteAll(actions);

    QString error;
    QVERIFY2(RcloneIgnore::apply(
                 configPath,
                 {{1,
                   QStringLiteral("~/PcloudSync"),
                   QStringLiteral("pcloud:sync/"),
                   {relativePath}}},
                 true, &error),
             qPrintable(error));
    QVERIFY(RcloneIgnore::hasRemoteExclude(
        configPath, 1, QStringLiteral("~/PcloudSync"),
        QStringLiteral("pcloud:sync/"), relativePath));
    QVERIFY(!RcloneIgnore::hasRemoteExclude(
        configPath, 0, QStringLiteral("~/MegaSync"),
        QStringLiteral("mega:sync/"), relativePath));
    QVERIFY(!RcloneIgnore::hasRemoteExclude(
        configPath, 2, QStringLiteral("~/Dropbox/sync"),
        QStringLiteral("dropbox:sync/"), relativePath));

    QFile editedConfig(configPath);
    QVERIFY(editedConfig.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString edited = QString::fromUtf8(editedConfig.readAll());
    QVERIFY2(
        edited.contains(QStringLiteral(
            "backup_dir_local: \"/tmp/backups\"\n"
            "      args:\n"
            "        - \"--exclude\"\n"
            "        - \"3d-print/baseplate-3x4.3mf\"\n"
            "    - path: \"~/Dropbox/sync\"")),
        qPrintable(edited));
    QVERIFY(RcloneIgnore::hasRemoteExclude(
        configPath, 2, QStringLiteral("~/Dropbox/sync"),
        QStringLiteral("dropbox:sync/"), QStringLiteral("*.bak")));

    actions = actionsFor({filePath});
    QCOMPARE(actions.size(), 2);
    QCOMPARE(actions.at(0)->text(),
             QStringLiteral("Unignore selected for pcloud"));
    QCOMPARE(actions.at(1)->text(), QStringLiteral("Share pcloud link"));
    QVERIFY(actions.at(1)->menu() != nullptr);
    qDeleteAll(actions);

    QVERIFY2(RcloneIgnore::apply(
                 configPath,
                 {{1,
                   QStringLiteral("~/PcloudSync"),
                   QStringLiteral("pcloud:sync/"),
                   {relativePath}}},
                 false, &error),
             qPrintable(error));
    QVERIFY(!RcloneIgnore::hasRemoteExclude(
        configPath, 1, QStringLiteral("~/PcloudSync"),
        QStringLiteral("pcloud:sync/"), relativePath));
    QVERIFY(RcloneIgnore::hasRemoteExclude(
        configPath, 2, QStringLiteral("~/Dropbox/sync"),
        QStringLiteral("dropbox:sync/"), QStringLiteral("*.bak")));
  }

  void existingLinkOffersUnlinkForSupportingBackends() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString rootPath = dir.filePath(QStringLiteral("sync"));
    QVERIFY(QDir().mkpath(rootPath));
    const QString filePath = rootPath + QStringLiteral("/a.txt");
    writeTextFile(filePath, "x");

    const QString linksDir = dir.filePath(QStringLiteral("rclone-links"));
    writeRootsConfig(
        linksDir,
        QJsonArray{rootEntry(
            rootPath, QStringLiteral("jotta"), QStringLiteral("jotta:sync/"),
            QStringLiteral("jottacloud"),
            QStringLiteral("https://www.jottacloud.com/web/sync"), false,
            true)});

    RcloneLinkEntry entry;
    entry.remote = QStringLiteral("jotta");
    entry.remoteRoot = QStringLiteral("jotta:sync/");
    entry.remotePath = QStringLiteral("a.txt");
    entry.target = QStringLiteral("jotta:sync/a.txt");
    entry.url = QStringLiteral("https://jotta.example/abc");
    QVERIFY(RcloneLinks::writeEntry(linksDir, entry));

    const QList<QAction *> actions = actionsFor({filePath});
    QCOMPARE(actions.size(), 1);
    const QList<QAction *> items = actions.first()->menu()->actions();
    QCOMPARE(items.size(), 2);
    QCOMPARE(items.at(0)->text(), QStringLiteral("Copy link"));
    QCOMPARE(items.at(1)->text(), QStringLiteral("Unlink"));
  }

  void excludesAllActionsWithoutLinksDirectoryOrSupport() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString rootPath = dir.filePath(QStringLiteral("sync"));
    QVERIFY(QDir().mkpath(rootPath));
    const QString filePath = rootPath + QStringLiteral("/a.txt");
    writeTextFile(filePath, "x");

    writeRootsConfig(QString(), QJsonArray{rootEntry(
                                    rootPath, QStringLiteral("example-remote"),
                                    QStringLiteral("example-remote:sync/"),
                                    QStringLiteral("example-remote"), QString(),
                                    false, false)});
    QVERIFY(actionsFor({filePath}).isEmpty());

    writeRootsConfig(
        dir.filePath(QStringLiteral("links")),
        QJsonArray{QJsonObject{
            {QStringLiteral("path"), rootPath},
            {QStringLiteral("excludes"), QJsonArray()},
            {QStringLiteral("remote"), QStringLiteral("local")},
            {QStringLiteral("remote_root"), QStringLiteral("/tmp/local")},
            {QStringLiteral("backend"), QStringLiteral("local")},
            {QStringLiteral("link"),
             QJsonObject{{QStringLiteral("supported"), false}}},
        }});
    QVERIFY(actionsFor({filePath}).isEmpty());
  }

  void dialogCreatesLinkCopiesItAndRecordsIt() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString scriptPath = dir.filePath(QStringLiteral("fake-rclone.sh"));
    const QString argsLog = dir.filePath(QStringLiteral("rclone-args.log"));
    writeTextFile(scriptPath,
                  QStringLiteral("#!/bin/sh\n"
                                 "printf '%s\\n' \"$*\" >> '%1'\n"
                                 "echo 'https://example.com/share/abc'\n")
                      .arg(argsLog)
                      .toUtf8());
    QVERIFY(QFile::setPermissions(
        scriptPath, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    qputenv("OMNITRAY_RCLONE_BIN", scriptPath.toUtf8());
    const auto restoreBinary =
        qScopeGuard([] { qunsetenv("OMNITRAY_RCLONE_BIN"); });

    const QString linksDir = dir.filePath(QStringLiteral("rclone-links"));
    ShareLinkDialog dialog(
        dir.filePath(QStringLiteral("a.txt")), QStringLiteral("dropbox"),
        QStringLiteral("dropbox:sync/"), QStringLiteral("a.txt"),
        QStringLiteral("/tmp/dropbox.conf"), QStringLiteral("dropbox"),
        linksDir, true);

    auto *expiry = dialog.findChild<QComboBox *>();
    QVERIFY(expiry != nullptr);
    expiry->setCurrentIndex(2);

    auto *linkEdit = dialog.findChild<QLineEdit *>();
    QVERIFY(linkEdit != nullptr);
    QVERIFY(linkEdit->text().isEmpty());

    QPushButton *create = nullptr;
    for (QPushButton *button : dialog.findChildren<QPushButton *>()) {
      if (button->text() == QStringLiteral("Create link")) {
        create = button;
      }
    }
    QVERIFY(create != nullptr);
    create->click();

    QTRY_COMPARE(linkEdit->text(),
                 QStringLiteral("https://example.com/share/abc"));
    QCOMPARE(QGuiApplication::clipboard()->text(), linkEdit->text());

    QString createLabel;
    for (QPushButton *button : dialog.findChildren<QPushButton *>()) {
      if (button->text().startsWith(QStringLiteral("Link created"))) {
        createLabel = button->text();
      }
    }
    QCOMPARE(createLabel, QStringLiteral("Link created"));

    QFile logFile(argsLog);
    QVERIFY(logFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString arguments = QString::fromUtf8(logFile.readAll()).trimmed();
    QVERIFY2(arguments.contains(QStringLiteral("--expire 1d")),
             qPrintable(arguments));
    QVERIFY2(arguments.endsWith(QStringLiteral("dropbox:sync/a.txt")),
             qPrintable(arguments));

    RcloneLinkEntry entry;
    QVERIFY(RcloneLinks::readEntry(
        linksDir, RcloneLinks::entryId(QStringLiteral("dropbox:sync/a.txt")),
        &entry));
    QCOMPARE(entry.url, QStringLiteral("https://example.com/share/abc"));
    QCOMPARE(entry.expire, QStringLiteral("1d"));
    QCOMPARE(entry.target, QStringLiteral("dropbox:sync/a.txt"));
    QCOMPARE(entry.backend, QStringLiteral("dropbox"));
    QVERIFY(!entry.hostname.isEmpty());
  }

  void historyDiscoveryRequiresExactNumericSuffix() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = dir.filePath(QStringLiteral("Music"));
    const QString archiveDir = root + QStringLiteral("/.history/Artist");
    QVERIFY(QDir().mkpath(archiveDir));
    const QStringList names{
        QStringLiteral("song.flac.1796385600123456789"),
        QStringLiteral("song.flac.1796385601123456789"),
        QStringLiteral("song.flac.0000000000000000001"),
        QStringLiteral("song.flac.0000000000000000000"),
        QStringLiteral("song.flac.backup"),
        QStringLiteral("song.flac.2024"),
        QStringLiteral("song.flac.17963856001234567890"),
        QStringLiteral("song.flac.0006385600123456789"),
        QStringLiteral("song.flac.179638560012345678x"),
        QStringLiteral("song2.flac.1796385602123456789"),
        QStringLiteral("song.flac.1796385603123456789.tmp")};
    for (const QString &name : names) {
      writeTextFile(QDir(archiveDir).filePath(name), "x");
    }

    const auto versions =
        RcloneHistory::versions(root, QStringLiteral("Artist/song.flac"));
    QCOMPARE(versions.size(), 4);
    QVERIFY(versions.at(0).epochNs > versions.at(1).epochNs);
    QCOMPARE(versions.at(2).epochNs, qint64(6385600123456789));
    QCOMPARE(versions.at(3).epochNs, qint64(1));
    QCOMPARE(versions.at(0).size, qint64(1));
  }

  void historyDiscoveryUsesConfiguredDirectory() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString root = dir.filePath(QStringLiteral("Music"));
    const QString externalHistory =
        dir.filePath(QStringLiteral("Music.history"));
    const QString archiveDir = externalHistory + QStringLiteral("/Artist");
    QVERIFY(QDir().mkpath(archiveDir));
    writeTextFile(archiveDir + QStringLiteral("/song.mp3.1796385600123456789"),
                  "old");

    const auto versions = RcloneHistory::versions(
        root, QStringLiteral("Artist/song.mp3"), externalHistory);
    QCOMPARE(versions.size(), 1);
    QCOMPARE(versions.first().size, qint64(3));
    QCOMPARE(versions.first().path,
             archiveDir + QStringLiteral("/song.mp3.1796385600123456789"));
  }

  void historyActionDoesNotRequireLinkConfiguration() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rootPath = dir.filePath(QStringLiteral("Music"));
    QVERIFY(QDir().mkpath(rootPath + QStringLiteral("/.history/Artist")));
    writeTextFile(rootPath + QStringLiteral("/Artist/song.mp3"), "current");
    writeTextFile(
        rootPath +
            QStringLiteral("/.history/Artist/song.mp3.1796385600123456789"),
        "old");

    QJsonObject root = rootEntry(
        rootPath, QStringLiteral("box"),
        QStringLiteral("example-remote:media/"), QStringLiteral("box"),
        QStringLiteral("https://app.box.com"), false, false);
    root.insert(QStringLiteral("history"), historyCapability());
    writeRootsConfig(QString(), QJsonArray{root});

    const QList<QAction *> actions =
        actionsFor({rootPath + QStringLiteral("/Artist/song.mp3")});
    QCOMPARE(actions.size(), 1);
    QCOMPARE(actions.first()->text(), QStringLiteral("Recover from history…"));
    qDeleteAll(actions);
  }

  void existingShareAndHistoryActionsAreIndependent() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rootPath = dir.filePath(QStringLiteral("Music"));
    const QString live = rootPath + QStringLiteral("/song.mp3");
    QVERIFY(QDir().mkpath(rootPath + QStringLiteral("/.history")));
    writeTextFile(live, "current");
    writeTextFile(rootPath +
                      QStringLiteral("/.history/song.mp3.1796385600123456789"),
                  "old");

    QJsonObject root = rootEntry(
        rootPath, QStringLiteral("box"),
        QStringLiteral("example-remote:media/"), QStringLiteral("box"),
        QStringLiteral("https://app.box.com"), false, false);
    root.insert(QStringLiteral("history"), historyCapability());
    writeRootsConfig(dir.filePath(QStringLiteral("links")), QJsonArray{root});

    const QList<QAction *> actions = actionsFor({live});
    QCOMPARE(actions.size(), 2);
    QCOMPARE(actions.at(0)->text(), QStringLiteral("Share box link"));
    QCOMPARE(actions.at(1)->text(), QStringLiteral("Recover from history…"));
    qDeleteAll(actions);
  }

  void recoveryDialogShowsNewestFirstAndPreservesCurrentFile() {
    const QVector<RcloneHistoryVersion> versions{
        {QStringLiteral("/tmp/song.mp3.1796385602123456789"),
         qint64(1796385602123456789), qint64(4096)},
        {QStringLiteral("/tmp/song.mp3.1796385601123456789"),
         qint64(1796385601123456789), qint64(2048)}};
    RecoverHistoryDialog dialog(QStringLiteral("/home/user/Music"),
                                QStringLiteral("Artist/song.mp3"), versions);
    const auto *list = dialog.findChild<QListWidget *>();
    QVERIFY(list);
    QCOMPARE(list->count(), 2);
    QCOMPARE(list->currentRow(), 0);
    QCOMPARE(list->item(0)->data(Qt::UserRole).toLongLong(),
             qint64(1796385602123456789));
    QCOMPARE(list->item(1)->data(Qt::UserRole).toLongLong(),
             qint64(1796385601123456789));

    bool explainsCurrentFileProtection = false;
    for (const auto *label : dialog.findChildren<QLabel *>()) {
      if (label->text().contains(
              QStringLiteral("current file will be saved"))) {
        explainsCurrentFileProtection = true;
      }
    }
    QVERIFY(explainsCurrentFileProtection);
  }

  void historyFilesDoNotOfferShareActions() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rootPath = dir.filePath(QStringLiteral("Music"));
    const QString archived =
        rootPath +
        QStringLiteral("/.history/Artist/song.mp3.1796385600123456789");
    writeTextFile(archived, "old");
    QJsonObject root = rootEntry(
        rootPath, QStringLiteral("box"),
        QStringLiteral("example-remote:media/"), QStringLiteral("box"),
        QStringLiteral("https://app.box.com"), true, true);
    root.insert(QStringLiteral("history"), historyCapability());
    writeRootsConfig(dir.filePath(QStringLiteral("links")), QJsonArray{root});

    const QList<QAction *> actions = actionsFor({archived});
    QVERIFY(actions.isEmpty());
  }

  void customInRootHistoryTreeDoesNotOfferActions() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rootPath = dir.filePath(QStringLiteral("Music"));
    const QString historyPath = rootPath + QStringLiteral("/HistoryStore");
    const QString archived =
        historyPath + QStringLiteral("/Artist/song.mp3.1796385600123456789");
    writeTextFile(archived, "old");
    QJsonObject root = rootEntry(
        rootPath, QStringLiteral("box"),
        QStringLiteral("example-remote:media/"), QStringLiteral("box"),
        QStringLiteral("https://app.box.com"), true, true);
    root.insert(QStringLiteral("history"),
                historyCapability(QStringLiteral("HistoryStore")));
    writeRootsConfig(dir.filePath(QStringLiteral("links")), QJsonArray{root});

    const QList<QAction *> actions = actionsFor({archived});
    QVERIFY(actions.isEmpty());
  }

  void externalCustomHistoryOffersRecoveryForLiveFile() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rootPath = dir.filePath(QStringLiteral("Music"));
    const QString historyPath = dir.filePath(QStringLiteral("Music.history"));
    const QString live = rootPath + QStringLiteral("/Artist/song.mp3");
    const QString archived =
        historyPath + QStringLiteral("/Artist/song.mp3.1796385600123456789");
    writeTextFile(live, "current");
    writeTextFile(archived, "old");

    QJsonObject root = rootEntry(
        rootPath, QStringLiteral("box"),
        QStringLiteral("example-remote:media/"), QStringLiteral("box"),
        QStringLiteral("https://app.box.com"), false, false);
    root.insert(QStringLiteral("history"), historyCapability(historyPath));
    writeRootsConfig(QString(), QJsonArray{root});

    const QList<QAction *> actions = actionsFor({live});
    QCOMPARE(actions.size(), 1);
    QCOMPARE(actions.first()->text(), QStringLiteral("Recover from history…"));
    qDeleteAll(actions);
  }
};

QTEST_MAIN(TestRcloneLinks)

#include "test_rclonelinks.moc"
