#include "config.h"
#include "model.h"
#include "token_count.h"
#include <common-qt/json_store.h>
#include <common-qt/process_runner.h>
#include <common-qt/tree_utils.h>

#include <QFile>
#include <QJsonObject>

#include <common-qt/prelude.h>
#include <QtTest>

namespace {
QString writeTestScript(const QTemporaryDir& dir, const QString& name, const QString& body) {
    const QString path = dir.filePath(name);
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) return {};
    file.write(body.toUtf8());
    file.close();
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner |
                                QFileDevice::ReadGroup | QFileDevice::ExeGroup |
                                QFileDevice::ReadOther | QFileDevice::ExeOther);
    return path;
}
}

class YekPromptTest : public QObject {
    Q_OBJECT

private slots:
    void testTreeCompressionAndRendering();
    void testIgnorePatternBuilder();
    void testPathListModelFilteringAndSorting();
    void testInspectPath();
    void testConfigLoadSave();
    void testConfigSaveKeepsANewerFileIntact();
    void testGroupLocationAndName();
    void testGroupCollapsesItsMembers();
    void testGroupSelectionStates();
    void testGroupReportsCombinedTotals();
    void testGroupMovesPathsAndDropsEmptyGroups();
    void testGroupShowsMatchingMembersWhileFiltering();
    void testNewlyAddedPathFlag();
    void testTokenCounterNeverBlocksOnHungScript();
    void testTokenCounterParsesResult();
    void testTokenCounterReportsFailure();
    void testTokenCounterReportsMissingScriptAsync();
};

void YekPromptTest::testTreeCompressionAndRendering() {
    QList<QPair<QString, bool>> paths;
    paths.append({"/home/user/project/src/main.cpp", false});
    paths.append({"/home/user/project/src/helper.cpp", false});
    paths.append({"/home/user/project/include/helper.h", false});

    QString tree = CommonUi::TreeUtils::buildAsciiTree(paths);
    QVERIFY(tree.contains("main.cpp"));
    QVERIFY(tree.contains("helper.cpp"));
    QVERIFY(tree.contains("helper.h"));
    QVERIFY(tree.contains("|--") || tree.contains("`--"));
}

void YekPromptTest::testIgnorePatternBuilder() {
    QTemporaryDir tempDir;
    QDir projectDir(tempDir.path());
    projectDir.mkdir("project");
    QString root = tempDir.filePath("project");

    QDir rootDir(root);
    rootDir.mkdir("build");
    rootDir.mkdir("src");
    rootDir.mkdir("mymedia");
    QDir mymediaDir(rootDir.filePath("mymedia"));
    mymediaDir.mkpath("src/gen/client");
    QFile secretFile(rootDir.filePath("src/secret.txt"));
    QVERIFY(secretFile.open(QIODevice::WriteOnly));
    secretFile.write("top secret");
    secretFile.close();

    QStringList roots = {
        root,
        rootDir.filePath("mymedia")
    };
    QSet<QString> excluded = {
        rootDir.filePath("build"),
        rootDir.filePath("src/secret.txt"),
        rootDir.filePath("mymedia/src/gen/client")
    };

    QStringList patterns = CommonUi::TreeUtils::buildIgnorePatterns(roots, excluded);
    QVERIFY(patterns.contains("build/**/*"));
    QVERIFY(patterns.contains("src/secret.txt"));
    // Must be relative to the most specific given root (mymedia), not root/mymedia
    QVERIFY(patterns.contains("src/gen/client/**/*"));
    QVERIFY(!patterns.contains("mymedia/src/gen/client/**/*"));
}

void YekPromptTest::testPathListModelFilteringAndSorting() {
    PathListModel model;
    QList<PathItem> items = {
        {"/a/b/zebra.txt", "zebra.txt", false, 500, 10, true},
        {"/a/b/apple.txt", "apple.txt", false, 1000, 2, true},
        {"/a/b/banana.txt", "banana.txt", false, 200, 50, true}
    };

    model.setItems(items);
    QCOMPARE(model.rowCount(), 3);

    // Sort by size ascending
    model.setSort(SortMode::Size, true);
    QCOMPARE(model.itemAt(0)->basename, QString("banana.txt"));
    QCOMPARE(model.itemAt(2)->basename, QString("apple.txt"));

    // Sort by lines descending
    model.setSort(SortMode::LineCount, false);
    QCOMPARE(model.itemAt(0)->basename, QString("banana.txt"));
    QCOMPARE(model.itemAt(2)->basename, QString("apple.txt"));

    // Filter
    model.setFilter("app");
    QCOMPARE(model.rowCount(), 1);
    QCOMPARE(model.itemAt(0)->basename, QString("apple.txt"));

    model.setFilter("");
    QCOMPARE(model.rowCount(), 3);
}

