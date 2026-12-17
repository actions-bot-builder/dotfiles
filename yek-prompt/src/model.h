#pragma once

#include <QAbstractListModel>
#include <QList>
#include <QStandardItemModel>
#include <QSet>
#include <QString>
#include <QStringList>
#include <optional>
#include <tuple>
#include <common-qt/json_store.h>
#include <common-qt/multi_token_filter_proxy_model.h>

enum class SortMode {
    FullPath,
    Size,
    LineCount,
    Basename
};

struct PathItem {
    QString fullPath;
    QString basename;
    bool isDir = false;
    quint64 sizeBytes = 0;
    std::optional<quint64> lineCount = std::nullopt;
    bool exists = true;
};

/// A named set of paths collapsed into one expandable row in the path list.
struct PathGroup {
    QString id;
    QString name;
    QStringList paths;
    /// Accordion state. Purely a view concern, so it is not written to config.
    bool expanded = false;

    static const auto &jsonFields() {
        using CommonUi::JsonMapping::field;
        static const auto fields =
            std::tuple{field("id", &PathGroup::id), field("name", &PathGroup::name),
                       field("paths", &PathGroup::paths)};
        return fields;
    }
};

QString formatBytes(quint64 bytes);
std::optional<PathItem> inspectPath(const QString &fullPath);
std::optional<quint64> countFileLines(const QString &path, quint64 sizeBytes);
QPair<quint64, quint64> scanDirRecursive(const QString &dirPath);

/// Deepest directory all `paths` live in, e.g. {"/repo/src/a.cpp",
/// "/repo/src/b.cpp"} -> "/repo/src". Files are located through their parent,
/// directories through themselves. Empty when there is no common directory.
QString groupLocationForPaths(const QStringList &paths);
/// Row label for a group: the last component of groupLocationForPaths().
QString groupNameForPaths(const QStringList &paths);

/// Flat list of rows: ungrouped paths, one row per group, and — while a group is
/// expanded — one row per member. Group rows keep the members together instead of
/// scattering them through the list, which is what makes long path lists shorter.
class PathListModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Role {
        FullPathRole = Qt::UserRole + 1,
        BasenameRole,
        IsDirRole,
        SizeBytesRole,
        LineCountRole,
        IsSelectedRole,
        IsActiveTreeRole,
        ExistsRole,
        RowKindRole,
        GroupIdRole,
        GroupExpandedRole,
        GroupMemberCountRole,
        GroupSelectedCountRole,
        GroupLocationRole,
        GroupLineCountRole,
        GroupSizeBytesRole,
        /// Path was added after this session loaded its saved list, so the view
        /// can flag it as new without the model forgetting about it on a rebuild.
        NewlyAddedRole
    };

    enum RowKind {
        PathRow = 0,
        GroupRow,
        GroupChildRow
    };

    explicit PathListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;

    void setItems(const QList<PathItem> &items);
    const QList<PathItem> &items() const { return m_items; }
    /// Adds `fullPath` unless it is already listed. `markAsNew` tags it as added
    /// during this session (see NewlyAddedRole); paths restored from config or a
    /// preset on startup are not new.
    void addPath(const QString &fullPath, bool markAsNew = false);
    void removePaths(const QSet<QString> &paths);
    void clear();

    void setFilter(const QString &filter);
    void setSort(SortMode mode, bool ascending);

    SortMode sortMode() const { return m_sortMode; }
    bool isSortAscending() const { return m_sortAscending; }

    /// Item behind a visible row, or nullptr for a group header row.
    const PathItem *itemAt(int visibleRow) const;
    /// Path behind a visible row, or an empty string for a group header row.
    QString pathAt(int visibleRow) const;
    /// Row of a path that is currently visible, or -1. Paths folded into a
    /// collapsed group have no row, so use containsPath() for membership.
    int indexOfPath(const QString &fullPath) const;
    bool containsPath(const QString &fullPath) const;

    void setSelectedPaths(const QSet<QString> &selected);
    void setActiveTreeRoot(const QString &path);

    // --- Groups -------------------------------------------------------------

    void setGroups(const QList<PathGroup> &groups);
    const QList<PathGroup> &groups() const { return m_groups; }
    /// Group a path belongs to, or an empty string.
    QString groupIdForPath(const QString &fullPath) const;
    /// Group a visible row belongs to (group header or group child), or an empty string.
    QString groupIdAtRow(int row) const;
    QStringList pathsOfGroup(const QString &groupId) const;

    /// Puts `paths` in a new group and returns its id. Paths that already belong
    /// to another group are moved; groups left empty are dropped.
    QString createGroup(const QSet<QString> &paths);
    void removeGroup(const QString &groupId);
    void setGroupExpanded(const QString &groupId, bool expanded);
    bool isGroupExpanded(const QString &groupId) const;

signals:
    /// Membership changed (created, dissolved, or a member was removed).
    void groupsChanged();

private:
    struct Row {
        RowKind kind = PathRow;
        int itemIndex = -1;
        int groupIndex = -1;
        // Totals behind a group row, summed from its members when rows are built.
        quint64 totalSize = 0;
        quint64 totalLines = 0;
        bool hasLineCount = false;
    };

    void rebuildRows();
    void applySort();
    void reload();
    const PathGroup *groupById(const QString &groupId) const;
    bool matchesFilter(const PathItem &item) const;
    int selectedMemberCount(const PathGroup &group) const;

    QList<PathItem> m_items;
    QStandardItemModel m_filterSource;
    CommonUi::MultiTokenFilterProxyModel m_filterProxy;
    QSet<QString> m_matchingPaths;
    QList<PathGroup> m_groups;
    QList<Row> m_rows;
    QSet<QString> m_selectedPaths;
    QSet<QString> m_newlyAddedPaths;
    QString m_activeTreeRoot;
    QString m_filter;
    SortMode m_sortMode = SortMode::FullPath;
    bool m_sortAscending = true;
};
