#include "common-qt/lazy_file_tree_widget.h"
#include "common-qt/tree_utils.h"

#include <common-qt/dialog_helpers.h>
#include <common-qt/qt_queued_callable.h>
#include <common-qt/text_utils.h>
#include <common-qt/widgets.h>

#include <QFileInfo>
#include <QHeaderView>
#include <QPointer>

#include <filesystem>

namespace CommonUi {

namespace {

/// Recursive total of the regular files below `root`. Symlinked folders are not
/// followed, so a link cycle cannot hang the scan.
qint64 directorySize(const QString &root, const std::atomic_bool &cancelled) {
  namespace fs = std::filesystem;
  qint64 total = 0;
  std::error_code error;
  fs::recursive_directory_iterator it(fs::path(root.toStdString()),
                                      fs::directory_options::skip_permission_denied, error);
  const fs::recursive_directory_iterator end;
  while (!error && it != end) {
    if (cancelled.load()) {
      return -1;
    }
    std::error_code entryError;
    if (it->is_regular_file(entryError) && !entryError) {
      const auto size = it->file_size(entryError);
      if (!entryError) {
        total += static_cast<qint64>(size);
      }
    }
    it.increment(error);
  }
  return total;
}

class FileTreeItem final : public QTreeWidgetItem {
public:
  using QTreeWidgetItem::QTreeWidgetItem;

  void setSizeBytes(qint64 bytes) { m_sizeBytes = bytes; }

  bool operator<(const QTreeWidgetItem &other) const override {
    const QTreeWidget *tree = treeWidget();
    const int column = tree ? tree->sortColumn() : 0;
    const Qt::SortOrder order =
        (tree && tree->header()) ? tree->header()->sortIndicatorOrder() : Qt::AscendingOrder;

    if (column == 1) {
      const auto *otherItem = dynamic_cast<const FileTreeItem *>(&other);
      const qint64 lhsSize = m_sizeBytes;
      const qint64 rhsSize = otherItem ? otherItem->m_sizeBytes : -1;
      const bool lhsKnown = lhsSize >= 0;
      const bool rhsKnown = rhsSize >= 0;
      if (lhsKnown != rhsKnown) {
        // Keep pending directory sizes after known sizes in both directions.
        return order == Qt::AscendingOrder ? lhsKnown : rhsKnown;
      }
      if (lhsKnown && lhsSize != rhsSize) {
        return lhsSize < rhsSize;
      }
      const int nameCmp = text(0).compare(other.text(0), Qt::CaseInsensitive);
      return order == Qt::AscendingOrder ? nameCmp < 0 : nameCmp > 0;
    }

    const bool lhsIsDir = data(0, LazyFileTreeWidget::IsDirRole).toBool();
    const bool rhsIsDir = other.data(0, LazyFileTreeWidget::IsDirRole).toBool();
    if (lhsIsDir != rhsIsDir) {
      // Keep directories grouped before files in both Name sort directions.
      return order == Qt::AscendingOrder ? lhsIsDir : rhsIsDir;
    }
    return text(0).compare(other.text(0), Qt::CaseInsensitive) < 0;
  }

private:
  qint64 m_sizeBytes = -1;
};

} // namespace

LazyFileTreeWidget::LazyFileTreeWidget(QWidget *parent) : QTreeWidget(parent) {
  setHeaderHidden(true);
  setExpandsOnDoubleClick(false);
  setContextMenuPolicy(Qt::CustomContextMenu);
  setUniformRowHeights(true);
  setSelectionMode(QAbstractItemView::SingleSelection);
  setAllColumnsShowFocus(true);

  connect(this, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem *item) {
    if (item && !item->data(0, LoadedRole).toBool()) {
      ensureLoaded(item);
    }
  });
  connect(this, &QTreeWidget::itemChanged, this, [this](QTreeWidgetItem *item, int column) {
    if (m_populating || column != 0 || !item) {
      return;
    }
    const QString path = item->data(0, PathRole).toString();
    if (path.isEmpty()) {
      return;
    }
    const bool checked = item->checkState(0) == Qt::Checked;
    if (checked) {
      m_uncheckedPaths.remove(path);
    } else {
      m_uncheckedPaths.insert(path);
    }
    refreshStyles();
    emit pathChecked(path, checked);
  });
  connect(this, &QTreeWidget::currentItemChanged, this,
          [this](QTreeWidgetItem *current, QTreeWidgetItem *) {
            emit currentPathChanged(current ? current->data(0, PathRole).toString() : QString());
          });
  connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
    QTreeWidgetItem *item = itemAt(pos);
    if (!item) {
      return;
    }
    const QString path = item->data(0, PathRole).toString();
    if (!path.isEmpty()) {
      emit contextMenuRequested(path, viewport()->mapToGlobal(pos));
    }
  });
  // QHeaderView already flips the sort indicator on click when the indicator
  // is shown and sections are clickable, so react to sortIndicatorChanged
  // instead of toggling a second time in sectionClicked.
  const auto lastSortSection = std::make_shared<int>(0);
  connect(header(), &QHeaderView::sortIndicatorChanged, this,
          [this, lastSortSection](int column, Qt::SortOrder order) {
            if (column != 0 && column != 1) {
              return;
            }
            const bool sectionChanged = (*lastSortSection != column);
            *lastSortSection = column;
            if (!m_sizesVisible) {
              return;
            }
            if (sectionChanged) {
              const Qt::SortOrder preferredOrder =
                  (column == 1) ? Qt::DescendingOrder : Qt::AscendingOrder;
              if (order != preferredOrder) {
                order = preferredOrder;
                const QSignalBlocker blocker(header());
                header()->setSortIndicator(column, order);
              }
            }
            sortItems(column, order);
          });
}

