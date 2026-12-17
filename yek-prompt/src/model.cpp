#include "model.h"
#include <common-qt/core.h>
#include <common-qt/model_utils.h>


#include <common-qt/prelude.h>

QString formatBytes(quint64 bytes) {
    return CommonUi::PathUtils::formatBytes(bytes);
}

std::optional<quint64> countFileLines(const QString &path, quint64 sizeBytes) {
    return CommonUi::FileScan::countTextLines(path, sizeBytes);
}

QPair<quint64, quint64> scanDirRecursive(const QString &dirPath) {
    return CommonUi::FileScan::directoryTotals(dirPath);
}

std::optional<PathItem> inspectPath(const QString &fullPath) {
    QFileInfo fi(fullPath);
    if (!fi.exists()) {
        QString basename = fi.fileName();
        if (basename.isEmpty()) {
            basename = fullPath;
        }
        return PathItem{fullPath, basename, false, 0, std::nullopt, false};
    }

    bool isDir = fi.isDir();
    QString basename = fi.fileName();
    if (basename.isEmpty()) {
        basename = (fullPath == "/") ? "/" : fullPath;
    }

    if (isDir) {
        auto [size, lines] = scanDirRecursive(fullPath);
        return PathItem{fullPath, basename, true, size, lines, true};
    } else {
        quint64 size = static_cast<quint64>(fi.size());
        auto lines = countFileLines(fullPath, size);
        return PathItem{fullPath, basename, false, size, lines, true};
    }
}

namespace {

/// Directory holding `path`: the path itself when it is a directory, its parent
/// otherwise, as path components so two locations can be compared segment by segment.
QStringList locationComponents(const QString &path) {
    const QFileInfo fi(path);
    const QString dir = fi.isDir() ? fi.absoluteFilePath() : fi.absolutePath();
    return QDir::cleanPath(dir).split('/', Qt::SkipEmptyParts);
}

QString displayPath(const QString &path) {
    const QString home = QDir::homePath();
    if (path == home) {
        return QStringLiteral("~");
    }
    if (path.startsWith(home + '/')) {
        return QStringLiteral("~") + path.mid(home.size());
    }
    return path;
}

} // namespace

QString groupLocationForPaths(const QStringList &paths) {
    if (paths.isEmpty()) {
        return {};
    }

    QStringList common = locationComponents(paths.first());
    for (int i = 1; i < paths.size(); ++i) {
        const QStringList location = locationComponents(paths.at(i));
        int shared = 0;
        while (shared < common.size() && shared < location.size() &&
               common.at(shared) == location.at(shared)) {
            ++shared;
        }
        if (shared == common.size()) {
            continue;
        }
        common = common.mid(0, shared);
        // Nothing shared beyond the filesystem root.
        if (common.isEmpty()) {
            return QStringLiteral("/");
        }
    }

    return common.isEmpty() ? QStringLiteral("/") : '/' + common.join('/');
}

QString groupNameForPaths(const QStringList &paths) {
    const QString location = groupLocationForPaths(paths);
    if (location.isEmpty()) {
        return QStringLiteral("Group");
    }
    const QString base = QFileInfo(location).fileName();
    // Home and root have no file name of their own; show them as they are.
    return base.isEmpty() ? location : base;
}

PathListModel::PathListModel(QObject *parent) : QAbstractListModel(parent) {
    m_filterProxy.setSourceModel(&m_filterSource);
    m_filterProxy.setSearchRoles({Qt::DisplayRole, FullPathRole});
}

int PathListModel::rowCount(const QModelIndex &parent) const {
    return parent.isValid() ? 0 : static_cast<int>(m_rows.size());
}

