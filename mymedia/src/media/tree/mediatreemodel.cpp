#include "media/tree/mediatreemodel.h"
#include <common-qt/media.h>
#include <common-qt/icons.h>
#include <common-qt/widgets.h>

using CommonUi::FileTreeNode;

bool MediaTreeModel::isMediaFile(const QString &fileName) {
  return CommonUi::MediaFilenameParser::isMediaFile(fileName);
}

QString MediaTreeModel::findFirstMediaFile(const QString &dirPath) {
  QDir dir(dirPath);
  const QFileInfoList directFiles =
      dir.entryInfoList(QDir::Files | QDir::NoDotAndDotDot, QDir::Name);
  for (const QFileInfo &fi : directFiles) {
    if (CommonUi::MediaFilenameParser::isMediaFile(fi.fileName())) {
      return fi.absoluteFilePath();
    }
  }

  QDirIterator it(dirPath, QDir::Files, QDirIterator::Subdirectories);
  while (it.hasNext()) {
    const QString file = it.next();
    if (CommonUi::MediaFilenameParser::isMediaFile(file)) {
      return file;
    }
  }
  return {};
}

MediaTreeModel::MediaTreeModel(ThumbnailManager *thumbMgr, QObject *parent)
    : CommonUi::FileTreeModel(parent), m_thumbMgr(thumbMgr) {}

MediaTreeModel::~MediaTreeModel() = default;

void MediaTreeModel::setRootFolders(const QList<QString> &folders) {
  m_rootFolders = folders;
  rebuildTree();
}

void MediaTreeModel::setFilter(const QString &query) {
  m_filterQuery = query.trimmed().toCaseFolded();
  rebuildTree();
}

void MediaTreeModel::setChildDisplayNames(const QHash<QString, QString> &namesByPath) {
  QHash<QString, QString> cleaned;
  cleaned.reserve(namesByPath.size());
  for (auto it = namesByPath.cbegin(); it != namesByPath.cend(); ++it) {
    const QString path = QDir::cleanPath(it.key().trimmed());
    const QString name = it.value().trimmed();
    if (!path.isEmpty() && !name.isEmpty()) {
      cleaned.insert(path, name);
    }
  }
  if (cleaned == m_childDisplayNames) {
    return;
  }
  m_childDisplayNames = cleaned;

  // Only the direct children of a marked folder are relabelled, so repaint
  // exactly those rows.
  FileTreeNode *root = rootNode();
  for (int row = 0; root && row < root->childCount(); ++row) {
    const QModelIndex top = index(row, 0);
    const int children = rowCount(top);
    if (children > 0) {
      emit dataChanged(index(0, 0, top), index(children - 1, 0, top), {Qt::DisplayRole});
    }
  }
}

QStringList MediaTreeModel::topLevelChildPaths() const {
  QStringList paths;
  FileTreeNode *root = rootNode();
  if (!root) {
    return paths;
  }
  for (int i = 0; i < root->childCount(); ++i) {
    FileTreeNode *top = root->child(i);
    for (int j = 0; j < top->childCount(); ++j) {
      paths.append(top->child(j)->fullPath());
    }
  }
  return paths;
}

void MediaTreeModel::setSeeAllFilesInFolder(bool enabled) {
  if (m_seeAllFilesInFolder != enabled) {
    m_seeAllFilesInFolder = enabled;
    rebuildTree();
  }
}

void MediaTreeModel::setLastPlayedPath(const QString &path) {
  const QString trimmed = path.trimmed();
  const QString effective = trimmed.isEmpty() ? QString() : QDir::cleanPath(trimmed);
  if (m_lastPlayedPath == effective) {
    return;
  }

  const QModelIndex previous =
      m_lastPlayedPath.isEmpty() ? QModelIndex() : indexForPath(m_lastPlayedPath);
  m_lastPlayedPath = effective;
  const QModelIndex current = effective.isEmpty() ? QModelIndex() : indexForPath(effective);

  if (previous.isValid()) {
    emit dataChanged(previous, previous, {IsLastPlayedRole});
  }
  if (current.isValid()) {
    emit dataChanged(current, current, {IsLastPlayedRole});
  }
}

void MediaTreeModel::refresh() {
  rebuildTree();
}

