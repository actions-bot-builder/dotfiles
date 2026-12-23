// SPDX-License-Identifier: GPL-3.0-or-later
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRandomGenerator>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

#include "../overlaymatcher.h"

class TestOverlayMatcher : public QObject {
  Q_OBJECT

  static SyncRoot
  makeRoot(const QString &rootPath, const QStringList &patterns = {},
           const QSet<QString> &conflicts = {},
           const QSet<QString> &pendingPaths = {},
           const QHash<QString, SyncSnapshotEntry> &snapshotEntries = {}) {
    SyncRoot root;
    root.path = rootPath;
    root.canonicalPath = OverlayMatcher::canonicalPathNoTrailingSlash(rootPath);
    root.patterns = OverlayMatcher::compileExcludePatterns(patterns);
    root.conflicts = conflicts;
    root.pendingPaths = pendingPaths;
    root.snapshotEntries = snapshotEntries;
    return root;
  }

  static void writeFile(const QString &path, const QByteArray &content) {
    QFile file(path);
    QVERIFY2(file.open(QIODevice::WriteOnly | QIODevice::Truncate),
             qPrintable(file.errorString()));
    QCOMPARE(file.write(content), content.size());
  }

  static SyncSnapshotEntry snapshotEntryForPath(const QString &path) {
    const QFileInfo info(path);
    SyncSnapshotEntry entry;
    entry.kind = info.isSymLink()
                     ? SyncSnapshotEntry::Kind::Symlink
                     : (info.isDir() ? SyncSnapshotEntry::Kind::Directory
                                     : SyncSnapshotEntry::Kind::File);
    entry.size = info.isDir() ? 0 : info.size();
    entry.mtimeMs = info.lastModified().toMSecsSinceEpoch();
    entry.ctimeMs =
        info.fileTime(QFileDevice::FileMetadataChangeTime).toMSecsSinceEpoch();
    return entry;
  }

private Q_SLOTS:

  void normalizePath_data() {
    QTest::addColumn<QString>("input");
    QTest::addColumn<QString>("expected");

    QTest::newRow("empty") << QString() << QString();
    QTest::newRow("root slash preserved")
        << QStringLiteral("/") << QStringLiteral("/");
    QTest::newRow("no trailing slash") << QStringLiteral("/home/user/Sync")
                                       << QStringLiteral("/home/user/Sync");
    QTest::newRow("trailing slash stripped")
        << QStringLiteral("/home/user/Sync/")
        << QStringLiteral("/home/user/Sync");
    QTest::newRow("double slash collapsed")
        << QStringLiteral("/home//user/Sync")
        << QStringLiteral("/home/user/Sync");
    QTest::newRow("dot segments resolved")
        << QStringLiteral("/home/user/./Sync")
        << QStringLiteral("/home/user/Sync");
  }

  void normalizePath() {
    QFETCH(QString, input);
    QFETCH(QString, expected);
    QCOMPARE(OverlayMatcher::normalizePathNoTrailingSlash(input), expected);
  }

  void isLiteralDirPattern_data() {
    QTest::addColumn<QString>("pattern");
    QTest::addColumn<bool>("expected");

    QTest::newRow("plain name") << QStringLiteral(".git") << true;
    QTest::newRow("with space") << QStringLiteral("Personal Vault") << true;
    QTest::newRow("star") << QStringLiteral("*.tmp") << false;
    QTest::newRow("question mark") << QStringLiteral("file?.txt") << false;
    QTest::newRow("bracket") << QStringLiteral("file[0-9]") << false;
  }

  void isLiteralDirPattern() {
    QFETCH(QString, pattern);
    QFETCH(bool, expected);
    QCOMPARE(OverlayMatcher::isLiteralDirPattern(pattern), expected);
  }

  void compileExcludePatterns_empty() {
    QVERIFY(OverlayMatcher::compileExcludePatterns({}).isEmpty());
  }

  void compileExcludePatterns_skipsWhitespace() {
    const QVector<ExcludePattern> result =
        OverlayMatcher::compileExcludePatterns(
            {QStringLiteral("  "), QString(), QStringLiteral("\t"),
             QStringLiteral("*.tmp"), QStringLiteral("  ")});
    QCOMPARE(result.size(), 1);
    QCOMPARE(result.at(0).type, ExcludePattern::Type::BasenameSuffix);
    QCOMPARE(result.at(0).name, QStringLiteral(".tmp"));
  }

