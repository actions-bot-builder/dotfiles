/*
    SPDX-FileCopyrightText: 2026 CommonUI contributors
    SPDX-License-Identifier: GPL-3.0-or-later
*/

#include "windowpickermodel.h"

namespace KWin::PinnedThumbnail
{

WindowPickerFilterModel::WindowPickerFilterModel(WindowPickerModel *source, bool pinned,
                                                 QObject *parent)
    : QSortFilterProxyModel(parent), m_pinned(pinned)
{
    setSourceModel(source);
    setDynamicSortFilter(true);
}

bool WindowPickerFilterModel::filterAcceptsRow(int sourceRow,
                                               const QModelIndex &sourceParent) const
{
    const QModelIndex index = sourceModel()->index(sourceRow, 0, sourceParent);
    return index.isValid()
        && index.data(WindowPickerModel::PinnedRole).toBool() == m_pinned;
}

WindowPickerModel::WindowPickerModel(QObject *parent)
    : QAbstractListModel(parent)
    , m_pinnedModel(new WindowPickerFilterModel(this, true, this))
    , m_unpinnedModel(new WindowPickerFilterModel(this, false, this))
{
}

int WindowPickerModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_entries.size());
}

QVariant WindowPickerModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_entries.size()) {
        return {};
    }

    const WindowEntry &entry = m_entries.at(index.row());
    switch (role) {
    case WindowIdRole:
        return entry.id.toString(QUuid::WithoutBraces);
    case CaptionRole:
        return entry.caption;
    case IconRole:
        return entry.icon;
    case PinnedRole:
        return entry.pinned;
    case MinimizedRole:
        return entry.minimized;
    default:
        return {};
    }
}

QHash<int, QByteArray> WindowPickerModel::roleNames() const
{
    return {
        {WindowIdRole, QByteArrayLiteral("windowId")},
        {CaptionRole, QByteArrayLiteral("caption")},
        {IconRole, QByteArrayLiteral("icon")},
        {PinnedRole, QByteArrayLiteral("pinned")},
        {MinimizedRole, QByteArrayLiteral("minimized")},
    };
}

void WindowPickerModel::setEntries(QVector<WindowEntry> entries)
{
    beginResetModel();
    m_entries = std::move(entries);
    endResetModel();
}

bool WindowPickerModel::setPinned(const QUuid &id, bool pinned)
{
    const int row = rowForId(id);
    if (row < 0) {
        return false;
    }

    if (m_entries.at(row).pinned == pinned) {
        return true;
    }

    m_entries[row].pinned = pinned;
    const QModelIndex changed = index(row, 0);
    Q_EMIT dataChanged(changed, changed, {PinnedRole});
    m_pinnedModel->refreshFilter();
    m_unpinnedModel->refreshFilter();
    return true;
}

int WindowPickerModel::rowForId(const QUuid &id) const
{
    if (id.isNull()) {
        return -1;
    }

    for (qsizetype row = 0; row < m_entries.size(); ++row) {
        if (m_entries.at(row).id == id) {
            return int(row);
        }
    }
    return -1;
}

} // namespace KWin::PinnedThumbnail