static QDateTime getFolderCreationDate(const QString &path) {
  const QFileInfo fi(path);
  QDateTime dt = fi.birthTime();
  if (dt.isValid()) {
    return dt;
  }
  dt = fi.metadataChangeTime();
  if (dt.isValid()) {
    return dt;
  }
  return fi.lastModified();
}

void MediaTreeModel::rebuildTree() {
  QList<QString> sortedRoots = m_rootFolders;
  std::sort(sortedRoots.begin(), sortedRoots.end(), [](const QString &a, const QString &b) {
    const QDateTime dtA = getFolderCreationDate(a);
    const QDateTime dtB = getFolderCreationDate(b);
    if (dtA != dtB) {
      return dtA > dtB;
    }
    return a.compare(b, Qt::CaseInsensitive) < 0;
  });

  CommonUi::FileTreeBuildOptions options;
  options.filter = m_filterQuery;
  options.includeChildrenOfMatchingDirectory = m_seeAllFilesInFolder;
  options.isTargetFile = [](const QFileInfo &info) {
    return CommonUi::MediaFilenameParser::isMediaFile(info.fileName());
  };
  options.displayName = [](const QFileInfo &info) {
    QString name = info.fileName();
    if (!info.isDir() && name.endsWith(QStringLiteral(".!qB"), Qt::CaseInsensitive)) {
      name.chop(4);
    }
    return name;
  };
  options.decorate = [](CommonUi::FileTreeNode &node, const QFileInfo &info) {
    auto &media = static_cast<MediaNode &>(node);
    if (node.type() == CommonUi::FileTreeNode::File) {
      media.setIsIncomplete(info.fileName().endsWith(QStringLiteral(".!qB"), Qt::CaseInsensitive));
      return;
    }

    const auto firstBuiltFile = [](const CommonUi::FileTreeNode &folder) {
      for (int i = 0; i < folder.childCount(); ++i) {
        const CommonUi::FileTreeNode *child = folder.child(i);
        if (child->type() == CommonUi::FileTreeNode::File) {
          return child->fullPath();
        }
      }
      for (int i = 0; i < folder.childCount(); ++i) {
        const CommonUi::FileTreeNode *child = folder.child(i);
        if (child->type() == CommonUi::FileTreeNode::Directory &&
            !child->firstFilePath().isEmpty()) {
          return child->firstFilePath();
        }
      }
      return QString();
    };
    QString firstFile = firstBuiltFile(node);
    if (firstFile.isEmpty()) {
      // A filter can hide every media file below a matching directory; keep
      // its thumbnail by falling back to the disk walk only in that case.
      firstFile = findFirstMediaFile(info.absoluteFilePath());
    }
    media.setFirstFilePath(firstFile);
    bool hasIncomplete = false;
    for (int i = 0; i < node.childCount(); ++i) {
      const auto *child = static_cast<const MediaNode *>(node.child(i));
      if (child->isIncomplete() || child->hasIncompleteMedia()) {
        hasIncomplete = true;
        break;
      }
    }
    media.setHasIncompleteMedia(hasIncomplete);
  };

  rebuild(sortedRoots, options);
}

std::unique_ptr<CommonUi::FileTreeNode>
MediaTreeModel::createNode(CommonUi::FileTreeNode::Type type, const QString &name,
                           const QString &fullPath, CommonUi::FileTreeNode *parent) const {
  return std::make_unique<MediaNode>(type, name, fullPath, parent);
}

