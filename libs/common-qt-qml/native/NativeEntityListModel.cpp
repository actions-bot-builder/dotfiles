#include "NativeEntityListModel.h"

#include <QVector>

#include <algorithm>
#include <limits>

namespace {

QVariantMap asMap(const QVariant &value) {
    return value.toMap();
}

QVariantList rowsAsVariants(const QList<QVariantMap> &rows) {
    QVariantList result;
    result.reserve(rows.size());
    for (const QVariantMap &row : rows) {
        result.append(row);
    }
    return result;
}

} // namespace

NativeEntityListModel::NativeEntityListModel(QObject *parent)
    : QAbstractListModel(parent) {
}

int NativeEntityListModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : m_visibleRows.size();
}

QVariant NativeEntityListModel::data(const QModelIndex &modelIndex, int role) const {
    if (!modelIndex.isValid() || modelIndex.column() != 0 || modelIndex.row() < 0 ||
        modelIndex.row() >= m_visibleRows.size()) {
        return {};
    }

    const int sourceIndex = m_visibleRows.at(modelIndex.row());
    const QString roleName = QString::fromUtf8(roleNames().value(role));
    return m_rows.at(sourceIndex).toMap().value(roleName);
}

QHash<int, QByteArray> NativeEntityListModel::roleNames() const {
    QHash<int, QByteArray> result = QAbstractListModel::roleNames();
    for (auto it = m_dynamicRoleNames.cbegin(); it != m_dynamicRoleNames.cend(); ++it) {
        result.insert(it.key(), it.value());
    }
    for (auto it = m_roleIds.cbegin(); it != m_roleIds.cend(); ++it) {
        result.insert(it.value(), it.key().toUtf8());
    }
    return result;
}

QVariantList NativeEntityListModel::rows() const {
    return m_rows;
}

void NativeEntityListModel::setRows(const QVariantList &rows) {
    if (rows == m_rows) {
        return;
    }

    const int previousCount = count();
    const int previousTotalCount = totalCount();
    const QHash<int, QByteArray> previousRoleNames = roleNames();

    beginResetModel();
    m_rows = rows;
    rebuildRoleNames(m_rows);
    rebuildVisibleRows();
    endResetModel();

    emit rowsChanged();
    if (previousCount != count()) {
        emit countChanged();
    }
    if (previousTotalCount != totalCount()) {
        emit totalCountChanged();
    }
    if (previousRoleNames != roleNames()) {
        emit roleNamesChanged();
    }
    advanceRevision();
}

int NativeEntityListModel::count() const {
    return m_visibleRows.size();
}

int NativeEntityListModel::matchedCount() const {
    return count();
}

int NativeEntityListModel::totalCount() const {
    return m_rows.size();
}

int NativeEntityListModel::revision() const {
    return m_revision;
}

QStringList NativeEntityListModel::searchableRoles() const {
    return m_searchableRoles;
}

void NativeEntityListModel::setSearchableRoles(const QStringList &roles) {
    QStringList normalized;
    for (const QString &role : roles) {
        const QString trimmed = role.trimmed();
        if (!trimmed.isEmpty() && !normalized.contains(trimmed)) {
            normalized.append(trimmed);
        }
    }
    if (m_searchableRoles == normalized) {
        return;
    }

    const int previousCount = count();
    beginResetModel();
    m_searchableRoles = normalized;
    rebuildVisibleRows();
    endResetModel();

    emit searchableRolesChanged();
    if (previousCount != count()) {
        emit countChanged();
    }
}

QString NativeEntityListModel::searchText() const {
    return m_searchText;
}

void NativeEntityListModel::setSearchText(const QString &text) {
    if (m_searchText == text) {
        return;
    }

    const QStringList tokens = tokenize(text);
    const bool filterChanged = tokens != m_tokens;
    const int previousCount = count();
    if (filterChanged) {
        beginResetModel();
    }
    m_searchText = text;
    m_tokens = tokens;
    if (filterChanged) {
        rebuildVisibleRows();
        endResetModel();
    }

    emit searchTextChanged();
    if (filterChanged && previousCount != count()) {
        emit countChanged();
    }
}

