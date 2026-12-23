#pragma once

#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

// Dry-run findings and result reporting.

namespace Prompter {

struct Finding {
  QString severity;
  QString location;
  QString message;

  QString render() const {
    return QStringLiteral("[%1] %2: %3").arg(severity, location, message);
  }
};

QVector<Finding> runDryRun(const QJsonObject &plan, const QString &repository,
                           const QStringList &schemaErrors = {});

} // namespace Prompter
