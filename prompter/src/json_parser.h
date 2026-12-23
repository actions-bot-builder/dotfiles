#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>

// Parses and validates JSON operation plans.

namespace Prompter {

struct ParseOutcome {
  QJsonObject plan;
  QString normalizedText;
  QStringList repairs;
  QString error;
  int errorLine = 0;
  int errorColumn = 0;
  bool ok() const { return error.isEmpty(); }
};

ParseOutcome parseJsonWithRepairs(const QString &raw);

QString prettyJson(const QJsonObject &object);

} // namespace Prompter