QVariant PathListModel::data(const QModelIndex &index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size()) {
        return {};
    }

    const Row &row = m_rows.at(index.row());

    if (row.kind == GroupRow) {
        if (row.groupIndex < 0 || row.groupIndex >= m_groups.size()) {
            return {};
        }
        const PathGroup &group = m_groups.at(row.groupIndex);
        const int memberCount = static_cast<int>(group.paths.size());
        const int selectedCount = selectedMemberCount(group);

        switch (role) {
        case Qt::DisplayRole:
            return group.name;
        case RowKindRole:
            return static_cast<int>(GroupRow);
        case GroupIdRole:
            return group.id;
        case GroupExpandedRole:
            // A filter always shows the matching members, so the row has to look
            // open even when the saved state is collapsed.
            return group.expanded || !m_filter.isEmpty();
        case GroupMemberCountRole:
            return memberCount;
        case GroupSelectedCountRole:
            return selectedCount;
        case IsSelectedRole:
            return memberCount > 0 && selectedCount == memberCount;
        case GroupLocationRole:
            return displayPath(groupLocationForPaths(group.paths));
        case GroupSizeBytesRole:
            return QVariant::fromValue(row.totalSize);
        case GroupLineCountRole:
            return row.hasLineCount ? QVariant::fromValue(row.totalLines) : QVariant();
        case IsActiveTreeRole:
            return false;
        case ExistsRole:
            return true;
        default:
            return {};
        }
    }

    if (row.itemIndex < 0 || row.itemIndex >= m_items.size()) {
        return {};
    }

    const PathItem &item = m_items.at(row.itemIndex);

    switch (role) {
    case Qt::DisplayRole:
        return item.basename;
    case FullPathRole:
        return item.fullPath;
    case BasenameRole:
        return item.basename;
    case IsDirRole:
        return item.isDir;
    case SizeBytesRole:
        return QVariant::fromValue(item.sizeBytes);
    case LineCountRole:
        return item.lineCount.has_value() ? QVariant::fromValue(item.lineCount.value()) : QVariant();
    case IsSelectedRole:
        return m_selectedPaths.contains(item.fullPath);
    case IsActiveTreeRole:
        return (m_activeTreeRoot == item.fullPath);
    case ExistsRole:
        return item.exists;
    case NewlyAddedRole:
        return m_newlyAddedPaths.contains(item.fullPath);
    case RowKindRole:
        return static_cast<int>(row.kind);
    case GroupIdRole:
        if (row.kind == GroupChildRow && row.groupIndex >= 0 && row.groupIndex < m_groups.size()) {
            return m_groups.at(row.groupIndex).id;
        }
        return QString();
    default:
        return {};
    }
}

void PathListModel::setItems(const QList<PathItem> &items) {
    m_items = items;
    applySort();
    reload();
}

void PathListModel::addPath(const QString &fullPath, bool markAsNew) {
    for (const auto &item : m_items) {
        if (item.fullPath == fullPath) {
            return;
        }
    }
    auto inspected = inspectPath(fullPath);
    if (inspected.has_value()) {
        m_items.append(inspected.value());
        if (markAsNew) {
            m_newlyAddedPaths.insert(fullPath);
        }
        applySort();
        reload();
    }
}

void PathListModel::removePaths(const QSet<QString> &paths) {
    m_items.removeIf([&paths](const PathItem &it) {
        return paths.contains(it.fullPath);
    });
    // A removed path is gone from the list, so its "new" tag has nothing left to
    // mark; re-adding it later is a fresh addition again.
    for (const QString &path : paths) {
        m_newlyAddedPaths.remove(path);
    }

    bool membershipChanged = false;
    for (PathGroup &group : m_groups) {
        const int before = group.paths.size();
        group.paths.removeIf([&paths](const QString &path) {
            return paths.contains(path);
        });
        membershipChanged = membershipChanged || group.paths.size() != before;
    }
    m_groups.removeIf([](const PathGroup &group) {
        return group.paths.isEmpty();
    });

    reload();
    if (membershipChanged) {
        emit groupsChanged();
    }
}

void PathListModel::clear() {
    const bool hadGroups = !m_groups.isEmpty();
    m_items.clear();
    m_groups.clear();
    m_selectedPaths.clear();
    m_newlyAddedPaths.clear();
    reload();
    if (hadGroups) {
        emit groupsChanged();
    }
}

void PathListModel::setFilter(const QString &filter) {
    m_filter = filter.trimmed().toCaseFolded();
    reload();
}

void PathListModel::setSort(SortMode mode, bool ascending) {
    m_sortMode = mode;
    m_sortAscending = ascending;
    applySort();
    reload();
}

void PathListModel::setSelectedPaths(const QSet<QString> &selected) {
    m_selectedPaths = selected;
    if (!m_rows.isEmpty()) {
        emit dataChanged(index(0, 0), index(static_cast<int>(m_rows.size()) - 1, 0),
                         {IsSelectedRole, GroupSelectedCountRole});
    }
}

void PathListModel::setActiveTreeRoot(const QString &path) {
    m_activeTreeRoot = path;
    if (!m_rows.isEmpty()) {
        emit dataChanged(index(0, 0), index(static_cast<int>(m_rows.size()) - 1, 0),
                         {IsActiveTreeRole});
    }
}

const PathItem *PathListModel::itemAt(int visibleRow) const {
    if (visibleRow >= 0 && visibleRow < m_rows.size()) {
        const Row &row = m_rows.at(visibleRow);
        if (row.itemIndex >= 0 && row.itemIndex < m_items.size()) {
            return &m_items.at(row.itemIndex);
        }
    }
    return nullptr;
}

