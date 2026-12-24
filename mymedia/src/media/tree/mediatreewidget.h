#pragma once

#include <common-qt/thumbnail_manager.h>
#include <QHash>
#include <QTreeView>
#include <QWidget>

#include <functional>

class MediaTreeDelegate;
class MediaTreeModel;
namespace CommonUi {
class SearchHighlighter;
}
using ThumbnailManager = CommonUi::ThumbnailManager;

/// Tree view whose folders expand/collapse on a single click. Files keep the
/// hover/selection behaviour of QTreeView; activation is handled by
/// MediaTreeWidget, so nothing happens here for them.
class MediaTreeView : public QTreeView {
  Q_OBJECT
public:
  explicit MediaTreeView(QWidget *parent = nullptr);

protected:
  void mousePressEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;
};

/// File navigator over the marked media folders, shared by the Media & History
/// tab and the Watchlist popup: one-click folder toggling, context menu with
/// reveal/copy/delete and the play-icon mark for the last played file.
class MediaTreeWidget : public QWidget {
  Q_OBJECT
public:
  /// Asked before a permanent delete; a false answer keeps the target. A media
  /// file asks once, a folder twice (it takes everything inside it), and the
  /// deletion happens only when every answer says yes. The default shows one
  /// confirmation dialog for a file and two for a folder. Tests replace it.
  using DeleteConfirmation = std::function<bool(const QString &path)>;

  explicit MediaTreeWidget(ThumbnailManager *thumbMgr, QWidget *parent = nullptr);

  QTreeView *treeView() const { return m_tree; }
  MediaTreeModel *model() const { return m_model; }

  void setRootFolders(const QList<QString> &folders);
  /// Optional labels for the direct children of marked folders (full path ->
  /// name). Paths, sorting and deletion are untouched.
  void setChildDisplayNames(const QHash<QString, QString> &namesByPath);
  QStringList topLevelChildPaths() const;
  void setFilter(const QString &query);
  void setSeeAllFilesInFolder(bool enabled);
  void setSearchHighlighter(const CommonUi::SearchHighlighter *highlighter);

  /// Marks the media file mpv played last; it is drawn with a play icon and
  /// the accent colour while it still exists in the tree.
  void setLastPlayedPath(const QString &path);
  QString lastPlayedPath() const;

  /// Expands the path's ancestors, selects and scrolls to it. When the path
  /// itself is not in the tree (deleted file, renamed folder) the nearest
  /// ancestor the tree knows is selected instead. `takeFocus` is false for
  /// callers that mirror another view's selection and must leave the keyboard
  /// focus where it is.
  bool focusPath(const QString &path, bool takeFocus = true);

  QString currentPath() const;

  void setDeleteConfirmation(DeleteConfirmation confirmation);
  /// Permanently deletes the media file `path` after confirmation. Returns
  /// whether it was removed; on success the tree is rebuilt, keeps its expanded
  /// folders and moves the focus to the next file, or to the next folder when
  /// the folder has no file left.
  bool deleteFile(const QString &path);
  bool deleteCurrentFile();

  void checkIncompleteFiles();
  QStringList incompleteFilePaths() const;

signals:
  void mediaActivated(const QString &path);
  void fileDeleted(const QString &path);

protected:
  bool eventFilter(QObject *obj, QEvent *event) override;

private:
  void activateIndex(const QModelIndex &index);
  void showContextMenu(const QPoint &pos);
  bool confirmDelete(const QString &path);
  /// Where to land once `deleted` is gone: the next file below it in the same
  /// folder, else the next folder in sorted order (climbing past empty
  /// levels), else the folder that held it. Empty when nothing is left.
  QString pathToFocusAfterDeleting(const QModelIndex &deleted) const;
  QStringList expandedFolderPaths() const;
  void restoreExpandedFolders(const QStringList &paths);

  ThumbnailManager *m_thumbMgr;
  MediaTreeView *m_tree = nullptr;
  MediaTreeDelegate *m_delegate = nullptr;
  MediaTreeModel *m_model = nullptr;
  DeleteConfirmation m_deleteConfirmation;
};
