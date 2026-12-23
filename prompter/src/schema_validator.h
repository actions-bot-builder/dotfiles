#pragma once

#include <QJsonObject>
#include <QStringList>

// Validates JSON plans against a schema.

namespace Prompter {

QStringList validateAgainstSchema(const QJsonObject &plan,
                                  const QJsonObject &schema);

} // namespace Prompter
