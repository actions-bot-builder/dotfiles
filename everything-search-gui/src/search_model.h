#pragma once

#include "es_core.h"
#include <QAbstractTableModel>
#include <QByteArray>
#include <QDateTime>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <vector>

// Search result table model and columns.

class QMimeData;

struct SearchResultItem {
    QString fullPath;
    QByteArray fullPathBytes;
    QString name;
    QString dir;
    QString symlinkTarget;
    uint64_t sizeBytes = 0;
    qint64 mtimeSec = 0;
    qint64 sortTimeSec = 0;
    EsFileKind kind = ES_KIND_FILE;
    EsDolphinStatus dolphinStatus = ES_DOLPHIN_UNTRACKED;
    bool isDir = false;
    bool deprioritized = false;
    bool matchPriority = false;

    QByteArray pathIdentity() const {
        return fullPathBytes.isEmpty() ? fullPath.toUtf8() : fullPathBytes;
    }

    bool hasLosslessUtf8Display() const { return pathIdentity() == fullPath.toUtf8(); }
};

/// Builds a file URI from native POSIX path bytes without passing through a lossy QString.
QUrl fileUrlForPathBytes(const QByteArray &path);

class SearchModel : public QAbstractTableModel {
    Q_OBJECT
public:
    enum Column {
        ColIcon = 0,
        ColName,
        ColDirectory,
        ColModified,
        ColSize,
        ColumnCount
    };

    enum Roles {
        FullPathRole = Qt::UserRole + 1,
        PathIdentityRole,
        KindRole,
        DolphinStatusRole,
        DeprioritizedRole,
        IsDirRole,
        SortTimeRole
    };

    explicit SearchModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    int columnCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    QVariant headerData(int section, Qt::Orientation orientation, int role = Qt::DisplayRole) const override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;

    QStringList mimeTypes() const override;
    QMimeData *mimeData(const QModelIndexList &indexes) const override;

    void setResults(std::vector<SearchResultItem> results);
    void clear();

    const SearchResultItem *itemAt(int row) const;

    static QString formatSize(uint64_t bytes, EsFileKind kind);
    static QString iconNameForPath(const QString &path, EsFileKind kind);

private:
    void performSort(int column, Qt::SortOrder order);

    std::vector<SearchResultItem> m_items;
    // Icon selection may read the file's contents for shared .ts/.mts names;
    // keep the answer for this result set instead of re-reading it on repaint.
    mutable QHash<QString, QString> m_iconNames;
    // A search response is already ranked by the engine. Only reorder it after
    // the user explicitly chooses a table column.
    int m_lastSortColumn = -1;
    Qt::SortOrder m_lastSortOrder = Qt::DescendingOrder;
};
