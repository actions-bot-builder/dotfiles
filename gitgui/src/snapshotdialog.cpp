#include "snapshotdialog.h"
#include <common-qt/ui.h>

#include <common-qt/syntax_highlighter.h>

#include <common-qt/widgets.h>

SnapshotDialog::SnapshotDialog(const QString &repoPath, QWidget *parent)
    : QDialog(parent), m_repoPath(repoPath) {
  setWindowTitle(QStringLiteral("Working Tree Snapshots"));
  setModal(true);
  setMinimumSize(860, 540);
  resize(1040, 660);

  auto *root = new QVBoxLayout(this);
  root->setContentsMargins(12, 12, 12, 12);
  root->setSpacing(8);

  auto *topRow = new QHBoxLayout();
  topRow->setSpacing(8);

  m_labelEdit = new QLineEdit(this);
  m_labelEdit->setObjectName(QStringLiteral("snapshotLabelEdit"));
  m_labelEdit->setPlaceholderText(QStringLiteral("Checkpoint label (optional)…"));
  connect(m_labelEdit, &QLineEdit::returnPressed, this, &SnapshotDialog::onCreateSnapshot);
  topRow->addWidget(m_labelEdit, 1);

  m_createBtn = new QPushButton(QStringLiteral("Take Snapshot"), this);
  m_createBtn->setObjectName(QStringLiteral("snapshotCreateBtn"));
  m_createBtn->setCursor(Qt::PointingHandCursor);
  CommonUi::setStyleVariant(m_createBtn, CommonUi::StyleVariant::Success);
  connect(m_createBtn, &QPushButton::clicked, this, &SnapshotDialog::onCreateSnapshot);
  topRow->addWidget(m_createBtn);

  m_deleteBtn = new CommonUi::ConfirmButton(QStringLiteral("Delete"), QStringLiteral("Confirm"),
                                            3000, this);
  m_deleteBtn->setObjectName(QStringLiteral("snapshotDeleteBtn"));
  CommonUi::setStyleVariant(m_deleteBtn, CommonUi::StyleVariant::Danger);
  m_deleteBtn->setFixedHeight(CommonUi::smallControlHeight());
  m_deleteBtn->setEnabled(false);
  connect(m_deleteBtn, &CommonUi::ConfirmButton::confirmed, this,
          &SnapshotDialog::onDeleteSnapshot);
  topRow->addWidget(m_deleteBtn);

  root->addLayout(topRow);

  auto *mainSplit = new CommonUi::PersistedSplitter(Qt::Horizontal, this);
  mainSplit->setObjectName(QStringLiteral("snapshotMainSplitter"));

  m_snapshotList = new QTreeWidget(mainSplit);
  m_snapshotList->setObjectName(QStringLiteral("snapshotList"));
  m_snapshotList->setRootIsDecorated(false);
  m_snapshotList->setUniformRowHeights(true);
  m_snapshotList->setSelectionMode(QAbstractItemView::SingleSelection);
  m_snapshotList->setHeaderLabels(
      {QStringLiteral("Time"), QStringLiteral("Label"), QStringLiteral("Base")});
  m_snapshotList->setColumnWidth(0, 145);
  m_snapshotList->setColumnWidth(1, 200);
  mainSplit->addWidget(m_snapshotList);

  auto *rightPane = new QWidget(mainSplit);
  auto *rightLayout = new QVBoxLayout(rightPane);
  rightLayout->setContentsMargins(0, 0, 0, 0);
  rightLayout->setSpacing(6);

  m_summary = new QLabel(rightPane);
  m_summary->setObjectName(QStringLiteral("snapshotSummary"));
  m_summary->setWordWrap(true);
  rightLayout->addWidget(m_summary);

  auto *detailSplit = new CommonUi::PersistedSplitter(Qt::Vertical, rightPane);
  detailSplit->setObjectName(QStringLiteral("snapshotDetailSplitter"));

  m_fileList = new QTreeWidget(detailSplit);
  m_fileList->setObjectName(QStringLiteral("snapshotFileList"));
  m_fileList->setRootIsDecorated(false);
  m_fileList->setUniformRowHeights(true);
  m_fileList->setSelectionMode(QAbstractItemView::SingleSelection);
  m_fileList->setHeaderLabels({QStringLiteral("File"), QStringLiteral("Restore Action")});
  m_fileList->setColumnWidth(0, 340);
  detailSplit->addWidget(m_fileList);

  m_preview = new QPlainTextEdit(detailSplit);
  m_preview->setObjectName(QStringLiteral("snapshotPreview"));
  m_preview->setReadOnly(true);
  m_preview->setLineWrapMode(QPlainTextEdit::NoWrap);
  CommonUi::applyCodeFont(m_preview);
  new CommonUi::SyntaxHighlighter(m_preview->document(), QStringLiteral("Diff"));
  detailSplit->addWidget(m_preview);
  detailSplit->setDefaultSizes({210, 310});
  rightLayout->addWidget(detailSplit, 1);

  mainSplit->addWidget(rightPane);
  mainSplit->setDefaultSizes({410, 590});
  root->addWidget(mainSplit, 1);

  auto *buttonRow = new QHBoxLayout();
  buttonRow->setSpacing(8);
  buttonRow->addStretch(1);

  auto *closeButton = new QPushButton(QStringLiteral("Close"), this);
  closeButton->setObjectName(QStringLiteral("snapshotCloseBtn"));
  connect(closeButton, &QPushButton::clicked, this, &QDialog::reject);
  buttonRow->addWidget(closeButton);

  m_restoreBtn = new QPushButton(QStringLiteral("Restore Selected"), this);
  m_restoreBtn->setObjectName(QStringLiteral("snapshotRestoreBtn"));
  CommonUi::setStyleVariant(m_restoreBtn, CommonUi::StyleVariant::Primary);
  m_restoreBtn->setEnabled(false);
  connect(m_restoreBtn, &QPushButton::clicked, this, &QDialog::accept);
  buttonRow->addWidget(m_restoreBtn);

  root->addLayout(buttonRow);

  connect(m_snapshotList, &QTreeWidget::currentItemChanged, this,
          [this](QTreeWidgetItem *, QTreeWidgetItem *) { onSnapshotSelectionChanged(); });
  connect(m_fileList, &QTreeWidget::currentItemChanged, this,
          [this](QTreeWidgetItem *, QTreeWidgetItem *) { onFileSelectionChanged(); });
  connect(m_fileList, &QTreeWidget::itemChanged, this,
          [this](QTreeWidgetItem *, int) { updateRestoreState(); });

  m_currentTreeSha = GitSnapshot::workingTreeSha(m_repoPath);
  reloadSnapshots();
}

