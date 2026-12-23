#include "common-qt/issues_dialog.h"
#include "common-qt/splitter.h"
#include "common-qt/theme.h"

#include <common-qt/widgets.h>

namespace CommonUi {
namespace {

QString severityLabel(IssueSeverity severity) {
  return severity == IssueSeverity::Error ? QStringLiteral("Error")
                                          : QStringLiteral("Warning");
}

QList<IssueEntry> sortedBySeverity(const QList<IssueEntry> &issues) {
  QList<IssueEntry> sorted = issues;
  std::stable_sort(sorted.begin(), sorted.end(),
                   [](const IssueEntry &a, const IssueEntry &b) {
                     return a.severity == IssueSeverity::Error &&
                            b.severity != IssueSeverity::Error;
                   });
  return sorted;
}

QString issueReport(const IssueEntry &issue) {
  QString text =
      QStringLiteral("[%1] %2").arg(severityLabel(issue.severity), issue.summary);
  if (issue.count > 1) {
    text += QStringLiteral(" (x%1)").arg(issue.count);
  }
  text += QStringLiteral("\nLast seen: %1")
              .arg(issue.lastSeen.toLocalTime().toString(Qt::ISODate));
  if (!issue.detail.isEmpty()) {
    text += QStringLiteral("\n\n%1").arg(issue.detail);
  }
  return text;
}

}
IssuesDialog::IssuesDialog(IssueLog *log, QWidget *parent)
    : QDialog(parent), m_log(log) {
  setWindowTitle(QStringLiteral("Issues"));
  resize(720, 420);

  auto *layout = new QVBoxLayout(this);
  auto *header = new QLabel(
      QStringLiteral("The application reported the following issues. Select "
                     "one to see the full report."),
      this);
  header->setWordWrap(true);
  layout->addWidget(header);

  auto *splitter = new GripSplitter(Qt::Horizontal, this);
  m_list = new QListWidget(splitter);
  m_list->setObjectName(QStringLiteral("issuesList"));
  m_list->setIconSize(QSize(16, 16));
  m_detail = new QPlainTextEdit(splitter);
  m_detail->setObjectName(QStringLiteral("issueDetail"));
  m_detail->setReadOnly(true);
  m_detail->setLineWrapMode(QPlainTextEdit::NoWrap);
  // The report is machine text: the suite's code face, not a stylesheet
  // `monospace` that resolves to whatever fontconfig substitutes.
  applyCodeFont(m_detail);
  splitter->addWidget(m_list);
  splitter->addWidget(m_detail);
  splitter->setSizes({280, 440});
  layout->addWidget(splitter, 1);

  auto *buttons = new QHBoxLayout();
  buttons->addStretch(1);
  auto *copyButton = new QPushButton(QStringLiteral("Copy All"), this);
  copyButton->setObjectName(QStringLiteral("copyIssuesButton"));
  connect(copyButton, &QPushButton::clicked, this, &IssuesDialog::copyAll);
  buttons->addWidget(copyButton);
  auto *dismissButton = new QPushButton(QStringLiteral("Dismiss"), this);
  dismissButton->setObjectName(QStringLiteral("dismissIssuesButton"));
  connect(dismissButton, &QPushButton::clicked, this, &IssuesDialog::dismiss);
  buttons->addWidget(dismissButton);
  layout->addLayout(buttons);

  connect(m_list, &QListWidget::currentRowChanged, this,
          [this](int) { updateDetail(); });
  if (m_log) {
    connect(m_log, &IssueLog::changed, this, &IssuesDialog::rebuildList);
  }
  rebuildList();
}

void IssuesDialog::rebuildList() {
  const QListWidgetItem *current = m_list->currentItem();
  const QString previousKey =
      current ? current->data(Qt::UserRole).toString() : QString();

  m_list->clear();
  int rowToSelect = -1;
  if (m_log) {
    for (const IssueEntry &issue : sortedBySeverity(m_log->issues())) {
      auto *item = new QListWidgetItem(issueSeverityIcon(issue.severity),
                                       issue.summary, m_list);
      item->setData(Qt::UserRole, issue.key);
      QString tooltip = QStringLiteral("%1 — last seen %2")
                            .arg(severityLabel(issue.severity),
                                 issue.lastSeen.toLocalTime().toString(
                                     Qt::ISODate));
      if (issue.count > 1) {
        tooltip += QStringLiteral(" (x%1)").arg(issue.count);
      }
      item->setToolTip(tooltip);
      if (issue.key == previousKey) {
        rowToSelect = m_list->count() - 1;
      }
    }
  }

  if (m_list->count() > 0) {
    m_list->setCurrentRow(rowToSelect >= 0 ? rowToSelect : 0);
  } else {
    updateDetail();
  }
}

void IssuesDialog::updateDetail() {
  const QListWidgetItem *item = m_list->currentItem();
  if (!item || !m_log) {
    m_detail->clear();
    return;
  }
  const QString key = item->data(Qt::UserRole).toString();
  for (const IssueEntry &issue : m_log->issues()) {
    if (issue.key == key) {
      m_detail->setPlainText(issueReport(issue));
      return;
    }
  }
  m_detail->clear();
}

void IssuesDialog::copyAll() {
  if (!m_log) {
    return;
  }
  QStringList reports;
  for (const IssueEntry &issue : sortedBySeverity(m_log->issues())) {
    reports.append(issueReport(issue));
  }
  if (!reports.isEmpty()) {
    QGuiApplication::clipboard()->setText(reports.join("\n\n"));
  }
}

void IssuesDialog::dismiss() {
  if (m_log) {
    m_log->clear();
  }
  accept();
}

}