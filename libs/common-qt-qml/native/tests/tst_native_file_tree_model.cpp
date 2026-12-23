// Exercises the QML callback adapter and the shared file-tree model contract.
#include "../NativeFileTreeModel.h"

#include <QAbstractItemModelTester>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

namespace {

bool writeFile(const QString &path, const QByteArray &contents = QByteArrayLiteral("data")) {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
        return false;
    }
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(contents) == contents.size();
}

QByteArray qmlStringList(const QStringList &values) {
    QJsonArray array;
    for (const QString &value : values) {
        array.append(value);
    }
    return QJsonDocument(array).toJson(QJsonDocument::Compact);
}

NativeFileTreeModel *createQmlModel(QQmlEngine &engine, QQmlComponent &component,
                                    const QByteArray &source) {
    component.setData(source, QUrl(QStringLiteral("qrc:/native-file-tree-model.qml")));
    QObject *object = component.create();
    if (!object) {
        qWarning().noquote() << component.errorString();
        return nullptr;
    }
    Q_UNUSED(engine);
    auto *model = qobject_cast<NativeFileTreeModel *>(object);
    if (!model) {
        delete object;
    }
    return model;
}

int roleId(const NativeFileTreeModel &model, const QByteArray &name) {
    const auto roles = model.roleNames();
    for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
        if (it.value() == name) {
            return it.key();
        }
    }
    return -1;
}

} // namespace

class NativeFileTreeModelTest final : public QObject {
    Q_OBJECT

private slots:
    void initTestCase() {
        qmlRegisterType<NativeFileTreeModel>("CommonUi.NativeTest", 1, 0,
                                             "NativeFileTreeModel");
    }

    void preservesRootOrderAndBuildsAValidHierarchicalModel() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString secondRoot = tempDir.filePath(QStringLiteral("second-root"));
        const QString firstRoot = tempDir.filePath(QStringLiteral("first-root"));
        const QString nestedDirectory = firstRoot + QStringLiteral("/nested");
        const QString nestedFile = nestedDirectory + QStringLiteral("/alpha.txt");
        const QString secondFile = secondRoot + QStringLiteral("/beta.txt");
        QVERIFY(writeFile(nestedFile));
        QVERIFY(writeFile(secondFile));

        NativeFileTreeModel model;
        QAbstractItemModelTester tester(
            &model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setRootPaths({secondRoot, firstRoot});

        QCOMPARE(model.rowCount(), 2);
        const QModelIndex secondRootIndex = model.index(0, 0);
        const QModelIndex firstRootIndex = model.index(1, 0);
        QVERIFY(secondRootIndex.isValid());
        QVERIFY(firstRootIndex.isValid());
        QCOMPARE(model.data(secondRootIndex, Qt::DisplayRole).toString(),
                 QStringLiteral("second-root"));
        QCOMPARE(model.data(firstRootIndex, Qt::DisplayRole).toString(),
                 QStringLiteral("first-root"));
        QCOMPARE(model.parent(secondRootIndex), QModelIndex());
        QCOMPARE(model.parent(firstRootIndex), QModelIndex());

        QCOMPARE(model.rowCount(secondRootIndex), 1);
        const QModelIndex betaIndex = model.index(0, 0, secondRootIndex);
        QCOMPARE(model.data(betaIndex, Qt::DisplayRole).toString(), QStringLiteral("beta.txt"));
        QCOMPARE(model.data(betaIndex, NativeFileTreeModel::NodeTypeRole).toString(),
                 QStringLiteral("file"));
        QVERIFY(model.data(betaIndex, CommonUi::FileTreeModel::IsFileRole).toBool());

        QCOMPARE(model.rowCount(firstRootIndex), 1);
        const QModelIndex nestedIndex = model.index(0, 0, firstRootIndex);
        QCOMPARE(model.data(nestedIndex, Qt::DisplayRole).toString(), QStringLiteral("nested"));
        QCOMPARE(model.data(nestedIndex, NativeFileTreeModel::NodeTypeRole).toString(),
                 QStringLiteral("directory"));
        const QModelIndex alphaIndex = model.index(0, 0, nestedIndex);
        QCOMPARE(model.data(alphaIndex, Qt::DisplayRole).toString(), QStringLiteral("alpha.txt"));
        QCOMPARE(model.parent(alphaIndex), nestedIndex);

        const auto roles = model.roleNames();
        QCOMPARE(roles.value(Qt::DisplayRole), QByteArrayLiteral("display"));
        QCOMPARE(roles.value(CommonUi::FileTreeModel::FullPathRole), QByteArrayLiteral("fullPath"));
        QCOMPARE(roles.value(CommonUi::FileTreeModel::IsFileRole), QByteArrayLiteral("isFile"));
        QCOMPARE(roles.value(NativeFileTreeModel::NameRole), QByteArrayLiteral("name"));
        QCOMPARE(model.data(alphaIndex, CommonUi::FileTreeModel::FullPathRole).toString(),
                 QFileInfo(nestedFile).absoluteFilePath());
    }

