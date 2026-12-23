#pragma once

#include <QtQmlIntegration/qqmlintegration.h>

#include <common-qt/file_tree_model.h>

#include <QJSValue>
#include <QSet>
#include <QVariantMap>

/// QML-facing adapter for CommonUi::FileTreeModel.
///
/// The model keeps the same fully-built, multi-root tree and token-filter
/// semantics as the C++ model. JavaScript predicates receive a QFileInfo-like
/// object map, and `decorate` may return extra named roles for the item.
class NativeFileTreeModel : public CommonUi::FileTreeModel {
    Q_OBJECT
    QML_NAMED_ELEMENT(NativeFileTreeModel)
    Q_PROPERTY(QStringList rootPaths READ rootPaths WRITE setRootPaths NOTIFY rootPathsChanged)
    Q_PROPERTY(QString filter READ filter WRITE setFilter NOTIFY filterChanged)
    Q_PROPERTY(bool includeChildrenOfMatchingDirectory READ includeChildrenOfMatchingDirectory
                   WRITE setIncludeChildrenOfMatchingDirectory
                       NOTIFY includeChildrenOfMatchingDirectoryChanged)
    Q_PROPERTY(bool checkable READ checkable WRITE setCheckable NOTIFY checkableChanged)
    Q_PROPERTY(QStringList checkedPaths READ checkedPaths NOTIFY checkedPathsChanged)
    Q_PROPERTY(QJSValue isTargetFile READ isTargetFile WRITE setIsTargetFile NOTIFY isTargetFileChanged)
    Q_PROPERTY(QJSValue shouldVisitDirectory READ shouldVisitDirectory WRITE setShouldVisitDirectory
                   NOTIFY shouldVisitDirectoryChanged)
    Q_PROPERTY(QJSValue displayName READ displayName WRITE setDisplayName NOTIFY displayNameChanged)
    Q_PROPERTY(QJSValue decorate READ decorate WRITE setDecorate NOTIFY decorateChanged)

public:
    enum Roles {
        NameRole = CommonUi::FileTreeModel::IsFileRole + 1,
        IsDirectoryRole,
        NodeTypeRole,
        CheckedRole,
    };
    Q_ENUM(Roles)

    explicit NativeFileTreeModel(QObject *parent = nullptr);

    QStringList rootPaths() const;
    void setRootPaths(const QStringList &paths);
    QString filter() const;
    void setFilter(const QString &filter);
    bool includeChildrenOfMatchingDirectory() const;
    void setIncludeChildrenOfMatchingDirectory(bool enabled);
    bool checkable() const;
    void setCheckable(bool enabled);
    QStringList checkedPaths() const;
    QJSValue isTargetFile() const;
    void setIsTargetFile(const QJSValue &callback);
    QJSValue shouldVisitDirectory() const;
    void setShouldVisitDirectory(const QJSValue &callback);
    QJSValue displayName() const;
    void setDisplayName(const QJSValue &callback);
    QJSValue decorate() const;
    void setDecorate(const QJSValue &callback);

    QHash<int, QByteArray> roleNames() const override;
    QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
    Qt::ItemFlags flags(const QModelIndex &index) const override;
    bool setData(const QModelIndex &index, const QVariant &value, int role) override;

    /// Rebuild with the current roots, filter, and callbacks.
    Q_INVOKABLE void rebuild();
    /// Finds a visible node by its clean or canonical file path.
    Q_INVOKABLE QModelIndex indexForPath(const QString &path) const;
    Q_INVOKABLE QString pathForIndex(const QModelIndex &index) const;
    Q_INVOKABLE QVariantMap itemForPath(const QString &path) const;
    Q_INVOKABLE bool setPathChecked(const QString &path, bool checked);
    Q_INVOKABLE bool isPathChecked(const QString &path) const;

signals:
    void rootPathsChanged();
    void filterChanged();
    void includeChildrenOfMatchingDirectoryChanged();
    void checkableChanged();
    void checkedPathsChanged();
    void isTargetFileChanged();
    void shouldVisitDirectoryChanged();
    void displayNameChanged();
    void decorateChanged();

private:
    static QVariantMap fileInfoMap(const QFileInfo &info);
    static bool isQmlRoleName(const QString &name);
    QJSValue call(const QJSValue &callback, const QFileInfo &info) const;
    QVariantMap extraRolesForPath(const QString &path) const;
    void setCallback(QJSValue &slot, const QJSValue &callback);

    QStringList m_rootPaths;
    QString m_filter;
    bool m_includeChildrenOfMatchingDirectory = false;
    bool m_checkable = false;
    QSet<QString> m_checkedPaths;
    QJSValue m_isTargetFile;
    QJSValue m_shouldVisitDirectory;
    QJSValue m_displayName;
    QJSValue m_decorate;
    QHash<int, QByteArray> m_extraRoleNames;
    QHash<QString, int> m_extraRoleIds;
    QHash<QString, QVariantMap> m_extraDataByPath;
};
