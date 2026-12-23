// SPDX-License-Identifier: GPL-3.0-or-later
#include "trashviewerdialog.h"

#include "rclonetrash.h"

#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QPushButton>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

TrashViewerDialog::TrashViewerDialog(const RootsConfig &config,
                                     int initialRootIndex, QWidget *parent)
    : QDialog(parent) {
  setWindowTitle(QStringLiteral("Cloud Trash Viewer"));
  setMinimumSize(760, 420);

  int initialComboIndex = 0;
  for (int rootIndex = 0; rootIndex < config.roots.size(); ++rootIndex) {
    const SyncRoot &root = config.roots.at(rootIndex);
    if (RcloneTrash::remoteName(RcloneTrash::targetForRoot(root)).isEmpty() &&
        root.remoteRoot.trimmed().isEmpty()) {
      continue;
    }
    m_roots.append(root);
    if (rootIndex == initialRootIndex) {
      initialComboIndex = m_roots.size() - 1;
    }
  }

  auto *layout = new QVBoxLayout(this);
  auto *controls = new QHBoxLayout();
  auto *remoteLabel = new QLabel(QStringLiteral("Remote:"), this);
  m_remoteCombo = new QComboBox(this);
  m_remoteCombo->setObjectName(QStringLiteral("remoteCombo"));
  m_refreshButton = new QPushButton(QIcon::fromTheme(
                                        QStringLiteral("view-refresh")),
                                    QStringLiteral("Refresh"), this);
  m_refreshButton->setObjectName(QStringLiteral("refreshButton"));
  m_webButton = new QPushButton(
      QIcon::fromTheme(QStringLiteral("internet-web-browser")),
      QStringLiteral("Open web client"), this);
  m_webButton->setObjectName(QStringLiteral("webButton"));
  controls->addWidget(remoteLabel);
  controls->addWidget(m_remoteCombo, 1);
  controls->addWidget(m_refreshButton);
  controls->addWidget(m_webButton);
  layout->addLayout(controls);

  auto *filterRow = new QHBoxLayout();
  auto *filterLabel = new QLabel(QStringLiteral("Filter:"), this);
  m_searchEdit = new QLineEdit(this);
  m_searchEdit->setObjectName(QStringLiteral("trashFilter"));
  m_searchEdit->setClearButtonEnabled(true);
  m_searchEdit->setPlaceholderText(
      QStringLiteral("Filter by path or file name"));
  filterRow->addWidget(filterLabel);
  filterRow->addWidget(m_searchEdit, 1);
  layout->addLayout(filterRow);

  m_statusLabel = new QLabel(this);
  m_statusLabel->setObjectName(QStringLiteral("statusLabel"));
  m_statusLabel->setWordWrap(true);
  m_statusLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(m_statusLabel);

  m_tree = new QTreeWidget(this);
  m_tree->setObjectName(QStringLiteral("trashTree"));
  m_tree->setColumnCount(5);
  m_tree->setHeaderLabels({QStringLiteral("Name"), QStringLiteral("Type"),
                           QStringLiteral("Path / location"),
                           QStringLiteral("Size"), QStringLiteral("Date")});
  m_tree->setRootIsDecorated(false);
  m_tree->setAlternatingRowColors(true);
  m_tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
  m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
  m_tree->header()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
  m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
  m_tree->header()->setSectionResizeMode(2, QHeaderView::Stretch);
  m_tree->header()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
  m_tree->header()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
  layout->addWidget(m_tree, 1);

  for (const SyncRoot &root : m_roots) {
    const RcloneTrash::RemoteTarget target =
        RcloneTrash::targetForRoot(root);
    const QString remote = RcloneTrash::remoteName(target);
    const QString detail = !target.remoteRoot.isEmpty()
                               ? target.remoteRoot
                               : root.path;
    m_remoteCombo->addItem(QStringLiteral("%1 — %2").arg(remote, detail));
  }

  if (!m_roots.isEmpty()) {
    m_remoteCombo->setCurrentIndex(initialComboIndex);
  }
  connect(m_remoteCombo, qOverload<int>(&QComboBox::currentIndexChanged), this,
          [this](int) { refresh(); });
  connect(m_refreshButton, &QPushButton::clicked, this,
          [this]() { refresh(); });
  connect(m_webButton, &QPushButton::clicked, this,
          [this]() { openWebClient(); });
  connect(m_searchEdit, &QLineEdit::textChanged, this,
          [this](const QString &) { applyFilter(); });
  connect(m_tree, &QTreeWidget::customContextMenuRequested, this,
          [this](const QPoint &position) { showContextMenu(position); });

  if (!m_roots.isEmpty()) {
    refresh();
  } else {
    m_statusLabel->setText(QStringLiteral("No configured remotes."));
  }
}