QString PathListModel::pathAt(int visibleRow) const {
    const PathItem *item = itemAt(visibleRow);
    return item ? item->fullPath : QString();
}

int PathListModel::indexOfPath(const QString &fullPath) const {
    for (int i = 0; i < m_rows.size(); ++i) {
        const Row &row = m_rows.at(i);
        if (row.itemIndex >= 0 && row.itemIndex < m_items.size() &&
            m_items.at(row.itemIndex).fullPath == fullPath) {
            return i;
        }
    }
    return -1;
}

bool PathListModel::containsPath(const QString &fullPath) const {
    return std::any_of(m_items.begin(), m_items.end(), [&fullPath](const PathItem &item) {
        return item.fullPath == fullPath;
    });
}

// --- Groups -----------------------------------------------------------------

void PathListModel::setGroups(const QList<PathGroup> &groups) {
    m_groups = groups;

    // A group is useless if its members are missing from the model, so paths that
    // only appear in the saved groups are inspected and listed as well.
    QSet<QString> known;
    known.reserve(m_items.size());
    for (const PathItem &item : m_items) {
        known.insert(item.fullPath);
    }
    for (const PathGroup &group : m_groups) {
        for (const QString &path : group.paths) {
            if (known.contains(path)) {
                continue;
            }
            if (auto inspected = inspectPath(path); inspected.has_value()) {
                m_items.append(inspected.value());
                known.insert(path);
            }
        }
    }

    applySort();
    reload();
}

QString PathListModel::groupIdForPath(const QString &fullPath) const {
    for (const PathGroup &group : m_groups) {
        if (group.paths.contains(fullPath)) {
            return group.id;
        }
    }
    return {};
}

QString PathListModel::groupIdAtRow(int row) const {
    if (row < 0 || row >= m_rows.size()) {
        return {};
    }
    const Row &visibleRow = m_rows.at(row);
    if (visibleRow.groupIndex < 0 || visibleRow.groupIndex >= m_groups.size()) {
        return {};
    }
    return m_groups.at(visibleRow.groupIndex).id;
}

QStringList PathListModel::pathsOfGroup(const QString &groupId) const {
    const PathGroup *group = groupById(groupId);
    return group ? group->paths : QStringList();
}

QString PathListModel::createGroup(const QSet<QString> &paths) {
    // Keep the list's own order so a group reads like the rows it replaced.
    QStringList members;
    for (const PathItem &item : m_items) {
        if (paths.contains(item.fullPath)) {
            members.append(item.fullPath);
        }
    }
    if (members.isEmpty()) {
        return {};
    }

    // A path belongs to at most one group; grouping it again moves it.
    for (PathGroup &group : m_groups) {
        group.paths.removeIf([&paths](const QString &path) {
            return paths.contains(path);
        });
    }
    m_groups.removeIf([](const PathGroup &group) {
        return group.paths.isEmpty();
    });

    PathGroup group;
    group.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    group.name = groupNameForPaths(members);
    group.paths = members;
    group.expanded = false;
    m_groups.append(group);

    reload();
    emit groupsChanged();
    return group.id;
}

void PathListModel::removeGroup(const QString &groupId) {
    const int before = static_cast<int>(m_groups.size());
    m_groups.removeIf([&groupId](const PathGroup &group) {
        return group.id == groupId;
    });
    if (static_cast<int>(m_groups.size()) == before) {
        return;
    }
    reload();
    emit groupsChanged();
}

void PathListModel::setGroupExpanded(const QString &groupId, bool expanded) {
    for (int i = 0; i < m_groups.size(); ++i) {
        if (m_groups.at(i).id != groupId || m_groups.at(i).expanded == expanded) {
            continue;
        }
        m_groups[i].expanded = expanded;
        reload();
        return;
    }
}

bool PathListModel::isGroupExpanded(const QString &groupId) const {
    const PathGroup *group = groupById(groupId);
    return group ? group->expanded : false;
}

const PathGroup *PathListModel::groupById(const QString &groupId) const {
    for (const PathGroup &group : m_groups) {
        if (group.id == groupId) {
            return &group;
        }
    }
    return nullptr;
}

int PathListModel::selectedMemberCount(const PathGroup &group) const {
    int count = 0;
    for (const QString &path : group.paths) {
        if (m_selectedPaths.contains(path)) {
            ++count;
        }
    }
    return count;
}

// --- Row building -----------------------------------------------------------