QString NativeEntityListModel::keyRole() const {
    return m_keyRole;
}

void NativeEntityListModel::setKeyRole(const QString &role) {
    const QString normalized = role.trimmed();
    if (m_keyRole == normalized) {
        return;
    }
    m_keyRole = normalized;
    emit keyRoleChanged();
}

QStringList NativeEntityListModel::roleNamesList() const {
    QStringList names = m_roleIds.keys();
    std::sort(names.begin(), names.end());
    return names;
}

QVariantMap NativeEntityListModel::rowAt(int viewIndex) const {
    const int sourceIndex = sourceRowForViewRow(viewIndex);
    return sourceIndex < 0 ? QVariantMap{} : m_rows.at(sourceIndex).toMap();
}

QVariantMap NativeEntityListModel::get(int viewIndex) const {
    return rowAt(viewIndex);
}

QVariantMap NativeEntityListModel::rowForKey(const QVariant &key) const {
    const int sourceIndex = findSourceRowForKey(key);
    return sourceIndex < 0 ? QVariantMap{} : m_rows.at(sourceIndex).toMap();
}

int NativeEntityListModel::indexOfKey(const QVariant &key) const {
    const int sourceIndex = findSourceRowForKey(key);
    return sourceIndex < 0 ? -1 : visibleRowForSourceRow(sourceIndex);
}

int NativeEntityListModel::sourceIndexOfKey(const QVariant &key) const {
    return findSourceRowForKey(key);
}

bool NativeEntityListModel::appendEntity(const QVariantMap &row) {
    return appendEntities(QVariantList{row});
}

bool NativeEntityListModel::appendEntities(const QVariantList &rowsToAppend) {
    if (rowsToAppend.isEmpty()) {
        return true;
    }

    QList<QVariantMap> converted;
    converted.reserve(rowsToAppend.size());
    for (const QVariant &row : rowsToAppend) {
        if (!row.canConvert<QVariantMap>()) {
            return false;
        }
        converted.append(asMap(row));
    }
    return insertRowsAtEnd(rowsAsVariants(converted));
}

bool NativeEntityListModel::updateAt(int viewIndex, const QVariantMap &changes) {
    const int sourceIndex = sourceRowForViewRow(viewIndex);
    return sourceIndex >= 0 && updateSourceRow(sourceIndex, changes);
}

bool NativeEntityListModel::updateEntity(const QVariant &key, const QVariantMap &changes) {
    const int sourceIndex = findSourceRowForKey(key);
    return sourceIndex >= 0 && updateSourceRow(sourceIndex, changes);
}

bool NativeEntityListModel::setValue(int viewIndex, const QString &role,
                                    const QVariant &value) {
    const int sourceIndex = sourceRowForViewRow(viewIndex);
    if (sourceIndex < 0 || role.isEmpty()) {
        return false;
    }
    return updateSourceRow(sourceIndex, QVariantMap{{role, value}});
}

bool NativeEntityListModel::removeEntityAt(int viewIndex) {
    const int sourceIndex = sourceRowForViewRow(viewIndex);
    return sourceIndex >= 0 && removeSourceRow(sourceIndex);
}

bool NativeEntityListModel::removeByKey(const QVariant &key) {
    const int sourceIndex = findSourceRowForKey(key);
    return sourceIndex >= 0 && removeSourceRow(sourceIndex);
}

void NativeEntityListModel::clearEntities() {
    if (m_rows.isEmpty()) {
        return;
    }

    const int previousCount = count();
    const int previousTotalCount = totalCount();
    beginResetModel();
    m_rows.clear();
    m_visibleRows.clear();
    endResetModel();

    emit rowsChanged();
    if (previousCount != 0) {
        emit countChanged();
    }
    if (previousTotalCount != 0) {
        emit totalCountChanged();
    }
    emit entitiesCleared();
    advanceRevision();
}

