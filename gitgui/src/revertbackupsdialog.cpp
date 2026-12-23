#include "revertbackupsdialog.h"

#include "diffview.h"

#include <common-qt/theme.h>
#include <common-qt/ui.h>

#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

QString repositoryLabel(const QString &root) {
  const QString name = QFileInfo(root).fileName();
  return name.isEmpty() ? root : name;
}

} // namespace

RevertBackupsDialog::RevertBackupsDialog(const QStringList &repositoryRoots, QWidget *parent)
    : QDialog(parent) {
  setWindowTitle(QStringLiteral("Revert stored changes"));
  setModal(true);
  setMinimumSize(820, 500);
  resize(1040, 640);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(8);

  m_summary = new QLabel(this);
  m_summary->setObjectName(QStringLiteral("backupSummary"));
  m_summary->setWordWrap(true);
  layout->addWidget(m_summary);

  auto *split = new CommonUi::PersistedSplitter(Qt::Horizontal, this);
  split->setObjectName(QStringLiteral("backupSplitter"));

  m_list = new QTreeWidget(split);
  m_list->setObjectName(QStringLiteral("backupList"));
  m_list->setRootIsDecorated(false);
  m_list->setUniformRowHeights(true);
  m_list->setSelectionMode(QAbstractItemView::SingleSelection);
  m_list->setHeaderLabels({QStringLiteral("Time"), QStringLiteral("Repository"),
                           QStringLiteral("Change"), QStringLiteral("Summary")});
  m_list->setColumnWidth(0, 135);
  m_list->setColumnWidth(1, 110);
  m_list->setColumnWidth(2, 70);

  QString error;
  m_entries = GitPatchBackup::listForRepositories(repositoryRoots, &error);
  m_loadError = error;

  for (int row = 0; row < m_entries.size(); ++row) {
    const PatchBackupEntry &entry = m_entries.at(row);
    auto *item = new QTreeWidgetItem(m_list);
    const QString timeText =
        entry.createdAt.isValid()
            ? entry.createdAt.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm:ss"))
            : QString();
    item->setText(0, timeText);
    item->setText(1, repositoryLabel(entry.repositoryRoot));
    item->setToolTip(1, entry.repositoryRoot);
    item->setText(2, entry.operation);
    item->setText(3, entry.summary);
    item->setToolTip(3, entry.summary);
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    // Default off: applying every stored patch at once is destructive, so the
    // user ticks the specific changes to restore.
    item->setCheckState(0, Qt::Unchecked);
    const QString filesText = entry.files.join(QStringLiteral(", "));
    item->setToolTip(0, filesText.isEmpty() ? entry.summary : filesText);
  }
  split->addWidget(m_list);

  m_preview = new DiffView(split);
  m_preview->setObjectName(QStringLiteral("backupPreview"));
  split->addWidget(m_preview);
  split->setDefaultSizes({520, 500});
  layout->addWidget(split, 1);

  auto *buttonRow = new QHBoxLayout();
  buttonRow->setSpacing(8);
  buttonRow->addStretch(1);

  auto *cancelButton = new QPushButton(QStringLiteral("Cancel"), this);
  cancelButton->setObjectName(QStringLiteral("backupCancelBtn"));
  connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
  buttonRow->addWidget(cancelButton);

  m_applyBtn = new QPushButton(QStringLiteral("Apply combined patch"), this);
  m_applyBtn->setObjectName(QStringLiteral("backupApplyBtn"));
  m_applyBtn->setDefault(true);
  CommonUi::setStyleVariant(m_applyBtn, CommonUi::StyleVariant::Danger);
  connect(m_applyBtn, &QPushButton::clicked, this, &QDialog::accept);
  buttonRow->addWidget(m_applyBtn);
  layout->addLayout(buttonRow);

  connect(m_list, &QTreeWidget::currentItemChanged, this,
          [this](QTreeWidgetItem *, QTreeWidgetItem *) { updatePreview(); });
  connect(m_list, &QTreeWidget::itemChanged, this,
          [this](QTreeWidgetItem *, int) {
            updateApplyState();
            updatePreview();
          });

  if (m_list->topLevelItemCount() > 0) {
    m_list->setCurrentItem(m_list->topLevelItem(0));
  }
  updateApplyState();
  updatePreview();
}

int RevertBackupsDialog::rowCount() const {
  return m_list ? m_list->topLevelItemCount() : 0;
}

bool RevertBackupsDialog::rowChecked(int row) const {
  if (!m_list || row < 0 || row >= m_list->topLevelItemCount()) {
    return false;
  }
  return m_list->topLevelItem(row)->checkState(0) == Qt::Checked;
}

void RevertBackupsDialog::setRowChecked(int row, bool checked) {
  if (!m_list || row < 0 || row >= m_list->topLevelItemCount()) {
    return;
  }
  m_list->topLevelItem(row)->setCheckState(0, checked ? Qt::Checked : Qt::Unchecked);
}

PatchBackupEntry RevertBackupsDialog::entryAt(int row) const {
  if (row < 0 || row >= m_entries.size()) {
    return PatchBackupEntry{};
  }
  return m_entries.at(row);
}

QList<PatchBackupEntry> RevertBackupsDialog::selectedEntries() const {
  QList<PatchBackupEntry> chosen;
  for (int row = 0; row < m_entries.size(); ++row) {
    if (rowChecked(row)) {
      chosen.append(m_entries.at(row));
    }
  }
  return chosen;
}

QString RevertBackupsDialog::combinedPatchText() const {
  const QList<PatchBackupEntry> chosen = selectedEntries();
  if (!chosen.isEmpty()) {
    return GitPatchBackup::combinedPatchFor(chosen);
  }
  const int current = m_list ? m_list->currentIndex().row() : -1;
  return current >= 0 && current < m_entries.size() ? m_entries.at(current).combinedPatch()
                                                    : QString();
}

void RevertBackupsDialog::updatePreview() {
  const QString patch = combinedPatchText();
  if (patch.trimmed().isEmpty()) {
    m_preview->clear();
    return;
  }
  m_preview->setDiff(patch, QStringLiteral("Stored patch"));
}

void RevertBackupsDialog::updateApplyState() {
  const int count = selectedEntries().size();
  m_applyBtn->setText(count > 0 ? QStringLiteral("Apply combined patch (%1)").arg(count)
                                : QStringLiteral("Apply combined patch"));
  m_applyBtn->setEnabled(count > 0);

  QString text;
  if (m_entries.isEmpty()) {
    text = QStringLiteral("No stored patches yet. Changes made from this view are recorded here "
                          "as git patches.");
  } else if (count == 0) {
    text = QStringLiteral("%1 stored patch(es). Tick one or more entries to apply their combined "
                          "patch and undo those recorded changes.")
               .arg(m_entries.size());
  } else {
    text = QStringLiteral("%1 of %2 stored patch(es) selected. Applying updates "
                          "the affected repository files and index.")
               .arg(count)
               .arg(m_entries.size());
  }
  if (!m_loadError.isEmpty()) {
    text += QStringLiteral("\nCould not read all stored patches: %1").arg(m_loadError);
  }
  m_summary->setText(text);
}
