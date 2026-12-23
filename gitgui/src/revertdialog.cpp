#include "revertdialog.h"
#include <common-qt/ui.h>

#include "diffview.h"


#include <common-qt/widgets.h>

RevertDialog::RevertDialog(const QString &repoPath, const QList<GitItem> &items, QWidget *parent)
    : QDialog(parent), m_plan(GitRevert::plan(repoPath, items)) {
  setWindowTitle(QStringLiteral("Revert changes"));
  setModal(true);
  setMinimumSize(760, 480);
  resize(980, 620);

  auto *layout = new QVBoxLayout(this);
  layout->setContentsMargins(12, 12, 12, 12);
  layout->setSpacing(8);

  m_summary = new QLabel(this);
  m_summary->setObjectName(QStringLiteral("revertSummary"));
  m_summary->setWordWrap(true);
  layout->addWidget(m_summary);

  auto *split = new CommonUi::PersistedSplitter(Qt::Horizontal, this);
  split->setObjectName(QStringLiteral("revertSplitter"));

  m_list = new QTreeWidget(split);
  m_list->setObjectName(QStringLiteral("revertFileList"));
  m_list->setRootIsDecorated(false);
  m_list->setUniformRowHeights(true);
  m_list->setHeaderLabels({QStringLiteral("File"), QStringLiteral("Revert")});
  m_list->setColumnWidth(0, 320);
  m_list->setSelectionMode(QAbstractItemView::SingleSelection);

  for (const RevertPlanItem &item : m_plan) {
    auto *row = new QTreeWidgetItem(m_list);
    row->setText(0, item.filePath);
    row->setToolTip(0, item.filePath);
    if (item.applicable()) {
      row->setFlags(row->flags() | Qt::ItemIsUserCheckable);
      row->setCheckState(0, Qt::Checked);
      row->setText(1, item.summary);
    } else {
      row->setText(1, item.blockedReason);
      row->setForeground(0, CommonUi::themeColor(CommonUi::ColorRole::DimText));
      row->setForeground(1, CommonUi::themeColor(CommonUi::ColorRole::DimText));
      row->setToolTip(1, item.blockedReason);
    }
  }
  split->addWidget(m_list);

  // The patch preview uses the same labeled, red/green minimal diff as the
  // main window: the file name is a label, not the first line of the code.
  m_preview = new DiffView(split);
  m_preview->setObjectName(QStringLiteral("revertPreview"));
  split->addWidget(m_preview);
  split->setDefaultSizes({460, 500});
  layout->addWidget(split, 1);

  auto *buttonRow = new QHBoxLayout();
  buttonRow->setSpacing(8);
  buttonRow->addStretch(1);

  auto *cancelButton = new QPushButton(QStringLiteral("Cancel"), this);
  cancelButton->setObjectName(QStringLiteral("revertCancelBtn"));
  connect(cancelButton, &QPushButton::clicked, this, &QDialog::reject);
  buttonRow->addWidget(cancelButton);

  m_confirmBtn = new QPushButton(this);
  m_confirmBtn->setObjectName(QStringLiteral("revertConfirmBtn"));
  m_confirmBtn->setDefault(true);
  CommonUi::setStyleVariant(m_confirmBtn, CommonUi::StyleVariant::Danger);
  connect(m_confirmBtn, &QPushButton::clicked, this, &QDialog::accept);
  buttonRow->addWidget(m_confirmBtn);

  layout->addLayout(buttonRow);

  connect(m_list, &QTreeWidget::currentItemChanged, this,
          [this](QTreeWidgetItem *, QTreeWidgetItem *) { rebuildPreview(); });
  connect(m_list, &QTreeWidget::itemChanged, this,
          [this](QTreeWidgetItem *, int) { updateConfirmState(); });

  if (m_list->topLevelItemCount() > 0) {
    m_list->setCurrentItem(m_list->topLevelItem(0));
  }
  updateConfirmState();
}

int RevertDialog::rowCount() const {
  return m_list ? m_list->topLevelItemCount() : 0;
}

int RevertDialog::rowForPath(const QString &filePath) const {
  if (!m_list) {
    return -1;
  }
  for (int row = 0; row < m_list->topLevelItemCount(); ++row) {
    if (m_list->topLevelItem(row)->text(0) == filePath) {
      return row;
    }
  }
  return -1;
}

bool RevertDialog::rowChecked(int row) const {
  if (!m_list || row < 0 || row >= m_plan.size()) {
    return false;
  }
  return m_list->topLevelItem(row)->checkState(0) == Qt::Checked;
}

void RevertDialog::setRowChecked(int row, bool checked) {
  if (!m_list || row < 0 || row >= m_plan.size()) {
    return;
  }
  m_list->topLevelItem(row)->setCheckState(0, checked ? Qt::Checked : Qt::Unchecked);
}

QString RevertDialog::previewForRow(int row) const {
  if (row < 0 || row >= m_plan.size()) {
    return QString();
  }
  const RevertPlanItem &item = m_plan.at(row);
  if (!item.applicable()) {
    return item.blockedReason;
  }
  return item.preview;
}

QList<RevertPlanItem> RevertDialog::selectedItems() const {
  QList<RevertPlanItem> chosen;
  for (int row = 0; row < m_plan.size(); ++row) {
    if (m_plan.at(row).applicable() && rowChecked(row)) {
      chosen.append(m_plan.at(row));
    }
  }
  return chosen;
}

void RevertDialog::rebuildPreview() {
  const int row = m_list ? m_list->currentIndex().row() : -1;
  if (row < 0 || row >= m_plan.size()) {
    m_preview->clear();
    return;
  }
  const RevertPlanItem &item = m_plan.at(row);
  if (!item.applicable()) {
    m_preview->setSections({DiffSection{item.filePath, item.blockedReason}});
    return;
  }
  // The dialog lists repo-relative paths, and `git diff --no-index` may spell
  // one absolutely (the delete preview): label the section with the list's own
  // path so the two agree.
  QList<DiffSection> sections = GitDiff::sections(item.preview, item.filePath);
  if (sections.size() == 1) {
    sections[0].label = item.filePath;
  }
  m_preview->setSections(sections);
}

void RevertDialog::updateConfirmState() {
  const QList<RevertPlanItem> chosen = selectedItems();
  const int blocked = m_plan.size() - [this]() {
    int applicable = 0;
    for (const RevertPlanItem &item : m_plan) {
      if (item.applicable()) {
        ++applicable;
      }
    }
    return applicable;
  }();

  m_confirmBtn->setText(chosen.size() == 1 ? QStringLiteral("Revert 1 file")
                                           : QStringLiteral("Revert %1 files").arg(chosen.size()));
  m_confirmBtn->setEnabled(!chosen.isEmpty());

  QString text = chosen.size() == 1
                     ? QStringLiteral("1 file will be reverted. The change is undone in the "
                                      "working tree; no commit is made.")
                     : QStringLiteral("%1 files will be reverted. The changes are undone in the "
                                      "working tree; no commit is made.")
                           .arg(chosen.size());
  if (blocked > 0) {
    text += QStringLiteral(" %1 selected file(s) cannot be reverted and will be skipped.")
                .arg(blocked);
  }
  m_summary->setText(text);
}