void YekPromptTest::testInspectPath() {
    QTemporaryDir tempDir;
    QString filePath = tempDir.filePath("test.txt");
    QFile file(filePath);
    QVERIFY(file.open(QIODevice::WriteOnly | QIODevice::Text));
    file.write("line 1\nline 2\nline 3\n");
    file.close();

    auto item = inspectPath(filePath);
    QVERIFY(item.has_value());
    QCOMPARE(item->basename, QString("test.txt"));
    QCOMPARE(item->isDir, false);
    QCOMPARE(item->lineCount.value_or(0), 3ULL);
    QVERIFY(item->sizeBytes > 0);
    QVERIFY(item->exists);

    auto missing = inspectPath(tempDir.filePath("non_existent.txt"));
    QVERIFY(missing.has_value());
    QVERIFY(!missing->exists);
}

void YekPromptTest::testConfigLoadSave() {
    QTemporaryDir tempDir;
    qputenv("XDG_CONFIG_HOME", tempDir.path().toUtf8());

    AppConfig cfg;
    cfg.customYekArgs = "--tokens 50000";
    cfg.knownPaths = {"/some/path", "/another/path"};
    cfg.presets = {Preset{"my-preset", {"/some/path"}}};
    PathGroup group;
    group.id = "group-id";
    group.name = "path";
    group.paths = {"/some/path"};
    cfg.groups = {group};

    saveConfig(cfg);

    AppConfig loaded = loadConfig();
    QCOMPARE(loaded.customYekArgs, QString("--tokens 50000"));
    QCOMPARE(loaded.knownPaths, QStringList({"/some/path", "/another/path"}));
    QCOMPARE(loaded.presets.size(), 1);
    QCOMPARE(loaded.presets[0].name, QString("my-preset"));
    QCOMPARE(loaded.presets[0].paths, QStringList({"/some/path"}));
    QCOMPARE(loaded.groups.size(), 1);
    QCOMPARE(loaded.groups[0].id, QString("group-id"));
    QCOMPARE(loaded.groups[0].name, QString("path"));
    QCOMPARE(loaded.groups[0].paths, QStringList({"/some/path"}));

    const QJsonObject stored = CommonUi::JsonStore::read(configFilePath());
    QCOMPARE(stored.value(QStringLiteral("data_revision")).toInt(), 1);
}

void YekPromptTest::testConfigSaveKeepsANewerFileIntact() {
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QByteArray previousConfigHome = qgetenv("XDG_CONFIG_HOME");
    qputenv("XDG_CONFIG_HOME", tempDir.path().toUtf8());
    const auto restoreConfigHome = qScopeGuard([previousConfigHome] {
        previousConfigHome.isEmpty() ? qunsetenv("XDG_CONFIG_HOME")
                                     : qputenv("XDG_CONFIG_HOME", previousConfigHome);
    });

    AppConfig cfg;
    cfg.customYekArgs = "--tokens 50000";
    saveConfig(cfg);

    const QString path = configFilePath();
    QJsonObject stored = CommonUi::JsonStore::read(path);
    stored.insert(QStringLiteral("a_field_from_a_newer_build"), 7);
    QVERIFY(CommonUi::JsonStore::write(path, stored));
    cfg.knownPaths = {"/new/path"};
    saveConfig(cfg);
    QCOMPARE(CommonUi::JsonStore::read(path)
                 .value(QStringLiteral("a_field_from_a_newer_build"))
                 .toInt(),
             7);

    stored = CommonUi::JsonStore::read(path);
    stored.insert(QStringLiteral("data_revision"), 2);
    QVERIFY(CommonUi::JsonStore::write(path, stored));
    QFile file(path);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QByteArray owned = file.readAll();
    file.close();

    cfg.knownPaths = {"/older/binary"};
    saveConfig(cfg);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QCOMPARE(file.readAll(), owned);
}