void TrashViewerDialog::refresh() {
  m_tree->clear();
  m_items.clear();
  m_operationNotice.clear();
  m_notice.clear();
  const int index = m_remoteCombo->currentIndex();
  if (index < 0 || index >= m_roots.size()) {
    m_statusLabel->setText(QStringLiteral("No configured remotes."));
    m_webButton->setEnabled(false);
    return;
  }

  const RcloneTrash::RemoteTarget target =
      RcloneTrash::targetForRoot(m_roots.at(index));
  const bool hasWebUrl = !target.webUrl.trimmed().isEmpty();
  m_webButton->setEnabled(hasWebUrl);
  m_webButton->setToolTip(hasWebUrl ? target.webUrl
                                    : QStringLiteral("No web URL is configured "
                                                     "for this remote."));

  m_statusLabel->setText(QStringLiteral("Loading trash metadata…"));
  QApplication::processEvents();
  QApplication::setOverrideCursor(Qt::WaitCursor);
  const RcloneTrashResult result = RcloneTrash::list(target);
  QApplication::restoreOverrideCursor();

  if (!result.error.isEmpty()) {
    m_statusLabel->setText(QStringLiteral("Error: %1").arg(result.error));
    return;
  }

  m_items = result.items;
  m_notice = result.notice;
  for (int itemIndex = 0; itemIndex < m_items.size(); ++itemIndex) {
    const RcloneTrashItem &item = m_items.at(itemIndex);
    QTreeWidgetItem *row = new QTreeWidgetItem(m_tree);
    row->setData(0, Qt::UserRole, itemIndex);
    row->setText(0, item.name);
    row->setIcon(0, QIcon::fromTheme(item.directory
                                         ? QStringLiteral("folder")
                                         : QStringLiteral("text-x-generic")));
    if (!item.typeKnown) {
      row->setText(1, QStringLiteral("Deleted"));
    } else {
      row->setText(1, item.directory ? QStringLiteral("Folder")
                                     : QStringLiteral("File"));
    }
    row->setText(2, item.path);
    row->setText(3, RcloneTrash::formatSize(item.size));
    row->setText(4, item.date);
    if (!item.path.isEmpty()) {
      row->setToolTip(2, item.path);
    }
    if (!item.restorable && !item.restoreBlockedReason.isEmpty()) {
      row->setToolTip(0, item.restoreBlockedReason);
    }
  }

  applyFilter();
}

void TrashViewerDialog::applyFilter() {
  const QString query = m_searchEdit->text().trimmed();
  int visibleCount = 0;
  qint64 totalSize = 0;
  bool hasKnownSize = false;
  for (int index = 0; index < m_tree->topLevelItemCount(); ++index) {
    QTreeWidgetItem *row = m_tree->topLevelItem(index);
    if (index >= m_items.size()) {
      continue;
    }
    const RcloneTrashItem &item = m_items.at(index);
    const bool matches =
        query.isEmpty() ||
        item.path.contains(query, Qt::CaseInsensitive) ||
        item.name.contains(query, Qt::CaseInsensitive);
    row->setHidden(!matches);
    if (!matches) {
      continue;
    }
    ++visibleCount;
    if (!item.directory && item.size >= 0) {
      totalSize += item.size;
      hasKnownSize = true;
    }
  }

  QStringList parts;
  if (!m_operationNotice.isEmpty()) {
    parts.append(m_operationNotice);
  }
  if (m_items.isEmpty()) {
    parts.append(QStringLiteral("No trashed items."));
  } else if (visibleCount == 0) {
    parts.append(QStringLiteral("No matching items (%1 total).")
                     .arg(m_items.size()));
  } else {
    if (query.isEmpty()) {
      parts.append(QStringLiteral("%1 item(s)").arg(visibleCount));
    } else {
      parts.append(QStringLiteral("%1 of %2 item(s)")
                       .arg(visibleCount)
                       .arg(m_items.size()));
    }
    if (hasKnownSize) {
      parts.append(
          QStringLiteral("total %1").arg(RcloneTrash::formatSize(totalSize)));
    }
  }
  if (!m_notice.isEmpty()) {
    parts.append(m_notice);
  }
  m_statusLabel->setText(parts.join(QStringLiteral(" — ")));
}