GitSnapshotInfo SnapshotDialog::selectedSnapshot() const {
  if (!m_snapshotList) {
    return {};
  }
  const QTreeWidgetItem *current = m_snapshotList->currentItem();
  if (!current) {
    return {};
  }
  const int row = m_snapshotList->indexOfTopLevelItem(const_cast<QTreeWidgetItem *>(current));
  return row >= 0 && row < m_snapshots.size() ? m_snapshots.at(row) : GitSnapshotInfo{};
}

QList<SnapshotDiffItem> SnapshotDialog::selectedChanges() const {
  QList<SnapshotDiffItem> chosen;
  if (!m_fileList) {
    return chosen;
  }
  for (int row = 0; row < m_currentDiffs.size() && row < m_fileList->topLevelItemCount(); ++row) {
    if (m_fileList->topLevelItem(row)->checkState(0) == Qt::Checked) {
      chosen.append(m_currentDiffs.at(row));
    }
  }
  return chosen;
}

void SnapshotDialog::reloadSnapshots(const QString &selectRef) {
  QString error;
  m_snapshots = GitSnapshot::list(m_repoPath, &error);

  m_snapshotList->blockSignals(true);
  m_snapshotList->clear();
  int selectRow = m_snapshots.isEmpty() ? -1 : 0;

  for (int row = 0; row < m_snapshots.size(); ++row) {
    const GitSnapshotInfo &snap = m_snapshots.at(row);
    auto *item = new QTreeWidgetItem(m_snapshotList);
    const QString timeText = snap.createdAt.isValid()
                                 ? snap.createdAt.toLocalTime().toString(
                                       QStringLiteral("yyyy-MM-dd HH:mm:ss"))
                                 : snap.commitAbbrev;
    item->setText(0, timeText);
    item->setText(1, snap.label);
    item->setToolTip(1, snap.label);
    item->setText(2, snap.baseCommit.isEmpty() ? QStringLiteral("unborn") : snap.baseCommit.left(8));
    if (!selectRef.isEmpty() && snap.refName == selectRef) {
      selectRow = row;
    }
  }
  if (selectRow >= 0 && selectRow < m_snapshotList->topLevelItemCount()) {
    m_snapshotList->setCurrentItem(m_snapshotList->topLevelItem(selectRow));
  }
  m_snapshotList->blockSignals(false);

  onSnapshotSelectionChanged();
}

void SnapshotDialog::onCreateSnapshot() {
  QString error;
  const GitSnapshotInfo created =
      GitSnapshot::create(m_repoPath, m_labelEdit->text().trimmed(), false, &error);
  if (!created.isValid()) {
    CommonUi::showWarning(this, QStringLiteral("Snapshot failed"),
                         error.isEmpty() ? QStringLiteral("Could not create snapshot.") : error);
    return;
  }
  m_labelEdit->clear();
  m_currentTreeSha = created.treeHash.isEmpty() ? GitSnapshot::workingTreeSha(m_repoPath)
                                                : created.treeHash;
  m_previewCache.clear();
  reloadSnapshots(created.refName);
}

