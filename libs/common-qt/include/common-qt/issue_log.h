#pragma once

#include "common-qt/api_error.h"

#include <QDateTime>
#include <QIcon>
#include <QList>
#include <QObject>
#include <QString>

namespace CommonUi {

enum class IssueSeverity { Warning, Error };

/// Desktop warning/error icon with Qt standard fallback for minimal/offscreen systems.
QIcon issueSeverityIcon(IssueSeverity severity);

struct IssueEntry {
  QString key;
  IssueSeverity severity = IssueSeverity::Warning;
  QString summary;
  QString detail;
  int count = 1;
  QDateTime lastSeen;
};

/// Tracks warnings and errors for status indicators and diagnostics.
class IssueLog : public QObject {
  Q_OBJECT
public:
  explicit IssueLog(QObject *parent = nullptr);

  void add(const QString &key, IssueSeverity severity, const QString &summary,
           const QString &detail, bool increment = true);
  void remove(const QString &key);
  void clear();

  void reportApiError(const ApiErrorInfo &error);
  void reportSkippedEvents(int count);

  bool isEmpty() const { return m_issues.isEmpty(); }
  int totalCount() const { return m_issues.size(); }
  int errorCount() const;
  int warningCount() const;
  IssueSeverity highestSeverity() const;
  QList<IssueEntry> issues() const { return m_issues; }

signals:
  void changed();

private:
  QList<IssueEntry> m_issues;
};

}