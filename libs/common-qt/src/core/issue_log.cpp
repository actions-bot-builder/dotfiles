#include "common-qt/issue_log.h"

#include <QApplication>
#include <QStyle>

namespace CommonUi {

QIcon issueSeverityIcon(IssueSeverity severity) {
  const bool isError = severity == IssueSeverity::Error;
  QIcon icon = QIcon::fromTheme(isError ? QStringLiteral("dialog-error")
                                        : QStringLiteral("dialog-warning"));
  if (icon.isNull()) {
    icon = QIcon::fromTheme(isError ? QStringLiteral("messagebox_critical")
                                    : QStringLiteral("messagebox_warning"));
  }
  if (icon.isNull() && QApplication::instance()) {
    icon = QApplication::style()->standardIcon(
        isError ? QStyle::SP_MessageBoxCritical
                : QStyle::SP_MessageBoxWarning);
  }
  return icon;
}

IssueLog::IssueLog(QObject *parent) : QObject(parent) {}

void IssueLog::add(const QString &key, IssueSeverity severity,
                   const QString &summary, const QString &detail,
                   bool increment) {
  if (key.trimmed().isEmpty()) {
    return;
  }
  for (IssueEntry &issue : m_issues) {
    if (issue.key != key) {
      continue;
    }
    const bool dataChanged = issue.severity != severity ||
                             issue.summary != summary ||
                             issue.detail != detail;
    issue.severity = severity;
    issue.summary = summary;
    issue.detail = detail;
    if (increment) {
      issue.count += 1;
    }
    issue.lastSeen = QDateTime::currentDateTimeUtc();
    if (dataChanged || increment) {
      emit changed();
    }
    return;
  }

  IssueEntry issue;
  issue.key = key;
  issue.severity = severity;
  issue.summary = summary;
  issue.detail = detail;
  issue.lastSeen = QDateTime::currentDateTimeUtc();
  m_issues.append(issue);
  emit changed();
}

void IssueLog::remove(const QString &key) {
  for (int i = 0; i < m_issues.size(); ++i) {
    if (m_issues[i].key == key) {
      m_issues.removeAt(i);
      emit changed();
      return;
    }
  }
}

void IssueLog::clear() {
  if (m_issues.isEmpty()) {
    return;
  }
  m_issues.clear();
  emit changed();
}

void IssueLog::reportApiError(const ApiErrorInfo &error) {
  const bool serverSide = error.httpStatus == 0 || error.httpStatus >= 500;
  const IssueSeverity severity =
      serverSide ? IssueSeverity::Error : IssueSeverity::Warning;
  const QString endpoint =
      error.endpoint.isEmpty() ? QStringLiteral("(unknown endpoint)")
                               : error.endpoint;
  QStringList lines;
  if (!error.errorCode.isEmpty()) {
    lines.append(QStringLiteral("Code: %1").arg(error.errorCode));
  }
  if (!error.message.isEmpty()) {
    lines.append(QStringLiteral("Message: %1").arg(error.message));
  }
  if (!error.rawResponse.isEmpty()) {
    lines.append(QStringLiteral("Response: %1")
                     .arg(QString::fromUtf8(error.rawResponse)));
  }
  add(QStringLiteral("api:%1 %2").arg(error.method, endpoint), severity,
      QStringLiteral("%1 %2 %3")
          .arg(apiErrorStatusText(error.httpStatus), error.method, endpoint)
          .simplified(),
      lines.join('\n'));
}

void IssueLog::reportSkippedEvents(int count) {
  const QString key = QStringLiteral("health:skipped_events");
  if (count <= 0) {
    remove(key);
    return;
  }
  add(key, IssueSeverity::Warning,
      QStringLiteral("%1 event(s) skipped during replay").arg(count),
      QStringLiteral("The event store could not apply %1 event(s) while "
                     "rebuilding its state. Run the backend with verbose "
                     "logging to inspect the skipped payloads.")
          .arg(count),
      /*increment=*/false);
}

int IssueLog::errorCount() const {
  int count = 0;
  for (const IssueEntry &issue : m_issues) {
    if (issue.severity == IssueSeverity::Error) {
      ++count;
    }
  }
  return count;
}

int IssueLog::warningCount() const {
  int count = 0;
  for (const IssueEntry &issue : m_issues) {
    if (issue.severity == IssueSeverity::Warning) {
      ++count;
    }
  }
  return count;
}

IssueSeverity IssueLog::highestSeverity() const {
  for (const IssueEntry &issue : m_issues) {
    if (issue.severity == IssueSeverity::Error) {
      return IssueSeverity::Error;
    }
  }
  return IssueSeverity::Warning;
}

}