  void compileExcludePattern_rootAnchoredSlashForm() {
    const ExcludePattern ep =
        OverlayMatcher::compileExcludePattern(QStringLiteral("/temp/"));
    QCOMPARE(ep.type, ExcludePattern::Type::RootAnchored);
    QCOMPARE(ep.name, QStringLiteral("temp"));
  }

  void compileExcludePattern_rootAnchoredDirGlob() {
    const ExcludePattern ep = OverlayMatcher::compileExcludePattern(
        QStringLiteral("/Personal Vault/**"));
    QCOMPARE(ep.type, ExcludePattern::Type::RootAnchored);
    QCOMPARE(ep.name, QStringLiteral("Personal Vault"));
  }

  void compileExcludePattern_dirGlob() {
    const ExcludePattern ep =
        OverlayMatcher::compileExcludePattern(QStringLiteral(".git/**"));
    QCOMPARE(ep.type, ExcludePattern::Type::DirGlob);
    QCOMPARE(ep.name, QStringLiteral(".git"));
  }

  void compileExcludePattern_simpleGlob() {
    const ExcludePattern ep =
        OverlayMatcher::compileExcludePattern(QStringLiteral("*.sw?"));
    QCOMPARE(ep.type, ExcludePattern::Type::SimpleGlob);
    QVERIFY(ep.re.isValid());
  }

  void compileExcludePattern_exactBasename() {
    const ExcludePattern ep =
        OverlayMatcher::compileExcludePattern(QStringLiteral(".dropbox"));
    QCOMPARE(ep.type, ExcludePattern::Type::ExactBasename);
    QCOMPARE(ep.name, QStringLiteral(".dropbox"));
  }

  void compileExcludePattern_basenameSuffix() {
    const ExcludePattern ep =
        OverlayMatcher::compileExcludePattern(QStringLiteral("*.tmp"));
    QCOMPARE(ep.type, ExcludePattern::Type::BasenameSuffix);
    QCOMPARE(ep.name, QStringLiteral(".tmp"));

    const ExcludePattern epTilde =
        OverlayMatcher::compileExcludePattern(QStringLiteral("*~"));
    QCOMPARE(epTilde.type, ExcludePattern::Type::BasenameSuffix);
    QCOMPARE(epTilde.name, QStringLiteral("~"));
  }

  void compileExcludePattern_basemamePrefix() {
    const ExcludePattern ep =
        OverlayMatcher::compileExcludePattern(QStringLiteral(".fuse_hidden*"));
    QCOMPARE(ep.type, ExcludePattern::Type::BasenamePrefix);
    QCOMPARE(ep.name, QStringLiteral(".fuse_hidden"));
  }

  void basenameGlob_data() {
    QTest::addColumn<QString>("pattern");
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<bool>("expected");

    QTest::newRow("*~ end-tilde match")
        << QStringLiteral("*~") << QStringLiteral("foo~") << true;
    QTest::newRow("*~ tilde prefix must not match")
        << QStringLiteral("*~") << QStringLiteral("~_BoxSync.conf") << false;
    QTest::newRow("*~ plain name no match")
        << QStringLiteral("*~") << QStringLiteral("notes.txt") << false;

    QTest::newRow("*.tmp positive")
        << QStringLiteral("*.tmp") << QStringLiteral("x.tmp") << true;
    QTest::newRow("*.tmp no false positive on double extension")
        << QStringLiteral("*.tmp") << QStringLiteral("x.tmp.backup") << false;
    QTest::newRow("*.blend1 positive")
        << QStringLiteral("*.blend1") << QStringLiteral("scene.blend1") << true;
    QTest::newRow("*.blend1 no false positive on shorter")
        << QStringLiteral("*.blend1") << QStringLiteral("scene.blend") << false;

    QTest::newRow("*.swp positive")
        << QStringLiteral("*.swp") << QStringLiteral("file.swp") << true;
    QTest::newRow("*.swo positive")
        << QStringLiteral("*.swo") << QStringLiteral("file.swo") << true;
    QTest::newRow("*.sw? matches .swp")
        << QStringLiteral("*.sw?") << QStringLiteral("file.swp") << true;
    QTest::newRow("*.sw? matches .swx")
        << QStringLiteral("*.sw?") << QStringLiteral("file.swx") << true;
    QTest::newRow("*.sw? no match two trailing chars")
        << QStringLiteral("*.sw?") << QStringLiteral("file.swpq") << false;

    QTest::newRow(".dropbox exact match")
        << QStringLiteral(".dropbox") << QStringLiteral(".dropbox") << true;
    QTest::newRow(".dropbox no partial match")
        << QStringLiteral(".dropbox") << QStringLiteral(".dropbox.cache")
        << false;

    QTest::newRow(".fuse_hidden* prefix match")
        << QStringLiteral(".fuse_hidden*") << QStringLiteral(".fuse_hidden0abc")
        << true;
    QTest::newRow(".fuse_hidden* no match without prefix")
        << QStringLiteral(".fuse_hidden*") << QStringLiteral("notfuse_hidden0")
        << false;
    QTest::newRow(".fuse_hidden* no match empty")
        << QStringLiteral(".fuse_hidden*") << QString() << false;

    QTest::newRow("empty fileName never matches")
        << QStringLiteral("*.tmp") << QString() << false;
  }