LazyFileTreeWidget::~LazyFileTreeWidget() {
  if (m_sizeCancel) {
    m_sizeCancel->store(true);
  }
  if (m_sizePool) {
    m_sizePool->clear();
    m_sizePool->waitForDone();
  }
}

void LazyFileTreeWidget::setSizesVisible(bool visible) {
  if (m_sizesVisible == visible) {
    return;
  }
  m_sizesVisible = visible;
  m_populating = true;
  if (visible) {
    setColumnCount(2);
    setHeaderHidden(false);
    setHeaderLabels({tr("Name"), tr("Size")});
    header()->setSectionResizeMode(0, QHeaderView::Stretch);
    header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    header()->setStretchLastSection(false);
    header()->setSectionsClickable(true);
    header()->setSortIndicatorShown(true);
    header()->setSortIndicator(0, Qt::AscendingOrder);
  } else {
    header()->setSortIndicatorShown(false);
    header()->setSectionsClickable(false);
    header()->setSortIndicator(0, Qt::AscendingOrder);
    setHeaderHidden(true);
    setColumnCount(1);
  }
  m_populating = false;
  requestSizes();
  sortItems(header()->sortIndicatorSection(), header()->sortIndicatorOrder());
}

void LazyFileTreeWidget::requestSizes() {
  if (!m_sizesVisible) {
    return;
  }
  const std::function<void(QTreeWidgetItem *)> visit = [&](QTreeWidgetItem *parent) {
    const int count = parent ? parent->childCount() : topLevelItemCount();
    for (int row = 0; row < count; ++row) {
      QTreeWidgetItem *item = parent ? parent->child(row) : topLevelItem(row);
      requestSize(item);
      visit(item);
    }
  };
  visit(nullptr);
}