QVariant MediaTreeModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid()) {
    return {};
  }
  auto *node = static_cast<MediaNode *>(nodeForIndex(index));
  if (!node) {
    return {};
  }

  switch (role) {
  case Qt::DisplayRole: {
    FileTreeNode *parentNode = node->parentItem();
    if (parentNode && parentNode->type() == FileTreeNode::TopLevelFolder) {
      const QString labelled = m_childDisplayNames.value(QDir::cleanPath(node->fullPath()));
      if (!labelled.isEmpty()) {
        return labelled;
      }
    }
    break;
  }
  case IsTopFolderRole:
    return node->type() == FileTreeNode::TopLevelFolder;
  case IsIncompleteRole:
    return node->isIncomplete();
  case HasIncompleteMediaRole:
    return node->hasIncompleteMedia();
  case IsLastPlayedRole:
    return node->type() == FileTreeNode::File && !m_lastPlayedPath.isEmpty() &&
           QDir::cleanPath(node->fullPath()) == m_lastPlayedPath;
  case Qt::DecorationRole:
    if (node->type() == FileTreeNode::TopLevelFolder ||
        node->type() == FileTreeNode::Directory) {
      if (m_thumbMgr && !node->firstFilePath().isEmpty()) {
        QPixmap pm = m_thumbMgr->getThumbnail(node->firstFilePath());
        if (!pm.isNull()) {
          return QIcon(pm.scaled(46, 28, Qt::KeepAspectRatio, Qt::SmoothTransformation));
        }
      }
      return CommonUi::Icons::themeIcon({QStringLiteral("folder-video"), QStringLiteral("folder")},
                                        QStyle::SP_DirIcon);
    }
    if (node->type() == FileTreeNode::File) {
      return CommonUi::Icons::video();
    }
    return {};
  default:
    break;
  }

  return CommonUi::FileTreeModel::data(index, role);
}

bool MediaTreeModel::checkIncompleteNode(MediaNode *node, const QModelIndex &nodeIndex) {
  if (!node) {
    return false;
  }

  // Directory flags are built after their children, so a completed subtree
  // does not need to be walked again by the periodic incomplete-file check.
  if (node->type() != FileTreeNode::Root && !node->isIncomplete() &&
      !node->hasIncompleteMedia() &&
      !node->firstFilePath().endsWith(QStringLiteral(".!qB"), Qt::CaseInsensitive)) {
    return false;
  }

  bool anyChanged = false;

  if (node->type() == FileTreeNode::File) {
    if (node->isIncomplete()) {
      QString completedPath = node->fullPath();
      if (CommonUi::MediaFilenameParser::resolveIncompleteDownload(completedPath)) {
        node->setFullPath(completedPath);
        node->setIsIncomplete(false);
        anyChanged = true;
        emit dataChanged(nodeIndex, nodeIndex, {Qt::DisplayRole, FullPathRole, IsIncompleteRole});
      }
    }
    return anyChanged;
  }

  for (int i = 0; i < node->childCount(); ++i) {
    auto *childNode = static_cast<MediaNode *>(node->child(i));
    const QModelIndex childIndex = createIndex(i, 0, childNode);
    if (checkIncompleteNode(childNode, childIndex)) {
      anyChanged = true;
    }
  }

  bool hasIncomplete = false;
  for (int i = 0; i < node->childCount(); ++i) {
    const auto *childNode = static_cast<const MediaNode *>(node->child(i));
    if (childNode->isIncomplete() || childNode->hasIncompleteMedia()) {
      hasIncomplete = true;
      break;
    }
  }

  if (node->hasIncompleteMedia() != hasIncomplete) {
    node->setHasIncompleteMedia(hasIncomplete);
    if (nodeIndex.isValid()) {
      emit dataChanged(nodeIndex, nodeIndex, {HasIncompleteMediaRole});
    }
  }

  if (node->firstFilePath().endsWith(QStringLiteral(".!qB"), Qt::CaseInsensitive)) {
    QString comp = node->firstFilePath();
    if (CommonUi::MediaFilenameParser::resolveIncompleteDownload(comp)) {
      node->setFirstFilePath(comp);
      if (nodeIndex.isValid()) {
        emit dataChanged(nodeIndex, nodeIndex, {Qt::DecorationRole});
      }
    }
  }

  return anyChanged;
}

bool MediaTreeModel::checkIncompleteFiles() {
  return checkIncompleteNode(static_cast<MediaNode *>(rootNode()), QModelIndex());
}

static void collectIncompletePaths(const MediaNode *node, QStringList &out) {
  if (!node) {
    return;
  }
  if (node->type() == CommonUi::FileTreeNode::File && node->isIncomplete()) {
    out.append(node->fullPath());
  }
  for (int i = 0; i < node->childCount(); ++i) {
    collectIncompletePaths(static_cast<const MediaNode *>(node->child(i)), out);
  }
}

QStringList MediaTreeModel::incompleteFilePaths() const {
  QStringList paths;
  collectIncompletePaths(static_cast<const MediaNode *>(rootNode()), paths);
  return paths;
}
