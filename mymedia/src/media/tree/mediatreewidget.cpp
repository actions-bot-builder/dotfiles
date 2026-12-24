#include "media/tree/mediatreewidget.h"
#include <common-qt/ui.h>
#include "media/tree/mediatreedelegate.h"
#include "media/tree/mediatreemodel.h"


#include <common-qt/widgets.h>

namespace {

/// First row at or after `fromRow` in `parent`'s children that is (or is not,
/// for `wantMedia == false`) a media file.
QModelIndex firstRowAfter(const QAbstractItemModel *model, const QModelIndex &parent, int fromRow,
                          bool wantMedia) {
  const int count = model->rowCount(parent);
  for (int row = fromRow; row < count; ++row) {
    const QModelIndex sibling = model->index(row, 0, parent);
    if (sibling.data(MediaTreeModel::IsMediaRole).toBool() == wantMedia) {
      return sibling;
    }
  }
  return {};
}

}
MediaTreeView::MediaTreeView(QWidget *parent) : QTreeView(parent) {
  setExpandsOnDoubleClick(false);
  setUniformRowHeights(false);
  setHeaderHidden(true);
  setIconSize(QSize(46, 28));
  setContextMenuPolicy(Qt::CustomContextMenu);
}

void MediaTreeView::mousePressEvent(QMouseEvent *event) {
  const bool leftPress = event->button() == Qt::LeftButton;

  QModelIndex index;
  bool wasExpanded = false;
  if (leftPress) {
    index = indexAt(event->position().toPoint());
    wasExpanded = index.isValid() && isExpanded(index);
  }

  QTreeView::mousePressEvent(event);

  if (!index.isValid() || index.data(MediaTreeModel::IsMediaRole).toBool() ||
      model()->rowCount(index) == 0) {
    return;
  }
  if (isExpanded(index) == wasExpanded) {
    setExpanded(index, !wasExpanded);
  }
}

void MediaTreeView::mouseDoubleClickEvent(QMouseEvent *event) {
  const QModelIndex index =
      event->button() == Qt::LeftButton ? indexAt(event->position().toPoint()) : QModelIndex();
  QTreeView::mouseDoubleClickEvent(event);

  if (!index.isValid() || index.data(MediaTreeModel::IsMediaRole).toBool() ||
      model()->rowCount(index) == 0) {
    return;
  }
  setExpanded(index, !isExpanded(index));
}

MediaTreeWidget::MediaTreeWidget(ThumbnailManager *thumbMgr, QWidget *parent)
    : QWidget(parent), m_thumbMgr(thumbMgr), m_tree(new MediaTreeView(this)),
      m_model(new MediaTreeModel(thumbMgr, this)) {
  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  m_tree->setObjectName("mediaTree");
  m_delegate = new MediaTreeDelegate(thumbMgr, this);
  m_tree->setItemDelegate(m_delegate);
  m_tree->setModel(m_model);
  layout->addWidget(m_tree);

  m_tree->installEventFilter(this);
  m_tree->viewport()->installEventFilter(this);

  connect(m_tree, &QTreeView::customContextMenuRequested, this, &MediaTreeWidget::showContextMenu);
  connect(m_tree, &QTreeView::doubleClicked, this, [this](const QModelIndex &index) {
    if (index.data(MediaTreeModel::IsMediaRole).toBool()) {
      activateIndex(index);
    }
  });
  connect(m_tree->selectionModel(), &QItemSelectionModel::currentChanged, this,
          [this](const QModelIndex &current, const QModelIndex &) {
            if (current.isValid()) {
              m_tree->selectionModel()->select(current, QItemSelectionModel::ClearAndSelect |
                                                            QItemSelectionModel::Rows);
              m_tree->viewport()->update();
            }
          });

  if (m_thumbMgr) {
    connect(m_thumbMgr, &ThumbnailManager::thumbnailLoaded, m_tree->viewport(),
            [this](const QString &) { m_tree->viewport()->update(); });
  }
}

void MediaTreeWidget::setRootFolders(const QList<QString> &folders) {
  m_model->setRootFolders(folders);
}

void MediaTreeWidget::setChildDisplayNames(const QHash<QString, QString> &namesByPath) {
  m_model->setChildDisplayNames(namesByPath);
}

QStringList MediaTreeWidget::topLevelChildPaths() const {
  return m_model->topLevelChildPaths();
}

void MediaTreeWidget::setSearchHighlighter(
    const CommonUi::SearchHighlighter *highlighter) {
  if (m_delegate) {
    m_delegate->setSearchHighlighter(highlighter);
  }
}

void MediaTreeWidget::setFilter(const QString &query) {
  m_model->setFilter(query);
  if (!query.trimmed().isEmpty()) {
    m_tree->expandAll();
  }
}

