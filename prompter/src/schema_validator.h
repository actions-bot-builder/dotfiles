#pragma once

#include <QJsonObject>
#include <QStringList>

namespace Prompter {

QStringList validateAgainstSchema(const QJsonObject &plan,
                                  const QJsonObject &schema);

} // namespace Prompter
