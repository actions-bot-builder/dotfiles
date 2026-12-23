/*
    SPDX-FileCopyrightText: 2026 CommonUI contributors
    SPDX-License-Identifier: GPL-3.0-or-later
*/

#pragma once

#include <QAbstractListModel>
#include <QIcon>
#include <QSortFilterProxyModel>
#include <QString>
#include <QUuid>
#include <QVector>

// List model and filter for choosing windows to pin.

namespace KWin::PinnedThumbnail
{

class WindowPickerModel;

/// Filters the picker model into the pinned or unpinned section.
class WindowPickerFilterModel final : public QSortFilterProxyModel
{
    Q_OBJECT

public:
    explicit WindowPickerFilterModel(WindowPickerModel *source, bool pinned,
                                     QObject *parent = nullptr);

    void refreshFilter()
    {
        beginFilterChange();
        endFilterChange();
    }

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

private:
    bool m_pinned = false;
};

struct WindowEntry {
    QUuid id;
    QString caption;
    QIcon icon;
    bool pinned = false;
    bool minimized = false;
};

class WindowPickerModel final : public QAbstractListModel
{
    Q_OBJECT
    Q_PROPERTY(QAbstractItemModel *pinnedModel READ pinnedModel CONSTANT)
    Q_PROPERTY(QAbstractItemModel *unpinnedModel READ unpinnedModel CONSTANT)

public:
    enum Role {
        WindowIdRole = Qt::UserRole + 1,
        CaptionRole,
        IconRole,
        PinnedRole,
        MinimizedRole,
    };
    Q_ENUM(Role)

    explicit WindowPickerModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QAbstractItemModel *pinnedModel() const { return m_pinnedModel; }
    QAbstractItemModel *unpinnedModel() const { return m_unpinnedModel; }

    void setEntries(QVector<WindowEntry> entries);
    bool setPinned(const QUuid &id, bool pinned);
    int rowForId(const QUuid &id) const;

private:
    QVector<WindowEntry> m_entries;
    WindowPickerFilterModel *m_pinnedModel = nullptr;
    WindowPickerFilterModel *m_unpinnedModel = nullptr;
};

} // namespace KWin::PinnedThumbnail