void YekPromptTest::testGroupLocationAndName() {
    const struct {
        QStringList paths;
        QString location;
        QString name;
    } cases[] = {
        {{"/repo/src/a.cpp", "/repo/src/b.cpp"}, "/repo/src", "src"},
        {{"/repo/src/a.cpp", "/repo/tests/a.cpp"}, "/repo", "repo"},
        // Nothing in common below the filesystem root.
        {{"/repo/a.cpp", "/other/b.cpp"}, "/", ""},
    };

    for (const auto &entry : cases) {
        QCOMPARE(groupLocationForPaths(entry.paths), entry.location);
        if (!entry.name.isEmpty()) {
            QCOMPARE(groupNameForPaths(entry.paths), entry.name);
        }
    }
}

void YekPromptTest::testGroupCollapsesItsMembers() {
    PathListModel model;
    model.setItems({
        {"/repo/src/a.cpp", "a.cpp", false, 10, 1, true},
        {"/repo/src/b.cpp", "b.cpp", false, 20, 2, true},
        {"/repo/README.md", "README.md", false, 5, 1, true},
    });
    QCOMPARE(model.rowCount(), 3);

    const QString groupId = model.createGroup({"/repo/src/a.cpp", "/repo/src/b.cpp"});
    QVERIFY(!groupId.isEmpty());

    // Collapsed by default: two members became one row at the top of the list.
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(model.data(model.index(0, 0), PathListModel::RowKindRole).toInt(),
             static_cast<int>(PathListModel::GroupRow));
    QCOMPARE(model.data(model.index(0, 0), PathListModel::GroupMemberCountRole).toInt(), 2);
    QCOMPARE(model.data(model.index(0, 0), PathListModel::GroupLocationRole).toString(),
             QString("/repo/src"));
    QCOMPARE(model.data(model.index(1, 0), PathListModel::RowKindRole).toInt(),
             static_cast<int>(PathListModel::PathRow));
    QCOMPARE(model.data(model.index(1, 0), PathListModel::FullPathRole).toString(),
             QString("/repo/README.md"));

    model.setGroupExpanded(groupId, true);
    QCOMPARE(model.rowCount(), 4);
    QCOMPARE(model.data(model.index(0, 0), PathListModel::GroupExpandedRole).toBool(), true);
    QCOMPARE(model.data(model.index(1, 0), PathListModel::RowKindRole).toInt(),
             static_cast<int>(PathListModel::GroupChildRow));
    QCOMPARE(model.data(model.index(1, 0), PathListModel::GroupIdRole).toString(), groupId);
    QCOMPARE(model.data(model.index(2, 0), PathListModel::RowKindRole).toInt(),
             static_cast<int>(PathListModel::GroupChildRow));
    QCOMPARE(model.itemAt(0), nullptr);
    QCOMPARE(model.pathAt(1), QString("/repo/src/a.cpp"));
}

void YekPromptTest::testGroupSelectionStates() {
    PathListModel model;
    model.setItems({
        {"/repo/src/a.cpp", "a.cpp", false, 10, 1, true},
        {"/repo/src/b.cpp", "b.cpp", false, 20, 2, true},
        {"/repo/README.md", "README.md", false, 5, 1, true},
    });
    model.createGroup({"/repo/src/a.cpp", "/repo/src/b.cpp"});

    const QModelIndex groupRow = model.index(0, 0);
    QCOMPARE(model.data(groupRow, PathListModel::GroupSelectedCountRole).toInt(), 0);
    QCOMPARE(model.data(groupRow, PathListModel::IsSelectedRole).toBool(), false);

    model.setSelectedPaths({"/repo/src/a.cpp", "/repo/src/b.cpp"});
    QCOMPARE(model.data(groupRow, PathListModel::GroupSelectedCountRole).toInt(), 2);
    QCOMPARE(model.data(groupRow, PathListModel::IsSelectedRole).toBool(), true);

    // Partially selected: the row is not selected, but reports one of two members.
    model.setSelectedPaths({"/repo/src/a.cpp"});
    QCOMPARE(model.data(groupRow, PathListModel::GroupSelectedCountRole).toInt(), 1);
    QCOMPARE(model.data(groupRow, PathListModel::IsSelectedRole).toBool(), false);
}

