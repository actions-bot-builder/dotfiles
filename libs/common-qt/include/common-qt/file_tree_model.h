#pragma once

#include <QAbstractItemModel>
#include <QSet>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>
#include <vector>

class QFileInfo;

namespace CommonUi {

/// One node of a FileTreeModel. Applications derive from it when a node needs
/// extra state; the default factory returns plain nodes.
class FileTreeNode {
public:
  enum Type { Root, TopLevelFolder, Directory, File };

  FileTreeNode(Type type, QString name, QString fullPath, FileTreeNode *parent = nullptr);
  virtual ~FileTreeNode();

  void appendChild(std::unique_ptr<FileTreeNode> child);
  FileTreeNode *child(int row) const;
  int childCount() const;
  int row() const;
  FileTreeNode *parentItem() const;

  Type type() const { return m_type; }
  const QString &name() const { return m_name; }
  const QString &fullPath() const { return m_fullPath; }
  void setFullPath(QString path) { m_fullPath = std::move(path); }

  /// The first file below a directory node, used for folder thumbnails.
  const QString &firstFilePath() const { return m_firstFilePath; }
  void setFirstFilePath(QString path) { m_firstFilePath = std::move(path); }

private:
  Type m_type;
  QString m_name;
  QString m_fullPath;
  QString m_firstFilePath;
  FileTreeNode *m_parentItem = nullptr;
  std::vector<std::unique_ptr<FileTreeNode>> m_children;
};

/// How a FileTreeModel walks and filters a directory tree.
struct FileTreeBuildOptions {
  /// Whitespace-separated search terms; every term must appear in a name.
  QString filter;
  /// A directory whose own name matches the filter keeps all of its children,
  /// not only the matching ones.
  bool includeChildrenOfMatchingDirectory = false;
  /// Files to show. Everything else is ignored while walking.
  std::function<bool(const QFileInfo &)> isTargetFile;
  /// Optional pruning, e.g. skip hidden and build directories.
  std::function<bool(const QFileInfo &)> shouldVisitDirectory;
  /// Display name for a node, before filter matching. Defaults to fileName().
  std::function<QString(const QFileInfo &)> displayName;
  /// Called on every node, for files after creation and for directories after
  /// their children, so an application can set extra node state.
  std::function<void(FileTreeNode &, const QFileInfo &)> decorate;
};

/// A plain, fully built file tree with the standard node roles. Applications
/// override createNode() for extra node state and data() for extra roles.
class FileTreeModel : public QAbstractItemModel {
  Q_OBJECT
public:
  enum Roles { FullPathRole = Qt::UserRole + 1, IsFileRole };

  explicit FileTreeModel(QObject *parent = nullptr);
  ~FileTreeModel() override;

  /// Rebuilds the model from `roots`; the roots themselves are not sorted.
  void rebuild(const QStringList &roots, const FileTreeBuildOptions &options);

  /// Index of the node whose path is `path` (clean or canonical), or invalid.
  QModelIndex indexForPath(const QString &path) const;

  QModelIndex index(int row, int column, const QModelIndex &parent = QModelIndex()) const override;
  QModelIndex parent(const QModelIndex &child) const override;
  int rowCount(const QModelIndex &parent = QModelIndex()) const override;
  int columnCount(const QModelIndex &parent = QModelIndex()) const override;
  QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;

protected:
  virtual std::unique_ptr<FileTreeNode> createNode(FileTreeNode::Type type, const QString &name,
                                                  const QString &fullPath,
                                                  FileTreeNode *parent) const;
  FileTreeNode *rootNode() const { return m_rootNode.get(); }
  FileTreeNode *nodeForIndex(const QModelIndex &index) const;

private:
  bool populate(FileTreeNode *parent, const QString &path, const QStringList &tokens,
                bool ancestorMatched, QSet<QString> &visited,
                const FileTreeBuildOptions &options);
  QModelIndex findPathIndex(FileTreeNode *node, const QString &cleanPath,
                            const QString &canonicalPath) const;

  std::unique_ptr<FileTreeNode> m_rootNode;
};

}