QStringList NativeEntityListModel::tokenize(const QString &query) {
    QStringList tokens;
    QString token;
    bool quoted = false;
    bool escaped = false;

    const auto flush = [&tokens, &token]() {
        if (!token.isEmpty()) {
            tokens.append(token.toCaseFolded());
            token.clear();
        }
    };

    for (const QChar character : query) {
        if (escaped) {
            token.append(character);
            escaped = false;
        } else if (quoted && character == QLatin1Char('\\')) {
            escaped = true;
        } else if (character == QLatin1Char('"')) {
            quoted = !quoted;
        } else if (!quoted && character.isSpace()) {
            flush();
        } else {
            token.append(character);
        }
    }
    if (escaped) {
        token.append(QLatin1Char('\\'));
    }
    flush();
    return tokens;
}

bool NativeEntityListModel::isQmlRoleName(const QString &name) {
    if (name.isEmpty()) {
        return false;
    }
    const auto isStart = [](QChar character) {
        return character == QLatin1Char('_') || character.isLetter();
    };
    const auto isContinue = [&isStart](QChar character) {
        return isStart(character) || character.isDigit();
    };
    if (!isStart(name.front())) {
        return false;
    }
    return std::all_of(name.cbegin() + 1, name.cend(), isContinue);
}

int NativeEntityListModel::standardRoleForName(const QString &name) {
    if (name == QStringLiteral("display")) return Qt::DisplayRole;
    if (name == QStringLiteral("decoration")) return Qt::DecorationRole;
    if (name == QStringLiteral("edit")) return Qt::EditRole;
    if (name == QStringLiteral("toolTip")) return Qt::ToolTipRole;
    if (name == QStringLiteral("statusTip")) return Qt::StatusTipRole;
    if (name == QStringLiteral("whatsThis")) return Qt::WhatsThisRole;
    if (name == QStringLiteral("font")) return Qt::FontRole;
    if (name == QStringLiteral("textAlignment")) return Qt::TextAlignmentRole;
    if (name == QStringLiteral("background")) return Qt::BackgroundRole;
    if (name == QStringLiteral("foreground")) return Qt::ForegroundRole;
    if (name == QStringLiteral("checkState")) return Qt::CheckStateRole;
    if (name == QStringLiteral("accessibleText")) return Qt::AccessibleTextRole;
    if (name == QStringLiteral("accessibleDescription")) return Qt::AccessibleDescriptionRole;
    return -1;
}

bool NativeEntityListModel::rowMatches(const QVariantMap &row) const {
    if (m_tokens.isEmpty()) {
        return true;
    }

    QStringList roles = m_searchableRoles;
    if (roles.isEmpty()) {
        roles = row.keys();
    }

    for (const QString &token : m_tokens) {
        bool found = false;
        for (const QString &role : roles) {
            if (row.value(role).toString().toCaseFolded().contains(token)) {
                found = true;
                break;
            }
        }
        if (!found) {
            return false;
        }
    }
    return true;
}

void NativeEntityListModel::rebuildVisibleRows() {
    m_visibleRows.clear();
    m_visibleRows.reserve(m_rows.size());
    for (int sourceIndex = 0; sourceIndex < m_rows.size(); ++sourceIndex) {
        if (rowMatches(m_rows.at(sourceIndex).toMap())) {
            m_visibleRows.append(sourceIndex);
        }
    }
}

void NativeEntityListModel::rebuildRoleNames(const QVariantList &rowsToInspect) {
    m_dynamicRoleNames.clear();
    m_roleIds.clear();
    m_nextRole = Qt::UserRole + 1;

    QStringList names;
    for (const QVariant &rowValue : rowsToInspect) {
        const QVariantMap row = rowValue.toMap();
        for (auto it = row.cbegin(); it != row.cend(); ++it) {
            if (isQmlRoleName(it.key()) && !names.contains(it.key())) {
                names.append(it.key());
            }
        }
    }
    std::sort(names.begin(), names.end());

    for (const QString &name : names) {
        int role = standardRoleForName(name);
        if (role < 0) {
            role = m_nextRole++;
            m_dynamicRoleNames.insert(role, name.toUtf8());
        }
        m_roleIds.insert(name, role);
    }
}