  void basenameGlob() {
    QFETCH(QString, pattern);
    QFETCH(QString, fileName);
    QFETCH(bool, expected);

    const ExcludePattern ep = OverlayMatcher::compileExcludePattern(pattern);
    QCOMPARE(OverlayMatcher::matchesExclude(QString(), fileName, ep), expected);
  }

  void pathGlob_data() {
    QTest::addColumn<QString>("pattern");
    QTest::addColumn<QString>("relativePath");
    QTest::addColumn<QString>("fileName");
    QTest::addColumn<bool>("expected");

    QTest::newRow("subdir/*.tmp direct child")
        << QStringLiteral("subdir/*.tmp") << QStringLiteral("subdir/a.tmp")
        << QStringLiteral("a.tmp") << true;
    QTest::newRow("subdir/*.tmp no deeper match")
        << QStringLiteral("subdir/*.tmp")
        << QStringLiteral("subdir/nested/a.tmp") << QStringLiteral("a.tmp")
        << false;

    QTest::newRow("/temp/ root match child")
        << QStringLiteral("/temp/") << QStringLiteral("temp/file.txt")
        << QStringLiteral("file.txt") << true;
    QTest::newRow("/temp/ root match dir itself")
        << QStringLiteral("/temp/") << QStringLiteral("temp")
        << QStringLiteral("temp") << true;
    QTest::newRow("/temp/ no nested match")
        << QStringLiteral("/temp/") << QStringLiteral("a/temp/x")
        << QStringLiteral("x") << false;

    QTest::newRow("empty relativePath for path glob")
        << QStringLiteral("subdir/*.tmp") << QString() << QString() << false;
  }

  void pathGlob() {
    QFETCH(QString, pattern);
    QFETCH(QString, relativePath);
    QFETCH(QString, fileName);
    QFETCH(bool, expected);

    const ExcludePattern ep = OverlayMatcher::compileExcludePattern(pattern);
    QCOMPARE(OverlayMatcher::matchesExclude(relativePath, fileName, ep),
             expected);
  }

  void dirGlob_data() {
    QTest::addColumn<QString>("pattern");
    QTest::addColumn<QString>("relativePath");
    QTest::addColumn<bool>("expected");

    QTest::newRow(".git root itself")
        << QStringLiteral(".git/**") << QStringLiteral(".git") << true;
    QTest::newRow(".git direct child")
        << QStringLiteral(".git/**") << QStringLiteral(".git/config") << true;
    QTest::newRow(".git nested")
        << QStringLiteral(".git/**") << QStringLiteral("a/.git/config") << true;
    QTest::newRow(".git at end of path")
        << QStringLiteral(".git/**") << QStringLiteral("a/b/.git") << true;
    QTest::newRow(".git suffix not a match")
        << QStringLiteral(".git/**") << QStringLiteral("a/.gitignore") << false;
    QTest::newRow(".git prefix not a match")
        << QStringLiteral(".git/**") << QStringLiteral(".github/actions")
        << false;

    QTest::newRow("node_modules root")
        << QStringLiteral("node_modules/**") << QStringLiteral("node_modules")
        << true;
    QTest::newRow("node_modules nested")
        << QStringLiteral("node_modules/**")
        << QStringLiteral("pkg/node_modules/lodash") << true;
    QTest::newRow("node_modules partial prefix no match")
        << QStringLiteral("node_modules/**")
        << QStringLiteral("node_modules_backup/x") << false;

    QTest::newRow("root-only dir itself")
        << QStringLiteral("/Personal Vault/**")
        << QStringLiteral("Personal Vault") << true;
    QTest::newRow("root-only dir child")
        << QStringLiteral("/Personal Vault/**")
        << QStringLiteral("Personal Vault/x") << true;
    QTest::newRow("root-only dir nested no match")
        << QStringLiteral("/Personal Vault/**")
        << QStringLiteral("Docs/Personal Vault/x") << false;
  }