void LazyFileTreeWidget::requestSize(QTreeWidgetItem *item) {
  if (!m_sizesVisible || !item) {
    return;
  }
  const QString path = item->data(0, PathRole).toString();
  if (path.isEmpty()) {
    return;
  }
  if (m_sizes.contains(path)) {
    applySize(item, m_sizes.value(path));
    return;
  }
  if (m_sizeRequests.contains(path)) {
    return;
  }
  if (!item->data(0, IsDirRole).toBool()) {
    const qint64 bytes = QFileInfo(path).size();
    m_sizes.insert(path, bytes);
    applySize(item, bytes);
    return;
  }

  if (!m_sizePool) {
    m_sizePool = new QThreadPool(this);
    m_sizePool->setMaxThreadCount(1);
  }
  if (!m_sizeCancel) {
    m_sizeCancel = std::make_shared<std::atomic_bool>(false);
  }
  m_sizeRequests.insert(path);
  const auto cancelled = m_sizeCancel;
  QPointer<LazyFileTreeWidget> self(this);
  m_sizePool->start(QRunnable::create(detail::QtQueuedCallable{[self, path, cancelled]() {
    const qint64 bytes = directorySize(path, *cancelled);
    if (bytes < 0 || !qApp) {
      return;
    }
    // qApp outlives the widget, so the delivery survives a destroyed tree; the
    // QPointer drops the result.
    QMetaObject::invokeMethod(
        qApp, detail::QtQueuedCallable{[self, path, bytes]() {
          if (!self) {
            return;
          }
          self->m_sizeRequests.remove(path);
          self->m_sizes.insert(path, bytes);
          QTreeWidgetItem *row = self->itemForPath(path);
          if (row) {
            self->applySize(row, bytes);
            if (self->m_sizesVisible && self->header()->sortIndicatorSection() == 1) {
              const Qt::SortOrder order = self->header()->sortIndicatorOrder();
              if (QTreeWidgetItem *parent = row->parent()) {
                parent->sortChildren(1, order);
              } else {
                self->sortItems(1, order);
              }
            }
          }
        }},
        Qt::QueuedConnection);
  }}));
}

void LazyFileTreeWidget::applySize(QTreeWidgetItem *item, qint64 bytes) {
  if (!m_sizesVisible || !item) {
    return;
  }
  if (auto *fileItem = dynamic_cast<FileTreeItem *>(item)) {
    fileItem->setSizeBytes(bytes);
  }
  item->setText(1, Text::compactSize(bytes));
  item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
}

void LazyFileTreeWidget::setRootPaths(const QStringList &roots) {
  m_rootPaths.clear();
  for (const QString &root : roots) {
    const QString clean = QDir::cleanPath(root.trimmed());
    if (!clean.isEmpty() && QFileInfo(clean).isDir() && !m_rootPaths.contains(clean)) {
      m_rootPaths.append(clean);
    }
  }
  refresh();
}

void LazyFileTreeWidget::setRootPath(const QString &root) { setRootPaths({root}); }

void LazyFileTreeWidget::refresh() {
  const QStringList expanded = expandedPaths();
  const QString current = currentPath();

  m_populating = true;
  const QSignalBlocker blocker(this);
  clear();

  for (const QString &root : m_rootPaths) {
    const QFileInfo info(root);
    const QString name = info.fileName().isEmpty() ? root : info.fileName();
    auto *rootItem = new FileTreeItem(this);
    rootItem->setText(0, name);
    rootItem->setData(0, PathRole, root);
    rootItem->setData(0, IsDirRole, true);
    rootItem->setData(0, LoadedRole, false);
    if (m_filter.isEmpty() || directoryMatchesFilter(root)) {
      populate(rootItem, root);
      rootItem->setExpanded(true);
    }
  }

  m_populating = false;
  restoreExpandedPaths(expanded);
  applyRowStyles();
  requestSizes();
  if (m_sizesVisible) {
    sortItems(header()->sortIndicatorSection(), header()->sortIndicatorOrder());
  }
  if (!current.isEmpty()) {
    focusPath(current, true);
  }
}