bool NativeEntityListModel::addRoleNames(const QVariantList &rowsToInspect) {
    bool changed = false;
    for (const QVariant &rowValue : rowsToInspect) {
        const QVariantMap row = rowValue.toMap();
        for (auto it = row.cbegin(); it != row.cend(); ++it) {
            if (!isQmlRoleName(it.key()) || m_roleIds.contains(it.key())) {
                continue;
            }
            int role = standardRoleForName(it.key());
            if (role < 0) {
                role = m_nextRole++;
                m_dynamicRoleNames.insert(role, it.key().toUtf8());
            }
            m_roleIds.insert(it.key(), role);
            changed = true;
        }
    }
    return changed;
}

int NativeEntityListModel::sourceRowForViewRow(int viewRow) const {
    return viewRow >= 0 && viewRow < m_visibleRows.size() ? m_visibleRows.at(viewRow) : -1;
}

int NativeEntityListModel::visibleRowForSourceRow(int sourceRow) const {
    return m_visibleRows.indexOf(sourceRow);
}

int NativeEntityListModel::findSourceRowForKey(const QVariant &key) const {
    if (m_keyRole.isEmpty() || !key.isValid()) {
        return -1;
    }
    for (int sourceIndex = 0; sourceIndex < m_rows.size(); ++sourceIndex) {
        if (m_rows.at(sourceIndex).toMap().value(m_keyRole) == key) {
            return sourceIndex;
        }
    }
    return -1;
}

bool NativeEntityListModel::removeSourceRow(int sourceRow) {
    if (sourceRow < 0 || sourceRow >= m_rows.size()) {
        return false;
    }

    const int previousCount = count();
    const int previousTotalCount = totalCount();
    const QVariantMap removedRow = m_rows.at(sourceRow).toMap();
    const QVariant removedKey = removedRow.value(m_keyRole);
    const int viewRow = visibleRowForSourceRow(sourceRow);

    if (viewRow >= 0) {
        beginRemoveRows(QModelIndex(), viewRow, viewRow);
    }
    m_rows.removeAt(sourceRow);
    if (viewRow >= 0) {
        m_visibleRows.removeAt(viewRow);
    }
    for (int &visibleSourceRow : m_visibleRows) {
        if (visibleSourceRow > sourceRow) {
            --visibleSourceRow;
        }
    }
    if (viewRow >= 0) {
        endRemoveRows();
    }

    emit rowsChanged();
    if (previousCount != count()) {
        emit countChanged();
    }
    if (previousTotalCount != totalCount()) {
        emit totalCountChanged();
    }
    emit entityRemoved(removedKey, sourceRow);
    advanceRevision();
    return true;
}

