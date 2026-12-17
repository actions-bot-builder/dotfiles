#include "fileeditorpane.h"

#include "fileeditorpane_internal.h"

#include "gitquery.h"
#include "gitsnapshot.h"
#include "recovery_drafts.h"
#include <common-qt/ui.h>
#include <common-qt/code.h>
#include <common-qt/file_backup.h>
#include <common-qt/widgets.h>
#include <QTime>
#include <QVector>
#include <sys/stat.h>
#include <unistd.h>

using namespace gitgui_editor;

// The saved-versions side panel.

void FileEditorPane::setupHistoryPanel() {
  m_historyPanel = new QWidget(m_splitter);
  m_historyPanel->setObjectName(QStringLiteral("fileEditorHistoryPanel"));
  CommonUi::setStyleVariant(m_historyPanel, CommonUi::StyleVariant::Panel);

  auto *layout = new QVBoxLayout(m_historyPanel);
  layout->setContentsMargins(8, 6, 8, 8);
  layout->setSpacing(6);

  auto *header = new QLabel(QStringLiteral("History"), m_historyPanel);
  header->setObjectName(QStringLiteral("fileEditorHistoryHeader"));
  CommonUi::setTextStyle(header, CommonUi::TextStyles::Section);
  layout->addWidget(header);

  m_historyList = new QListWidget(m_historyPanel);
  m_historyList->setObjectName(QStringLiteral("fileEditorHistoryList"));
  m_historyList->setSelectionMode(QAbstractItemView::SingleSelection);
  m_historyList->setMaximumHeight(150);
  CommonUi::setStyleVariant(m_historyList, CommonUi::StyleVariant::Panel);
  CommonUi::setTextStyle(m_historyList,
                         {CommonUi::ColorRole::PrimaryText, CommonUi::FontScale::Xxs});
  CommonUi::setInstanceRadius(m_historyList,
                              std::max(0, CommonUi::currentThemeConfig().cornerRadiusPx - 2));
  connect(m_historyList, &QListWidget::currentRowChanged, this,
          [this](int) { updateHistoryDiff(); });
  layout->addWidget(m_historyList);

  m_historyDiff = new QPlainTextEdit(m_historyPanel);
  m_historyDiff->setObjectName(QStringLiteral("fileEditorHistoryDiff"));
  m_historyDiff->setReadOnly(true);
  m_historyDiff->setLineWrapMode(QPlainTextEdit::NoWrap);
  CommonUi::applyCodeFont(m_historyDiff);
  new DiffHighlighter(m_historyDiff->document(), m_historyDiff);
  layout->addWidget(m_historyDiff, 1);

  m_splitter->addWidget(m_historyPanel);
  m_historyPanel->hide();
  refreshHistoryUi();
}

bool FileEditorPane::historyVisible() const {
  return m_historyPanel && !m_historyPanel->isHidden();
}

int FileEditorPane::historyCount() const {
  return m_history.size();
}

QString FileEditorPane::historyLabelAt(int index) const {
  return index >= 0 && index < m_history.size() ? m_history.at(index).label : QString();
}

QString FileEditorPane::historyDiffAt(int index) const {
  if (index < 0 || index >= m_history.size()) {
    return {};
  }
  const HistoryEntry &entry = m_history.at(index);
  const QString afterLabel = QStringLiteral("%1 %2").arg(entry.timestamp, entry.label);
  if (index == 0) {
    // The opened file is the baseline, not a change to every line: reference
    // it without dumping the whole contents as additions.
    return QStringLiteral("Opened %1 (baseline; no earlier version to compare).\n")
        .arg(QFileInfo(m_path).fileName());
  }
  const HistoryEntry &before = m_history.at(index - 1);
  return formatDiffText(before.text, entry.text,
                        QStringLiteral("%1 %2").arg(before.timestamp, before.label), afterLabel);
}

void FileEditorPane::setHistoryVisible(bool visible) {
  if (!m_historyPanel || historyVisible() == visible) {
    return;
  }
  m_historyPanel->setVisible(visible);
  if (visible && m_splitter) {
    const int total = qMax(1, m_splitter->width());
    m_splitter->setSizes({qMax(1, total * 2 / 3), qMax(1, total / 3)});
  }
  emit historyVisibleChanged(visible);
}

void FileEditorPane::toggleHistory() {
  setHistoryVisible(!historyVisible());
}

void FileEditorPane::recordHistory(const QString &label) {
  if (!m_editor) {
    return;
  }
  m_history.append({label, editorText(), QTime::currentTime().toString("HH:mm:ss")});
  constexpr int kMaxHistoryEntries = 40;
  while (m_history.size() > kMaxHistoryEntries) {
    m_history.removeFirst();
  }
  refreshHistoryUi();
}

void FileEditorPane::refreshHistoryUi() {
  if (!m_historyList) {
    return;
  }
  m_historyList->blockSignals(true);
  m_historyList->clear();
  for (const HistoryEntry &entry : m_history) {
    m_historyList->addItem(QStringLiteral("%1  %2").arg(entry.timestamp, entry.label));
  }
  if (!m_history.isEmpty()) {
    m_historyList->setCurrentRow(m_history.size() - 1);
  }
  m_historyList->blockSignals(false);
  updateHistoryDiff();
}

void FileEditorPane::updateHistoryDiff() {
  if (!m_historyDiff) {
    return;
  }
  const int row = m_historyList ? m_historyList->currentRow() : -1;
  m_historyDiff->setPlainText(historyDiffAt(row));
}