bool LazyFileTreeWidget::focusPath(const QString &path, bool select) {
  const QString target = path.trimmed();
  if (target.isEmpty() || m_rootPaths.isEmpty()) {
    return false;
  }

  // Walk down from the matching root, loading each directory on the way. The
  // recorded path may be gone: then the nearest ancestor the tree knows wins.
  QTreeWidgetItem *item = nullptr;
  for (QString candidate = target;;) {
    const QString clean = QDir::cleanPath(candidate);
    QString root;
    for (const QString &entry : m_rootPaths) {
      if (clean == entry || clean.startsWith(entry + QLatin1Char('/'))) {
        if (entry.length() > root.length()) {
          root = entry;
        }
      }
    }
    if (!root.isEmpty()) {
      item = findChildByPath(nullptr, root);
      if (item) {
        const QString relative = clean.mid(root.length());
        const QStringList parts = relative.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        for (const QString &part : parts) {
          if (!item->data(0, LoadedRole).toBool()) {
            ensureLoaded(item);
          }
          QTreeWidgetItem *child = nullptr;
          for (int row = 0; row < item->childCount(); ++row) {
            if (item->child(row)->text(0).compare(part, Qt::CaseInsensitive) == 0 ||
                QFileInfo(item->child(row)->data(0, PathRole).toString()).fileName() == part) {
              child = item->child(row);
              break;
            }
          }
          if (!child) {
            break;
          }
          item = child;
        }
        if (item && item->data(0, PathRole).toString() == clean) {
          break;
        }
      }
    }

    const QString parent = QFileInfo(candidate).absolutePath();
    if (parent == candidate || parent.isEmpty() || parent == QLatin1String("/")) {
      return false;
    }
    item = nullptr;
    candidate = parent;
  }

  if (!item) {
    return false;
  }

  for (QTreeWidgetItem *ancestor = item->parent(); ancestor; ancestor = ancestor->parent()) {
    ancestor->setExpanded(true);
    if (!ancestor->data(0, LoadedRole).toBool()) {
      ensureLoaded(ancestor);
    }
  }
  if (item->data(0, IsDirRole).toBool() && item->childCount() > 0) {
    item->setExpanded(true);
  }

  if (select) {
    setCurrentItem(item);
    scrollToItem(item, QAbstractItemView::PositionAtCenter);
    setFocus();
  }
  return true;
}

QString LazyFileTreeWidget::currentPath() const {
  const QTreeWidgetItem *item = currentItem();
  return item ? item->data(0, PathRole).toString() : QString();
}

void LazyFileTreeWidget::setFilter(const QString &query) {
  const QString clean = query.trimmed();
  if (m_filter == clean) {
    return;
  }
  m_filter = clean;
  refresh();
  if (!m_filter.isEmpty()) {
    expandAll();
  }
}

void LazyFileTreeWidget::setSingleClickExpands(bool enabled) {
  m_singleClickExpands = enabled;
}

void LazyFileTreeWidget::setFileDeletionEnabled(bool enabled) {
  m_fileDeletionEnabled = enabled;
}

void LazyFileTreeWidget::setCheckboxesEnabled(bool enabled) {
  if (m_checkboxesEnabled == enabled) {
    return;
  }
  m_checkboxesEnabled = enabled;
  refresh();
}

QSet<QString> LazyFileTreeWidget::checkedPaths() const {
  QSet<QString> paths;
  if (!m_checkboxesEnabled) {
    return paths;
  }
  const std::function<void(QTreeWidgetItem *)> visit = [&](QTreeWidgetItem *item) {
    const QString path = item->data(0, PathRole).toString();
    if (!path.isEmpty() && item->checkState(0) == Qt::Checked) {
      paths.insert(path);
    }
    for (int row = 0; row < item->childCount(); ++row) {
      visit(item->child(row));
    }
  };
  for (int row = 0; row < topLevelItemCount(); ++row) {
    visit(topLevelItem(row));
  }
  return paths;
}

void LazyFileTreeWidget::setUncheckedPaths(const QSet<QString> &paths) {
  m_uncheckedPaths = paths;
  refreshStyles();
  const std::function<void(QTreeWidgetItem *)> apply = [&](QTreeWidgetItem *item) {
    if (!item->data(0, PathRole).toString().isEmpty()) {
      const QSignalBlocker blocker(this);
      item->setCheckState(0, m_uncheckedPaths.contains(item->data(0, PathRole).toString())
                                ? Qt::Unchecked
                                : Qt::Checked);
    }
    for (int row = 0; row < item->childCount(); ++row) {
      apply(item->child(row));
    }
  };
  for (int row = 0; row < topLevelItemCount(); ++row) {
    apply(topLevelItem(row));
  }
  applyRowStyles();
}