void YekPromptTest::testGroupReportsCombinedTotals() {
    PathListModel model;
    model.setItems({
        {"/repo/src/a.cpp", "a.cpp", false, 100, 4, true},
        {"/repo/src/b.cpp", "b.cpp", false, 250, 6, true},
        {"/repo/src/c.bin", "c.bin", false, 50, std::nullopt, true},
    });
    model.createGroup({"/repo/src/a.cpp", "/repo/src/b.cpp", "/repo/src/c.bin"});

    const QModelIndex groupRow = model.index(0, 0);
    QCOMPARE(groupRow.data(PathListModel::GroupSizeBytesRole).toULongLong(), 400ULL);
    // Members without a line count (binary/failed reads) are simply left out.
    QCOMPARE(groupRow.data(PathListModel::GroupLineCountRole).toULongLong(), 10ULL);

    // A group of only unreadable files reports no line count at all.
    model.createGroup({"/repo/src/c.bin"});
    const QModelIndex binaryGroupRow = model.index(1, 0);
    QVERIFY(!binaryGroupRow.data(PathListModel::GroupLineCountRole).isValid());
    QCOMPARE(binaryGroupRow.data(PathListModel::GroupSizeBytesRole).toULongLong(), 50ULL);
}

void YekPromptTest::testGroupMovesPathsAndDropsEmptyGroups() {
    PathListModel model;
    model.setItems({
        {"/repo/src/a.cpp", "a.cpp", false, 10, 1, true},
        {"/repo/src/b.cpp", "b.cpp", false, 20, 2, true},
    });

    const QString first = model.createGroup({"/repo/src/a.cpp", "/repo/src/b.cpp"});
    QCOMPARE(model.groups().size(), 1);

    // Grouping b.cpp again moves it out of the first group.
    const QString second = model.createGroup({"/repo/src/b.cpp"});
    QCOMPARE(model.pathsOfGroup(first), QStringList({"/repo/src/a.cpp"}));
    QCOMPARE(model.pathsOfGroup(second), QStringList({"/repo/src/b.cpp"}));

    // A group whose last member is removed disappears with it.
    model.removePaths({"/repo/src/a.cpp"});
    QCOMPARE(model.groups().size(), 1);
    QCOMPARE(model.groups().first().id, second);

    model.removeGroup(second);
    QVERIFY(model.groups().isEmpty());
}

void YekPromptTest::testGroupShowsMatchingMembersWhileFiltering() {
    PathListModel model;
    model.setItems({
        {"/repo/src/alpha.cpp", "alpha.cpp", false, 10, 1, true},
        {"/repo/src/beta.cpp", "beta.cpp", false, 20, 2, true},
        {"/repo/src/gamma.cpp", "gamma.cpp", false, 30, 3, true},
        {"/repo/README.md", "README.md", false, 5, 1, true},
    });
    model.createGroup({"/repo/src/alpha.cpp", "/repo/src/beta.cpp", "/repo/src/gamma.cpp"});
    QCOMPARE(model.rowCount(), 2);

    // A filter opens the group and lists only the members that match.
    model.setFilter("beta");
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(model.data(model.index(0, 0), PathListModel::RowKindRole).toInt(),
             static_cast<int>(PathListModel::GroupRow));
    QCOMPARE(model.data(model.index(1, 0), PathListModel::FullPathRole).toString(),
             QString("/repo/src/beta.cpp"));

    // Tokens can be found across the basename and full path roles.
    model.setFilter("beta repo");
    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(model.data(model.index(1, 0), PathListModel::FullPathRole).toString(),
             QString("/repo/src/beta.cpp"));

    // A matching group name keeps every member of that group.
    model.setFilter("src");
    QCOMPARE(model.rowCount(), 4);

    model.setFilter("");
    QCOMPARE(model.rowCount(), 2);
}