bool PathListModel::matchesFilter(const PathItem &item) const {
    return m_matchingPaths.contains(item.fullPath);
}

void PathListModel::rebuildRows() {
    m_rows.clear();
    m_matchingPaths.clear();
    m_filterSource.clear();
    m_filterSource.setColumnCount(1);
    for (const PathItem &item : m_items) {
        auto *row = new QStandardItem(item.basename);
        row->setData(item.fullPath, FullPathRole);
        m_filterSource.appendRow(row);
    }
    m_filterProxy.setSearchText(m_filter);
    for (int row = 0; row < m_filterProxy.rowCount(); ++row) {
        const QModelIndex source = m_filterProxy.mapToSource(m_filterProxy.index(row, 0));
        if (source.isValid()) {
            m_matchingPaths.insert(source.data(FullPathRole).toString());
        }
    }
    const QStringList tokens = CommonUi::ModelUtils::searchTokens(m_filter);

    QHash<QString, int> itemIndexByPath;
    itemIndexByPath.reserve(m_items.size());
    for (int i = 0; i < m_items.size(); ++i) {
        itemIndexByPath.insert(m_items.at(i).fullPath, i);
    }

    QSet<QString> groupedPaths;
    for (const PathGroup &group : m_groups) {
        for (const QString &path : group.paths) {
            groupedPaths.insert(path);
        }
    }

    // Groups first, so a grouped set of files never needs scrolling to find.
    for (int groupIndex = 0; groupIndex < m_groups.size(); ++groupIndex) {
        const PathGroup &group = m_groups.at(groupIndex);
        if (group.paths.isEmpty()) {
            continue;
        }

        const QString groupName = group.name.toCaseFolded();
        const bool nameMatches = !tokens.isEmpty() &&
            std::all_of(tokens.cbegin(), tokens.cend(), [&groupName](const QString &token) {
                return groupName.contains(token);
            });
        const QSet<QString> memberPaths(group.paths.begin(), group.paths.end());

        QList<int> memberItems;
        for (int i = 0; i < m_items.size(); ++i) {
            if (!memberPaths.contains(m_items.at(i).fullPath)) {
                continue;
            }
            if (m_filter.isEmpty() || nameMatches || matchesFilter(m_items.at(i))) {
                memberItems.append(i);
            }
        }
        if (memberItems.isEmpty()) {
            continue;
        }

        // The collapsed row stands for all of its members, so it reports their
        // combined size and line count instead of hiding them inside.
        Row groupRow{GroupRow, -1, groupIndex};
        for (int itemIndex : memberItems) {
            const PathItem &member = m_items.at(itemIndex);
            groupRow.totalSize += member.sizeBytes;
            if (member.lineCount.has_value()) {
                groupRow.totalLines += member.lineCount.value();
                groupRow.hasLineCount = true;
            }
        }
        m_rows.append(groupRow);

        // A filter opens the groups it matches so the hits are visible right away.
        if (!group.expanded && m_filter.isEmpty()) {
            continue;
        }
        for (int itemIndex : memberItems) {
            m_rows.append(Row{GroupChildRow, itemIndex, groupIndex});
        }
    }

    for (int i = 0; i < m_items.size(); ++i) {
        if (groupedPaths.contains(m_items.at(i).fullPath) || !matchesFilter(m_items.at(i))) {
            continue;
        }
        m_rows.append(Row{PathRow, i, -1});
    }
}

void PathListModel::reload() {
    beginResetModel();
    rebuildRows();
    endResetModel();
}

void PathListModel::applySort() {
    std::sort(m_items.begin(), m_items.end(), [this](const PathItem &a, const PathItem &b) {
        if (m_sortMode == SortMode::FullPath) {
            return m_sortAscending ? (a.fullPath < b.fullPath) : (a.fullPath > b.fullPath);
        }
        if (m_sortMode == SortMode::Size) {
            return m_sortAscending ? (a.sizeBytes < b.sizeBytes) : (a.sizeBytes > b.sizeBytes);
        }
        if (m_sortMode == SortMode::LineCount) {
            quint64 la = a.lineCount.value_or(0);
            quint64 lb = b.lineCount.value_or(0);
            return m_sortAscending ? (la < lb) : (la > lb);
        }
        if (m_sortMode == SortMode::Basename) {
            int cmp = a.basename.compare(b.basename, Qt::CaseInsensitive);
            if (cmp != 0) {
                return m_sortAscending ? (cmp < 0) : (cmp > 0);
            }
            return a.fullPath < b.fullPath;
        }
        return false;
    });
}