    void filtersByEveryNameTokenAndKeepsChildrenOfMatchingDirectoryOnRequest() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString root = tempDir.filePath(QStringLiteral("library"));
        const QString matchingDirectory = root + QStringLiteral("/Matching Folder");
        const QString otherDirectory = root + QStringLiteral("/Other Folder");
        const QString matchingFile = matchingDirectory + QStringLiteral("/alpha-song.txt");
        const QString otherFile = otherDirectory + QStringLiteral("/alpha-song.txt");
        QVERIFY(writeFile(matchingFile));
        QVERIFY(writeFile(otherFile));

        NativeFileTreeModel model;
        QAbstractItemModelTester tester(
            &model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setRootPaths({root});
        model.setFilter(QStringLiteral("ALPHA song"));

        QCOMPARE(model.rowCount(), 1);
        const QModelIndex rootIndex = model.index(0, 0);
        QCOMPARE(model.rowCount(rootIndex), 2);
        for (int row = 0; row < model.rowCount(rootIndex); ++row) {
            const QModelIndex directoryIndex = model.index(row, 0, rootIndex);
            QCOMPARE(model.rowCount(directoryIndex), 1);
            QCOMPARE(model.data(model.index(0, 0, directoryIndex), Qt::DisplayRole).toString(),
                     QStringLiteral("alpha-song.txt"));
        }

        model.setFilter(QStringLiteral("matching folder"));
        QVERIFY(model.rowCount() == 0);
        model.setIncludeChildrenOfMatchingDirectory(true);
        QCOMPARE(model.rowCount(), 1);
        const QModelIndex matchedRootIndex = model.index(0, 0);
        QCOMPARE(model.rowCount(matchedRootIndex), 1);
        const QModelIndex matchedDirectoryIndex = model.index(0, 0, matchedRootIndex);
        QCOMPARE(model.data(matchedDirectoryIndex, Qt::DisplayRole).toString(),
                 QStringLiteral("Matching Folder"));
        QCOMPARE(model.rowCount(matchedDirectoryIndex), 1);
        QCOMPARE(model.data(model.index(0, 0, matchedDirectoryIndex), Qt::DisplayRole).toString(),
                 QStringLiteral("alpha-song.txt"));
    }

