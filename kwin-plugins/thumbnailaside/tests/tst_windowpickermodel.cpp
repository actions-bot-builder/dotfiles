/*
    SPDX-FileCopyrightText: 2026 CommonUI contributors
    SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "../windowpickermodel.h"

#include <QSignalSpy>
#include <QtTest>

using namespace KWin::PinnedThumbnail;

class WindowPickerModelTest : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void exposesEntriesInGivenOrder();
    void setPinnedUpdatesTheMatchingRow();
    void setPinnedIgnoresUnknownAndNullIds();
    void setEntriesReplacesPreviousEntries();
    void pinnedAndUnpinnedModelsSplitEntries();
    void roleNamesMatchThePickerQml();
};

void WindowPickerModelTest::exposesEntriesInGivenOrder()
{
    WindowPickerModel model;
    const QUuid editorId = QUuid::createUuid();
    const QUuid browserId = QUuid::createUuid();
    model.setEntries({
        {editorId, QStringLiteral("Editor"), QIcon(), false, false},
        {browserId, QStringLiteral("Browser"), QIcon(), true, true},
    });

    QCOMPARE(model.rowCount(), 2);
    QCOMPARE(model.rowCount(model.index(0, 0)), 0);
    QCOMPARE(model.data(model.index(0, 0), WindowPickerModel::WindowIdRole).toString(),
             editorId.toString(QUuid::WithoutBraces));
    QCOMPARE(model.data(model.index(0, 0), WindowPickerModel::CaptionRole).toString(),
             QStringLiteral("Editor"));
    QCOMPARE(model.data(model.index(0, 0), WindowPickerModel::PinnedRole).toBool(), false);
    QCOMPARE(model.data(model.index(1, 0), WindowPickerModel::PinnedRole).toBool(), true);
    QCOMPARE(model.data(model.index(1, 0), WindowPickerModel::MinimizedRole).toBool(), true);
    QVERIFY(!model.data(model.index(2, 0), WindowPickerModel::CaptionRole).isValid());
}

void WindowPickerModelTest::setPinnedUpdatesTheMatchingRow()
{
    WindowPickerModel model;
    const QUuid first = QUuid::createUuid();
    const QUuid second = QUuid::createUuid();
    model.setEntries({
        {first, QStringLiteral("Editor"), QIcon(), false, false},
        {second, QStringLiteral("Browser"), QIcon(), true, false},
    });

    QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
    QVERIFY(model.setPinned(first, true));

    QCOMPARE(changed.count(), 1);
    QCOMPARE(model.rowForId(first), 0);
    QCOMPARE(model.data(model.index(0, 0), WindowPickerModel::PinnedRole).toBool(), true);
    QCOMPARE(model.data(model.index(1, 0), WindowPickerModel::PinnedRole).toBool(), true);
}

void WindowPickerModelTest::setPinnedIgnoresUnknownAndNullIds()
{
    WindowPickerModel model;
    model.setEntries({{QUuid::createUuid(), QStringLiteral("Editor"), QIcon(), false, false}});

    QSignalSpy changed(&model, &QAbstractItemModel::dataChanged);
    QVERIFY(!model.setPinned(QUuid::createUuid(), true));
    QVERIFY(!model.setPinned(QUuid(), true));
    QCOMPARE(changed.count(), 0);
    QCOMPARE(model.rowForId(QUuid()), -1);
}

void WindowPickerModelTest::setEntriesReplacesPreviousEntries()
{
    WindowPickerModel model;
    model.setEntries({{QUuid::createUuid(), QStringLiteral("Editor"), QIcon(), true, false}});

    QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
    model.setEntries({});

    QCOMPARE(reset.count(), 1);
    QCOMPARE(model.rowCount(), 0);
}

void WindowPickerModelTest::pinnedAndUnpinnedModelsSplitEntries()
{
    WindowPickerModel model;
    const QUuid editorId = QUuid::createUuid();
    const QUuid browserId = QUuid::createUuid();
    const QUuid notesId = QUuid::createUuid();
    model.setEntries({
        {editorId, QStringLiteral("Editor"), QIcon(), false, false},
        {browserId, QStringLiteral("Browser"), QIcon(), true, true},
        {notesId, QStringLiteral("Notes"), QIcon(), false, false},
    });

    QAbstractItemModel *pinned = model.pinnedModel();
    QAbstractItemModel *unpinned = model.unpinnedModel();
    QVERIFY(pinned);
    QVERIFY(unpinned);

    QCOMPARE(pinned->rowCount(), 1);
    QCOMPARE(pinned->index(0, 0).data(WindowPickerModel::CaptionRole).toString(),
             QStringLiteral("Browser"));
    QCOMPARE(unpinned->rowCount(), 2);
    QCOMPARE(unpinned->index(0, 0).data(WindowPickerModel::CaptionRole).toString(),
             QStringLiteral("Editor"));
    QCOMPARE(unpinned->index(1, 0).data(WindowPickerModel::CaptionRole).toString(),
             QStringLiteral("Notes"));

    // Toggling a pin moves the row between the two sections without a reset.
    QSignalSpy reset(&model, &QAbstractItemModel::modelReset);
    QVERIFY(model.setPinned(editorId, true));
    QCOMPARE(reset.count(), 0);
    QCOMPARE(pinned->rowCount(), 2);
    QCOMPARE(unpinned->rowCount(), 1);
    QCOMPARE(unpinned->index(0, 0).data(WindowPickerModel::CaptionRole).toString(),
             QStringLiteral("Notes"));

    QVERIFY(model.setPinned(browserId, false));
    QCOMPARE(pinned->rowCount(), 1);
    QCOMPARE(pinned->index(0, 0).data(WindowPickerModel::CaptionRole).toString(),
             QStringLiteral("Editor"));
    QCOMPARE(unpinned->rowCount(), 2);
    QCOMPARE(unpinned->index(0, 0).data(WindowPickerModel::CaptionRole).toString(),
             QStringLiteral("Browser"));
}

void WindowPickerModelTest::roleNamesMatchThePickerQml()
{
    // The picker QML binds model.windowId, model.caption, model.icon,
    // model.pinned, and model.minimized. Renaming a role silently unbinds
    // those expressions, so the names are part of the QML contract.
    WindowPickerModel model;
    const QHash<int, QByteArray> roles = model.roleNames();

    QCOMPARE(roles.value(WindowPickerModel::WindowIdRole), QByteArrayLiteral("windowId"));
    QCOMPARE(roles.value(WindowPickerModel::CaptionRole), QByteArrayLiteral("caption"));
    QCOMPARE(roles.value(WindowPickerModel::IconRole), QByteArrayLiteral("icon"));
    QCOMPARE(roles.value(WindowPickerModel::PinnedRole), QByteArrayLiteral("pinned"));
    QCOMPARE(roles.value(WindowPickerModel::MinimizedRole), QByteArrayLiteral("minimized"));
    QCOMPARE(roles.size(), 5);
}

QTEST_GUILESS_MAIN(WindowPickerModelTest)

#include "tst_windowpickermodel.moc"
