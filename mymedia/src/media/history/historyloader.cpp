#include "media/history/historyloader.h"
#include <common-qt/path_utils.h>
#include <common-qt/prelude.h>

// Log file names can contain literal `$`, so expand only `~` and file:// URLs here.
static QString resolveCandidate(QString str) {
  return CommonUi::PathUtils::expandUserPath(str);
}

QString HistoryLoader::extractPathFromLine(const QString &rawLine) {
  QString line = rawLine.trimmed();
  if (line.isEmpty()) {
    return {};
  }

  static const QRegularExpression leadingBracket(R"(^\[[^\]]+\]\s*)");
  static const QRegularExpression isoDateRegex(R"(^\d{4}-\d{2}-\d{2}[ T]\d{2}:\d{2}(:\d{2})?\s*)");
  line.remove(leadingBracket);
  line.remove(isoDateRegex);
  line = line.trimmed();

  if ((line.startsWith('"') && line.endsWith('"') && line.length() >= 2) ||
      (line.startsWith('\'') && line.endsWith('\'') && line.length() >= 2)) {
    line = line.mid(1, line.length() - 2).trimmed();
  }

  QString candidate = resolveCandidate(line);
  if (QFileInfo::exists(candidate))
    return candidate;

  static const QRegularExpression trailingParen(R"(\s*\([^)]*\)\s*$)");
  if (line.contains(trailingParen)) {
    QString stripped = line;
    stripped.remove(trailingParen);
    QString c2 = resolveCandidate(stripped);
    if (QFileInfo::exists(c2))
      return c2;
  }

  static const QRegularExpression quotedPathRegex(R"(["']([^"']+)["'])");
  auto match = quotedPathRegex.match(line);
  if (match.hasMatch()) {
    QString c3 = resolveCandidate(match.captured(1));
    if (QFileInfo::exists(c3))
      return c3;
  }

  static const QRegularExpression extRegex(
      R"((.*?\.(mp4|mkv|avi|mov|webm|flv|wmv|m4v|ts|mp3|flac|wav|m4a|opus|ogg|aac)(\.!qB)?)(\s.*)?$)",
      QRegularExpression::CaseInsensitiveOption);
  auto extMatch = extRegex.match(line);
  if (extMatch.hasMatch()) {
    QString c4 = resolveCandidate(extMatch.captured(1));
    if (QFileInfo::exists(c4))
      return c4;
    candidate = c4;
  } else if (line.contains(trailingParen)) {
    QString stripped = line;
    stripped.remove(trailingParen);
    candidate = resolveCandidate(stripped);
  }

  if (!candidate.isEmpty() && !QFileInfo(candidate).isAbsolute()) {
    const QString homeRel = QDir::homePath() + "/" + candidate;
    if (QFileInfo::exists(homeRel))
      return homeRel;
  }

  if (!QFileInfo::exists(candidate)) {
    if (QFileInfo::exists(candidate + ".!qB"))
      return candidate + ".!qB";
    if (candidate.endsWith(".!qB", Qt::CaseInsensitive)) {
      const QString cleanWithoutQb = candidate.left(candidate.length() - 4);
      if (QFileInfo::exists(cleanWithoutQb))
        return cleanWithoutQb;
    }
  }

  return candidate;
}

QDateTime HistoryLoader::parseTimestampFromLine(const QString &line) {
  if (!line.startsWith('[')) {
    return QDateTime();
  }
  int endBracket = line.indexOf(']');
  if (endBracket <= 1) {
    return QDateTime();
  }
  QString tsStr = line.mid(1, endBracket - 1).trimmed();
  QDateTime dt = QDateTime::fromString(tsStr, "yyyy-MM-dd hh:mm:ss");
  if (dt.isValid()) {
    return dt.toUTC();
  }
  dt = QLocale::c().toDateTime(tsStr, "dd/MMM/yy hh:mm:ss");
  if (dt.isValid()) {
    return dt.toUTC();
  }
  dt = QDateTime::fromString(tsStr, Qt::ISODate);
  if (dt.isValid()) {
    return dt.toUTC();
  }
  static const QRegularExpression customRegex(
      R"([A-Za-z]+/[A-Za-z]+\s+(\d{1,2}/\d{1,2}/\d{4})\s+(\d{1,2}:\d{2}:\d{2}))");
  auto match = customRegex.match(tsStr);
  if (match.hasMatch()) {
    QString datePart = match.captured(1);
    QString timePart = match.captured(2);
    dt = QDateTime::fromString(datePart + " " + timePart, "dd/MM/yyyy hh:mm:ss");
    if (dt.isValid())
      return dt.toUTC();
  }
  return QDateTime();
}

void HistoryLoader::visitNewestFirst(const QString &path,
                                    const std::function<bool(const QString &)> &visit) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    return;
  }

  constexpr qint64 blockSize = 64 * 1024;
  qint64 end = file.size();
  qint64 lineEnd = end;
  while (end > 0) {
    const qint64 start = std::max<qint64>(0, end - blockSize);
    if (!file.seek(start)) {
      return;
    }
    const QByteArray block = file.read(end - start);
    if (block.size() != end - start) {
      return;
    }

    // Each newline ends the previous line and starts the next. Offset zero
    // acts as a final boundary for the first line, including a one-line log.
    auto visitLine = [&](qsizetype offset) {
      const qint64 length = lineEnd - (start + offset);
      if (length == 0) {
        return true;
      }
      if (lineEnd <= end) {
        return visit(QString::fromUtf8(block.constData() + offset, length));
      }
      // The line crosses a block boundary. Decode only after reassembling
      // the complete byte range so a split UTF-8 character stays intact.
      if (!file.seek(start + offset)) {
        return false;
      }
      const QByteArray bytes = file.read(length);
      return bytes.size() == length && visit(QString::fromUtf8(bytes));
    };
    for (qsizetype i = block.size(); i > 0; --i) {
      if (block.at(i - 1) == '\n') {
        if (!visitLine(i)) {
          return;
        }
        lineEnd = start + i - 1;
      }
    }
    if (start == 0) {
      visitLine(0);
    }
    end = start;
  }
}

QList<HistoryEntry> HistoryLoader::load(const QString &historyFilePath) {
  QList<HistoryEntry> entries;
  QSet<QPair<QString, QString>> seenKeys;
  visitNewestFirst(historyFilePath, [&](const QString &line) {
    const QString cleanPath = extractPathFromLine(line);
    if (cleanPath.isEmpty()) {
      return true;
    }

    QFileInfo info(cleanPath);
    const bool exists = info.exists();
    const bool isIncomplete = cleanPath.endsWith(".!qB", Qt::CaseInsensitive);

    QString fileName = info.fileName().isEmpty() ? cleanPath : info.fileName();
    if (isIncomplete && fileName.endsWith(".!qB", Qt::CaseInsensitive)) {
      fileName.chop(4);
    }

    const QPair<QString, QString> key{cleanPath, fileName};
    if (seenKeys.contains(key)) {
      return true;
    }
    seenKeys.insert(key);

    const QString directory = info.dir().absolutePath();
    QDateTime ts = HistoryLoader::parseTimestampFromLine(line);

    HistoryEntry entry;
    entry.rawPath = cleanPath;
    entry.fileName = fileName;
    entry.directory = directory;
    entry.exists = exists;
    entry.isIncomplete = isIncomplete;
    entry.timestamp = ts;
    entries.append(entry);
    return true;
  });

  return entries;
}
