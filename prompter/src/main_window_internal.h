#pragma once

#include "json_parser.h"

#include <common-qt/theme.h>

#include <QColor>
#include <QDir>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <QVector>

// Internal path, theme and formatting helpers for the Prompter window.

namespace Prompter {

QString schemaFilePath(const QString &applicationDirectory = QString());
bool isValidContextRequestPayload(const QString &text, QJsonObject *planOut = nullptr);

/// A failed dry-run row: dark red fill with a readable red ink, shared by the
/// whole row and by a single path that does not exist.
inline QColor failedRowBackground() {
  return CommonUi::themeColor(CommonUi::ColorRole::ErrorSurface);
}

inline QColor failedRowInk() {
  return CommonUi::themeColor(CommonUi::ColorRole::Error);
}

inline QString canonicalRepository(const QString &repository) {
  const QFileInfo info(repository);
  return info.canonicalFilePath().isEmpty() ? QDir::cleanPath(info.absoluteFilePath())
                                            : info.canonicalFilePath();
}

inline QString joinFindings(const QVector<Finding> &findings, int limit = -1) {
  QStringList lines;
  int count = 0;
  for (const Finding &finding : findings) {
    if (limit >= 0 && count++ >= limit) {
      break;
    }
    lines.append(finding.render());
  }
  return lines.join(QLatin1Char('\n'));
}

} // namespace Prompter
