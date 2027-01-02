// SPDX-License-Identifier: GPL-3.0-or-later
#include <QClipboard>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QHostAddress>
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
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QUrlQuery>
#include <QtTest>

#include <functional>
#include <memory>

#include <KFileItem>
#include <KFileItemListProperties>

#include "../protectedfolders.h"
#include "../rclonehistory.h"
#include "../rcloneignore.h"
#include "../rclonelinkactionplugin.h"
#include "../rclonelinks.h"
#include "../rclonetrash.h"
#include "../recoverhistorydialog.h"
#include "../sharelinkdialog.h"
#include "../trashviewerdialog.h"

class LocalHttpServer : public QObject {
public:
  using Handler = std::function<QPair<int, QByteArray>(
      const QString &method, const QUrl &url,
      const QMap<QString, QString> &headers, const QByteArray &body)>;

  explicit LocalHttpServer(Handler handler) : m_handler(std::move(handler)) {
    connect(&m_server, &QTcpServer::newConnection, this,
            [this]() { acceptConnections(); });
    m_server.listen(QHostAddress::LocalHost, 0);
  }

  bool isListening() const { return m_server.isListening(); }
  QString baseUrl() const {
    return QStringLiteral("http://127.0.0.1:%1").arg(m_server.serverPort());
  }

private:
  void acceptConnections() {
    while (m_server.hasPendingConnections()) {
      QTcpSocket *socket = m_server.nextPendingConnection();
      auto buffer = std::make_shared<QByteArray>();
      connect(socket, &QTcpSocket::readyRead, socket,
              [this, socket, buffer]() {
                buffer->append(socket->readAll());
                process(socket, *buffer);
              });
      connect(socket, &QTcpSocket::disconnected, socket,
              &QObject::deleteLater);
    }
  }

  void process(QTcpSocket *socket, QByteArray &buffer) {
    if (socket->property("responded").toBool()) {
      return;
    }
    const qsizetype headerEnd = buffer.indexOf("\r\n\r\n");
    if (headerEnd < 0) {
      return;
    }
    const QList<QByteArray> lines = buffer.left(headerEnd).split('\n');
    if (lines.isEmpty()) {
      return;
    }
    const QList<QByteArray> requestLine =
        lines.first().trimmed().split(' ');
    if (requestLine.size() < 2) {
      return;
    }
    const QString method = QString::fromLatin1(requestLine.at(0));
    const QString target = QString::fromLatin1(requestLine.at(1));
    QMap<QString, QString> headers;
    int contentLength = 0;
    for (int i = 1; i < lines.size(); ++i) {
      const QByteArray line = lines.at(i).trimmed();
      const qsizetype colon = line.indexOf(':');
      if (colon <= 0) {
        continue;
      }
      const QString key =
          QString::fromLatin1(line.left(colon)).trimmed().toLower();
      const QString value =
          QString::fromLatin1(line.mid(colon + 1)).trimmed();
      headers.insert(key, value);
      if (key == QStringLiteral("content-length")) {
        contentLength = value.toInt();
      }
    }
    QByteArray body = buffer.mid(headerEnd + 4);
    if (body.size() < contentLength) {
      return;
    }
    body.truncate(contentLength);
    const QUrl url(QStringLiteral("http://localhost") + target);
    const QPair<int, QByteArray> result = m_handler(method, url, headers, body);
    const QByteArray reason = result.first == 200   ? QByteArrayLiteral("OK")
                              : result.first == 409 ? QByteArrayLiteral("Conflict")
                                                    : QByteArrayLiteral("Error");
    QByteArray response = "HTTP/1.1 " + QByteArray::number(result.first) +
                          ' ' + reason +
                          "\r\nContent-Type: application/json\r\n"
                          "Content-Length: " +
                          QByteArray::number(result.second.size()) +
                          "\r\nConnection: close\r\n\r\n" + result.second;
    socket->setProperty("responded", true);
    socket->write(response);
    socket->flush();
    socket->disconnectFromHost();
  }

  QTcpServer m_server;
  Handler m_handler;
};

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

  static QAction *actionWithText(const QList<QAction *> &actions,
                                 const QString &text) {
    for (QAction *action : actions) {
      if (action->text() == text) {
        return action;
      }
    }
    return nullptr;
  }

  static QStringList readLogLines(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
      return {};
    }
    return QString::fromUtf8(file.readAll())
        .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
  }

  static void triggerAcceptingMessageBoxes(QAction *action) {
    QTimer closer;
    closer.setInterval(10);
    QObject::connect(&closer, &QTimer::timeout, &closer, [&closer]() {
      auto *dialog =
          qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
      if (dialog) {
        dialog->accept();
        closer.stop();
      }
    });
    closer.start();
    action->trigger();
  }

  // Context-menu actions are connected to the plugin, which stays alive in
  // Dolphin for the whole session.
  RcloneLinkActionPlugin m_plugin{nullptr};

