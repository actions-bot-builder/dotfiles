#include "NativeFileTreeModel.h"

#include <QFileInfo>
#include <QJSEngine>
#include <QLoggingCategory>
#include <QQmlEngine>

#include <algorithm>

namespace {

Q_LOGGING_CATEGORY(logNativeFileTreeModel, "commonui.qml.file-tree-model")

bool isReservedRole(const QString &name) {
    static const QStringList reserved{
        QStringLiteral("display"), QStringLiteral("decoration"), QStringLiteral("edit"),
        QStringLiteral("toolTip"), QStringLiteral("statusTip"), QStringLiteral("whatsThis"),
        QStringLiteral("font"), QStringLiteral("textAlignment"), QStringLiteral("background"),
        QStringLiteral("foreground"), QStringLiteral("checkState"),
        QStringLiteral("accessibleText"), QStringLiteral("accessibleDescription"),
        QStringLiteral("fullPath"), QStringLiteral("isFile"), QStringLiteral("name"),
        QStringLiteral("isDirectory"), QStringLiteral("nodeType"), QStringLiteral("checked"),
    };
    return reserved.contains(name);
}

} // namespace

NativeFileTreeModel::NativeFileTreeModel(QObject *parent)
    : CommonUi::FileTreeModel(parent) {
}

QStringList NativeFileTreeModel::rootPaths() const {
    return m_rootPaths;
}

void NativeFileTreeModel::setRootPaths(const QStringList &paths) {
    if (m_rootPaths == paths) {
        return;
    }
    m_rootPaths = paths;
    emit rootPathsChanged();
    rebuild();
}

QString NativeFileTreeModel::filter() const {
    return m_filter;
}

void NativeFileTreeModel::setFilter(const QString &filterText) {
    if (m_filter == filterText) {
        return;
    }
    m_filter = filterText;
    emit filterChanged();
    rebuild();
}

bool NativeFileTreeModel::includeChildrenOfMatchingDirectory() const {
    return m_includeChildrenOfMatchingDirectory;
}

void NativeFileTreeModel::setIncludeChildrenOfMatchingDirectory(bool enabled) {
    if (m_includeChildrenOfMatchingDirectory == enabled) {
        return;
    }
    m_includeChildrenOfMatchingDirectory = enabled;
    emit includeChildrenOfMatchingDirectoryChanged();
    rebuild();
}

bool NativeFileTreeModel::checkable() const {
    return m_checkable;
}

void NativeFileTreeModel::setCheckable(bool enabled) {
    if (m_checkable == enabled) {
        return;
    }
    m_checkable = enabled;
    emit checkableChanged();
}

QStringList NativeFileTreeModel::checkedPaths() const {
    QStringList paths = m_checkedPaths.values();
    std::sort(paths.begin(), paths.end());
    return paths;
}

QJSValue NativeFileTreeModel::isTargetFile() const {
    return m_isTargetFile;
}

void NativeFileTreeModel::setIsTargetFile(const QJSValue &callback) {
    setCallback(m_isTargetFile, callback);
    emit isTargetFileChanged();
    rebuild();
}

QJSValue NativeFileTreeModel::shouldVisitDirectory() const {
    return m_shouldVisitDirectory;
}

void NativeFileTreeModel::setShouldVisitDirectory(const QJSValue &callback) {
    setCallback(m_shouldVisitDirectory, callback);
    emit shouldVisitDirectoryChanged();
    rebuild();
}

QJSValue NativeFileTreeModel::displayName() const {
    return m_displayName;
}

void NativeFileTreeModel::setDisplayName(const QJSValue &callback) {
    setCallback(m_displayName, callback);
    emit displayNameChanged();
    rebuild();
}

QJSValue NativeFileTreeModel::decorate() const {
    return m_decorate;
}

void NativeFileTreeModel::setDecorate(const QJSValue &callback) {
    setCallback(m_decorate, callback);
    emit decorateChanged();
    rebuild();
}

QHash<int, QByteArray> NativeFileTreeModel::roleNames() const {
    QHash<int, QByteArray> roles = QAbstractItemModel::roleNames();
    roles.insert(CommonUi::FileTreeModel::FullPathRole, QByteArrayLiteral("fullPath"));
    roles.insert(CommonUi::FileTreeModel::IsFileRole, QByteArrayLiteral("isFile"));
    roles.insert(NameRole, QByteArrayLiteral("name"));
    roles.insert(IsDirectoryRole, QByteArrayLiteral("isDirectory"));
    roles.insert(NodeTypeRole, QByteArrayLiteral("nodeType"));
    roles.insert(CheckedRole, QByteArrayLiteral("checked"));
    for (auto it = m_extraRoleNames.cbegin(); it != m_extraRoleNames.cend(); ++it) {
        roles.insert(it.key(), it.value());
    }
    return roles;
}

