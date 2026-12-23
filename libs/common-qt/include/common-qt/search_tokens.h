#pragma once

#include <QStringList>

namespace CommonUi::Text {

/// Splits quoted search terms and case-folds them using Qt.
QStringList searchTokens(const QString &query);

} // namespace CommonUi::Text
