#pragma once

#include "media/history/historyentry.h"
#include <QList>
#include <functional>

// Loads playback history from local media sources.

class HistoryLoader {
public:
  static QList<HistoryEntry> load(const QString &historyFilePath);
  // Reads backwards in blocks. Return false from the visitor to stop at the first match.
  static void visitNewestFirst(const QString &path, const std::function<bool(const QString &)> &visit);
  static QString extractPathFromLine(const QString &rawLine);
  static QDateTime parseTimestampFromLine(const QString &line);
};
