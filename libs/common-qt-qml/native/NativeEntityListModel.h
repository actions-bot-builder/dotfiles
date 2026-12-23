#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <QAbstractListModel>
#include <QHash>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>

/// A QML-facing row-map list model with dynamic roles and token filtering.
///
/// Unlike CommonUi::EntityListModel<T>, this model stores QVariantMap rows and
/// exposes each valid map key as a QML model role. Row values remain owned by
/// this model; callers mutate them through the invokable methods.
class NativeEntityListModel : public QAbstractListModel {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeEntityListModel)
    Q_PROPERTY(QVariantList rows READ rows WRITE setRows NOTIFY rowsChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)
    Q_PROPERTY(int matchedCount READ count NOTIFY countChanged)
    Q_PROPERTY(int totalCount READ totalCount NOTIFY totalCountChanged)
    Q_PROPERTY(int revision READ revision NOTIFY revisionChanged)
    Q_PROPERTY(QStringList searchableRoles READ searchableRoles WRITE setSearchableRoles
                   NOTIFY searchableRolesChanged)
    Q_PROPERTY(QString searchText READ searchText WRITE setSearchText NOTIFY searchTextChanged)
    Q_PROPERTY(QString keyRole READ keyRole WRITE setKeyRole NOTIFY keyRoleChanged)
    Q_PROPERTY(QStringList roleNamesList READ roleNamesList NOTIFY roleNamesChanged)

public:
    explicit NativeEntityListModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    QHash<int, QByteArray> roleNames() const override;

    QVariantList rows() const;
    void setRows(const QVariantList &rows);
    int count() const;
    int matchedCount() const;
    int totalCount() const;
    int revision() const;

    QStringList searchableRoles() const;
    void setSearchableRoles(const QStringList &roles);
    QString searchText() const;
    void setSearchText(const QString &text);
    QString keyRole() const;
    void setKeyRole(const QString &role);
    QStringList roleNamesList() const;

    Q_INVOKABLE QVariantMap rowAt(int index) const;
    Q_INVOKABLE QVariantMap get(int index) const;
    Q_INVOKABLE QVariantMap rowForKey(const QVariant &key) const;
    Q_INVOKABLE int indexOfKey(const QVariant &key) const;
    Q_INVOKABLE int sourceIndexOfKey(const QVariant &key) const;

    Q_INVOKABLE bool appendEntity(const QVariantMap &row);
    Q_INVOKABLE bool appendEntities(const QVariantList &rows);
    Q_INVOKABLE bool updateAt(int index, const QVariantMap &changes);
    Q_INVOKABLE bool updateEntity(const QVariant &key, const QVariantMap &changes);
    Q_INVOKABLE bool setValue(int index, const QString &role, const QVariant &value);
    Q_INVOKABLE bool removeEntityAt(int index);
    Q_INVOKABLE bool removeByKey(const QVariant &key);
    Q_INVOKABLE void clearEntities();

signals:
    void rowsChanged();
    void countChanged();
    void totalCountChanged();
    void revisionChanged();
    void searchableRolesChanged();
    void searchTextChanged();
    void keyRoleChanged();
    void roleNamesChanged();
    void entityAppended(const QVariantMap &row, int sourceIndex);
    void entityUpdated(const QVariant &oldKey, const QVariantMap &row, int sourceIndex);
    void entityRemoved(const QVariant &key, int sourceIndex);
    void entitiesCleared();

private:
    static QStringList tokenize(const QString &query);
    static bool isQmlRoleName(const QString &name);
    static int standardRoleForName(const QString &name);

    bool rowMatches(const QVariantMap &row) const;
    void rebuildVisibleRows();
    void rebuildRoleNames(const QVariantList &rows);
    bool addRoleNames(const QVariantList &rows);
    int sourceRowForViewRow(int viewRow) const;
    int visibleRowForSourceRow(int sourceRow) const;
    int findSourceRowForKey(const QVariant &key) const;
    bool removeSourceRow(int sourceRow);
    bool updateSourceRow(int sourceRow, const QVariantMap &changes);
    bool insertRowsAtEnd(const QVariantList &rows);
    void advanceRevision();

    QVariantList m_rows;
    QVector<int> m_visibleRows;
    QStringList m_searchableRoles;
    QStringList m_tokens;
    QString m_searchText;
    QString m_keyRole;
    QHash<int, QByteArray> m_dynamicRoleNames;
    QHash<QString, int> m_roleIds;
    int m_nextRole = Qt::UserRole + 1;
    int m_revision = 0;
};