void LazyFileTreeWidget::setPathChecked(const QString &path, bool checked) {
  const QString clean = QDir::cleanPath(path);
  const std::function<void(QTreeWidgetItem *)> apply = [&](QTreeWidgetItem *item) {
    if (item->data(0, PathRole).toString() == clean) {
      item->setCheckState(0, checked ? Qt::Checked : Qt::Unchecked);
    }
    for (int row = 0; row < item->childCount(); ++row) {
      apply(item->child(row));
    }
  };
  for (int row = 0; row < topLevelItemCount(); ++row) {
    apply(topLevelItem(row));
  }
}

void LazyFileTreeWidget::setPathLabeler(PathLabeler labeler) {
  m_labeler = std::move(labeler);
  refreshStyles();
}

void LazyFileTreeWidget::setPathColorer(PathColorer colorer) {
  m_colorer = std::move(colorer);
  refreshStyles();
}

void LazyFileTreeWidget::refreshStyles() {
  m_populating = true;
  applyRowStyles();
  m_populating = false;
}

void LazyFileTreeWidget::setDeleteConfirmation(DeleteConfirmation confirmation) {
  m_deleteConfirmation = std::move(confirmation);
}

bool LazyFileTreeWidget::deleteFile(const QString &path) {
  const QString clean = QDir::cleanPath(path.trimmed());
  if (clean.isEmpty() || !QFileInfo(clean).isFile()) {
    return false;
  }
  if (!confirmDelete(clean)) {
    return false;
  }

  QTreeWidgetItem *item = itemForPath(clean);
  const QString nextPath = item ? pathToFocusAfterDeleting(item) : QString();
  const QStringList expanded = expandedPaths();

  if (!QFile::remove(clean)) {
    return false;
  }

  refresh();
  restoreExpandedPaths(expanded);
  if (!nextPath.isEmpty()) {
    focusPath(nextPath);
  }
  emit fileDeleted(clean);
  return true;
}

bool LazyFileTreeWidget::deleteSelectedFile() {
  const QTreeWidgetItem *item = currentItem();
  if (!item || item->data(0, IsDirRole).toBool()) {
    return false;
  }
  return deleteFile(item->data(0, PathRole).toString());
}

void LazyFileTreeWidget::populate(QTreeWidgetItem *parent, const QString &dirPath) {
  const QSignalBlocker blocker(this);
  while (parent->childCount() > 0) {
    delete parent->takeChild(0);
  }

  for (const DirectoryEntry &entry : TreeUtils::readDirectoryEntries(dirPath)) {
    if (!m_filter.isEmpty() && !entry.name.toCaseFolded().contains(m_filter.toCaseFolded()) &&
        !(entry.isDir && directoryMatchesFilter(entry.path))) {
      continue;
    }

    auto *item = new FileTreeItem(parent);
    item->setText(0, m_labeler ? m_labeler(entry.path, entry.isDir) : entry.name);
    item->setData(0, PathRole, entry.path);
    item->setData(0, IsDirRole, entry.isDir);
    item->setData(0, LoadedRole, !entry.isDir);
    applyItemState(item);

    if (entry.isDir) {
      // One placeholder so the disclosure indicator appears; expanding
      // replaces it with the real listing.
      auto *placeholder = new FileTreeItem(item);
      placeholder->setData(0, PathRole, QString());
      placeholder->setFlags(Qt::ItemIsEnabled);
    }
  }

  parent->setData(0, LoadedRole, true);
  if (!m_filter.isEmpty()) {
    parent->setExpanded(true);
  }
  // Rows this expansion revealed get their size as soon as they exist.
  requestSizes();
  if (m_sizesVisible) {
    parent->sortChildren(header()->sortIndicatorSection(), header()->sortIndicatorOrder());
  }
}

void LazyFileTreeWidget::ensureLoaded(QTreeWidgetItem *item) {
  if (!item || item->data(0, LoadedRole).toBool()) {
    return;
  }
  const QString path = item->data(0, PathRole).toString();
  if (path.isEmpty() || !QFileInfo(path).isDir()) {
    item->setData(0, LoadedRole, true);
    return;
  }
  populate(item, path);
}