QVariant NativeFileTreeModel::data(const QModelIndex &modelIndex, int role) const {
    if (!modelIndex.isValid()) {
        return {};
    }

    if (role == NameRole) {
        return CommonUi::FileTreeModel::data(modelIndex, Qt::DisplayRole);
    }
    if (role == IsDirectoryRole) {
        return !CommonUi::FileTreeModel::data(modelIndex,
                                              CommonUi::FileTreeModel::IsFileRole).toBool();
    }
    if (role == NodeTypeRole) {
        if (CommonUi::FileTreeModel::data(modelIndex,
                                          CommonUi::FileTreeModel::IsFileRole).toBool()) {
            return QStringLiteral("file");
        }
        return CommonUi::FileTreeModel::parent(modelIndex).isValid()
                   ? QStringLiteral("directory")
                   : QStringLiteral("topLevelFolder");
    }
    if (role == CheckedRole || role == Qt::CheckStateRole) {
        const QString path = CommonUi::FileTreeModel::data(
                                 modelIndex, CommonUi::FileTreeModel::FullPathRole).toString();
        const bool checked = m_checkedPaths.contains(path);
        return role == Qt::CheckStateRole ? QVariant(checked ? Qt::Checked : Qt::Unchecked)
                                          : QVariant(checked);
    }

    const QByteArray extraRole = m_extraRoleNames.value(role);
    if (!extraRole.isEmpty()) {
        const QString path = CommonUi::FileTreeModel::data(
                                 modelIndex, CommonUi::FileTreeModel::FullPathRole).toString();
        return extraRolesForPath(path).value(QString::fromUtf8(extraRole));
    }
    return CommonUi::FileTreeModel::data(modelIndex, role);
}

Qt::ItemFlags NativeFileTreeModel::flags(const QModelIndex &modelIndex) const {
    Qt::ItemFlags itemFlags = CommonUi::FileTreeModel::flags(modelIndex);
    if (modelIndex.isValid() && m_checkable) {
        itemFlags |= Qt::ItemIsUserCheckable;
    }
    return itemFlags;
}

bool NativeFileTreeModel::setData(const QModelIndex &modelIndex, const QVariant &value, int role) {
    if (!m_checkable || !modelIndex.isValid() ||
        (role != Qt::CheckStateRole && role != CheckedRole)) {
        return false;
    }
    const QString path = pathForIndex(modelIndex);
    if (path.isEmpty()) {
        return false;
    }
    const bool checked = role == Qt::CheckStateRole ? value.toInt() == Qt::Checked
                                                     : value.toBool();
    return setPathChecked(path, checked);
}

void NativeFileTreeModel::rebuild() {
    const QStringList previousCheckedPaths = checkedPaths();
    m_extraDataByPath.clear();
    m_extraRoleNames.clear();
    m_extraRoleIds.clear();

    CommonUi::FileTreeBuildOptions options;
    options.filter = m_filter;
    options.includeChildrenOfMatchingDirectory = m_includeChildrenOfMatchingDirectory;
    if (m_isTargetFile.isCallable()) {
        options.isTargetFile = [this](const QFileInfo &info) {
            const QJSValue result = call(m_isTargetFile, info);
            return result.isError() || result.isUndefined() || result.isNull() || result.toBool();
        };
    }
    if (m_shouldVisitDirectory.isCallable()) {
        options.shouldVisitDirectory = [this](const QFileInfo &info) {
            const QJSValue result = call(m_shouldVisitDirectory, info);
            return result.isError() || result.isUndefined() || result.isNull() || result.toBool();
        };
    }
    if (m_displayName.isCallable()) {
        options.displayName = [this](const QFileInfo &info) {
            const QJSValue result = call(m_displayName, info);
            return result.isError() || !result.isString() ? info.fileName() : result.toString();
        };
    }
    if (m_decorate.isCallable()) {
        options.decorate = [this](CommonUi::FileTreeNode &node, const QFileInfo &info) {
            const QJSValue result = call(m_decorate, info);
            if (result.isError() || !result.isObject()) {
                return;
            }
            const QVariantMap values = result.toVariant().toMap();
            QVariantMap accepted;
            for (auto it = values.cbegin(); it != values.cend(); ++it) {
                if (!isQmlRoleName(it.key()) || isReservedRole(it.key())) {
                    continue;
                }
                accepted.insert(it.key(), it.value());
                if (!m_extraRoleIds.contains(it.key())) {
                    const int role = CheckedRole + 1 + m_extraRoleIds.size();
                    m_extraRoleIds.insert(it.key(), role);
                    m_extraRoleNames.insert(role, it.key().toUtf8());
                }
            }
            if (!accepted.isEmpty()) {
                m_extraDataByPath.insert(node.fullPath(), accepted);
            }
        };
    }

    CommonUi::FileTreeModel::rebuild(m_rootPaths, options);

    bool removedCheckedPath = false;
    for (const QString &path : previousCheckedPaths) {
        if (!CommonUi::FileTreeModel::indexForPath(path).isValid()) {
            m_checkedPaths.remove(path);
            removedCheckedPath = true;
        }
    }
    if (removedCheckedPath) {
        emit checkedPathsChanged();
    }
}