bool NativeEntityListModel::updateSourceRow(int sourceRow, const QVariantMap &changes) {
    if (sourceRow < 0 || sourceRow >= m_rows.size() || changes.isEmpty()) {
        return false;
    }

    const QVariantMap previousRow = m_rows.at(sourceRow).toMap();
    QVariantMap updatedRow = previousRow;
    for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
        updatedRow.insert(it.key(), it.value());
    }
    if (updatedRow == previousRow) {
        return false;
    }

    const QVariant oldKey = previousRow.value(m_keyRole);
    const int previousCount = count();
    const QHash<int, QByteArray> previousRoleNames = roleNames();

    bool hasNewRole = false;
    for (auto it = updatedRow.cbegin(); it != updatedRow.cend(); ++it) {
        if (isQmlRoleName(it.key()) && !m_roleIds.contains(it.key())) {
            hasNewRole = true;
            break;
        }
    }

    if (hasNewRole) {
        beginResetModel();
        m_rows[sourceRow] = updatedRow;
        addRoleNames(QVariantList{updatedRow});
        rebuildVisibleRows();
        endResetModel();
    } else {
        const int viewRow = visibleRowForSourceRow(sourceRow);
        const bool matches = rowMatches(updatedRow);
        if (viewRow >= 0 && !matches) {
            beginRemoveRows(QModelIndex(), viewRow, viewRow);
            m_rows[sourceRow] = updatedRow;
            m_visibleRows.removeAt(viewRow);
            endRemoveRows();
        } else if (viewRow < 0 && matches) {
            const auto insertion = std::lower_bound(m_visibleRows.cbegin(), m_visibleRows.cend(), sourceRow);
            const int newViewRow = static_cast<int>(std::distance(m_visibleRows.cbegin(), insertion));
            beginInsertRows(QModelIndex(), newViewRow, newViewRow);
            m_rows[sourceRow] = updatedRow;
            m_visibleRows.insert(newViewRow, sourceRow);
            endInsertRows();
        } else {
            m_rows[sourceRow] = updatedRow;
            if (viewRow >= 0) {
                QList<int> changedRoles;
                for (auto it = changes.cbegin(); it != changes.cend(); ++it) {
                    const auto role = m_roleIds.constFind(it.key());
                    if (role != m_roleIds.cend() && !changedRoles.contains(role.value())) {
                        changedRoles.append(role.value());
                    }
                }
                emit dataChanged(index(viewRow, 0), index(viewRow, 0), changedRoles);
            }
        }
    }

    emit rowsChanged();
    if (previousCount != count()) {
        emit countChanged();
    }
    if (previousRoleNames != roleNames()) {
        emit roleNamesChanged();
    }
    emit entityUpdated(oldKey, updatedRow, sourceRow);
    advanceRevision();
    return true;
}

bool NativeEntityListModel::insertRowsAtEnd(const QVariantList &rowsToAppend) {
    if (rowsToAppend.isEmpty()) {
        return true;
    }

    const int previousCount = count();
    const int previousTotalCount = totalCount();
    const QHash<int, QByteArray> previousRoleNames = roleNames();
    bool hasNewRole = false;
    for (const QVariant &rowValue : rowsToAppend) {
        const QVariantMap row = rowValue.toMap();
        for (auto it = row.cbegin(); it != row.cend(); ++it) {
            if (isQmlRoleName(it.key()) && !m_roleIds.contains(it.key())) {
                hasNewRole = true;
                break;
            }
        }
        if (hasNewRole) {
            break;
        }
    }

    if (hasNewRole) {
        beginResetModel();
        for (const QVariant &rowValue : rowsToAppend) {
            m_rows.append(rowValue.toMap());
        }
        addRoleNames(rowsToAppend);
        rebuildVisibleRows();
        endResetModel();
    } else {
        int newVisibleRows = 0;
        for (const QVariant &rowValue : rowsToAppend) {
            if (rowMatches(rowValue.toMap())) {
                ++newVisibleRows;
            }
        }
        const int firstNewViewRow = count();
        if (newVisibleRows > 0) {
            beginInsertRows(QModelIndex(), firstNewViewRow,
                            firstNewViewRow + newVisibleRows - 1);
        }
        for (const QVariant &rowValue : rowsToAppend) {
            const int sourceIndex = m_rows.size();
            const QVariantMap row = rowValue.toMap();
            m_rows.append(row);
            if (rowMatches(row)) {
                m_visibleRows.append(sourceIndex);
            }
        }
        if (newVisibleRows > 0) {
            endInsertRows();
        }
    }

    emit rowsChanged();
    if (previousCount != count()) {
        emit countChanged();
    }
    if (previousTotalCount != totalCount()) {
        emit totalCountChanged();
    }
    if (previousRoleNames != roleNames()) {
        emit roleNamesChanged();
    }
    for (int offset = 0; offset < rowsToAppend.size(); ++offset) {
        emit entityAppended(rowsToAppend.at(offset).toMap(), previousTotalCount + offset);
    }
    advanceRevision();
    return true;
}

void NativeEntityListModel::advanceRevision() {
    m_revision = m_revision == std::numeric_limits<int>::max() ? 0 : m_revision + 1;
    emit revisionChanged();
}