void TrashViewerDialog::showContextMenu(const QPoint &position) {
  if (QTreeWidgetItem *row = m_tree->itemAt(position)) {
    if (!row->isSelected()) {
      m_tree->clearSelection();
      row->setSelected(true);
    }
  }
  const QList<QTreeWidgetItem *> selectedRows = m_tree->selectedItems();
  QMenu menu(this);
  QAction *restoreAction = menu.addAction(
      QIcon::fromTheme(QStringLiteral("edit-undo")),
      QStringLiteral("Restore selected item(s)"));
  restoreAction->setObjectName(QStringLiteral("restoreSelectedAction"));

  bool anyRestorable = false;
  QString blockedReason;
  for (QTreeWidgetItem *row : selectedRows) {
    const int itemIndex = row->data(0, Qt::UserRole).toInt();
    if (itemIndex < 0 || itemIndex >= m_items.size()) {
      continue;
    }
    const RcloneTrashItem &item = m_items.at(itemIndex);
    if (item.restorable) {
      anyRestorable = true;
      break;
    }
    if (blockedReason.isEmpty()) {
      blockedReason = item.restoreBlockedReason;
    }
  }
  restoreAction->setEnabled(!selectedRows.isEmpty() && anyRestorable);
  if (!selectedRows.isEmpty() && !anyRestorable && !blockedReason.isEmpty()) {
    restoreAction->setToolTip(blockedReason);
  }
  connect(restoreAction, &QAction::triggered, this,
          [this]() { restoreSelected(); });

  menu.addSeparator();
  QAction *refreshAction = menu.addAction(
      QIcon::fromTheme(QStringLiteral("view-refresh")),
      QStringLiteral("Refresh"));
  connect(refreshAction, &QAction::triggered, this, [this]() { refresh(); });
  menu.exec(m_tree->viewport()->mapToGlobal(position));
}

void TrashViewerDialog::restoreSelected() {
  const int rootIndex = m_remoteCombo->currentIndex();
  if (rootIndex < 0 || rootIndex >= m_roots.size()) {
    return;
  }
  QVector<RcloneTrashItem> selectedItems;
  for (QTreeWidgetItem *row : m_tree->selectedItems()) {
    const int itemIndex = row->data(0, Qt::UserRole).toInt();
    if (itemIndex >= 0 && itemIndex < m_items.size()) {
      selectedItems.append(m_items.at(itemIndex));
    }
  }
  if (selectedItems.isEmpty()) {
    return;
  }

  QApplication::setOverrideCursor(Qt::WaitCursor);
  const RcloneTrashRestoreResult result = RcloneTrash::restore(
      RcloneTrash::targetForRoot(m_roots.at(rootIndex)), selectedItems);
  QApplication::restoreOverrideCursor();

  QString operationMessage;
  if (result.errors.isEmpty()) {
    operationMessage = QStringLiteral("Restored %1 item(s).")
                           .arg(result.restored);
  } else if (result.restored > 0) {
    operationMessage =
        QStringLiteral("Restored %1 item(s); %2 failed: %3")
            .arg(result.restored)
            .arg(result.errors.size())
            .arg(result.errors.join(QStringLiteral("; ")));
  } else {
    operationMessage = QStringLiteral("Restore failed: %1")
                           .arg(result.errors.join(QStringLiteral("; ")));
  }

  refresh();
  m_operationNotice = operationMessage;
  applyFilter();
}

void TrashViewerDialog::openWebClient() {
  const int index = m_remoteCombo->currentIndex();
  if (index < 0 || index >= m_roots.size()) {
    return;
  }
  const RcloneTrash::RemoteTarget target =
      RcloneTrash::targetForRoot(m_roots.at(index));
  if (target.webUrl.trimmed().isEmpty()) {
    return;
  }
  QDesktopServices::openUrl(QUrl(target.webUrl.trimmed()));
}
