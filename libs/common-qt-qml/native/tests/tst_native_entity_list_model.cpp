#include "../NativeEntityListModel.h"

#include <QAbstractItemModelTester>
#include <QSignalSpy>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QScopedPointer>
#include <QtTest>

namespace {

int roleId(const NativeEntityListModel &model, const QByteArray &name) {
    const auto roles = model.roleNames();
    for (auto it = roles.cbegin(); it != roles.cend(); ++it) {
        if (it.value() == name) {
            return it.key();
        }
    }
    return -1;
}

QVariantMap entity(int id, const QString &title, const QString &category,
                   const QString &notes = QString()) {
    QVariantMap row{
        {QStringLiteral("id"), id},
        {QStringLiteral("title"), title},
        {QStringLiteral("category"), category},
    };
    if (!notes.isNull()) {
        row.insert(QStringLiteral("notes"), notes);
    }
    return row;
}

QObject *createQmlModel(QQmlEngine &engine, QQmlComponent &component,
                        const QByteArray &source) {
    Q_UNUSED(engine);
    component.setData(source, QUrl(QStringLiteral("inmemory:/entity-list-model.qml")));
    if (component.isLoading()) {
        QEventLoop loop;
        QObject::connect(&component, &QQmlComponent::statusChanged, &loop,
                         [&loop](QQmlComponent::Status status) {
                             if (status != QQmlComponent::Loading) {
                                 loop.quit();
                             }
                         });
        loop.exec();
    }
    if (!component.isReady()) {
        qWarning().noquote() << component.errorString();
        return nullptr;
    }
    return component.create();
}

} // namespace

class NativeEntityListModelTest final : public QObject {
    Q_OBJECT

private slots:
    void exposesDynamicRolesAndMaintainsItemModelProtocol() {
        NativeEntityListModel model;
        QAbstractItemModelTester tester(
            &model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QSignalSpy roleNamesChanged(&model, &NativeEntityListModel::roleNamesChanged);
        QSignalSpy rowsChanged(&model, &NativeEntityListModel::rowsChanged);
        QSignalSpy revisionChanged(&model, &NativeEntityListModel::revisionChanged);

        model.setRows(QVariantList{
            entity(1, QStringLiteral("Blue Planet"), QStringLiteral("Documentary")),
            entity(2, QStringLiteral("Planet Earth"), QStringLiteral("Nature")),
        });

        QCOMPARE(model.rowCount(), 2);
        QCOMPARE(model.count(), 2);
        QCOMPARE(model.totalCount(), 2);
        QCOMPARE(model.rows().size(), 2);
        QVERIFY(model.roleNamesList().contains(QStringLiteral("title")));
        QVERIFY(model.roleNamesList().contains(QStringLiteral("category")));
        QVERIFY(model.roleNamesList().contains(QStringLiteral("id")));
        const int titleRole = roleId(model, QByteArrayLiteral("title"));
        QVERIFY(titleRole >= Qt::UserRole + 1);
        QCOMPARE(model.index(0, 0).data(titleRole).toString(), QStringLiteral("Blue Planet"));
        QCOMPARE(model.rowAt(1).value(QStringLiteral("id")).toInt(), 2);
        QCOMPARE(model.revision(), 1);

        QVERIFY(model.appendEntity({
            {QStringLiteral("id"), 3},
            {QStringLiteral("title"), QStringLiteral("Blue Star")},
            {QStringLiteral("category"), QStringLiteral("Drama")},
            {QStringLiteral("status"), QStringLiteral("New")},
        }));
        QCOMPARE(model.totalCount(), 3);
        QCOMPARE(model.count(), 3);
        QVERIFY(model.roleNamesList().contains(QStringLiteral("status")));
        QVERIFY(roleNamesChanged.count() >= 2);
        QCOMPARE(model.index(2, 0).data(roleId(model, QByteArrayLiteral("status"))).toString(),
                 QStringLiteral("New"));
        QCOMPARE(model.revision(), 2);
        QCOMPARE(rowsChanged.count(), 2);
        QCOMPARE(revisionChanged.count(), 2);
    }

    void filtersEveryCaseFoldedTokenAcrossConfiguredRoles() {
        NativeEntityListModel model;
        QAbstractItemModelTester tester(
            &model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setRows(QVariantList{
            entity(1, QStringLiteral("Blue Planet"), QStringLiteral("Documentary")),
            entity(2, QStringLiteral("Planet Earth"), QStringLiteral("Nature"),
                   QStringLiteral("Slow burn")),
            entity(3, QStringLiteral("Blue Star"), QStringLiteral("Drama")),
        });
        model.setSearchableRoles({QStringLiteral("title"), QStringLiteral("category")});

        model.setSearchText(QStringLiteral("BLUE documentary"));
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.rowAt(0).value(QStringLiteral("id")).toInt(), 1);
        QCOMPARE(model.totalCount(), 3);
        QCOMPARE(model.matchedCount(), 1);

        model.setSearchText(QStringLiteral("\"blue planet\" documentary"));
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.rowAt(0).value(QStringLiteral("title")).toString(),
                 QStringLiteral("Blue Planet"));

        model.setSearchText(QStringLiteral("slow"));
        QCOMPARE(model.count(), 0);
        model.setSearchableRoles({QStringLiteral("title"), QStringLiteral("category"),
                                  QStringLiteral("notes")});
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.rowAt(0).value(QStringLiteral("id")).toInt(), 2);