QTreeWidgetItem *LazyFileTreeWidget::findChildByPath(QTreeWidgetItem *parent,
                                                     const QString &path) const {
  if (!parent) {
    for (int row = 0; row < topLevelItemCount(); ++row) {
      if (topLevelItem(row)->data(0, PathRole).toString() == path) {
        return topLevelItem(row);
      }
    }
    return nullptr;
  }
  for (int row = 0; row < parent->childCount(); ++row) {
    if (parent->child(row)->data(0, PathRole).toString() == path) {
      return parent->child(row);
    }
  }
  return nullptr;
}

QTreeWidgetItem *LazyFileTreeWidget::itemForPath(const QString &path) const {
  const QString clean = QDir::cleanPath(path);
  const std::function<QTreeWidgetItem *(QTreeWidgetItem *)> search =
      [&](QTreeWidgetItem *parent) -> QTreeWidgetItem * {
    const int count = parent ? parent->childCount() : topLevelItemCount();
    for (int row = 0; row < count; ++row) {
      QTreeWidgetItem *item = parent ? parent->child(row) : topLevelItem(row);
      if (item->data(0, PathRole).toString() == clean) {
        return item;
      }
      if (QTreeWidgetItem *found = search(item)) {
        return found;
      }
    }
    return nullptr;
  };
  return search(nullptr);
}

QStringList LazyFileTreeWidget::expandedPaths() const {
  QStringList paths;
  const std::function<void(QTreeWidgetItem *)> visit = [&](QTreeWidgetItem *parent) {
    const int count = parent ? parent->childCount() : topLevelItemCount();
    for (int row = 0; row < count; ++row) {
      QTreeWidgetItem *item = parent ? parent->child(row) : topLevelItem(row);
      if (item->data(0, IsDirRole).toBool() && item->isExpanded()) {
        const QString path = item->data(0, PathRole).toString();
        if (!path.isEmpty()) {
          paths.append(path);
        }
      }
      visit(item);
    }
  };
  visit(nullptr);
  return paths;
}

void LazyFileTreeWidget::restoreExpandedPaths(const QStringList &paths) {
  for (const QString &path : paths) {
    focusPath(path, false);
  }
}

bool LazyFileTreeWidget::toggleFolder(QTreeWidgetItem *item) {
  if (!item || !item->data(0, IsDirRole).toBool()) {
    return false;
  }
  item->setExpanded(!item->isExpanded());
  return true;
}

bool LazyFileTreeWidget::confirmDelete(const QString &path) {
  const QString name = QFileInfo(path).fileName();
  if (m_deleteConfirmation) {
    return m_deleteConfirmation(path);
  }
  return askConfirmation(this, QStringLiteral("Delete file"),
                         QStringLiteral("Permanently delete \"%1\"?").arg(name),
                         QStringLiteral("Delete"), /*destructive=*/true);
}

QString LazyFileTreeWidget::pathToFocusAfterDeleting(QTreeWidgetItem *deleted) const {
  if (!deleted) {
    return {};
  }
  QTreeWidgetItem *parent = deleted->parent();
  const int count = parent ? parent->childCount() : topLevelItemCount();
  const auto childAt = [parent, this](int row) {
    return parent ? parent->child(row) : topLevelItem(row);
  };
  const auto rowOf = [this](QTreeWidgetItem *item) {
    QTreeWidgetItem *owner = item->parent();
    return owner ? owner->indexOfChild(item) : indexOfTopLevelItem(item);
  };

  for (int row = rowOf(deleted) + 1; row < count; ++row) {
    QTreeWidgetItem *sibling = childAt(row);
    if (!sibling->data(0, IsDirRole).toBool()) {
      return sibling->data(0, PathRole).toString();
    }
  }
  for (int row = rowOf(deleted) + 1; row < count; ++row) {
    QTreeWidgetItem *sibling = childAt(row);
    if (sibling->data(0, IsDirRole).toBool()) {
      return sibling->data(0, PathRole).toString();
    }
  }

  // Nothing after it on this level: continue after the containing folder.
  for (QTreeWidgetItem *folder = parent; folder; folder = folder->parent()) {
    QTreeWidgetItem *grandParent = folder->parent();
    const int folderCount = grandParent ? grandParent->childCount() : topLevelItemCount();
    for (int row = rowOf(folder) + 1; row < folderCount; ++row) {
      QTreeWidgetItem *sibling = grandParent ? grandParent->child(row) : topLevelItem(row);
      if (sibling->data(0, IsDirRole).toBool()) {
        return sibling->data(0, PathRole).toString();
      }
    }
  }

  return parent ? parent->data(0, PathRole).toString() : QString();
}