void MediaTreeWidget::setSeeAllFilesInFolder(bool enabled) {
  m_model->setSeeAllFilesInFolder(enabled);
}

void MediaTreeWidget::setLastPlayedPath(const QString &path) {
  m_model->setLastPlayedPath(path);
}

QString MediaTreeWidget::lastPlayedPath() const {
  return m_model->lastPlayedPath();
}

bool MediaTreeWidget::focusPath(const QString &path, bool takeFocus) {
  const QString target = path.trimmed();
  if (target.isEmpty()) {
    return false;
  }

  // The recorded file may be gone (or a folder renamed): climb the ancestors
  // until the tree knows one, so both tabs land on the closest surviving row.
  QModelIndex index = m_model->indexForPath(target);
  for (QString ancestor = QFileInfo(target).absolutePath();
       !index.isValid() && !ancestor.isEmpty();) {
    index = m_model->indexForPath(ancestor);
    const QString parent = QFileInfo(ancestor).absolutePath();
    ancestor = parent == ancestor ? QString() : parent;
  }
  if (!index.isValid()) {
    return false;
  }

  QModelIndex ancestor = index.parent();
  while (ancestor.isValid()) {
    m_tree->expand(ancestor);
    ancestor = ancestor.parent();
  }
  if (m_model->rowCount(index) > 0) {
    m_tree->expand(index);
  }

  m_tree->setCurrentIndex(index);
  if (m_tree->selectionModel()) {
    m_tree->selectionModel()->select(index, QItemSelectionModel::ClearAndSelect |
                                                QItemSelectionModel::Rows);
  }
  m_tree->scrollTo(index, QAbstractItemView::PositionAtCenter);
  m_tree->viewport()->update();
  if (takeFocus) {
    m_tree->setFocus();
  }
  return true;
}

QString MediaTreeWidget::currentPath() const {
  return m_tree->currentIndex().data(MediaTreeModel::FullPathRole).toString();
}

void MediaTreeWidget::setDeleteConfirmation(DeleteConfirmation confirmation) {
  m_deleteConfirmation = std::move(confirmation);
}

bool MediaTreeWidget::confirmDelete(const QString &path) {
  const QString name = QFileInfo(path).fileName();
  const auto ask = [&](const QString &title, const QString &question) {
    return CommonUi::askConfirmation(this, title, question, QStringLiteral("Delete"),
                                     /*destructive=*/true);
  };

  // A folder takes everything inside it, so it is confirmed twice; a single
  // file only once. A "no" on any prompt keeps the target.
  const int prompts = QFileInfo(path).isDir() ? 2 : 1;

  if (m_deleteConfirmation) {
    for (int prompt = 0; prompt < prompts; ++prompt) {
      if (!m_deleteConfirmation(path)) {
        return false;
      }
    }
    return true;
  }
  if (!ask(QStringLiteral("Delete file"), QStringLiteral("Permanently delete \"%1\"?").arg(name))) {
    return false;
  }
  if (prompts < 2) {
    return true;
  }
  return ask(QStringLiteral("Confirm permanent deletion"),
             QStringLiteral("\"%1\" and everything inside it will be removed from disk. This "
                            "cannot be undone.\n\nDelete it for good?")
                 .arg(name));
}

QString MediaTreeWidget::pathToFocusAfterDeleting(const QModelIndex &deleted) const {
  if (!deleted.isValid()) {
    return {};
  }

  const QModelIndex parent = deleted.parent();

  QModelIndex next = firstRowAfter(m_model, parent, deleted.row() + 1, /*wantMedia=*/true);
  if (!next.isValid()) {
    next = firstRowAfter(m_model, parent, deleted.row() + 1, /*wantMedia=*/false);
  }

  // The folder itself is the next step once it has no file left, so continue
  // after it and climb while a level has nothing after it.
  for (QModelIndex folder = parent; !next.isValid() && folder.isValid();
       folder = folder.parent()) {
    const QModelIndex grandParent = folder.parent();
    next = firstRowAfter(m_model, grandParent, folder.row() + 1, /*wantMedia=*/false);
    if (!next.isValid()) {
      next = firstRowAfter(m_model, grandParent, folder.row() + 1, /*wantMedia=*/true);
    }
  }

  if (next.isValid()) {
    return next.data(MediaTreeModel::FullPathRole).toString();
  }
  return parent.isValid() ? parent.data(MediaTreeModel::FullPathRole).toString() : QString();
}