        model.setSearchText(QString());
        QCOMPARE(model.count(), 3);
    }

    void stableKeyLookupWorksOutsideTheFilteredView() {
        NativeEntityListModel model;
        QAbstractItemModelTester tester(
            &model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setKeyRole(QStringLiteral("id"));
        model.setSearchableRoles({QStringLiteral("title")});
        model.setRows(QVariantList{
            entity(101, QStringLiteral("Blue Planet"), QStringLiteral("Documentary")),
            entity(202, QStringLiteral("Red Planet"), QStringLiteral("Science")),
        });
        model.setSearchText(QStringLiteral("blue"));

        QCOMPARE(model.indexOfKey(101), 0);
        QCOMPARE(model.indexOfKey(202), -1);
        QCOMPARE(model.sourceIndexOfKey(202), 1);
        QCOMPARE(model.rowForKey(202).value(QStringLiteral("title")).toString(),
                 QStringLiteral("Red Planet"));
        QCOMPARE(model.sourceIndexOfKey(999), -1);
    }

    void appendUpdateSetValueRemoveAndClearEmitRevisionAndModelSignals() {
        NativeEntityListModel model;
        QAbstractItemModelTester tester(
            &model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        model.setKeyRole(QStringLiteral("id"));
        model.setRows(QVariantList{
            entity(1, QStringLiteral("One"), QStringLiteral("A")),
        });
        QSignalSpy appended(&model, &NativeEntityListModel::entityAppended);
        QSignalSpy updated(&model, &NativeEntityListModel::entityUpdated);
        QSignalSpy removed(&model, &NativeEntityListModel::entityRemoved);
        QSignalSpy insertedRows(&model, &QAbstractItemModel::rowsInserted);
        QSignalSpy changedData(&model, &QAbstractItemModel::dataChanged);
        QSignalSpy removedRows(&model, &QAbstractItemModel::rowsRemoved);

        QVERIFY(model.appendEntity(entity(2, QStringLiteral("Two"), QStringLiteral("B"))));
        QCOMPARE(appended.count(), 1);
        QCOMPARE(insertedRows.count(), 1);
        QCOMPARE(model.revision(), 2);

        QVERIFY(model.updateEntity(2, {{QStringLiteral("title"), QStringLiteral("Second")},
                                       {QStringLiteral("rating"), 8}}));
        QCOMPARE(updated.count(), 1);
        QCOMPARE(model.rowForKey(2).value(QStringLiteral("title")).toString(),
                 QStringLiteral("Second"));
        QCOMPARE(model.rowAt(1).value(QStringLiteral("rating")).toInt(), 8);
        QCOMPARE(model.revision(), 3);

        QVERIFY(model.setValue(0, QStringLiteral("title"), QStringLiteral("First")));
        QCOMPARE(model.rowAt(0).value(QStringLiteral("title")).toString(), QStringLiteral("First"));
        QCOMPARE(changedData.count(), 1);
        QCOMPARE(model.revision(), 4);

        QVERIFY(model.removeByKey(1));
        QCOMPARE(removed.count(), 1);
        QCOMPARE(removedRows.count(), 1);
        QCOMPARE(model.count(), 1);
        QCOMPARE(model.rowAt(0).value(QStringLiteral("id")).toInt(), 2);
        QCOMPARE(model.revision(), 5);

        QSignalSpy cleared(&model, &NativeEntityListModel::entitiesCleared);
        model.clearEntities();
        QCOMPARE(cleared.count(), 1);
        QCOMPARE(model.count(), 0);
        QCOMPARE(model.totalCount(), 0);
        QCOMPARE(model.revision(), 6);
    }

    void qmlImportExposesRowsRolesAndInvokableMutations() {
        QQmlEngine engine;
        engine.addImportPath(QString::fromUtf8(WATCHERS_NATIVE_QML_IMPORT_PATH));
        QQmlComponent component(&engine);
        QObject *rawModel = createQmlModel(
            engine, component,
            QByteArrayLiteral("import Watchers.Native 1.0\n"
                              "NativeEntityListModel { keyRole: 'id'; "
                              "searchableRoles: ['title']; "
                              "rows: [{ id: 1, title: 'First' }, { id: 2, title: 'Second' }]; "
                              "function appendFromQml() { "
                              "return appendEntity({ id: 3, title: 'Third' }) } }"));
        QVERIFY2(rawModel, qPrintable(component.errorString()));
        QScopedPointer<QObject> object(rawModel);
        auto *model = qobject_cast<QAbstractItemModel *>(object.data());
        QVERIFY(model);
        QAbstractItemModelTester tester(
            model, QAbstractItemModelTester::FailureReportingMode::QtTest);
        QCOMPARE(model->rowCount(), 2);
        int idRole = -1;
        const auto qmlRoles = model->roleNames();
        for (auto it = qmlRoles.cbegin(); it != qmlRoles.cend(); ++it) {
            if (it.value() == QByteArrayLiteral("id")) {
                idRole = it.key();
                break;
            }
        }
        QVERIFY(idRole >= Qt::UserRole + 1);

        QVariantMap first;
        QVERIFY(QMetaObject::invokeMethod(object.data(), "rowAt", Qt::DirectConnection,
                                          Q_RETURN_ARG(QVariantMap, first), Q_ARG(int, 0)));
        QCOMPARE(first.value(QStringLiteral("title")).toString(), QStringLiteral("First"));

        QVariant appendResult;
        QVERIFY(QMetaObject::invokeMethod(object.data(), "appendFromQml", Qt::DirectConnection,
                                          Q_RETURN_ARG(QVariant, appendResult)));
        QVERIFY(appendResult.toBool());
        QCOMPARE(model->rowCount(), 3);
        QCOMPARE(object->property("count").toInt(), 3);
        QCOMPARE(object->property("totalCount").toInt(), 3);
        QCOMPARE(object->property("revision").toInt(), 2);

        bool setValueResult = false;
        QVERIFY(QMetaObject::invokeMethod(object.data(), "setValue", Qt::DirectConnection,
                                          Q_RETURN_ARG(bool, setValueResult),
                                          Q_ARG(int, 0), Q_ARG(QString, QStringLiteral("title")),
                                          Q_ARG(QVariant, QVariant(QStringLiteral("First updated")))));
        QVERIFY(setValueResult);
        QVariantMap updatedFirst;
        QVERIFY(QMetaObject::invokeMethod(object.data(), "rowAt", Qt::DirectConnection,
                                          Q_RETURN_ARG(QVariantMap, updatedFirst), Q_ARG(int, 0)));
        QCOMPARE(updatedFirst.value(QStringLiteral("title")).toString(),
                 QStringLiteral("First updated"));
        QCOMPARE(object->property("revision").toInt(), 3);
    }
};

QTEST_MAIN(NativeEntityListModelTest)

#include "tst_native_entity_list_model.moc"