void LazyFileTreeWidget::applyItemState(QTreeWidgetItem *item) {
  if (!item) {
    return;
  }
  if (m_checkboxesEnabled) {
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(0, m_uncheckedPaths.contains(item->data(0, PathRole).toString())
                               ? Qt::Unchecked
                               : Qt::Checked);
  } else {
    item->setFlags(item->flags() & ~Qt::ItemIsUserCheckable);
  }
}

void LazyFileTreeWidget::applyRowStyles() {
  const std::function<void(QTreeWidgetItem *)> visit = [&](QTreeWidgetItem *parent) {
    const int count = parent ? parent->childCount() : topLevelItemCount();
    for (int row = 0; row < count; ++row) {
      QTreeWidgetItem *item = parent ? parent->child(row) : topLevelItem(row);
      const QString path = item->data(0, PathRole).toString();
      if (path.isEmpty()) {
        visit(item);
        continue;
      }
      const bool isDir = item->data(0, IsDirRole).toBool();
      const bool checked =
          !m_checkboxesEnabled || item->checkState(0) == Qt::Checked;
      item->setText(0, m_labeler ? m_labeler(path, isDir) : QFileInfo(path).fileName());
      if (m_colorer) {
        item->setForeground(0, m_colorer(path, isDir, checked));
      }
      applyItemState(item);
      visit(item);
    }
  };
  visit(nullptr);
}

bool LazyFileTreeWidget::directoryMatchesFilter(const QString &dirPath) const {
  if (m_filter.isEmpty()) {
    return true;
  }
  const QString needle = m_filter.toCaseFolded();
  QDirIterator it(dirPath,
                  QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks,
                  QDirIterator::Subdirectories);
  while (it.hasNext()) {
    it.next();
    if (it.fileName().toCaseFolded().contains(needle)) {
      return true;
    }
  }
  return false;
}

void LazyFileTreeWidget::mousePressEvent(QMouseEvent *event) {
  const bool leftPress = event->button() == Qt::LeftButton;
  QTreeWidgetItem *index = nullptr;
  bool wasExpanded = false;
  if (leftPress) {
    index = itemAt(event->position().toPoint());
    wasExpanded = index && index->isExpanded();
  }

  QTreeWidget::mousePressEvent(event);

  if (!m_singleClickExpands || !index || !index->data(0, IsDirRole).toBool()) {
    return;
  }
  // The disclosure indicator may have toggled the row in the base handler.
  if (index->isExpanded() == wasExpanded) {
    index->setExpanded(!wasExpanded);
  }
}

void LazyFileTreeWidget::mouseDoubleClickEvent(QMouseEvent *event) {
  QTreeWidgetItem *index =
      event->button() == Qt::LeftButton ? itemAt(event->position().toPoint()) : nullptr;
  QTreeWidget::mouseDoubleClickEvent(event);

  if (!index) {
    return;
  }
  if (index->data(0, IsDirRole).toBool()) {
    index->setExpanded(!index->isExpanded());
    return;
  }
  const QString path = index->data(0, PathRole).toString();
  if (!path.isEmpty()) {
    emit fileActivated(path);
  }
}

void LazyFileTreeWidget::keyPressEvent(QKeyEvent *event) {
  QTreeWidgetItem *item = currentItem();
  if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) {
    if (item) {
      if (item->data(0, IsDirRole).toBool()) {
        item->setExpanded(!item->isExpanded());
      } else {
        const QString path = item->data(0, PathRole).toString();
        if (!path.isEmpty()) {
          emit fileActivated(path);
        }
      }
    }
    return;
  }
  if (event->key() == Qt::Key_Delete) {
    if (m_fileDeletionEnabled && deleteSelectedFile()) {
      return;
    }
  }
  QTreeWidget::keyPressEvent(event);
}

}
