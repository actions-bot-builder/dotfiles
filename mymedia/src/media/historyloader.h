#pragma once

#include "media/historyentry.h"
#include <QList>
#include <functional>

class HistoryLoader {
public:
  static QList<HistoryEntry> load(const QString &historyFilePath);
  // Reads backwards in blocks. Return false from the visitor to stop at the first match.
  static void visitNewestFirst(const QString &path, const std::function<bool(const QString &)> &visit);
  static QString extractPathFromLine(const QString &rawLine);
  static QDateTime parseTimestampFromLine(const QString &line);
};