  void dirGlob() {
    QFETCH(QString, pattern);
    QFETCH(QString, relativePath);
    QFETCH(bool, expected);

    const ExcludePattern ep = OverlayMatcher::compileExcludePattern(pattern);
    const QString fileName = QFileInfo(relativePath).fileName();
    QCOMPARE(OverlayMatcher::matchesExclude(relativePath, fileName, ep),
             expected);
  }

  void rootMembership_data() {
    QTest::addColumn<QString>("rootPath");
    QTest::addColumn<QString>("localPath");
    QTest::addColumn<bool>("expectedInRoot");
    QTest::addColumn<QString>("expectedRelative");

    QTest::newRow("root itself")
        << QStringLiteral("/home/user/sync-root")
        << QStringLiteral("/home/user/sync-root") << true << QString();
    QTest::newRow("direct child")
        << QStringLiteral("/home/user/sync-root")
        << QStringLiteral("/home/user/sync-root/file.txt") << true
        << QStringLiteral("file.txt");
    QTest::newRow("nested child") << QStringLiteral("/home/user/sync-root")
                                  << QStringLiteral("/home/user/sync-root/a/b")
                                  << true << QStringLiteral("a/b");
    QTest::newRow("prefix trap")
        << QStringLiteral("/home/user/sync-root")
        << QStringLiteral("/home/user/sync-root2/a") << false << QString();
    QTest::newRow("completely outside")
        << QStringLiteral("/home/user/sync-root")
        << QStringLiteral("/home/user/Other/file.txt") << false << QString();
    QTest::newRow("root with trailing slash normalised")
        << QStringLiteral("/home/user/sync-root/")
        << QStringLiteral("/home/user/sync-root/a/") << true
        << QStringLiteral("a");
    QTest::newRow("sibling dir not a match")
        << QStringLiteral("/home/user/Sync")
        << QStringLiteral("/home/user/SyncOther") << false << QString();
  }

  void rootMembership() {
    QFETCH(QString, rootPath);
    QFETCH(QString, localPath);
    QFETCH(bool, expectedInRoot);
    QFETCH(QString, expectedRelative);

    QCOMPARE(OverlayMatcher::isPathInRoot(localPath, rootPath), expectedInRoot);
    QCOMPARE(OverlayMatcher::relativePathFromRoot(localPath, rootPath),
             expectedRelative);
  }

  void overlayDecision_data() {
    QTest::addColumn<QString>("rootPath");
    QTest::addColumn<QStringList>("patterns");
    QTest::addColumn<QString>("localPath");
    QTest::addColumn<QStringList>("expected");

    const QString root = QStringLiteral("/home/user/sync-root");
    const QStringList commonPatterns{
        QStringLiteral("*.tmp"),    QStringLiteral("*~"),
        QStringLiteral(".git/**"),  QStringLiteral("*.blend1"),
        QStringLiteral(".dropbox"),
    };
    const QStringList tracked{QStringLiteral("omnitray-rclone-emblem-tracked")};
    const QStringList excluded{
        QStringLiteral("omnitray-rclone-emblem-excluded")};

    QTest::newRow("tracked regular file")
        << root << commonPatterns
        << QStringLiteral("/home/user/sync-root/docs/file.txt") << tracked;

    QTest::newRow("tracked root itself")
        << root << commonPatterns << QStringLiteral("/home/user/sync-root")
        << tracked;

    QTest::newRow("excluded *.tmp")
        << root << commonPatterns
        << QStringLiteral("/home/user/sync-root/docs/file.tmp") << excluded;

    QTest::newRow("excluded *.blend1")
        << root << commonPatterns
        << QStringLiteral("/home/user/sync-root/art/scene.blend1") << excluded;

    QTest::newRow("excluded .dropbox exact name")
        << root << commonPatterns
        << QStringLiteral("/home/user/sync-root/.dropbox") << excluded;

    QTest::newRow("excluded .git dir child")
        << root << commonPatterns
        << QStringLiteral("/home/user/sync-root/project/.git/config")
        << excluded;

    QTest::newRow("tilde-prefix conf stays tracked")
        << root << commonPatterns
        << QStringLiteral("/home/user/sync-root/shared-config"
                          "/.machine-specific/host-a"
                          "/.config/rclone/configs/~_BoxSync.conf")
        << tracked;

    QTest::newRow(".gitignore stays tracked")
        << root << commonPatterns
        << QStringLiteral("/home/user/sync-root/project/.gitignore") << tracked;

    QTest::newRow("outside all roots returns empty")
        << root << commonPatterns << QStringLiteral("/home/user/Other/file.txt")
        << QStringList{};

    QTest::newRow("prefix trap returns empty")
        << root << commonPatterns
        << QStringLiteral("/home/user/sync-root2/file.txt") << QStringList{};
  }

