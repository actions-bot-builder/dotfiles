#include "common-qt/file_tree_model.h"

#include <QDir>
#include <QFileInfo>
#include <QFont>

#include <algorithm>
#include <memory>

namespace CommonUi {

FileTreeNode::FileTreeNode(Type type, QString name, QString fullPath, FileTreeNode *parent)
    : m_type(type), m_name(std::move(name)), m_fullPath(std::move(fullPath)),
      m_parentItem(parent) {}

FileTreeNode::~FileTreeNode() = default;

void FileTreeNode::appendChild(std::unique_ptr<FileTreeNode> child) {
  m_children.push_back(std::move(child));
}

FileTreeNode *FileTreeNode::child(int row) const {
  if (row >= 0 && row < static_cast<int>(m_children.size())) {
    return m_children[row].get();
  }
  return nullptr;
}

int FileTreeNode::childCount() const {
  return static_cast<int>(m_children.size());
}

FileTreeNode *FileTreeNode::parentItem() const {
  return m_parentItem;
}

int FileTreeNode::row() const {
  if (m_parentItem) {
    for (int i = 0; i < m_parentItem->childCount(); ++i) {
      if (m_parentItem->child(i) == this) {
        return i;
      }
    }
  }
  return 0;
}

FileTreeModel::FileTreeModel(QObject *parent) : QAbstractItemModel(parent) {}

FileTreeModel::~FileTreeModel() = default;

std::unique_ptr<FileTreeNode> FileTreeModel::createNode(FileTreeNode::Type type,
                                                       const QString &name,
                                                       const QString &fullPath,
                                                       FileTreeNode *parent) const {
  return std::make_unique<FileTreeNode>(type, name, fullPath, parent);
}

FileTreeNode *FileTreeModel::nodeForIndex(const QModelIndex &index) const {
  return index.isValid() ? static_cast<FileTreeNode *>(index.internalPointer()) : m_rootNode.get();
}

void FileTreeModel::rebuild(const QStringList &roots, const FileTreeBuildOptions &options) {
  beginResetModel();
  m_rootNode = createNode(FileTreeNode::Root, QString(), QString(), nullptr);
  if (!m_rootNode) {
    endResetModel();
    return;
  }

  const QStringList tokens = options.filter.trimmed().toCaseFolded().split(' ', Qt::SkipEmptyParts);
  QSet<QString> visited;

  for (const QString &folder : roots) {
    const QFileInfo info(folder);
    if (!info.exists() || !info.isDir()) {
      continue;
    }

    const QString name =
        options.displayName ? options.displayName(info) : info.fileName();
    auto top = createNode(FileTreeNode::TopLevelFolder, name, folder, m_rootNode.get());
    const bool selfMatches =
        !tokens.isEmpty() && std::all_of(tokens.begin(), tokens.end(), [&](const QString &token) {
          return name.toCaseFolded().contains(token);
        });
    const bool ancestorMatched = options.includeChildrenOfMatchingDirectory && selfMatches;
    const bool hasChildren =
        populate(top.get(), folder, tokens, ancestorMatched, visited, options);
    if (options.decorate) {
      options.decorate(*top, info);
    }

    if (tokens.isEmpty() || hasChildren) {
      m_rootNode->appendChild(std::move(top));
    }
  }

  endResetModel();
}

bool FileTreeModel::populate(FileTreeNode *parent, const QString &path,
                             const QStringList &tokens, bool ancestorMatched,
                             QSet<QString> &visited, const FileTreeBuildOptions &options) {
  const QFileInfo directoryInfo(path);
  QString identity = directoryInfo.canonicalFilePath();
  if (identity.isEmpty()) {
    identity = QDir::cleanPath(directoryInfo.absoluteFilePath());
  }
  if (visited.contains(identity)) {
    return false;
  }
  visited.insert(identity);

  const QFileInfoList entries =
      QDir(path).entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot,
                               QDir::DirsFirst | QDir::Name);