QModelIndex NativeFileTreeModel::indexForPath(const QString &path) const {
    return CommonUi::FileTreeModel::indexForPath(path);
}

QString NativeFileTreeModel::pathForIndex(const QModelIndex &modelIndex) const {
    return modelIndex.isValid()
               ? CommonUi::FileTreeModel::data(modelIndex,
                                               CommonUi::FileTreeModel::FullPathRole).toString()
               : QString();
}

QVariantMap NativeFileTreeModel::itemForPath(const QString &path) const {
    const QModelIndex modelIndex = indexForPath(path);
    if (!modelIndex.isValid()) {
        return {};
    }

    QVariantMap item{
        {QStringLiteral("display"), data(modelIndex, Qt::DisplayRole)},
        {QStringLiteral("name"), data(modelIndex, NameRole)},
        {QStringLiteral("fullPath"), data(modelIndex, CommonUi::FileTreeModel::FullPathRole)},
        {QStringLiteral("isFile"), data(modelIndex, CommonUi::FileTreeModel::IsFileRole)},
        {QStringLiteral("isDirectory"), data(modelIndex, IsDirectoryRole)},
        {QStringLiteral("nodeType"), data(modelIndex, NodeTypeRole)},
        {QStringLiteral("checked"), data(modelIndex, CheckedRole)},
    };
    const QVariantMap extra = extraRolesForPath(path);
    for (auto it = extra.cbegin(); it != extra.cend(); ++it) {
        item.insert(it.key(), it.value());
    }
    return item;
}

bool NativeFileTreeModel::setPathChecked(const QString &path, bool checked) {
    const QModelIndex modelIndex = indexForPath(path);
    if (!m_checkable || !modelIndex.isValid()) {
        return false;
    }

    const QString cleanPath = pathForIndex(modelIndex);
    const bool changed = checked ? !m_checkedPaths.contains(cleanPath)
                                 : m_checkedPaths.contains(cleanPath);
    if (!changed) {
        return true;
    }
    if (checked) {
        m_checkedPaths.insert(cleanPath);
    } else {
        m_checkedPaths.remove(cleanPath);
    }
    emit dataChanged(modelIndex, modelIndex, {CheckedRole, Qt::CheckStateRole});
    emit checkedPathsChanged();
    return true;
}

bool NativeFileTreeModel::isPathChecked(const QString &path) const {
    const QModelIndex modelIndex = indexForPath(path);
    return modelIndex.isValid() && m_checkedPaths.contains(pathForIndex(modelIndex));
}

QVariantMap NativeFileTreeModel::fileInfoMap(const QFileInfo &info) {
    return {
        {QStringLiteral("path"), info.filePath()},
        {QStringLiteral("absoluteFilePath"), info.absoluteFilePath()},
        {QStringLiteral("canonicalFilePath"), info.canonicalFilePath()},
        {QStringLiteral("fileName"), info.fileName()},
        {QStringLiteral("baseName"), info.baseName()},
        {QStringLiteral("completeBaseName"), info.completeBaseName()},
        {QStringLiteral("suffix"), info.suffix()},
        {QStringLiteral("completeSuffix"), info.completeSuffix()},
        {QStringLiteral("size"), info.size()},
        {QStringLiteral("exists"), info.exists()},
        {QStringLiteral("isDir"), info.isDir()},
        {QStringLiteral("isFile"), info.isFile()},
        {QStringLiteral("isSymLink"), info.isSymLink()},
        {QStringLiteral("isHidden"), info.isHidden()},
        {QStringLiteral("isReadable"), info.isReadable()},
        {QStringLiteral("isWritable"), info.isWritable()},
    };
}

bool NativeFileTreeModel::isQmlRoleName(const QString &name) {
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

QJSValue NativeFileTreeModel::call(const QJSValue &callback, const QFileInfo &info) const {
    if (!callback.isCallable()) {
        return {};
    }
    QQmlEngine *engine = qmlEngine(const_cast<NativeFileTreeModel *>(this));
    if (!engine) {
        qCWarning(logNativeFileTreeModel) << "Cannot call a QML file callback without an engine";
        return {};
    }

    QJSValue error;
    const QJSValue result = callback.call({engine->toScriptValue(fileInfoMap(info))});
    if (result.isError()) {
        qCWarning(logNativeFileTreeModel) << "File tree callback failed:" << result.toString();
        error = result;
    }
    return error.isError() ? error : result;
}

QVariantMap NativeFileTreeModel::extraRolesForPath(const QString &path) const {
    return m_extraDataByPath.value(path);
}

void NativeFileTreeModel::setCallback(QJSValue &slot, const QJSValue &callback) {
    slot = callback;
}
