#pragma once

#include <common-qt/file_tree_model.h>
#include <common-qt/thumbnail_manager.h>
#include <QHash>
#include <QIcon>
#include <QPixmap>
#include <QSet>
#include <QString>

// Local media directory tree model.

using ThumbnailManager = CommonUi::ThumbnailManager;

class MediaNode : public CommonUi::FileTreeNode {
public:
  using CommonUi::FileTreeNode::FileTreeNode;

  bool isIncomplete() const { return m_isIncomplete; }
  void setIsIncomplete(bool incomplete) { m_isIncomplete = incomplete; }

  bool hasIncompleteMedia() const { return m_hasIncompleteMedia; }
  void setHasIncompleteMedia(bool hasIncomplete) { m_hasIncompleteMedia = hasIncomplete; }

private:
  bool m_isIncomplete = false;
  bool m_hasIncompleteMedia = false;
};

class MediaTreeModel : public CommonUi::FileTreeModel {
  Q_OBJECT
public:
  enum Roles {
    FullPathRole = CommonUi::FileTreeModel::FullPathRole,
    IsMediaRole = CommonUi::FileTreeModel::IsFileRole,
    IsTopFolderRole = Qt::UserRole + 3,
    IsIncompleteRole,
    HasIncompleteMediaRole,
    /// True for the media file mpv played last, while it still exists.
    IsLastPlayedRole
  };

  explicit MediaTreeModel(ThumbnailManager *thumbMgr, QObject *parent = nullptr);
  ~MediaTreeModel() override;

  void setRootFolders(const QList<QString> &folders);
  const QList<QString> &rootFolders() const { return m_rootFolders; }
  /// Labels the direct children of marked folders (full path -> display name)
  /// for the Watchlist popup. Paths and deletion still target the real node.
  void setChildDisplayNames(const QHash<QString, QString> &namesByPath);
  /// Paths of the direct children of each top-level marked folder, from the
  /// tree just built, so callers do not need to rescan the filesystem.
  QStringList topLevelChildPaths() const;
  void setFilter(const QString &query);
  bool seeAllFilesInFolder() const { return m_seeAllFilesInFolder; }
  void setSeeAllFilesInFolder(bool enabled);

  /// Marks `path` as the most recently played media file; an empty or
  /// different path clears the previous mark.
  void setLastPlayedPath(const QString &path);
  QString lastPlayedPath() const { return m_lastPlayedPath; }

  /// Rebuilds the tree from the same roots and filter, e.g. after a file was
  /// deleted outside the model.
  void refresh();

  QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;

  bool checkIncompleteFiles();
  QStringList incompleteFilePaths() const;

  static bool isMediaFile(const QString &fileName);
  static QString findFirstMediaFile(const QString &dirPath);

protected:
  std::unique_ptr<CommonUi::FileTreeNode>
  createNode(CommonUi::FileTreeNode::Type type, const QString &name, const QString &fullPath,
             CommonUi::FileTreeNode *parent) const override;

private:
  void rebuildTree();
  bool checkIncompleteNode(MediaNode *node, const QModelIndex &nodeIndex);

  ThumbnailManager *m_thumbMgr;
  QList<QString> m_rootFolders;
  QString m_filterQuery;
  QString m_lastPlayedPath;
  QHash<QString, QString> m_childDisplayNames;
  bool m_seeAllFilesInFolder = true;
};
