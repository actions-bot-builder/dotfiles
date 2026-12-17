#pragma once

#include <QHash>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QThreadPool>
#include <QTreeWidget>

#include <atomic>
#include <functional>
#include <memory>

namespace CommonUi {

/// Explorer-style file tree with lazy directory loading.
class LazyFileTreeWidget : public QTreeWidget {
  Q_OBJECT

public:
  enum Roles {
    PathRole = Qt::UserRole + 1,
    IsDirRole,
    LoadedRole,
  };

  /// Asked before deleting; a false answer keeps the file.
  using DeleteConfirmation = std::function<bool(const QString &path)>;
  using PathLabeler = std::function<QString(const QString &path, bool isDir)>;
  /// `checked` is the row's checkbox state, or true when checkboxes are off.
  using PathColorer = std::function<QColor(const QString &path, bool isDir, bool checked)>;

  explicit LazyFileTreeWidget(QWidget *parent = nullptr);
  /// Cancels queued size scans and waits briefly for the running one.
  ~LazyFileTreeWidget() override;

  /// Replaces the tree with one top-level row per root. Roots that do not
  /// exist are skipped. The first root is expanded.
  void setRootPaths(const QStringList &roots);
  void setRootPath(const QString &root);
  QStringList rootPaths() const { return m_rootPaths; }

  /// Rebuilds from the same roots, keeping the expanded folders and the
  /// current row when they still exist.
  void refresh();

  /// Expands the ancestors of `path`, reveals it and optionally makes it
  /// current. When the path itself is gone, the nearest ancestor the tree knows
  /// is revealed instead. Returns false when even that is not in the tree.
  bool focusPath(const QString &path, bool select = true);

  /// Absolute path of the current row, empty when nothing is current.
  QString currentPath() const;

  /// Case-insensitive name filter; folders that contain a match stay visible
  /// so the matches can be reached. An empty query shows everything.
  void setFilter(const QString &query);
  QString filter() const { return m_filter; }

  void setSingleClickExpands(bool enabled);
  bool singleClickExpands() const { return m_singleClickExpands; }

  /// Adds a size column: files show their own size, folders the recursive total
  /// of everything inside them. Folder totals are summed on a worker and
  /// delivered when ready; rows loaded by expanding show theirs too.
  void setSizesVisible(bool visible);
  bool sizesVisible() const { return m_sizesVisible; }

  /// Whether Delete permanently deletes the current file. Enabled by default;
  /// read-only hosts such as preview panes turn it off.
  void setFileDeletionEnabled(bool enabled);
  bool fileDeletionEnabled() const { return m_fileDeletionEnabled; }

  /// Adds a checkbox to every row. Checked is the default for rows the host
  /// has not listed in setUncheckedPaths().
  void setCheckboxesEnabled(bool enabled);
  bool checkboxesEnabled() const { return m_checkboxesEnabled; }

  /// Checked rows currently loaded in the tree.
  QSet<QString> checkedPaths() const;
  /// Rows the host marked unchecked, including lazy children not loaded yet.
  QSet<QString> uncheckedPaths() const { return m_uncheckedPaths; }
  void setUncheckedPaths(const QSet<QString> &paths);
  /// Marks one path and every checkbox row it is shown in.
  void setPathChecked(const QString &path, bool checked);

  void setPathLabeler(PathLabeler labeler);
  void setPathColorer(PathColorer colorer);
  /// Re-applies the labeler and colourer to the loaded rows.
  void refreshStyles();

  void setDeleteConfirmation(DeleteConfirmation confirmation);
  /// Permanently deletes an existing file after confirmation and moves focus to
  /// the next file in the folder, else the next folder, else the parent.
  bool deleteFile(const QString &path);
  bool deleteSelectedFile();

signals:
  /// A file was activated (double click or Enter). Folders only expand.
  void fileActivated(const QString &path);
  void pathChecked(const QString &path, bool checked);
  void currentPathChanged(const QString &path);
  void contextMenuRequested(const QString &path, const QPoint &globalPos);
  void fileDeleted(const QString &path);

protected:
  void mousePressEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;

private:
  void populate(QTreeWidgetItem *parent, const QString &dirPath);
  void ensureLoaded(QTreeWidgetItem *item);
  void requestSizes();
  void requestSize(QTreeWidgetItem *item);
  void applySize(QTreeWidgetItem *item, qint64 bytes);
  QTreeWidgetItem *itemForPath(const QString &path) const;
  QTreeWidgetItem *findChildByPath(QTreeWidgetItem *parent, const QString &path) const;
  QStringList expandedPaths() const;
  void restoreExpandedPaths(const QStringList &paths);
  bool toggleFolder(QTreeWidgetItem *item);
  bool confirmDelete(const QString &path);
  QString pathToFocusAfterDeleting(QTreeWidgetItem *deleted) const;
  void applyItemState(QTreeWidgetItem *item);
  void applyRowStyles();
  bool directoryMatchesFilter(const QString &dirPath) const;

  QStringList m_rootPaths;
  QString m_filter;
  bool m_singleClickExpands = true;
  bool m_fileDeletionEnabled = true;
  bool m_checkboxesEnabled = false;
  bool m_populating = false;
  QSet<QString> m_uncheckedPaths;
  DeleteConfirmation m_deleteConfirmation;
  PathLabeler m_labeler;
  PathColorer m_colorer;
  bool m_sizesVisible = false;
  QHash<QString, qint64> m_sizes;
  QSet<QString> m_sizeRequests;
  /// Owned rather than the global pool: the destructor cancels and awaits it.
  QThreadPool *m_sizePool = nullptr;
  std::shared_ptr<std::atomic_bool> m_sizeCancel;
};

}