QStringList MediaTreeWidget::expandedFolderPaths() const {
  QStringList paths;
  const std::function<void(const QModelIndex &)> visit = [&](const QModelIndex &parent) {
    const int count = m_model->rowCount(parent);
    for (int row = 0; row < count; ++row) {
      const QModelIndex index = m_model->index(row, 0, parent);
      if (index.data(MediaTreeModel::IsMediaRole).toBool() || !m_tree->isExpanded(index)) {
        continue;
      }
      paths.append(index.data(MediaTreeModel::FullPathRole).toString());
      visit(index);
    }
  };
  visit(QModelIndex());
  return paths;
}

void MediaTreeWidget::restoreExpandedFolders(const QStringList &paths) {
  for (const QString &path : paths) {
    const QModelIndex index = m_model->indexForPath(path);
    if (index.isValid()) {
      m_tree->setExpanded(index, true);
    }
  }
}

bool MediaTreeWidget::deleteFile(const QString &path) {
  if (path.isEmpty() || !QFileInfo(path).isFile()) {
    return false;
  }
  if (!confirmDelete(path)) {
    return false;
  }

  // Where to land and which folders to keep open have to be read while the
  // row still exists: the rebuild drops both.
  const QString nextPath = pathToFocusAfterDeleting(m_model->indexForPath(path));
  const QStringList expanded = expandedFolderPaths();

  if (!QFile::remove(path)) {
    return false;
  }
  m_model->refresh();
  restoreExpandedFolders(expanded);
  if (!nextPath.isEmpty()) {
    focusPath(nextPath);
  }
  emit fileDeleted(path);
  return true;
}

bool MediaTreeWidget::deleteCurrentFile() {
  const QModelIndex index = m_tree->currentIndex();
  if (index.data(MediaTreeModel::IsMediaRole).toBool()) {
    return deleteFile(index.data(MediaTreeModel::FullPathRole).toString());
  }
  return false;
}

void MediaTreeWidget::checkIncompleteFiles() {
  if (m_model->checkIncompleteFiles()) {
    m_tree->viewport()->update();
  }
}

QStringList MediaTreeWidget::incompleteFilePaths() const {
  return m_model->incompleteFilePaths();
}

void MediaTreeWidget::activateIndex(const QModelIndex &index) {
  if (!index.isValid()) {
    return;
  }
  const QString path = index.data(MediaTreeModel::FullPathRole).toString();
  if (path.isEmpty()) {
    return;
  }
  if (!index.data(MediaTreeModel::IsMediaRole).toBool()) {
    m_tree->setExpanded(index, !m_tree->isExpanded(index));
    return;
  }
  setLastPlayedPath(path);
  emit mediaActivated(path);
}

void MediaTreeWidget::showContextMenu(const QPoint &pos) {
  const QModelIndex index = m_tree->indexAt(pos);
  if (!index.isValid()) {
    return;
  }
  const QString fullPath = index.data(MediaTreeModel::FullPathRole).toString();
  if (fullPath.isEmpty()) {
    return;
  }

  CommonUi::ContextMenu::ContextMenuBuilder menu(this);
  menu.addRevealInFileManager(fullPath);
  menu.addCopyPath(fullPath);
  if (index.data(MediaTreeModel::IsMediaRole).toBool()) {
    menu.addSeparator();
    menu.addAction(
        CommonUi::Icons::remove(), QStringLiteral("Delete permanently"),
        [this, fullPath]() { deleteFile(fullPath); }, QKeySequence(Qt::Key_Delete));
  }
  menu.exec(m_tree->viewport()->mapToGlobal(pos));
}

bool MediaTreeWidget::eventFilter(QObject *obj, QEvent *event) {
  if ((obj == m_tree || obj == m_tree->viewport()) && event->type() == QEvent::MouseButtonRelease) {
    auto *mouse = static_cast<QMouseEvent *>(event);
    if (mouse->button() == Qt::MiddleButton) {
      const QModelIndex index = m_tree->indexAt(mouse->position().toPoint());
      const QString path = index.data(MediaTreeModel::FullPathRole).toString();
      if (!path.isEmpty()) {
        CommonUi::ShellActions::revealInFileManager(path);
        return true;
      }
    }
  }

  if ((obj == m_tree || obj == m_tree->viewport()) && event->type() == QEvent::KeyPress) {
    auto *key = static_cast<QKeyEvent *>(event);
    if (key->key() == Qt::Key_Delete) {
      return deleteCurrentFile();
    }
    if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
      activateIndex(m_tree->currentIndex());
      return true;
    }
    if (key->key() == Qt::Key_Space) {
      const QString path = currentPath();
      if (!path.isEmpty()) {
        CommonUi::ShellActions::revealInFileManager(path);
        return true;
      }
    }
  }
  return QWidget::eventFilter(obj, event);
}
