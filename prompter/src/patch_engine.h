#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <stdexcept>

// Applies operation plans as patches with structured errors.

namespace Prompter {

class PatchError : public std::runtime_error {
public:
  explicit PatchError(const QString &message)
      : std::runtime_error(message.toStdString()) {}
};

struct OperationPlan {
  QString kind;
  QString path;
  QString source;
  QString destination;
  QString content;
  QJsonObject operation;
  int appliedEdits = 0;
  int totalEdits = 0;
};

struct ApplyResult {
  QVector<OperationPlan> applied;
  QJsonArray failures;
};

QStringList semanticValidate(const QJsonObject &plan);
QStringList semanticValidateOp(const QJsonValue &operation);

ApplyResult applyOperations(const QJsonArray &operations, const QString &base,
                            bool partial);

QString retryInstructions();
QString makeUnifiedDiff(const QString &original, const QString &updated,
                        const QString &path);
QString safeJoin(const QString &base, const QString &relative);

} // namespace Prompter