  bool hasMatches = false;
  for (const QFileInfo &info : entries) {
    if (info.isDir()) {
      if (options.shouldVisitDirectory && !options.shouldVisitDirectory(info)) {
        continue;
      }

      const QString name =
          options.displayName ? options.displayName(info) : info.fileName();
      auto dirNode = createNode(FileTreeNode::Directory, name, info.absoluteFilePath(), parent);
      const bool selfMatches =
          !tokens.isEmpty() && std::all_of(tokens.begin(), tokens.end(), [&](const QString &token) {
            return name.toCaseFolded().contains(token);
          });
      const bool childAncestorMatched =
          ancestorMatched || (options.includeChildrenOfMatchingDirectory && selfMatches);
      const bool childMatches = populate(dirNode.get(), info.absoluteFilePath(), tokens,
                                         childAncestorMatched, visited, options);
      if (options.decorate) {
        options.decorate(*dirNode, info);
      }

      if (tokens.isEmpty() || childMatches) {
        parent->appendChild(std::move(dirNode));
        hasMatches = true;
      }
    } else if (!options.isTargetFile || options.isTargetFile(info)) {
      const QString name =
          options.displayName ? options.displayName(info) : info.fileName();
      const bool matches =
          tokens.isEmpty() || ancestorMatched ||
          std::all_of(tokens.begin(), tokens.end(), [&](const QString &token) {
            return name.toCaseFolded().contains(token);
          });
      if (!matches) {
        continue;
      }

      auto fileNode = createNode(FileTreeNode::File, name, info.absoluteFilePath(), parent);
      if (options.decorate) {
        options.decorate(*fileNode, info);
      }
      parent->appendChild(std::move(fileNode));
      hasMatches = true;
    }
  }
  return hasMatches;
}

QModelIndex FileTreeModel::findPathIndex(FileTreeNode *node, const QString &cleanPath,
                                         const QString &canonicalPath) const {
  if (!node) {
    return {};
  }
  for (int i = 0; i < node->childCount(); ++i) {
    FileTreeNode *child = node->child(i);
    const QModelIndex index = createIndex(i, 0, child);
    const QString childPath = QDir::cleanPath(child->fullPath());
    if (childPath == cleanPath ||
        (!canonicalPath.isEmpty() && QFileInfo(childPath).canonicalFilePath() == canonicalPath)) {
      return index;
    }
    const QModelIndex found = findPathIndex(child, cleanPath, canonicalPath);
    if (found.isValid()) {
      return found;
    }
  }
  return {};
}

QModelIndex FileTreeModel::indexForPath(const QString &path) const {
  const QString trimmed = path.trimmed();
  if (trimmed.isEmpty()) {
    return {};
  }
  const QString clean = QDir::cleanPath(trimmed);
  const QString canonical = QFileInfo(clean).canonicalFilePath();
  return findPathIndex(m_rootNode.get(), clean, canonical);
}

QModelIndex FileTreeModel::index(int row, int column, const QModelIndex &parent) const {
  if (!hasIndex(row, column, parent)) {
    return {};
  }
  FileTreeNode *parentNode = nodeForIndex(parent);
  FileTreeNode *childNode = parentNode ? parentNode->child(row) : nullptr;
  return childNode ? createIndex(row, column, childNode) : QModelIndex();
}

QModelIndex FileTreeModel::parent(const QModelIndex &child) const {
  if (!child.isValid()) {
    return {};
  }
  FileTreeNode *childNode = static_cast<FileTreeNode *>(child.internalPointer());
  FileTreeNode *parentNode = childNode->parentItem();
  if (!parentNode || parentNode == m_rootNode.get()) {
    return {};
  }
  return createIndex(parentNode->row(), 0, parentNode);
}

int FileTreeModel::rowCount(const QModelIndex &parent) const {
  if (parent.column() > 0) {
    return 0;
  }
  FileTreeNode *parentNode = nodeForIndex(parent);
  return parentNode ? parentNode->childCount() : 0;
}

int FileTreeModel::columnCount(const QModelIndex &) const {
  return 1;
}

QVariant FileTreeModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid()) {
    return {};
  }
  FileTreeNode *node = nodeForIndex(index);
  if (!node) {
    return {};
  }
  switch (role) {
  case Qt::DisplayRole:
    return node->name();
  case FullPathRole:
    return node->fullPath();
  case IsFileRole:
    return node->type() == FileTreeNode::File;
  case Qt::FontRole:
    if (node->type() == FileTreeNode::TopLevelFolder ||
        node->type() == FileTreeNode::Directory) {
      QFont folderFont;
      folderFont.setPointSize(10);
      folderFont.setBold(true);
      return folderFont;
    }
    return {};
  default:
    return {};
  }
}

}