    void looksUpCleanAndCanonicalPathsAndPrunesDirectoriesWithQmlCallbacks() {
        QTemporaryDir tempDir;
        QVERIFY(tempDir.isValid());

        const QString root = tempDir.filePath(QStringLiteral("library"));
        const QString keepDirectory = root + QStringLiteral("/keep");
        const QString skipDirectory = root + QStringLiteral("/skip");
        const QString keepFile = keepDirectory + QStringLiteral("/result.txt");
        const QString ignoredFile = keepDirectory + QStringLiteral("/ignored.log");
        const QString skippedFile = skipDirectory + QStringLiteral("/hidden.txt");
        QVERIFY(writeFile(keepFile));
        QVERIFY(writeFile(ignoredFile));
        QVERIFY(writeFile(skippedFile));

        QQmlEngine engine;
        QQmlComponent component(&engine);
        QByteArray source = QByteArrayLiteral("import CommonUi.NativeTest 1.0\n"
                                              "NativeFileTreeModel {\n"
                                              "    rootPaths: ") + qmlStringList({root}) +
                         QByteArrayLiteral("\n"
                                           "    checkable: true\n"
                                           "    isTargetFile: function(info) { return info.suffix === 'txt' }\n"
                                           "    shouldVisitDirectory: function(info) { return info.fileName !== 'skip' }\n"
                                           "    displayName: function(info) { return 'shown-' + info.fileName }\n"
                                           "    decorate: function(info) { return ({ kind: info.isDir ? 'directory' : 'file' }) }\n"
                                           "}\n");
        std::unique_ptr<NativeFileTreeModel> model(createQmlModel(engine, component, source));
        QVERIFY2(model, qPrintable(component.errorString()));
        QAbstractItemModelTester tester(
            model.get(), QAbstractItemModelTester::FailureReportingMode::QtTest);

        QCOMPARE(model->rowCount(), 1);
        const QModelIndex rootIndex = model->index(0, 0);
        QCOMPARE(model->data(rootIndex, Qt::DisplayRole).toString(), QStringLiteral("shown-library"));
        QCOMPARE(model->rowCount(rootIndex), 1);

        const QModelIndex keepIndex = model->index(0, 0, rootIndex);
        QCOMPARE(model->data(keepIndex, Qt::DisplayRole).toString(), QStringLiteral("shown-keep"));
        QCOMPARE(model->rowCount(keepIndex), 1);
        QCOMPARE(model->indexForPath(skipDirectory), QModelIndex());
        QCOMPARE(model->indexForPath(ignoredFile), QModelIndex());

        const QModelIndex fileIndex = model->index(0, 0, keepIndex);
        QVERIFY(fileIndex.isValid());
        QCOMPARE(model->data(fileIndex, Qt::DisplayRole).toString(), QStringLiteral("shown-result.txt"));
        QCOMPARE(model->data(fileIndex, NativeFileTreeModel::NodeTypeRole).toString(),
                 QStringLiteral("file"));
        QCOMPARE(model->data(fileIndex, roleId(*model, QByteArrayLiteral("kind"))).toString(),
                 QStringLiteral("file"));
        QVERIFY(model->flags(fileIndex).testFlag(Qt::ItemIsUserCheckable));

        const QModelIndex viaCleanPath = model->indexForPath(keepDirectory + QStringLiteral("/./result.txt"));
        QCOMPARE(viaCleanPath, fileIndex);
        QCOMPARE(model->pathForIndex(fileIndex), QFileInfo(keepFile).absoluteFilePath());
        QCOMPARE(model->itemForPath(keepFile).value(QStringLiteral("fullPath")).toString(),
                 QFileInfo(keepFile).absoluteFilePath());
        QCOMPARE(model->itemForPath(keepFile).value(QStringLiteral("kind")).toString(),
                 QStringLiteral("file"));

        QVERIFY(model->setData(fileIndex, Qt::Checked, Qt::CheckStateRole));
        QVERIFY(model->isPathChecked(keepFile));
        QCOMPARE(model->checkedPaths(), QStringList{QFileInfo(keepFile).absoluteFilePath()});
        QVERIFY(model->setPathChecked(keepFile, false));
        QVERIFY(!model->isPathChecked(keepFile));
    }
};

QTEST_MAIN(NativeFileTreeModelTest)
#include "tst_native_file_tree_model.moc"