  void overlayDecision() {
    QFETCH(QString, rootPath);
    QFETCH(QStringList, patterns);
    QFETCH(QString, localPath);
    QFETCH(QStringList, expected);

    const QVector<SyncRoot> roots{makeRoot(rootPath, patterns)};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(localPath, roots), expected);
  }

  void multipleRoots_firstRootWins() {
    const QVector<SyncRoot> roots{
        makeRoot(QStringLiteral("/home/user/A"), {QStringLiteral("*.tmp")}),
        makeRoot(QStringLiteral("/home/user/B"), {QStringLiteral("*.tmp")}),
    };

    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/A/file.txt"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-tracked")});

    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/B/file.txt"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-tracked")});

    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/B/file.tmp"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-excluded")});

    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/C/file.txt"), roots),
             QStringList{});
  }

  void multipleRoots_emptyListReturnsEmpty() {
    QCOMPARE(
        OverlayMatcher::overlaysForLocalPath(QStringLiteral("/any/path"), {}),
        QStringList{});
  }

  void overlayUrl_localFile() {
    const QVector<SyncRoot> roots{makeRoot(QStringLiteral("/home/user/Sync"))};
    const QUrl url =
        QUrl::fromLocalFile(QStringLiteral("/home/user/Sync/file.txt"));
    QCOMPARE(OverlayMatcher::overlaysForUrl(url, roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-tracked")});
  }

  void overlayUrl_nonLocalReturnsEmpty() {
    const QVector<SyncRoot> roots{makeRoot(QStringLiteral("/home/user/Sync"))};
    QCOMPARE(OverlayMatcher::overlaysForUrl(
                 QUrl(QStringLiteral("https://example.com/file.txt")), roots),
             QStringList{});
  }

  void overlayUrl_emptyUrlReturnsEmpty() {
    const QVector<SyncRoot> roots{makeRoot(QStringLiteral("/home/user/Sync"))};
    QCOMPARE(OverlayMatcher::overlaysForUrl(QUrl{}, roots), QStringList{});
  }

  void conflictFile_getsConflictEmblem() {
    const QSet<QString> conflicts{QStringLiteral("Superstats.page"),
                                  QStringLiteral("test/superstats.page")};
    const QVector<SyncRoot> roots{
        makeRoot(QStringLiteral("/home/user/sync-root"), {}, conflicts)};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/sync-root/Superstats.page"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-conflict")});
  }

  void conflictNestedFile_getsConflictEmblem() {
    const QSet<QString> conflicts{QStringLiteral("test/superstats.page")};
    const QVector<SyncRoot> roots{
        makeRoot(QStringLiteral("/home/user/sync-root"), {}, conflicts)};
    QCOMPARE(
        OverlayMatcher::overlaysForLocalPath(
            QStringLiteral("/home/user/sync-root/test/superstats.page"), roots),
        QStringList{QStringLiteral("omnitray-rclone-emblem-conflict")});
  }

  void nonConflictFile_getsTrackedEmblem() {
    const QSet<QString> conflicts{QStringLiteral("Superstats.page")};
    const QVector<SyncRoot> roots{
        makeRoot(QStringLiteral("/home/user/sync-root"), {}, conflicts)};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/sync-root/other.txt"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-tracked")});
  }

  void conflictTakesPriorityOverExclude() {
    const QSet<QString> conflicts{QStringLiteral("file.tmp")};
    const QVector<SyncRoot> roots{
        makeRoot(QStringLiteral("/home/user/sync-root"),
                 {QStringLiteral("*.tmp")}, conflicts)};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/sync-root/file.tmp"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-conflict")});
  }

  void rootItself_noConflict() {
    const QSet<QString> conflicts{QStringLiteral("file.txt")};
    const QVector<SyncRoot> roots{
        makeRoot(QStringLiteral("/home/user/sync-root"), {}, conflicts)};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/sync-root"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-tracked")});
  }

  void emptyConflicts_normalBehavior() {
    const QVector<SyncRoot> roots{makeRoot(
        QStringLiteral("/home/user/sync-root"), {QStringLiteral("*.tmp")})};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/sync-root/file.txt"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-tracked")});
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/sync-root/file.tmp"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-excluded")});
  }

  void pendingFile_getsPendingEmblem() {
    const QVector<SyncRoot> roots{
        makeRoot(QStringLiteral("/home/user/sync-root"), {}, {},
                 {QStringLiteral("docs/notes.txt")})};

    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/sync-root/docs/notes.txt"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});
  }

  void pendingChildMarksParentDirectory() {
    const QVector<SyncRoot> roots{
        makeRoot(QStringLiteral("/home/user/sync-root"), {}, {},
                 {QStringLiteral("docs/notes.txt")})};

    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/sync-root/docs"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});
  }

  void pendingDirectoryMarksDescendants() {
    const QVector<SyncRoot> roots{
        makeRoot(QStringLiteral("/home/user/sync-root"), {}, {},
                 {QStringLiteral("docs")})};

    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/sync-root/docs/notes.txt"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});
  }

  void pendingFileDoesNotMarkSiblingFiles() {
    const QVector<SyncRoot> roots{
        makeRoot(QStringLiteral("/home/user/sync-root"), {}, {},
                 {QStringLiteral("3d-print/aaaaa.3mf")})};

    QCOMPARE(
        OverlayMatcher::overlaysForLocalPath(
            QStringLiteral("/home/user/sync-root/3d-print/aaaaa.3mf"), roots),
        QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});

    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/sync-root/3d-print"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});

    QCOMPARE(
        OverlayMatcher::overlaysForLocalPath(
            QStringLiteral("/home/user/sync-root/3d-print/other.3mf"), roots),
        QStringList{QStringLiteral("omnitray-rclone-emblem-tracked")});
  }

  void pendingSubdirDoesNotMarkSiblingFiles() {
    const QVector<SyncRoot> roots{
        makeRoot(QStringLiteral("/home/user/sync-root"), {}, {},
                 {QStringLiteral("3d-print/mydir")})};

    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/sync-root/3d-print/mydir/file.stl"),
                 roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});

    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/sync-root/3d-print/mydir"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});

    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/sync-root/3d-print"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});

    QCOMPARE(
        OverlayMatcher::overlaysForLocalPath(
            QStringLiteral("/home/user/sync-root/3d-print/other.3mf"), roots),
        QStringList{QStringLiteral("omnitray-rclone-emblem-tracked")});
  }

  void rootShowsPendingWhenAnyChildIsPending() {
    const QVector<SyncRoot> roots{
        makeRoot(QStringLiteral("/home/user/sync-root"), {}, {},
                 {QStringLiteral("docs/notes.txt")})};

    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/sync-root"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});
  }

  void excludeTakesPriorityOverPending() {
    const QVector<SyncRoot> roots{
        makeRoot(QStringLiteral("/home/user/sync-root"),
                 {QStringLiteral("*.tmp")}, {}, {QStringLiteral("notes.tmp")})};

    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/sync-root/notes.tmp"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-excluded")});
  }

  void conflictTakesPriorityOverPending() {
    const QVector<SyncRoot> roots{
        makeRoot(QStringLiteral("/home/user/sync-root"), {},
                 {QStringLiteral("notes.txt")}, {QStringLiteral("notes.txt")})};

    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/sync-root/notes.txt"), roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-conflict")});
  }

  void existingPathWithoutSnapshotDefaultsToPending() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString filePath = dir.filePath(QStringLiteral("notes.txt"));
    writeFile(filePath, "hello");

    const QVector<SyncRoot> roots{makeRoot(dir.path())};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(filePath, roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});
  }

  void snapshotMatchGetsTrackedEmblem() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString docsDir = dir.filePath(QStringLiteral("docs"));
    QVERIFY(QDir().mkpath(docsDir));
    const QString filePath = dir.filePath(QStringLiteral("docs/notes.txt"));
    writeFile(filePath, "hello");

    QHash<QString, SyncSnapshotEntry> snapshotEntries;
    snapshotEntries.insert(QStringLiteral("docs/notes.txt"),
                           snapshotEntryForPath(filePath));

    const QVector<SyncRoot> roots{
        makeRoot(dir.path(), {}, {}, {}, snapshotEntries)};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(filePath, roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-tracked")});
  }

  void snapshotMissingEntryGetsPendingEmblem() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString docsDir = dir.filePath(QStringLiteral("docs"));
    QVERIFY(QDir().mkpath(docsDir));
    const QString filePath = dir.filePath(QStringLiteral("docs/notes.txt"));
    writeFile(filePath, "hello");

    const QHash<QString, SyncSnapshotEntry> snapshotEntries{
        {QStringLiteral("."), snapshotEntryForPath(dir.path())}};
    const QVector<SyncRoot> roots{
        makeRoot(dir.path(), {}, {}, {}, snapshotEntries)};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(filePath, roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});
  }

  void snapshotSizeMismatchGetsPendingEmblem() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString filePath = dir.filePath(QStringLiteral("notes.txt"));
    writeFile(filePath, "hello");

    SyncSnapshotEntry entry = snapshotEntryForPath(filePath);
    entry.size += 1;
    const QHash<QString, SyncSnapshotEntry> snapshotEntries{
        {QStringLiteral("notes.txt"), entry}};
    const QVector<SyncRoot> roots{
        makeRoot(dir.path(), {}, {}, {}, snapshotEntries)};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(filePath, roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});
  }

  void snapshotMtimeMismatchGetsPendingEmblem() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString filePath = dir.filePath(QStringLiteral("notes.txt"));
    writeFile(filePath, "hello");

    SyncSnapshotEntry entry = snapshotEntryForPath(filePath);
    entry.mtimeMs -= 1;
    const QHash<QString, SyncSnapshotEntry> snapshotEntries{
        {QStringLiteral("notes.txt"), entry}};
    const QVector<SyncRoot> roots{
        makeRoot(dir.path(), {}, {}, {}, snapshotEntries)};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(filePath, roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});
  }

  void snapshotCtimeMismatchGetsPendingEmblem() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString filePath = dir.filePath(QStringLiteral("notes.txt"));
    writeFile(filePath, "hello");

    SyncSnapshotEntry entry = snapshotEntryForPath(filePath);
    entry.ctimeMs -= 1;
    const QHash<QString, SyncSnapshotEntry> snapshotEntries{
        {QStringLiteral("notes.txt"), entry}};
    const QVector<SyncRoot> roots{
        makeRoot(dir.path(), {}, {}, {}, snapshotEntries)};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(filePath, roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});
  }

  void pendingChildMarksParentDirectoryEvenWithSnapshot() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString docsDir = dir.filePath(QStringLiteral("docs"));
    QVERIFY(QDir().mkpath(docsDir));
    const QString filePath = dir.filePath(QStringLiteral("docs/notes.txt"));
    writeFile(filePath, "hello");

    QHash<QString, SyncSnapshotEntry> snapshotEntries;
    snapshotEntries.insert(QStringLiteral("docs"),
                           snapshotEntryForPath(docsDir));
    snapshotEntries.insert(QStringLiteral("docs/notes.txt"),
                           snapshotEntryForPath(filePath));

    const QVector<SyncRoot> roots{makeRoot(dir.path(), {}, {},
                                           {QStringLiteral("docs/notes.txt")},
                                           snapshotEntries)};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(docsDir, roots),
             QStringList{QStringLiteral("omnitray-rclone-emblem-pending")});
  }

  // ── MPV media folder overlays ─────────────────────────────────────────────

  void mpvFolderOutsideRootsGetsMediaEmblem() {
    const QSet<QString> mpvFolders{QStringLiteral("/home/user/Downloads/series")};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/Downloads/series"), {}, mpvFolders),
             QStringList{QStringLiteral("omnitray-rclone-emblem-media")});

    // Subpaths of marked folder do not get the folder emblem
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/Downloads/series/episode1.mkv"), {}, mpvFolders),
             QStringList{});
  }

  void mpvFolderInsideRootGetsMediaAndTrackedEmblem() {
    const QString rootPath = QStringLiteral("/home/user/Sync");
    const QString mediaFolder = QStringLiteral("/home/user/Sync/Videos");
    const QSet<QString> mpvFolders{mediaFolder};

    const QVector<SyncRoot> roots{makeRoot(rootPath)};
    // Inside root: media emblem is primary overlay
    const QStringList overlays =
        OverlayMatcher::overlaysForLocalPath(mediaFolder, roots, mpvFolders);
    QVERIFY(overlays.contains(QStringLiteral("omnitray-rclone-emblem-media")));
  }

  void mpvFolderWithTrailingSlashNormalized() {
    const QSet<QString> mpvFolders{QStringLiteral("/home/user/Videos")};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(
                 QStringLiteral("/home/user/Videos/"), {}, mpvFolders),
             QStringList{QStringLiteral("omnitray-rclone-emblem-media")});
  }

  void mpvFolderSymlinkResolution() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString targetDir = dir.filePath(QStringLiteral("target_series"));
    QVERIFY(QDir().mkpath(targetDir));

    const QString linkDir = dir.filePath(QStringLiteral("link_series"));
    QVERIFY(QFile::link(targetDir, linkDir));

    // Case 1: marked_folders has target, queried with symlink
    const QSet<QString> mpvFoldersTarget{targetDir};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(linkDir, {}, mpvFoldersTarget),
             QStringList{QStringLiteral("omnitray-rclone-emblem-media")});

    // Case 2: marked_folders has symlink, queried with target
    const QSet<QString> mpvFoldersLink{linkDir};
    QCOMPARE(OverlayMatcher::overlaysForLocalPath(targetDir, {}, mpvFoldersLink),
             QStringList{QStringLiteral("omnitray-rclone-emblem-media")});
  }

  // ── fuzz / property tests ─────────────────────────────────────────────────

  void fuzz_starTildeMatchesIffEndsWithTilde() {
    const ExcludePattern ep =
        OverlayMatcher::compileExcludePattern(QStringLiteral("*~"));

    QRandomGenerator rng(0xC0FFEE);
    constexpr int iterations = 2000;

    for (int i = 0; i < iterations; ++i) {
      QString s;
      const int len = 1 + static_cast<int>(rng.generate() % 24u);
      for (int j = 0; j < len; ++j) {
        const unsigned bucket = rng.generate() % 40u;
        s += (bucket == 0u)
                 ? QLatin1Char('~')
                 : QLatin1Char('a' + static_cast<char>(rng.generate() % 26u));
      }

      const bool expected = s.endsWith(QLatin1Char('~'));
      const bool actual = OverlayMatcher::matchesExclude(QString(), s, ep);
      if (actual != expected) {
        QFAIL(qPrintable(
            QStringLiteral("*~ mismatch for \"%1\": expected %2, got %3")
                .arg(s)
                .arg(expected ? QStringLiteral("match")
                              : QStringLiteral("no-match"))
                .arg(actual ? QStringLiteral("match")
                            : QStringLiteral("no-match"))));
      }
    }
  }

  void fuzz_starTmpHandcraftedCases() {
    const ExcludePattern ep =
        OverlayMatcher::compileExcludePattern(QStringLiteral("*.tmp"));

    struct Case {
      QString name;
      bool expected;
    };
    const QList<Case> cases{
        {QStringLiteral("file.tmp"), true},
        {QStringLiteral("a.tmp"), true},
        {QStringLiteral(".tmp"), true},
        {QStringLiteral("file.tmp.bak"), false},
        {QStringLiteral("filetmp"), false},
        {QStringLiteral("file.TMP"), false},
        {QStringLiteral("tmp"), false},
    };

    for (const Case &c : cases) {
      const bool actual = OverlayMatcher::matchesExclude(QString(), c.name, ep);
      if (actual != c.expected) {
        QFAIL(qPrintable(
            QStringLiteral("*.tmp mismatch for \"%1\": expected %2, got %3")
                .arg(c.name)
                .arg(c.expected ? QStringLiteral("match")
                                : QStringLiteral("no-match"))
                .arg(actual ? QStringLiteral("match")
                            : QStringLiteral("no-match"))));
      }
    }
  }
};

QTEST_MAIN(TestOverlayMatcher)
#include "test_overlaymatcher.moc"