void YekPromptTest::testNewlyAddedPathFlag() {
    QTemporaryDir tempDir;
    QVERIFY(tempDir.isValid());
    const QString filePath = tempDir.filePath("added.cpp");
    QFile file(filePath);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("int main() {}\n");
    file.close();

    PathListModel model;
    // Restoring the saved list on startup is not an addition, so it is untagged.
    model.addPath(tempDir.path());
    model.addPath(filePath, /*markAsNew=*/true);

    const int newRow = model.indexOfPath(filePath);
    QVERIFY(newRow >= 0);
    QVERIFY(model.data(model.index(newRow, 0), PathListModel::NewlyAddedRole).toBool());

    const int restoredRow = model.indexOfPath(tempDir.path());
    QVERIFY(restoredRow >= 0);
    QVERIFY(!model.data(model.index(restoredRow, 0), PathListModel::NewlyAddedRole).toBool());

    // Removing the path drops its tag, so listing it again is untagged until it
    // is added once more as a new path.
    model.removePaths({filePath});
    model.addPath(filePath);
    const int readdedRow = model.indexOfPath(filePath);
    QVERIFY(readdedRow >= 0);
    QVERIFY(!model.data(model.index(readdedRow, 0), PathListModel::NewlyAddedRole).toBool());
}

void YekPromptTest::testTokenCounterNeverBlocksOnHungScript() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString script = writeTestScript(dir, "hang.sh", "#!/bin/sh\nexec sleep 30\n");
    QVERIFY(!script.isEmpty());

    QObject context;
    CommonUi::ProcessResult result;
    bool delivered = false;

    QElapsedTimer elapsed;
    elapsed.start();
    CommonUi::ProcessRunner::runAsync(
        &context, script, {}, 150,
        [&](const CommonUi::ProcessResult &r) {
            result = r;
            delivered = true;
        });
    QVERIFY2(elapsed.elapsed() < 500, qPrintable(QString("countTokens() blocked for %1 ms").arg(elapsed.elapsed())));

    QTRY_VERIFY_WITH_TIMEOUT(delivered, 10000);
    QVERIFY(result.started);
    QVERIFY(result.timedOut);
}

void YekPromptTest::testTokenCounterParsesResult() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString script = writeTestScript(
        dir, "ok.sh", "#!/bin/sh\ncat >/dev/null\necho \"Gemini tokens: 42\"\n");
    QVERIFY(!script.isEmpty());

    QObject context;
    CommonUi::ProcessResult result;
    bool delivered = false;
    CommonUi::ProcessRunner::runAsync(
        &context, script, {}, 10000,
        [&](const CommonUi::ProcessResult &r) {
            result = r;
            delivered = true;
        },
        QProcessEnvironment(), QByteArray("hello world"));

    QTRY_VERIFY_WITH_TIMEOUT(delivered, 10000);
    QCOMPARE(result.exitCode, 0);
    QCOMPARE(TokenCount::parseGeminiTokens(QString::fromUtf8(result.standardOutput)), 42);
}

void YekPromptTest::testTokenCounterReportsFailure() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    const QString script = writeTestScript(dir, "fail.sh", "#!/bin/sh\necho \"token api down\" >&2\nexit 3\n");
    QVERIFY(!script.isEmpty());

    QObject context;
    CommonUi::ProcessResult result;
    bool delivered = false;
    CommonUi::ProcessRunner::runAsync(
        &context, script, {}, 10000,
        [&](const CommonUi::ProcessResult &r) {
            result = r;
            delivered = true;
        });

    QTRY_VERIFY_WITH_TIMEOUT(delivered, 10000);
    QCOMPARE(result.exitCode, 3);
    QVERIFY(result.standardError.contains("token api down"));
}

void YekPromptTest::testTokenCounterReportsMissingScriptAsync() {
    QTemporaryDir dir;
    QVERIFY(dir.isValid());

    QObject context;
    CommonUi::ProcessResult result;
    bool delivered = false;

    QElapsedTimer elapsed;
    elapsed.start();
    CommonUi::ProcessRunner::runAsync(
        &context, dir.filePath("missing-token-counter.sh"), {}, 10000,
        [&](const CommonUi::ProcessResult &r) {
            result = r;
            delivered = true;
        });
    QVERIFY(elapsed.elapsed() < 500);

    QTRY_VERIFY_WITH_TIMEOUT(delivered, 10000);
    QVERIFY(!result.started);
    QVERIFY(!result.errorString.isEmpty());
}

QTEST_MAIN(YekPromptTest)
#include "yek_prompt_test.moc"