private Q_SLOTS:

  void initTestCase() {
    qunsetenv("DOTFILES_SYNC_REPO");
    qputenv("OMNITRAY_KDIALOG_BIN", "/bin/false");
    // Existing tests must not depend on a running protection service or on a
    // real omnitray-protectctl installation.
    qputenv("OMNITRAY_PROTECTCTL_BIN", "/bin/false");
  }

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
    QCOMPARE(actions.size(), 3);
    QCOMPARE(actions.at(0)->text(),
             QStringLiteral("Ignore selected for example"));
    QCOMPARE(actions.at(1)->text(),
             QStringLiteral("Unignore selected for example"));
    QCOMPARE(actions.at(2)->text(),
             QStringLiteral("Delete in example remote"));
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
    QCOMPARE(actions.size(), 2);
    QCOMPARE(actions.at(0)->text(),
             QStringLiteral("Ignore selected for example"));
    QCOMPARE(actions.at(1)->text(),
             QStringLiteral("View trash in example remote"));
    triggerAcceptingMessageBoxes(actions.first());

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

  void deleteArgumentsBypassDeletionLimitsAndFilters() {
    QCOMPARE(
        RcloneLinks::deleteArguments(QStringLiteral("/tmp/c.conf"),
                                     QStringLiteral("example:sync/a.txt"),
                                     false),
        QStringList({QStringLiteral("--config"), QStringLiteral("/tmp/c.conf"),
                     QStringLiteral("delete"),
                     QStringLiteral("--max-delete=-1"),
                     QStringLiteral("--max-delete-size=0"),
                     QStringLiteral("example:sync/a.txt")}));
    QCOMPARE(
        RcloneLinks::deleteArguments(QString(),
                                     QStringLiteral("example:sync/folder"),
                                     true),
        QStringList({QStringLiteral("delete"),
                     QStringLiteral("--max-delete=-1"),
                     QStringLiteral("--max-delete-size=0"),
                     QStringLiteral("--rmdirs"),
                     QStringLiteral("example:sync/folder")}));
    QCOMPARE(
        RcloneLinks::rmdirArguments(QStringLiteral("/tmp/c.conf"),
                                    QStringLiteral("example:sync/folder")),
        QStringList({QStringLiteral("--config"), QStringLiteral("/tmp/c.conf"),
                     QStringLiteral("rmdir"),
                     QStringLiteral("example:sync/folder")}));
  }

  void deleteActionTargetsOnlyIgnoredSelections() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rootPath = dir.filePath(QStringLiteral("sync"));
    const QString ignoredFolder = rootPath + QStringLiteral("/ignored-folder");
    const QString ignoredFile = rootPath + QStringLiteral("/skip.tmp");
    const QString trackedFile = rootPath + QStringLiteral("/tracked.txt");
    writeTextFile(ignoredFolder + QStringLiteral("/child.txt"), "child");
    writeTextFile(ignoredFile, "skip");
    writeTextFile(trackedFile, "keep");

    QJsonObject root = rootEntry(
        rootPath, QStringLiteral("example"), QStringLiteral("example:sync/"),
        QStringLiteral("unknown"), QString(), false, false);
    root.insert(QStringLiteral("excludes"),
                QJsonArray{QStringLiteral("ignored-folder/**"),
                           QStringLiteral("skip.tmp")});
    writeRootsConfig(QString(), QJsonArray{root},
                     dir.filePath(QStringLiteral("missing-config.yaml")));

    const QList<QAction *> actions =
        actionsFor({ignoredFolder, ignoredFile, trackedFile});
    QCOMPARE(actions.size(), 1);
    QCOMPARE(actions.first()->text(),
             QStringLiteral("Delete in example remote"));

    const QString scriptPath = dir.filePath(QStringLiteral("fake-rclone.sh"));
    const QString argsLog = dir.filePath(QStringLiteral("rclone-args.log"));
    writeTextFile(scriptPath,
                  QStringLiteral("#!/bin/sh\n"
                                 "printf '%s\\n' \"$*\" >> '%1'\n")
                      .arg(argsLog)
                      .toUtf8());
    QVERIFY(QFile::setPermissions(
        scriptPath, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    qputenv("OMNITRAY_RCLONE_BIN", scriptPath.toUtf8());
    const auto restoreBinary =
        qScopeGuard([] { qunsetenv("OMNITRAY_RCLONE_BIN"); });

    actions.first()->trigger();

    QFile logFile(argsLog);
    QVERIFY(logFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QStringList calls =
        QString::fromUtf8(logFile.readAll())
            .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QCOMPARE(calls.size(), 3);
    QCOMPARE(calls.at(0),
             QStringLiteral("--config /tmp/rclone.conf delete "
                            "--max-delete=-1 --max-delete-size=0 --rmdirs "
                            "example:sync/ignored-folder"));
    QCOMPARE(calls.at(1),
             QStringLiteral("--config /tmp/rclone.conf rmdir "
                            "example:sync/ignored-folder"));
    QCOMPARE(calls.at(2),
             QStringLiteral("--config /tmp/rclone.conf delete "
                            "--max-delete=-1 --max-delete-size=0 "
                            "example:sync/skip.tmp"));
    QVERIFY(!calls.join(QLatin1Char('\n'))
                 .contains(QStringLiteral("tracked.txt")));
    QVERIFY(QFileInfo::exists(ignoredFolder));
    QVERIFY(QFileInfo::exists(ignoredFile));
    QVERIFY(QFileInfo::exists(trackedFile));
    qDeleteAll(actions);
  }

  void ignorePromptDeletesRemoteFilesWhenConfirmed() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rootPath = dir.filePath(QStringLiteral("sync"));
    const QString filePath = rootPath + QStringLiteral("/report.txt");
    writeTextFile(filePath, "report");

    const QString configPath = dir.filePath(QStringLiteral("config.yaml"));
    writeTextFile(configPath, "rclone_watcher:\n"
                              "  remotes:\n"
                              "    - path: \"/unused\"\n"
                              "      remote: \"example:sync/\"\n"
                              "      args: []\n");
    QJsonObject root = rootEntry(
        rootPath, QStringLiteral("example"), QStringLiteral("example:sync/"),
        QStringLiteral("unknown"), QString(), false, false);
    root.insert(QStringLiteral("excludes"), QJsonArray());
    writeRootsConfig(QString(), QJsonArray{root}, configPath);

    const QString kdialogPath =
        dir.filePath(QStringLiteral("fake-kdialog.sh"));
    const QString kdialogLog = dir.filePath(QStringLiteral("kdialog.log"));
    writeTextFile(kdialogPath,
                  QStringLiteral("#!/bin/sh\n"
                                 "printf '%s\\n' \"$*\" >> '%1'\n"
                                 "exit 0\n")
                      .arg(kdialogLog)
                      .toUtf8());
    QVERIFY(QFile::setPermissions(
        kdialogPath, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    const QString rclonePath = dir.filePath(QStringLiteral("fake-rclone.sh"));
    const QString rcloneLog = dir.filePath(QStringLiteral("rclone-args.log"));
    writeTextFile(rclonePath,
                  QStringLiteral("#!/bin/sh\n"
                                 "printf '%s\\n' \"$*\" >> '%1'\n")
                      .arg(rcloneLog)
                      .toUtf8());
    QVERIFY(QFile::setPermissions(
        rclonePath, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    qputenv("OMNITRAY_KDIALOG_BIN", kdialogPath.toUtf8());
    const auto restoreKDialog =
        qScopeGuard([] { qputenv("OMNITRAY_KDIALOG_BIN", "/bin/false"); });
    qputenv("OMNITRAY_RCLONE_BIN", rclonePath.toUtf8());
    const auto restoreBinary =
        qScopeGuard([] { qunsetenv("OMNITRAY_RCLONE_BIN"); });

    const QList<QAction *> actions = actionsFor({filePath});
    QCOMPARE(actions.size(), 1);
    QCOMPARE(actions.first()->text(),
             QStringLiteral("Ignore selected for example"));
    triggerAcceptingMessageBoxes(actions.first());

    QFile configFile(configPath);
    QVERIFY(configFile.open(QIODevice::ReadOnly | QIODevice::Text));
    QVERIFY(QString::fromUtf8(configFile.readAll())
                .contains(QStringLiteral("- \"report.txt\"")));

    QFile kdialogFile(kdialogLog);
    QVERIFY(kdialogFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QString prompt = QString::fromUtf8(kdialogFile.readAll());
    QVERIFY2(prompt.contains(QStringLiteral("--yesno")),
             qPrintable(prompt));
    QVERIFY2(prompt.contains(QStringLiteral("Delete remote files as well?")),
             qPrintable(prompt));
    QVERIFY2(prompt.contains(QStringLiteral("--yes-label Yes")),
             qPrintable(prompt));
    QVERIFY2(prompt.contains(QStringLiteral("--no-label No")),
             qPrintable(prompt));

    QFile rcloneFile(rcloneLog);
    QVERIFY(rcloneFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QStringList calls =
        QString::fromUtf8(rcloneFile.readAll())
            .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QCOMPARE(calls.size(), 1);
    QCOMPARE(calls.first(),
             QStringLiteral("--config /tmp/rclone.conf delete "
                            "--max-delete=-1 --max-delete-size=0 "
                            "example:sync/report.txt"));
    qDeleteAll(actions);
  }

  void ignorePromptSkipsRemoteDeleteWhenDeclined() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rootPath = dir.filePath(QStringLiteral("sync"));
    const QString filePath = rootPath + QStringLiteral("/keep-remote.txt");
    writeTextFile(filePath, "keep remote");

    const QString configPath = dir.filePath(QStringLiteral("config.yaml"));
    writeTextFile(configPath, "rclone_watcher:\n"
                              "  remotes:\n"
                              "    - path: \"/unused\"\n"
                              "      remote: \"example:sync/\"\n"
                              "      args: []\n");
    QJsonObject root = rootEntry(
        rootPath, QStringLiteral("example"), QStringLiteral("example:sync/"),
        QStringLiteral("unknown"), QString(), false, false);
    root.insert(QStringLiteral("excludes"), QJsonArray());
    writeRootsConfig(QString(), QJsonArray{root}, configPath);

    const QString kdialogPath =
        dir.filePath(QStringLiteral("fake-kdialog.sh"));
    const QString kdialogLog = dir.filePath(QStringLiteral("kdialog.log"));
    writeTextFile(kdialogPath,
                  QStringLiteral("#!/bin/sh\n"
                                 "printf '%s\\n' \"$*\" >> '%1'\n"
                                 "exit 1\n")
                      .arg(kdialogLog)
                      .toUtf8());
    QVERIFY(QFile::setPermissions(
        kdialogPath, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    const QString rclonePath = dir.filePath(QStringLiteral("fake-rclone.sh"));
    const QString rcloneLog = dir.filePath(QStringLiteral("rclone-args.log"));
    writeTextFile(rclonePath,
                  QStringLiteral("#!/bin/sh\n"
                                 "printf '%s\\n' \"$*\" >> '%1'\n")
                      .arg(rcloneLog)
                      .toUtf8());
    QVERIFY(QFile::setPermissions(
        rclonePath, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    qputenv("OMNITRAY_KDIALOG_BIN", kdialogPath.toUtf8());
    const auto restoreKDialog =
        qScopeGuard([] { qputenv("OMNITRAY_KDIALOG_BIN", "/bin/false"); });
    qputenv("OMNITRAY_RCLONE_BIN", rclonePath.toUtf8());
    const auto restoreBinary =
        qScopeGuard([] { qunsetenv("OMNITRAY_RCLONE_BIN"); });

    const QList<QAction *> actions = actionsFor({filePath});
    QCOMPARE(actions.size(), 1);
    triggerAcceptingMessageBoxes(actions.first());

    QFile configFile(configPath);
    QVERIFY(configFile.open(QIODevice::ReadOnly | QIODevice::Text));
    QVERIFY(QString::fromUtf8(configFile.readAll())
                .contains(QStringLiteral("- \"keep-remote.txt\"")));
    QVERIFY(QFileInfo::exists(kdialogLog));
    QVERIFY(!QFileInfo::exists(rcloneLog));
    qDeleteAll(actions);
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

    const QList<QAction *> excluded = actionsFor({excludedFile});
    QCOMPARE(excluded.size(), 1);
    QCOMPARE(excluded.first()->text(),
             QStringLiteral("Delete in mega remote"));
    qDeleteAll(excluded);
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
    QCOMPARE(actions.size(), 3);
    QCOMPARE(actions.at(0)->text(),
             QStringLiteral("Unignore selected for pcloud"));
    QCOMPARE(actions.at(1)->text(),
             QStringLiteral("Delete in pcloud remote"));
    QCOMPARE(actions.at(2)->text(), QStringLiteral("Share pcloud link"));
    QVERIFY(actions.at(2)->menu() != nullptr);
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

  void trashFormatSizeIsHumanReadable() {
    QCOMPARE(RcloneTrash::formatSize(-1), QStringLiteral("—"));
    QCOMPARE(RcloneTrash::formatSize(0), QStringLiteral("0 B"));
    QCOMPARE(RcloneTrash::formatSize(1023), QStringLiteral("1023 B"));
    QCOMPARE(RcloneTrash::formatSize(1024), QStringLiteral("1.0 KiB"));
    QCOMPARE(RcloneTrash::formatSize(1048576), QStringLiteral("1.0 MiB"));
    QCOMPARE(RcloneTrash::formatSize(5LL * 1024 * 1024 * 1024),
             QStringLiteral("5.0 GiB"));
  }

  void trashJottacloudRunsRcloneTrashedOnly() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString scriptPath = dir.filePath(QStringLiteral("fake-rclone.sh"));
    const QString argsLog = dir.filePath(QStringLiteral("rclone-args.log"));
    writeTextFile(
        scriptPath,
        QStringLiteral("#!/bin/sh\n"
                       "printf '%s\\n' \"$*\" >> '%1'\n"
                       "cat <<'JSON'\n"
                       "[{\"Path\":\"docs/report.pdf\",\"Name\":\"report.pdf\","
                       "\"Size\":2048,\"ModTime\":\"2026-12-01T10:00:00Z\","
                       "\"IsDir\":false},"
                       "{\"Path\":\"docs\",\"Name\":\"docs\",\"Size\":-1,"
                       "\"ModTime\":\"2026-11-01T10:00:00Z\",\"IsDir\":true}]\n"
                       "JSON\n")
            .arg(argsLog)
            .toUtf8());
    QVERIFY(QFile::setPermissions(
        scriptPath, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    qputenv("OMNITRAY_RCLONE_BIN", scriptPath.toUtf8());
    const auto restoreBinary =
        qScopeGuard([] { qunsetenv("OMNITRAY_RCLONE_BIN"); });

    RcloneTrash::RemoteTarget target;
    target.remote = QStringLiteral("jotta");
    target.remoteRoot = QStringLiteral("jotta:sync/");
    target.backend = QStringLiteral("jottacloud");
    target.rcloneConfig = QStringLiteral("/tmp/jotta.conf");
    const RcloneTrashResult result = RcloneTrash::list(target);
    QVERIFY2(result.ok, qPrintable(result.error));
    QVERIFY(result.error.isEmpty());
    QVERIFY(result.notice.isEmpty());
    QCOMPARE(result.items.size(), 2);
    QCOMPARE(result.items.at(0).name, QStringLiteral("report.pdf"));
    QCOMPARE(result.items.at(0).path, QStringLiteral("docs/report.pdf"));
    QCOMPARE(result.items.at(0).size, qint64(2048));
    QVERIFY(!result.items.at(0).directory);
    QCOMPARE(result.items.at(0).date, QStringLiteral("2026-12-01T10:00:00Z"));
    QCOMPARE(result.items.at(1).name, QStringLiteral("docs"));
    QCOMPARE(result.items.at(1).size, qint64(-1));
    QVERIFY(result.items.at(1).directory);

    QFile logFile(argsLog);
    QVERIFY(logFile.open(QIODevice::ReadOnly | QIODevice::Text));
    QCOMPARE(QString::fromUtf8(logFile.readAll()).trimmed(),
             QStringLiteral("--config /tmp/jotta.conf lsjson --recursive "
                            "--jottacloud-trashed-only jotta:sync/"));
  }

  void trashUnsupportedProvidersShowNotices() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    RcloneTrash::RemoteTarget mega;
    mega.remote = QStringLiteral("mega");
    mega.remoteRoot = QStringLiteral("mega:sync/");
    mega.backend = QStringLiteral("mega");
    const RcloneTrashResult megaResult = RcloneTrash::list(mega);
    QVERIFY(megaResult.ok);
    QVERIFY(megaResult.items.isEmpty());
    QVERIFY(megaResult.notice.contains(QStringLiteral("MEGA")));

    const QString scriptPath = dir.filePath(QStringLiteral("fake-rclone.sh"));
    const QString argsLog = dir.filePath(QStringLiteral("rclone-args.log"));
    writeTextFile(scriptPath,
                  QStringLiteral("#!/bin/sh\n"
                                 "printf '%s\\n' \"$*\" >> '%1'\n"
                                 "echo '{\"trashed\":1048576}'\n")
                      .arg(argsLog)
                      .toUtf8());
    QVERIFY(QFile::setPermissions(
        scriptPath, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    qputenv("OMNITRAY_RCLONE_BIN", scriptPath.toUtf8());
    const auto restoreBinary =
        qScopeGuard([] { qunsetenv("OMNITRAY_RCLONE_BIN"); });

    RcloneTrash::RemoteTarget onedrive;
    onedrive.remote = QStringLiteral("onedrive");
    onedrive.remoteRoot = QStringLiteral("onedrive:");
    onedrive.backend = QStringLiteral("onedrive");
    onedrive.rcloneConfig = QStringLiteral("/tmp/onedrive.conf");
    const RcloneTrashResult odResult = RcloneTrash::list(onedrive);
    QVERIFY(odResult.ok);
    QVERIFY(odResult.items.isEmpty());
    QVERIFY2(odResult.notice.contains(QStringLiteral("OneDrive")),
             qPrintable(odResult.notice));
    QVERIFY2(odResult.notice.contains(QStringLiteral("1.0 MiB")),
             qPrintable(odResult.notice));

    QFile logFile(argsLog);
    QVERIFY(logFile.open(QIODevice::ReadOnly | QIODevice::Text));
    QCOMPARE(QString::fromUtf8(logFile.readAll()).trimmed(),
             QStringLiteral("--config /tmp/onedrive.conf about --json --full "
                            "onedrive:"));
  }

  void trashBoxPaginatesAndUsesBearerToken() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString configPath = dir.filePath(QStringLiteral("box.conf"));
    writeTextFile(
        configPath,
        "[box]\n"
        "type = box\n"
        "token = {\"access_token\":\"box-token\",\"token_type\":\"bearer\","
        "\"expiry\":\"2099-01-01T00:00:00Z\"}\n");

    QStringList offsets;
    QStringList authorizations;
    QStringList restoreRequests;
    LocalHttpServer server(
        [&](const QString &method, const QUrl &url,
            const QMap<QString, QString> &headers,
            const QByteArray &) -> QPair<int, QByteArray> {
          authorizations.append(
              headers.value(QStringLiteral("authorization")));
          if (method == QStringLiteral("POST") &&
              (url.path() == QStringLiteral("/files/1") ||
               url.path() == QStringLiteral("/folders/2"))) {
            restoreRequests.append(method + QLatin1Char(' ') + url.path());
            return {200, QByteArrayLiteral("{}")};
          }
          if (method != QStringLiteral("GET") ||
              url.path() != QStringLiteral("/folders/trash/items")) {
            return {404, QByteArrayLiteral("{\"message\":\"missing\"}")};
          }
          const QUrlQuery query(url);
          offsets.append(query.queryItemValue(QStringLiteral("offset")));
          if (offsets.size() == 1) {
            const QJsonObject page{
                {QStringLiteral("total_count"), 2},
                {QStringLiteral("limit"), 1},
                {QStringLiteral("offset"), 0},
                {QStringLiteral("entries"),
                 QJsonArray{QJsonObject{
                     {QStringLiteral("type"), QStringLiteral("file")},
                     {QStringLiteral("id"), QStringLiteral("1")},
                     {QStringLiteral("name"), QStringLiteral("report.pdf")},
                     {QStringLiteral("size"), 123},
                     {QStringLiteral("trashed_at"),
                      QStringLiteral("2026-12-01T10:00:00Z")},
                     {QStringLiteral("parent"),
                      QJsonObject{{QStringLiteral("type"),
                                   QStringLiteral("folder")},
                                  {QStringLiteral("id"),
                                   QStringLiteral("10")},
                                  {QStringLiteral("name"),
                                   QStringLiteral("sync")}}},
                 }}}};
            return {200, QJsonDocument(page).toJson(QJsonDocument::Compact)};
          }
          const QJsonObject page{
              {QStringLiteral("total_count"), 2},
              {QStringLiteral("limit"), 1},
              {QStringLiteral("offset"), 1},
              {QStringLiteral("entries"),
               QJsonArray{QJsonObject{
                   {QStringLiteral("type"), QStringLiteral("folder")},
                   {QStringLiteral("id"), QStringLiteral("2")},
                   {QStringLiteral("name"), QStringLiteral("old folder")},
                   {QStringLiteral("size"), 456},
                   {QStringLiteral("trashed_at"),
                    QStringLiteral("2026-12-02T10:00:00Z")},
                   {QStringLiteral("parent"),
                    QJsonObject{{QStringLiteral("type"),
                                 QStringLiteral("folder")},
                                {QStringLiteral("id"), QStringLiteral("10")},
                                {QStringLiteral("name"),
                                 QStringLiteral("sync")}}},
               }}}};
          return {200, QJsonDocument(page).toJson(QJsonDocument::Compact)};
        });
    QVERIFY(server.isListening());
    qputenv("OMNITRAY_TRASH_BOX_URL", server.baseUrl().toUtf8());
    const auto restoreEndpoint =
        qScopeGuard([] { qunsetenv("OMNITRAY_TRASH_BOX_URL"); });

    RcloneTrash::RemoteTarget target;
    target.remote = QStringLiteral("box");
    target.remoteRoot = QStringLiteral("box:MUSICA/");
    target.backend = QStringLiteral("box");
    target.rcloneConfig = configPath;
    const RcloneTrashResult result = RcloneTrash::list(target);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.items.size(), 2);
    QCOMPARE(result.items.at(0).name, QStringLiteral("report.pdf"));
    QCOMPARE(result.items.at(0).size, qint64(123));
    QVERIFY(!result.items.at(0).directory);
    QCOMPARE(result.items.at(0).path, QStringLiteral("sync"));
    QCOMPARE(result.items.at(0).date, QStringLiteral("2026-12-01T10:00:00Z"));
    QCOMPARE(result.items.at(0).id, QStringLiteral("1"));
    QVERIFY(result.items.at(0).restorable);
    QCOMPARE(result.items.at(1).name, QStringLiteral("old folder"));
    QCOMPARE(result.items.at(1).size, qint64(456));
    QVERIFY(result.items.at(1).directory);
    QCOMPARE(result.items.at(1).id, QStringLiteral("2"));
    QVERIFY(result.items.at(1).restorable);
    QCOMPARE(offsets, QStringList({QStringLiteral("0"), QStringLiteral("1")}));

    const RcloneTrashRestoreResult restoreResult =
        RcloneTrash::restore(target, result.items);
    QVERIFY2(restoreResult.ok,
             qPrintable(restoreResult.errors.join(QStringLiteral("; "))));
    QCOMPARE(restoreResult.restored, 2);
    QVERIFY(restoreResult.errors.isEmpty());
    QCOMPARE(restoreRequests,
             QStringList({QStringLiteral("POST /files/1"),
                          QStringLiteral("POST /folders/2")}));
    QCOMPARE(authorizations.size(), 4);
    for (const QString &authorization : authorizations) {
      QCOMPARE(authorization, QStringLiteral("Bearer box-token"));
    }
  }

  void trashDropboxListsDeletedEntriesWithoutRevisionLookups() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString configPath = dir.filePath(QStringLiteral("dropbox.conf"));
    writeTextFile(
        configPath,
        "[dropbox]\n"
        "type = dropbox\n"
        "token = {\"access_token\":\"db-token\",\"token_type\":\"bearer\","
        "\"expiry\":\"2099-01-01T00:00:00Z\"}\n");

    QByteArray listFolderBody;
    QStringList revisionPaths;
    QStringList authorizations;
    LocalHttpServer server(
        [&](const QString &method, const QUrl &url,
            const QMap<QString, QString> &headers,
            const QByteArray &body) -> QPair<int, QByteArray> {
          authorizations.append(
              headers.value(QStringLiteral("authorization")));
          if (method != QStringLiteral("POST")) {
            return {404, QByteArrayLiteral("{\"error_summary\":\"bad\"}")};
          }
          if (url.path() == QStringLiteral("/files/list_folder")) {
            listFolderBody = body;
            const QJsonObject response{
                {QStringLiteral("entries"),
                 QJsonArray{
                     QJsonObject{
                         {QStringLiteral(".tag"), QStringLiteral("deleted")},
                         {QStringLiteral("name"), QStringLiteral("old.txt")},
                         {QStringLiteral("path_lower"),
                          QStringLiteral("/sync/old.txt")},
                         {QStringLiteral("path_display"),
                          QStringLiteral("/Sync/old.txt")},
                         {QStringLiteral("is_restorable"), true}},
                     QJsonObject{
                         {QStringLiteral(".tag"), QStringLiteral("deleted")},
                         {QStringLiteral("name"), QStringLiteral("olddir")},
                         {QStringLiteral("path_lower"),
                          QStringLiteral("/sync/olddir")},
                         {QStringLiteral("path_display"),
                          QStringLiteral("/Sync/olddir")},
                         {QStringLiteral("is_restorable"), true}},
                     QJsonObject{
                         {QStringLiteral(".tag"), QStringLiteral("deleted")},
                         {QStringLiteral("name"), QStringLiteral("child.txt")},
                         {QStringLiteral("path_lower"),
                          QStringLiteral("/sync/olddir/child.txt")},
                         {QStringLiteral("path_display"),
                          QStringLiteral("/Sync/olddir/child.txt")},
                         {QStringLiteral("is_restorable"), true}},
                     QJsonObject{
                         {QStringLiteral(".tag"), QStringLiteral("file")},
                         {QStringLiteral("name"),
                          QStringLiteral("current.txt")},
                         {QStringLiteral("path_lower"),
                          QStringLiteral("/sync/current.txt")},
                         {QStringLiteral("size"), 10}},
                 }},
                {QStringLiteral("cursor"), QStringLiteral("c1")},
                {QStringLiteral("has_more"), false},
            };
            return {200,
                    QJsonDocument(response).toJson(QJsonDocument::Compact)};
          }
          if (url.path() == QStringLiteral("/files/list_revisions")) {
            revisionPaths.append(QString::fromUtf8(
                QJsonDocument::fromJson(body)
                    .object()
                    .value(QStringLiteral("path"))
                    .toString()
                    .toUtf8()));
            return {500, QByteArrayLiteral("{\"error_summary\":\"unexpected\"}")};
          }
          return {404, QByteArrayLiteral("{\"error_summary\":\"bad\"}")};
        });
    QVERIFY(server.isListening());
    qputenv("OMNITRAY_TRASH_DROPBOX_URL", server.baseUrl().toUtf8());
    const auto restoreEndpoint =
        qScopeGuard([] { qunsetenv("OMNITRAY_TRASH_DROPBOX_URL"); });

    RcloneTrash::RemoteTarget target;
    target.remote = QStringLiteral("dropbox");
    target.remoteRoot = QStringLiteral("dropbox:sync/");
    target.backend = QStringLiteral("dropbox");
    target.rcloneConfig = configPath;
    const RcloneTrashResult result = RcloneTrash::list(target);
    QVERIFY2(result.ok, qPrintable(result.error));
    QCOMPARE(result.items.size(), 3);
    QCOMPARE(result.items.at(0).name, QStringLiteral("old.txt"));
    QCOMPARE(result.items.at(0).path, QStringLiteral("/Sync/old.txt"));
    QCOMPARE(result.items.at(0).restorePath,
             QStringLiteral("/sync/old.txt"));
    QCOMPARE(result.items.at(0).size, qint64(-1));
    QVERIFY(!result.items.at(0).directory);
    QVERIFY(!result.items.at(0).typeKnown);
    QVERIFY(result.items.at(0).restorable);
    QVERIFY(result.items.at(0).date.isEmpty());
    QCOMPARE(result.items.at(1).name, QStringLiteral("olddir"));
    QVERIFY(result.items.at(1).directory);
    QVERIFY(result.items.at(1).typeKnown);
    QVERIFY(!result.items.at(1).restorable);
    QVERIFY2(result.items.at(1).restoreBlockedReason.contains(
                 QStringLiteral("folders")),
             qPrintable(result.items.at(1).restoreBlockedReason));
    QCOMPARE(result.items.at(2).name, QStringLiteral("child.txt"));
    QVERIFY(result.items.at(2).restorable);

    const QJsonObject listArg =
        QJsonDocument::fromJson(listFolderBody).object();
    QCOMPARE(listArg.value(QStringLiteral("path")).toString(), QString());
    QVERIFY(listArg.value(QStringLiteral("recursive")).toBool());
    QVERIFY(listArg.value(QStringLiteral("include_deleted")).toBool());
    QVERIFY(listArg.value(QStringLiteral("include_restorable_info")).toBool());
    QCOMPARE(listArg.value(QStringLiteral("limit")).toInt(), 2000);
    QVERIFY(revisionPaths.isEmpty());
    QCOMPARE(authorizations,
             QStringList({QStringLiteral("Bearer db-token")}));
  }

  void trashDropboxRestoresFileAndRejectsFolder() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString configPath = dir.filePath(QStringLiteral("dropbox.conf"));
    writeTextFile(
        configPath,
        "[dropbox]\n"
        "type = dropbox\n"
        "token = {\"access_token\":\"db-token\",\"token_type\":\"bearer\","
        "\"expiry\":\"2099-01-01T00:00:00Z\"}\n");

    QString restorePath;
    QString restoreRev;
    LocalHttpServer server(
        [&](const QString &method, const QUrl &url,
            const QMap<QString, QString> &,
            const QByteArray &body) -> QPair<int, QByteArray> {
          if (method != QStringLiteral("POST")) {
            return {404, QByteArrayLiteral("{\"error_summary\":\"bad\"}")};
          }
          if (url.path() == QStringLiteral("/files/list_revisions")) {
            const QString path =
                QJsonDocument::fromJson(body)
                    .object()
                    .value(QStringLiteral("path"))
                    .toString();
            if (path == QStringLiteral("/sync/old.txt")) {
              const QJsonObject response{
                  {QStringLiteral("entries"),
                   QJsonArray{QJsonObject{
                       {QStringLiteral("name"), QStringLiteral("old.txt")},
                       {QStringLiteral("rev"), QStringLiteral("rev-1")},
                       {QStringLiteral("size"), 2048}}}},
                  {QStringLiteral("is_deleted"), true},
                  {QStringLiteral("has_more"), false},
              };
              return {200,
                      QJsonDocument(response).toJson(QJsonDocument::Compact)};
            }
            return {409,
                    QByteArrayLiteral(
                        "{\"error_summary\":\"path/not_file/\",\"error\":"
                        "{\".tag\":\"path\",\"path\":{\".tag\":\"not_file\"}}}")};
          }
          if (url.path() == QStringLiteral("/files/restore")) {
            const QJsonObject arg = QJsonDocument::fromJson(body).object();
            restorePath = arg.value(QStringLiteral("path")).toString();
            restoreRev = arg.value(QStringLiteral("rev")).toString();
            return {200,
                    QByteArrayLiteral(
                        "{\"name\":\"old.txt\",\"path_lower\":\"/sync/old.txt\"}")};
          }
          return {404, QByteArrayLiteral("{\"error_summary\":\"bad\"}")};
        });
    QVERIFY(server.isListening());
    qputenv("OMNITRAY_TRASH_DROPBOX_URL", server.baseUrl().toUtf8());
    const auto restoreEndpoint =
        qScopeGuard([] { qunsetenv("OMNITRAY_TRASH_DROPBOX_URL"); });

    RcloneTrash::RemoteTarget target;
    target.remote = QStringLiteral("dropbox");
    target.remoteRoot = QStringLiteral("dropbox:sync/");
    target.backend = QStringLiteral("dropbox");
    target.rcloneConfig = configPath;

    RcloneTrashItem file;
    file.name = QStringLiteral("old.txt");
    file.path = QStringLiteral("/Sync/old.txt");
    file.restorePath = QStringLiteral("/sync/old.txt");
    file.typeKnown = false;
    file.restorable = true;
    RcloneTrashItem folder;
    folder.name = QStringLiteral("olddir");
    folder.path = QStringLiteral("/Sync/olddir");
    folder.restorePath = QStringLiteral("/sync/olddir");
    folder.directory = true;
    folder.restorable = false;
    folder.restoreBlockedReason = QStringLiteral(
        "Dropbox does not restore deleted folders through its API; use the "
        "Dropbox web client.");

    const RcloneTrashRestoreResult fileResult =
        RcloneTrash::restore(target, QVector<RcloneTrashItem>{file});
    QVERIFY2(fileResult.ok,
             qPrintable(fileResult.errors.join(QStringLiteral("; "))));
    QCOMPARE(fileResult.restored, 1);
    QCOMPARE(restorePath, QStringLiteral("/sync/old.txt"));
    QCOMPARE(restoreRev, QStringLiteral("rev-1"));

    const RcloneTrashRestoreResult folderResult =
        RcloneTrash::restore(target, QVector<RcloneTrashItem>{folder});
    QVERIFY(!folderResult.ok);
    QCOMPARE(folderResult.restored, 0);
    QCOMPARE(folderResult.errors.size(), 1);
    QVERIFY(folderResult.errors.first().contains(QStringLiteral("folders")));
  }

  void trashPcloudUsesSessionLoginAndFlattensRecursiveTrash() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString configPath = dir.filePath(QStringLiteral("pcloud.conf"));
    writeTextFile(configPath,
                  "[pcloud]\n"
                  "type = pcloud\n"
                  "hostname = eapi.pcloud.com\n"
                  "username = user@example.com\n"
                  "password = obscuredpass\n");

    const QString scriptPath = dir.filePath(QStringLiteral("fake-rclone.sh"));
    const QString argsLog = dir.filePath(QStringLiteral("rclone-args.log"));
    writeTextFile(scriptPath,
                  QStringLiteral("#!/bin/sh\n"
                                 "printf '%s\\n' \"$*\" >> '%1'\n"
                                 "echo secret\n")
                      .arg(argsLog)
                      .toUtf8());
    QVERIFY(QFile::setPermissions(
        scriptPath, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    qputenv("OMNITRAY_RCLONE_BIN", scriptPath.toUtf8());
    const auto restoreBinary =
        qScopeGuard([] { qunsetenv("OMNITRAY_RCLONE_BIN"); });

    bool loginOk = false;
    QString trashAuth;
    QStringList restoreRequests;
    LocalHttpServer server(
        [&](const QString &method, const QUrl &url,
            const QMap<QString, QString> &,
            const QByteArray &) -> QPair<int, QByteArray> {
          Q_UNUSED(method);
          if (url.path() == QStringLiteral("/getdigest")) {
            return {200,
                    QByteArrayLiteral("{\"result\":0,\"digest\":\"digest123\"}")};
          }
          if (url.path() == QStringLiteral("/userinfo")) {
            const QUrlQuery query(url);
            const QString usernameSha1 = QString::fromLatin1(
                QCryptographicHash::hash(
                    QStringLiteral("user@example.com").toUtf8(),
                    QCryptographicHash::Sha1)
                    .toHex());
            const QString expectedDigest = QString::fromLatin1(
                QCryptographicHash::hash(
                    (QStringLiteral("secret") + usernameSha1 +
                     QStringLiteral("digest123"))
                        .toUtf8(),
                    QCryptographicHash::Sha1)
                    .toHex());
            loginOk =
                query.queryItemValue(QStringLiteral("getauth")) ==
                    QStringLiteral("1") &&
                query.queryItemValue(QStringLiteral("username")) ==
                    QStringLiteral("user@example.com") &&
                query.queryItemValue(QStringLiteral("digest")) ==
                    QStringLiteral("digest123") &&
                query.queryItemValue(QStringLiteral("passworddigest")) ==
                    expectedDigest;
            if (loginOk) {
              return {200,
                      QByteArrayLiteral(
                          "{\"result\":0,\"auth\":\"session-token\"}")};
            }
            return {200,
                    QByteArrayLiteral(
                        "{\"result\":1000,\"error\":\"bad\"}")};
          }
          if (url.path() == QStringLiteral("/trash_list")) {
            const QUrlQuery query(url);
            trashAuth = query.queryItemValue(QStringLiteral("auth"));
            const QJsonObject response{
                {QStringLiteral("result"), 0},
                {QStringLiteral("metadata"),
                 QJsonObject{
                     {QStringLiteral("name"), QStringLiteral("Trash")},
                     {QStringLiteral("isfolder"), true},
                     {QStringLiteral("contents"),
                      QJsonArray{
                          QJsonObject{
                              {QStringLiteral("id"), 101},
                              {QStringLiteral("name"),
                               QStringLiteral("folder")},
                              {QStringLiteral("isfolder"), true},
                              {QStringLiteral("modified"),
                               QStringLiteral("2026-12-01T10:00:00Z")},
                              {QStringLiteral("contents"),
                               QJsonArray{QJsonObject{
                                   {QStringLiteral("id"), 102},
                                   {QStringLiteral("name"),
                                    QStringLiteral("inner.txt")},
                                   {QStringLiteral("isfolder"), false},
                                   {QStringLiteral("size"), 1024},
                                   {QStringLiteral("modified"),
                                    QStringLiteral("2026-12-01T09:00:00Z")}}}}},
                          QJsonObject{
                              {QStringLiteral("id"), 103},
                              {QStringLiteral("name"),
                               QStringLiteral("loose.bin")},
                              {QStringLiteral("isfolder"), false},
                              {QStringLiteral("size"), 2048},
                              {QStringLiteral("modified"),
                               QStringLiteral("2026-12-02T10:00:00Z")}},
                      }}},
                },
            };
            return {200,
                    QJsonDocument(response).toJson(QJsonDocument::Compact)};
          }
          if (url.path() == QStringLiteral("/trash_restorepath")) {
            const QUrlQuery query(url);
            const QString folderId =
                query.queryItemValue(QStringLiteral("folderid"));
            const QString fileId =
                query.queryItemValue(QStringLiteral("fileid"));
            restoreRequests.append(
                (folderId.isEmpty()
                     ? QStringLiteral("fileid=") + fileId
                     : QStringLiteral("folderid=") + folderId) +
                QLatin1Char(':') +
                query.queryItemValue(QStringLiteral("auth")));
            return {200, QByteArrayLiteral("{\"result\":0}")};
          }
          return {404, QByteArrayLiteral("{\"result\":999,\"error\":\"bad\"}")};
        });
    QVERIFY(server.isListening());
    qputenv("OMNITRAY_TRASH_PCLOUD_URL", server.baseUrl().toUtf8());
    const auto restoreEndpoint =
        qScopeGuard([] { qunsetenv("OMNITRAY_TRASH_PCLOUD_URL"); });

    RcloneTrash::RemoteTarget target;
    target.remote = QStringLiteral("pcloud");
    target.remoteRoot = QStringLiteral("pcloud:sync/");
    target.backend = QStringLiteral("pcloud");
    target.rcloneConfig = configPath;
    const RcloneTrashResult result = RcloneTrash::list(target);
    QVERIFY2(result.ok, qPrintable(result.error));
    QVERIFY(loginOk);
    QCOMPARE(trashAuth, QStringLiteral("session-token"));
    QCOMPARE(result.items.size(), 3);
    QCOMPARE(result.items.at(0).name, QStringLiteral("folder"));
    QVERIFY(result.items.at(0).directory);
    QCOMPARE(result.items.at(0).size, qint64(1024));
    QCOMPARE(result.items.at(0).path, QStringLiteral("folder"));
    QCOMPARE(result.items.at(0).id, QStringLiteral("101"));
    QVERIFY(result.items.at(0).restorable);
    QCOMPARE(result.items.at(1).name, QStringLiteral("inner.txt"));
    QVERIFY(!result.items.at(1).directory);
    QCOMPARE(result.items.at(1).size, qint64(1024));
    QCOMPARE(result.items.at(1).path, QStringLiteral("folder/inner.txt"));
    QCOMPARE(result.items.at(1).id, QStringLiteral("102"));
    QCOMPARE(result.items.at(2).name, QStringLiteral("loose.bin"));
    QCOMPARE(result.items.at(2).size, qint64(2048));
    QCOMPARE(result.items.at(2).path, QStringLiteral("loose.bin"));
    QCOMPARE(result.items.at(2).id, QStringLiteral("103"));
    QVERIFY(result.items.at(2).restorable);

    const RcloneTrashRestoreResult restoreResult =
        RcloneTrash::restore(target, QVector<RcloneTrashItem>{
                                         result.items.at(0),
                                         result.items.at(2)});
    QVERIFY2(restoreResult.ok,
             qPrintable(restoreResult.errors.join(QStringLiteral("; "))));
    QCOMPARE(restoreResult.restored, 2);
    QCOMPARE(restoreRequests,
             QStringList({QStringLiteral("folderid=101:session-token"),
                          QStringLiteral("fileid=103:session-token")}));

    QFile logFile(argsLog);
    QVERIFY(logFile.open(QIODevice::ReadOnly | QIODevice::Text));
    const QStringList logLines = QString::fromUtf8(logFile.readAll())
                                     .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QVERIFY(!logLines.isEmpty());
    for (const QString &line : logLines) {
      QCOMPARE(line.trimmed(), QStringLiteral("reveal obscuredpass"));
    }
  }

  void trashPcloudOAuthRejectionIsActionable() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString configPath = dir.filePath(QStringLiteral("pcloud.conf"));
    writeTextFile(
        configPath,
        "[pcloud]\n"
        "type = pcloud\n"
        "token = {\"access_token\":\"oauth-token\",\"token_type\":\"bearer\","
        "\"expiry\":\"2099-01-01T00:00:00Z\"}\n");

    QString observedAccessToken;
    LocalHttpServer server(
        [&](const QString &, const QUrl &url,
            const QMap<QString, QString> &,
            const QByteArray &) -> QPair<int, QByteArray> {
          if (url.path() == QStringLiteral("/trash_list")) {
            observedAccessToken =
                QUrlQuery(url).queryItemValue(QStringLiteral("access_token"));
            return {200,
                    QByteArrayLiteral(
                        "{\"result\":1000,\"error\":\"Log in required\"}")};
          }
          return {404, QByteArrayLiteral("{\"result\":999}")};
        });
    QVERIFY(server.isListening());
    qputenv("OMNITRAY_TRASH_PCLOUD_URL", server.baseUrl().toUtf8());
    const auto restoreEndpoint =
        qScopeGuard([] { qunsetenv("OMNITRAY_TRASH_PCLOUD_URL"); });

    RcloneTrash::RemoteTarget target;
    target.remote = QStringLiteral("pcloud");
    target.remoteRoot = QStringLiteral("pcloud:sync/");
    target.backend = QStringLiteral("pcloud");
    target.rcloneConfig = configPath;
    const RcloneTrashResult result = RcloneTrash::list(target);
    QVERIFY(!result.ok);
    QVERIFY2(result.error.contains(QStringLiteral("OAuth tokens")),
             qPrintable(result.error));
    QVERIFY2(result.error.contains(QStringLiteral("username")),
             qPrintable(result.error));
    QVERIFY2(result.error.contains(QStringLiteral("Google")),
             qPrintable(result.error));
    QVERIFY2(result.error.contains(QStringLiteral("obscured password")),
             qPrintable(result.error));
    QCOMPARE(observedAccessToken, QStringLiteral("oauth-token"));
  }

  void trashViewerDialogRendersItems() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString scriptPath = dir.filePath(QStringLiteral("fake-rclone.sh"));
    writeTextFile(
        scriptPath,
        QStringLiteral("#!/bin/sh\n"
                       "echo '[{\"Path\":\"docs/report.pdf\",\"Name\":"
                       "\"report.pdf\",\"Size\":2048,\"ModTime\":"
                       "\"2026-12-01T10:00:00Z\",\"IsDir\":false},'"
                       "'{\"Path\":\"docs\",\"Name\":\"docs\",\"Size\":-1,"
                       "\"ModTime\":\"2026-11-01T10:00:00Z\",\"IsDir\":true}]'\n")
            .toUtf8());
    QVERIFY(QFile::setPermissions(
        scriptPath, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    qputenv("OMNITRAY_RCLONE_BIN", scriptPath.toUtf8());
    const auto restoreBinary =
        qScopeGuard([] { qunsetenv("OMNITRAY_RCLONE_BIN"); });

    RootsConfig config;
    config.parsed = true;
    SyncRoot root;
    root.path = QStringLiteral("/tmp/sync");
    root.remote = QStringLiteral("jotta");
    root.remoteRoot = QStringLiteral("jotta:sync/");
    root.backend = QStringLiteral("jottacloud");
    root.rcloneConfig = QStringLiteral("/tmp/jotta.conf");
    config.roots.append(root);

    TrashViewerDialog dialog(config, 0);
    auto *combo = dialog.findChild<QComboBox *>(QStringLiteral("remoteCombo"));
    QVERIFY(combo != nullptr);
    QCOMPARE(combo->count(), 1);
    auto *tree = dialog.findChild<QTreeWidget *>(QStringLiteral("trashTree"));
    QVERIFY(tree != nullptr);
    QCOMPARE(tree->columnCount(), 5);
    QCOMPARE(tree->topLevelItemCount(), 2);
    QCOMPARE(tree->topLevelItem(0)->text(0), QStringLiteral("report.pdf"));
    QCOMPARE(tree->topLevelItem(0)->text(1), QStringLiteral("File"));
    QCOMPARE(tree->topLevelItem(0)->text(2),
             QStringLiteral("docs/report.pdf"));
    QCOMPARE(tree->topLevelItem(0)->text(3), QStringLiteral("2.0 KiB"));
    QCOMPARE(tree->topLevelItem(1)->text(1), QStringLiteral("Folder"));
    QCOMPARE(tree->topLevelItem(1)->text(3), QStringLiteral("—"));
    auto *status = dialog.findChild<QLabel *>(QStringLiteral("statusLabel"));
    QVERIFY(status != nullptr);
    QVERIFY2(status->text().contains(QStringLiteral("2 item(s)")),
             qPrintable(status->text()));
    QVERIFY2(status->text().contains(QStringLiteral("total 2.0 KiB")),
             qPrintable(status->text()));

    auto *filter = dialog.findChild<QLineEdit *>(QStringLiteral("trashFilter"));
    QVERIFY(filter != nullptr);
    filter->setText(QStringLiteral("REPORT.PDF"));
    QVERIFY(!tree->topLevelItem(0)->isHidden());
    QVERIFY(tree->topLevelItem(1)->isHidden());
    QVERIFY2(status->text().contains(QStringLiteral("1 of 2 item(s)")),
             qPrintable(status->text()));
    filter->clear();
    QVERIFY(!tree->topLevelItem(0)->isHidden());
    QVERIFY(!tree->topLevelItem(1)->isHidden());
  }

  void trashViewerActionAppearsInContainedFolders() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString rootPath = dir.filePath(QStringLiteral("sync"));
    QVERIFY(QDir().mkpath(rootPath));
    const QString childDir = rootPath + QStringLiteral("/nested");
    QVERIFY(QDir().mkpath(childDir));
    const QString nestedDir = childDir + QStringLiteral("/deeper");
    QVERIFY(QDir().mkpath(nestedDir));
    const QString childFile = rootPath + QStringLiteral("/tracked.txt");
    writeTextFile(childFile, "x");
    const QString outsideDir = dir.filePath(QStringLiteral("outside"));
    QVERIFY(QDir().mkpath(outsideDir));
    QJsonObject root = rootEntry(
        rootPath, QStringLiteral("example"), QStringLiteral("example:sync/"),
        QStringLiteral("unknown"), QString(), false, false);
    root.insert(QStringLiteral("excludes"), QJsonArray());
    writeRootsConfig(QString(), QJsonArray{root},
                     dir.filePath(QStringLiteral("missing-config.yaml")));

    for (const QString &path : {rootPath, childDir, nestedDir}) {
      const QList<QAction *> actions = actionsFor({path});
      QCOMPARE(actions.size(), 1);
      QCOMPARE(actions.first()->text(),
               QStringLiteral("View trash in example remote"));
      qDeleteAll(actions);
    }

    QVERIFY(actionsFor({childFile}).isEmpty());
    QVERIFY(actionsFor({outsideDir}).isEmpty());
  }

  void protectionActionsWorkWithoutRcloneRoots() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QVERIFY(!QFile::exists(rootsConfigPath()) ||
            QFile::remove(rootsConfigPath()));

    const QString protectedDir = dir.filePath(QStringLiteral("Protected"));
    const QString unprotectedDir = dir.filePath(QStringLiteral("Plain"));
    QVERIFY(QDir().mkpath(protectedDir));
    QVERIFY(QDir().mkpath(unprotectedDir));
    const QString movie = protectedDir + QStringLiteral("/Movie.mkv");
    writeTextFile(movie, "movie");
    const QString outside = unprotectedDir + QStringLiteral("/other.mkv");
    writeTextFile(outside, "outside");

    const QString logPath = dir.filePath(QStringLiteral("args.log"));
    const QString scriptPath = dir.filePath(QStringLiteral("fake-protectctl.sh"));
    const QByteArray statusJson =
        QJsonDocument(QJsonObject{
            {QStringLiteral("available"), true},
            {QStringLiteral("temp_suffix"), QStringLiteral(".!qB")},
            {QStringLiteral("protected_count"), 1},
            {QStringLiteral("degraded"), false},
            {QStringLiteral("folders"),
             QJsonArray{QJsonObject{
                 {QStringLiteral("path"), protectedDir},
                 {QStringLiteral("canonical_path"), protectedDir},
                 {QStringLiteral("state"), QStringLiteral("PROTECTED")},
                 {QStringLiteral("protected"), true},
             }}},
        }).toJson(QJsonDocument::Compact);
    writeTextFile(
        scriptPath,
        QStringLiteral("#!/bin/sh\n"
                       "printf '%s\\n' \"$@\" >> '%1'\n"
                       "if [ \"$1\" = '--json' ] && [ \"$2\" = 'status' ]; then\n"
                       "  cat <<'EOF'\n%2\nEOF\n"
                       "  exit 0\n"
                       "fi\n"
                       "exit 0\n")
            .arg(logPath, QString::fromUtf8(statusJson))
            .toUtf8());
    QVERIFY(QFile::setPermissions(
        scriptPath, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
    qputenv("OMNITRAY_PROTECTCTL_BIN", scriptPath.toUtf8());
    const auto restoreBinary =
        qScopeGuard([] { qputenv("OMNITRAY_PROTECTCTL_BIN", "/bin/false"); });

    QList<QAction *> actions = actionsFor({movie});
    QAction *status = actionWithText(actions, QStringLiteral("Protection status"));
    QAction *deleteAction =
        actionWithText(actions, QStringLiteral("Delete protected file/folder…"));
    QVERIFY(status != nullptr);
    QVERIFY(deleteAction != nullptr);
    QCOMPARE(actionWithText(
                 actions,
                 QStringLiteral("Protect against accidental deletions")),
             nullptr);

    QSignalSpy removedSpy(&m_plugin,
                          &RcloneLinkActionPlugin::protectedFilesRemoved);

    QString clickedButtonText;
    QTimer closer;
    closer.setInterval(10);
    QObject::connect(&closer, &QTimer::timeout, &closer,
                     [&closer, &clickedButtonText]() {
                       auto *dialog = qobject_cast<QMessageBox *>(
                           QApplication::activeModalWidget());
                       if (dialog == nullptr) {
                         return;
                       }
                       for (QAbstractButton *button : dialog->buttons()) {
                         if (button->text() ==
                             QStringLiteral("Delete permanently")) {
                           clickedButtonText = button->text();
                           button->click();
                           closer.stop();
                           return;
                         }
                       }
                     });
    closer.start();
    deleteAction->trigger();
    QCOMPARE(clickedButtonText, QStringLiteral("Delete permanently"));
    QStringList lines = readLogLines(logPath);
    QVERIFY(lines.contains(QStringLiteral("delete")));
    QVERIFY(lines.contains(QStringLiteral("--confirm")));
    QVERIFY(lines.contains(movie));
    QCOMPARE(removedSpy.count(), 1);
    QCOMPARE(removedSpy.takeFirst().at(0).toStringList(),
             QStringList{movie});
    qDeleteAll(actions);

    actions = actionsFor({movie, outside});
    QCOMPARE(actionWithText(actions, QStringLiteral("Delete protected file/folder…")),
             nullptr);
    qDeleteAll(actions);

    actions = actionsFor({protectedDir});
    QVERIFY(actionWithText(actions, QStringLiteral("Protection status")) != nullptr);
    QCOMPARE(actionWithText(actions, QStringLiteral("Delete protected file/folder…")),
             nullptr);
    QAction *unprotect = actionWithText(actions, QStringLiteral("Unprotect folder"));
    QVERIFY(unprotect != nullptr);
    unprotect->trigger();
    lines = readLogLines(logPath);
    QVERIFY(lines.contains(QStringLiteral("unprotect")));
    QVERIFY(lines.contains(protectedDir));
    qDeleteAll(actions);

    actions = actionsFor({unprotectedDir});
    QAction *protect = actionWithText(
        actions, QStringLiteral("Protect against accidental deletions"));
    QVERIFY(protect != nullptr);
    QCOMPARE(actionWithText(actions, QStringLiteral("Protection status")), nullptr);
    protect->trigger();
    lines = readLogLines(logPath);
    QVERIFY(lines.contains(QStringLiteral("protect")));
    QVERIFY(lines.contains(unprotectedDir));
    qDeleteAll(actions);
  }
};

QTEST_MAIN(TestRcloneLinks)

#include "test_rclonelinks.moc"
