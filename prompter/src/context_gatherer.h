#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

#include <stdexcept>

// Gathers repository context for Prompter requests.

namespace Prompter {

class RequestError : public std::runtime_error {
public:
  explicit RequestError(const QString &message)
      : std::runtime_error(message.toStdString()) {}
};

struct ContextResult {
  QString output;
  QStringList errors;
  QStringList entries;
};

QJsonObject normalizeContextRequest(const QJsonObject &request);
ContextResult gatherContext(const QString &root, const QJsonArray &requests,
                            int maxOutputChars = 120000);

} // namespace Prompter