void SnapshotDialog::onDeleteSnapshot() {
  const GitSnapshotInfo snap = selectedSnapshot();
  if (!snap.isValid()) {
    return;
  }
  QString error;
  if (!GitSnapshot::remove(m_repoPath, snap, &error)) {
    CommonUi::showWarning(this, QStringLiteral("Delete snapshot failed"), error);
    return;
  }
  reloadSnapshots();
}

void SnapshotDialog::onSnapshotSelectionChanged() {
  const GitSnapshotInfo snap = selectedSnapshot();
  if (m_deleteBtn) {
    m_deleteBtn->reset();
    m_deleteBtn->setEnabled(snap.isValid());
  }
  rebuildFileList();
}

void SnapshotDialog::rebuildFileList() {
  m_fileList->blockSignals(true);
  m_fileList->clear();
  m_currentDiffs.clear();
  m_preview->clear();

  const GitSnapshotInfo snap = selectedSnapshot();
  if (!snap.isValid()) {
    m_fileList->blockSignals(false);
    m_summary->setText(
        QStringLiteral("No snapshots yet. Click Take Snapshot to checkpoint staged, unstaged, "
                       "and untracked files without modifying .git/index."));
    updateRestoreState();
    return;
  }

  QString error;
  m_currentDiffs = GitSnapshot::diffAgainstWorkingTree(m_repoPath, snap, m_currentTreeSha, &error);
  if (!error.isEmpty()) {
    m_fileList->blockSignals(false);
    m_summary->setText(QStringLiteral("Could not compare snapshot: %1").arg(error));
    updateRestoreState();
    return;
  }

  int addedAfterCount = 0;
  for (const SnapshotDiffItem &diff : m_currentDiffs) {
    auto *row = new QTreeWidgetItem(m_fileList);
    row->setText(0, diff.filePath);
    row->setToolTip(0, diff.filePath);
    row->setFlags(row->flags() | Qt::ItemIsUserCheckable);
    // Files created after the snapshot (e.g. by a background LLM) stay unticked
    // by default so restoring never deletes new work unless explicitly requested.
    const bool restoreByDefault = diff.action == SnapshotRestoreAction::RestoreFile;
    row->setCheckState(0, restoreByDefault ? Qt::Checked : Qt::Unchecked);
    row->setText(1, diff.summary);
    if (!restoreByDefault) {
      ++addedAfterCount;
      row->setForeground(1, CommonUi::themeColor(CommonUi::ColorRole::WarningText));
    }
  }
  m_fileList->blockSignals(false);

  if (m_currentDiffs.isEmpty()) {
    m_summary->setText(QStringLiteral("Working tree matches this snapshot (no differences)."));
  } else {
    QString text = QStringLiteral("%1 file(s) differ from the current working tree.")
                       .arg(m_currentDiffs.size());
    if (addedAfterCount > 0) {
      text += QStringLiteral(" %1 file(s) were created after this snapshot and are unchecked by "
                             "default.")
                  .arg(addedAfterCount);
    }
    m_summary->setText(text);
    m_fileList->setCurrentItem(m_fileList->topLevelItem(0));
  }
  updateRestoreState();
  onFileSelectionChanged();
}

void SnapshotDialog::onFileSelectionChanged() {
  const GitSnapshotInfo snap = selectedSnapshot();
  const QTreeWidgetItem *current = m_fileList ? m_fileList->currentItem() : nullptr;
  if (!snap.isValid() || !current) {
    m_preview->clear();
    return;
  }

  const int row = m_fileList->indexOfTopLevelItem(const_cast<QTreeWidgetItem *>(current));
  if (row < 0 || row >= m_currentDiffs.size()) {
    m_preview->clear();
    return;
  }

  const QString &filePath = m_currentDiffs.at(row).filePath;
  const QString cacheKey = snap.commitHash + QLatin1Char('\n') + filePath;
  auto cached = m_previewCache.constFind(cacheKey);
  if (cached != m_previewCache.constEnd()) {
    m_preview->setPlainText(cached.value());
    return;
  }

  QString error;
  QString diff = GitSnapshot::diffFileAgainstWorkingTree(m_repoPath, snap, filePath,
                                                         m_currentTreeSha, &error);
  if (!error.isEmpty()) {
    diff = QStringLiteral("/* %1 */").arg(error);
  } else if (diff.trimmed().isEmpty()) {
    diff = QStringLiteral("/* Mode or metadata change only. */");
  }
  m_previewCache.insert(cacheKey, diff);
  m_preview->setPlainText(diff);
}

void SnapshotDialog::updateRestoreState() {
  const int count = selectedChanges().size();
  m_restoreBtn->setText(count == 1 ? QStringLiteral("Restore 1 file")
                                   : QStringLiteral("Restore %1 files").arg(count));
  m_restoreBtn->setEnabled(count > 0);
}
