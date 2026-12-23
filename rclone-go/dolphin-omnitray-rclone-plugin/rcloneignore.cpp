// SPDX-License-Identifier: GPL-3.0-or-later
#include "rcloneignore.h"

#include <algorithm>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

namespace {

QStringList splitLines(const QString &text) {
  return text.split(QRegularExpression(QStringLiteral("\\r?\\n")),
                    Qt::KeepEmptyParts);
}

QString indentOf(const QString &line) {
  int length = 0;
  while (length < line.size() && (line.at(length) == QLatin1Char(' ') ||
                                  line.at(length) == QLatin1Char('\t'))) {
    ++length;
  }
  return line.left(length);
}

int indentWidth(const QString &line) {
  int width = 0;
  for (const QChar ch : indentOf(line)) {
    width += ch == QLatin1Char('\t') ? 8 : 1;
  }
  return width;
}

QString withoutComment(const QString &text) {
  QChar quote;
  bool escaped = false;
  for (int i = 0; i < text.size(); ++i) {
    const QChar ch = text.at(i);
    if (escaped) {
      escaped = false;
      continue;
    }
    if (quote == QLatin1Char('"') && ch == QLatin1Char('\\')) {
      escaped = true;
      continue;
    }
    if (!quote.isNull()) {
      if (ch == quote) {
        if (quote == QLatin1Char('\'') && i + 1 < text.size() &&
            text.at(i + 1) == quote) {
          ++i;
          continue;
        }
        quote = QChar();
      }
      continue;
    }
    if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
      quote = ch;
    } else if (ch == QLatin1Char('#') && (i == 0 || text.at(i - 1).isSpace())) {
      return text.left(i).trimmed();
    }
  }
  return text.trimmed();
}

QString scalarValue(QString value) {
  value = withoutComment(value).trimmed();
  if (value.size() >= 2 && value.startsWith(QLatin1Char('"')) &&
      value.endsWith(QLatin1Char('"'))) {
    const QJsonDocument doc =
        QJsonDocument::fromJson(QByteArray("[") + value.toUtf8() + "]");
    if (doc.isArray() && doc.array().size() == 1) {
      return doc.array().at(0).toString();
    }
    QString decoded;
    const QString body = value.mid(1, value.size() - 2);
    auto appendCodepoint = [&decoded](uint codepoint) {
      if (codepoint > 0x10ffff ||
          (codepoint >= 0xd800 && codepoint <= 0xdfff)) {
        return false;
      }
      if (codepoint <= 0xffff) {
        decoded.append(QChar(static_cast<ushort>(codepoint)));
      } else {
        codepoint -= 0x10000;
        decoded.append(QChar(static_cast<ushort>(0xd800 + (codepoint >> 10))));
        decoded.append(QChar(static_cast<ushort>(0xdc00 + (codepoint & 0x3ff))));
      }
      return true;
    };
    for (int i = 0; i < body.size(); ++i) {
      const QChar ch = body.at(i);
      if (ch != QLatin1Char('\\')) {
        decoded.append(ch);
        continue;
      }
      if (++i >= body.size()) {
        return {};
      }
      const QChar escaped = body.at(i);
      if (escaped == QLatin1Char('x') || escaped == QLatin1Char('u') ||
          escaped == QLatin1Char('U')) {
        const int digits = escaped == QLatin1Char('x')
                               ? 2
                               : escaped == QLatin1Char('u') ? 4 : 8;
        if (i + digits >= body.size()) {
          return {};
        }
        bool ok = false;
        const uint codepoint = body.mid(i + 1, digits).toUInt(&ok, 16);
        if (!ok || !appendCodepoint(codepoint)) {
          return {};
        }
        i += digits;
        continue;
      }
      QChar replacement;
      if (escaped == QLatin1Char('0')) {
        replacement = QChar(0x0000);
      } else if (escaped == QLatin1Char('a')) {
        replacement = QChar(0x0007);
      } else if (escaped == QLatin1Char('b')) {
        replacement = QChar(0x0008);
      } else if (escaped == QLatin1Char('t')) {
        replacement = QLatin1Char('\t');
      } else if (escaped == QLatin1Char(' ')) {
        replacement = QLatin1Char(' ');
      } else if (escaped == QLatin1Char('n')) {
        replacement = QLatin1Char('\n');
      } else if (escaped == QLatin1Char('v')) {
        replacement = QChar(0x000b);
      } else if (escaped == QLatin1Char('f')) {
        replacement = QChar(0x000c);
      } else if (escaped == QLatin1Char('r')) {
        replacement = QLatin1Char('\r');
      } else if (escaped == QLatin1Char('e')) {
        replacement = QChar(0x001b);
      } else if (escaped == QLatin1Char('N')) {
        replacement = QChar(0x0085);
      } else if (escaped == QLatin1Char('_')) {
        replacement = QChar(0x00a0);
      } else if (escaped == QLatin1Char('L')) {
        replacement = QChar(0x2028);
      } else if (escaped == QLatin1Char('P')) {
        replacement = QChar(0x2029);
      } else if (escaped == QLatin1Char('"') ||
                 escaped == QLatin1Char('\\') ||
                 escaped == QLatin1Char('/')) {
        replacement = escaped;
      } else {
        return {};
      }
      decoded.append(replacement);
    }
    return decoded;
  }
  if (value.size() >= 2 && value.startsWith(QLatin1Char('\'')) &&
      value.endsWith(QLatin1Char('\''))) {
    return QString(value.mid(1, value.size() - 2))
        .replace(QStringLiteral("''"), QStringLiteral("'"));
  }
  return value;
}

bool parseListItem(const QString &line, QString *value) {
  const QString trimmed = line.trimmed();
  if (!trimmed.startsWith(QLatin1Char('-')) ||
      (trimmed.size() > 1 && !trimmed.at(1).isSpace())) {
    return false;
  }
  if (value) {
    *value = scalarValue(trimmed.mid(1));
  }
  return true;
}

bool isMeaningful(const QString &line) {
  const QString trimmed = line.trimmed();
  return !trimmed.isEmpty() && !trimmed.startsWith(QLatin1Char('#'));
}

QString mappingKey(const QString &line) {
  const QString text = withoutComment(line.trimmed());
  const qsizetype colon = text.indexOf(QLatin1Char(':'));
  return colon < 0 ? QString() : text.left(colon).trimmed();
}

QString mappingValue(const QString &line) {
  const QString text = withoutComment(line.trimmed());
  const qsizetype colon = text.indexOf(QLatin1Char(':'));
  return colon < 0 ? QString() : text.mid(colon + 1).trimmed();
}

bool parseFlowList(const QString &value, QStringList *items) {
  const QString cleaned = withoutComment(value).trimmed();
  if (!cleaned.startsWith(QLatin1Char('[')) ||
      !cleaned.endsWith(QLatin1Char(']'))) {
    return false;
  }
  const QString body = cleaned.mid(1, cleaned.size() - 2).trimmed();
  if (body.isEmpty()) {
    items->clear();
    return true;
  }
  QStringList parts;
  QChar quote;
  bool escaped = false;
  int start = 0;
  for (int i = 0; i < body.size(); ++i) {
    const QChar ch = body.at(i);
    if (escaped) {
      escaped = false;
      continue;
    }
    if (quote == QLatin1Char('"') && ch == QLatin1Char('\\')) {
      escaped = true;
      continue;
    }
    if (!quote.isNull()) {
      if (ch == quote) {
        quote = QChar();
      }
      continue;
    }
    if (ch == QLatin1Char('"') || ch == QLatin1Char('\'')) {
      quote = ch;
    } else if (ch == QLatin1Char(',')) {
      parts.append(body.mid(start, i - start).trimmed());
      start = i + 1;
    }
  }
  if (!quote.isNull() || escaped) {
    return false;
  }
  parts.append(body.mid(start).trimmed());
  QStringList parsed;
  for (const QString &part : parts) {
    if (part.isEmpty()) {
      return false;
    }
    parsed.append(scalarValue(part));
  }
  *items = parsed;
  return true;
}

QString flowList(const QStringList &items) {
  QJsonArray array;
  for (const QString &item : items) {
    array.append(item);
  }
  return QString::fromUtf8(QJsonDocument(array).toJson(QJsonDocument::Compact));
}

bool remoteIdentityMatches(const QStringList &lines, int start, int end,
                           const QString &expectedPath,
                           const QString &expectedRemote) {
  if (expectedPath.isEmpty() && expectedRemote.isEmpty()) {
    return true;
  }
  const int itemIndent = indentWidth(lines.at(start));
  int fieldIndent = -1;
  for (int i = start + 1; i < end; ++i) {
    if (!isMeaningful(lines.at(i)) || parseListItem(lines.at(i), nullptr)) {
      continue;
    }
    const int indent = indentWidth(lines.at(i));
    if (indent > itemIndent && (fieldIndent < 0 || indent < fieldIndent)) {
      fieldIndent = indent;
    }
  }
  QString path;
  QString remote;
  for (int i = start; i < end; ++i) {
    QString text = lines.at(i).trimmed();
    if (i == start && text.startsWith(QLatin1Char('-'))) {
      text = text.mid(1).trimmed();
    } else if (indentWidth(lines.at(i)) != fieldIndent) {
      continue;
    }
    const qsizetype colon = text.indexOf(QLatin1Char(':'));
    if (colon < 0) {
      continue;
    }
    const QString key = text.left(colon).trimmed();
    const QString value = scalarValue(text.mid(colon + 1));
    if (key == QStringLiteral("path")) {
      path = value;
    } else if (key == QStringLiteral("remote")) {
      remote = value;
    }
  }
  return (expectedPath.isEmpty() || path == expectedPath) &&
         (expectedRemote.isEmpty() || remote == expectedRemote);
}

QString quoteYaml(const QString &value) {
  QJsonArray array;
  array.append(value);
  const QByteArray json = QJsonDocument(array).toJson(QJsonDocument::Compact);
  return QString::fromUtf8(json.mid(1, json.size() - 2));
}

struct ArgsBlock {
  int keyLine = -1;
  int endLine = -1;
  int indent = 0;
  bool inlineEmpty = false;
  bool inlineList = false;
  QString inlinePrefix;
  QStringList inlineValues;
};

bool remoteRange(const QStringList &lines, int requestedIndex, int *start,
                 int *end) {
  int watcherIndent = -1;
  int watcherFieldIndent = -1;
  int remotesLine = -1;
  int remotesIndent = -1;
  for (int i = 0; i < lines.size(); ++i) {
    if (!isMeaningful(lines.at(i))) {
      continue;
    }
    const QString text = withoutComment(lines.at(i).trimmed());
    const int indent = indentWidth(lines.at(i));
    if (watcherIndent < 0 && indent == 0 &&
        mappingKey(text) == QStringLiteral("rclone_watcher")) {
      watcherIndent = indent;
      continue;
    }
    if (watcherIndent >= 0 && indent <= watcherIndent &&
        mappingKey(text) != QStringLiteral("rclone_watcher")) {
      watcherIndent = -1;
      watcherFieldIndent = -1;
    }
    if (watcherIndent >= 0 && indent > watcherIndent) {
      if (watcherFieldIndent < 0) {
        watcherFieldIndent = indent;
      }
      if (indent == watcherFieldIndent &&
          mappingKey(text) == QStringLiteral("remotes")) {
        remotesLine = i;
        remotesIndent = indent;
        break;
      }
    }
  }
  if (remotesLine < 0) {
    return false;
  }

  int sequenceIndent = -1;
  for (int i = remotesLine + 1; i < lines.size(); ++i) {
    if (!isMeaningful(lines.at(i))) {
      continue;
    }
    const int indent = indentWidth(lines.at(i));
    if (indent < remotesIndent ||
        (indent == remotesIndent && !parseListItem(lines.at(i), nullptr))) {
      break;
    }
    if (parseListItem(lines.at(i), nullptr)) {
      sequenceIndent = indent;
      break;
    }
  }
  if (sequenceIndent < 0) {
    return false;
  }

  int index = -1;
  for (int i = remotesLine + 1; i < lines.size(); ++i) {
    if (!isMeaningful(lines.at(i))) {
      continue;
    }
    const int indent = indentWidth(lines.at(i));
    if (indent < remotesIndent ||
        (indent == remotesIndent && !parseListItem(lines.at(i), nullptr))) {
      break;
    }
    if (indent == sequenceIndent && parseListItem(lines.at(i), nullptr)) {
      ++index;
      if (index == requestedIndex) {
        *start = i;
        *end = lines.size();
        for (int j = i + 1; j < lines.size(); ++j) {
          if (!isMeaningful(lines.at(j))) {
            continue;
          }
          const int nextIndent = indentWidth(lines.at(j));
          if (nextIndent <= sequenceIndent) {
            *end = j;
            break;
          }
        }
        return true;
      }
    }
  }
  return false;
}

bool argsBlock(const QStringList &lines, int itemStart, int itemEnd,
               ArgsBlock *block) {
  const int itemIndent = indentWidth(lines.at(itemStart));
  int fieldIndent = -1;
  for (int i = itemStart + 1; i < itemEnd; ++i) {
    if (!isMeaningful(lines.at(i)) || parseListItem(lines.at(i), nullptr)) {
      continue;
    }
    const int indent = indentWidth(lines.at(i));
    if (indent > itemIndent && (fieldIndent < 0 || indent < fieldIndent)) {
      fieldIndent = indent;
    }
  }

  int keyLine = -1;
  int keyIndent = 0;
  QString value;
  if (mappingKey(lines.at(itemStart).trimmed().mid(1).trimmed()) ==
      QStringLiteral("args")) {
    keyLine = itemStart;
    keyIndent = itemIndent + 2;
    value = mappingValue(lines.at(itemStart).trimmed().mid(1).trimmed());
    block->inlinePrefix =
        lines.at(itemStart).left(lines.at(itemStart).indexOf(QStringLiteral("args:")));
  } else {
    for (int i = itemStart + 1; i < itemEnd; ++i) {
      if (!isMeaningful(lines.at(i)) || indentWidth(lines.at(i)) != fieldIndent ||
          mappingKey(lines.at(i)) != QStringLiteral("args")) {
        continue;
      }
      keyLine = i;
      keyIndent = indentWidth(lines.at(i));
      value = mappingValue(lines.at(i));
      block->inlinePrefix =
          lines.at(i).left(lines.at(i).indexOf(QStringLiteral("args:")));
      break;
    }
  }
  if (keyLine < 0) {
    return true;
  }

  block->keyLine = keyLine;
  block->indent = keyIndent;
  block->endLine = itemEnd;
  for (int j = keyLine + 1; j < itemEnd; ++j) {
    if (!isMeaningful(lines.at(j))) {
      continue;
    }
    const int indent = indentWidth(lines.at(j));
    if (indent < keyIndent ||
        (indent == keyIndent && !parseListItem(lines.at(j), nullptr))) {
      block->endLine = j;
      break;
    }
  }
  if (value.isEmpty()) {
    return true;
  }
  if (value == QStringLiteral("null") || value == QStringLiteral("~")) {
    block->inlineEmpty = true;
    return true;
  }
  if (value.startsWith(QLatin1Char('['))) {
    if (!parseFlowList(value, &block->inlineValues)) {
      return false;
    }
    block->inlineList = true;
    block->inlineEmpty = block->inlineValues.isEmpty();
    return true;
  }
  return false;
}

bool collectExcludeLines(const QStringList &lines, const ArgsBlock &block,
                         const QString &pattern, QVector<int> *removeLines,
                         bool *found) {
  if (block.inlineList) {
    QString previous;
    for (const QString &value : block.inlineValues) {
      if (previous == QStringLiteral("--exclude") && value == pattern) {
        *found = true;
      }
      const QString prefix = QStringLiteral("--exclude=");
      if (value.startsWith(prefix) && value.mid(prefix.size()) == pattern) {
        *found = true;
      }
      previous = value;
    }
  }
  QString previous;
  int previousLine = -1;
  for (int i = block.keyLine + 1; i < block.endLine; ++i) {
    QString value;
    if (!parseListItem(lines.at(i), &value)) {
      continue;
    }
    if (previous == QStringLiteral("--exclude")) {
      if (value == pattern) {
        *found = true;
        if (removeLines) {
          removeLines->append(previousLine);
          removeLines->append(i);
        }
      }
    }
    const QString prefix = QStringLiteral("--exclude=");
    if (value.startsWith(prefix) && value.mid(prefix.size()) == pattern) {
      *found = true;
      if (removeLines) {
        removeLines->append(i);
      }
    }
    previous = value;
    previousLine = i;
  }
  return true;
}

bool readConfig(const QString &path, QStringList *lines,
                QFile::Permissions *permissions, QString *newline,
                QString *error) {
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) {
    if (error) {
      *error =
          QStringLiteral("Could not read %1: %2").arg(path, file.errorString());
    }
    return false;
  }
  const QByteArray bytes = file.readAll();
  *permissions = QFileInfo(file).permissions();
  file.close();
  const QString text = QString::fromUtf8(bytes);
  *newline = text.contains(QStringLiteral("\r\n")) ? QStringLiteral("\r\n")
                                                   : QStringLiteral("\n");
  *lines = splitLines(text);
  return true;
}

bool hasPattern(const QStringList &lines, const RcloneExcludeEdit &edit,
                const QString &pattern) {
  int start = -1;
  int end = -1;
  if (!remoteRange(lines, edit.configIndex, &start, &end) ||
      !remoteIdentityMatches(lines, start, end, edit.configLocalPath,
                             edit.configRemotePath)) {
    return false;
  }
  ArgsBlock block;
  if (!argsBlock(lines, start, end, &block) || block.keyLine < 0) {
    return false;
  }
  bool found = false;
  collectExcludeLines(lines, block, pattern, nullptr, &found);
  return found;
}

bool addPattern(QStringList *lines, const RcloneExcludeEdit &edit,
                const QString &pattern, QString *error) {
  int start = -1;
  int end = -1;
  if (!remoteRange(*lines, edit.configIndex, &start, &end) ||
      !remoteIdentityMatches(*lines, start, end, edit.configLocalPath,
                             edit.configRemotePath)) {
    if (error) {
      *error = QStringLiteral(
                   "Could not verify rclone_watcher.remotes[%1] in the config")
                   .arg(edit.configIndex);
    }
    return false;
  }

  ArgsBlock block;
  if (!argsBlock(*lines, start, end, &block)) {
    if (error) {
      *error = QStringLiteral(
          "The selected remote has an unsupported inline args value");
    }
    return false;
  }
  if (block.keyLine >= 0 && hasPattern(*lines, edit, pattern)) {
    return true;
  }

  if (block.keyLine >= 0 && block.inlineList) {
    QStringList values = block.inlineValues;
    values.append(QStringLiteral("--exclude"));
    values.append(pattern);
    (*lines)[block.keyLine] = block.inlinePrefix + QStringLiteral("args:");
    QStringList additions;
    const QString pad(block.indent + 2, QLatin1Char(' '));
    for (const QString &value : values) {
      additions.append(pad + QStringLiteral("- ") + quoteYaml(value));
    }
    for (int i = 0; i < additions.size(); ++i) {
      lines->insert(block.keyLine + 1 + i, additions.at(i));
    }
    return true;
  }

  QStringList additions;
  int indent =
      block.keyLine >= 0 ? block.indent + 2 : indentWidth(lines->at(start)) + 4;
  if (block.keyLine >= 0 && !block.inlineEmpty) {
    for (int i = block.keyLine + 1; i < block.endLine; ++i) {
      if (parseListItem(lines->at(i), nullptr)) {
        indent = indentWidth(lines->at(i));
        break;
      }
    }
  }
  const QString pad(indent, QLatin1Char(' '));
  if (block.keyLine < 0) {
    additions.append(
        QString(indentWidth(lines->at(start)) + 2, QLatin1Char(' ')) +
        QStringLiteral("args:"));
  } else if (block.inlineEmpty) {
    const QString prefix = indentOf(lines->at(block.keyLine));
    (*lines)[block.keyLine] = prefix + QStringLiteral("args:");
  }
  additions.append(pad + QStringLiteral("- \"--exclude\""));
  additions.append(pad + QStringLiteral("- ") + quoteYaml(pattern));

  int insertion = block.keyLine < 0 ? end : block.endLine;
  if (block.keyLine >= 0) {
    insertion = block.keyLine + 1;
    for (int i = block.keyLine + 1; i < block.endLine; ++i) {
      QString ignored;
      if (parseListItem(lines->at(i), &ignored)) {
        insertion = i + 1;
      }
    }
  }
  for (int i = 0; i < additions.size(); ++i) {
    lines->insert(insertion + i, additions.at(i));
  }
  return true;
}

bool removePattern(QStringList *lines, const RcloneExcludeEdit &edit,
                   const QString &pattern, QString *error) {
  int start = -1;
  int end = -1;
  if (!remoteRange(*lines, edit.configIndex, &start, &end) ||
      !remoteIdentityMatches(*lines, start, end, edit.configLocalPath,
                             edit.configRemotePath)) {
    if (error) {
      *error = QStringLiteral(
                   "Could not verify rclone_watcher.remotes[%1] in the config")
                   .arg(edit.configIndex);
    }
    return false;
  }
  ArgsBlock block;
  if (!argsBlock(*lines, start, end, &block)) {
    if (error) {
      *error = QStringLiteral(
          "The selected remote has an unsupported inline args value");
    }
    return false;
  }
  if (block.keyLine < 0) {
    return true;
  }
  if (block.inlineList) {
    QStringList kept;
    bool foundInline = false;
    for (int i = 0; i < block.inlineValues.size(); ++i) {
      const QString value = block.inlineValues.at(i);
      if (value == QStringLiteral("--exclude") &&
          i + 1 < block.inlineValues.size() &&
          block.inlineValues.at(i + 1) == pattern) {
        foundInline = true;
        ++i;
        continue;
      }
      const QString prefix = QStringLiteral("--exclude=");
      if (value.startsWith(prefix) && value.mid(prefix.size()) == pattern) {
        foundInline = true;
        continue;
      }
      kept.append(value);
    }
    if (foundInline) {
      (*lines)[block.keyLine] =
          block.inlinePrefix + QStringLiteral("args: ") + flowList(kept);
    }
    return true;
  }
  QVector<int> remove;
  bool found = false;
  collectExcludeLines(*lines, block, pattern, &remove, &found);
  if (!found) {
    return true;
  }
  std::sort(remove.begin(), remove.end());
  remove.erase(std::unique(remove.begin(), remove.end()), remove.end());
  for (auto it = remove.crbegin(); it != remove.crend(); ++it) {
    lines->removeAt(*it);
  }
  return true;
}

} // namespace

namespace RcloneIgnore {

QString configPath(const RootsConfig &config) {
  if (!config.configPath.isEmpty()) {
    QString path = config.configPath.trimmed();
    if (!path.isEmpty()) {
      if (path == QStringLiteral("~")) {
        path = QDir::homePath();
      } else if (path.startsWith(QStringLiteral("~/"))) {
        path = QDir(QDir::homePath()).filePath(path.mid(2));
      }
      return QDir::cleanPath(path);
    }
  }

  QString syncRepo = qEnvironmentVariable("DOTFILES_SYNC_REPO").trimmed();
  if (syncRepo == QStringLiteral("~")) {
    syncRepo = QDir::homePath();
  } else if (syncRepo.startsWith(QStringLiteral("~/"))) {
    syncRepo = QDir(QDir::homePath()).filePath(syncRepo.mid(2));
  }
  if (!syncRepo.isEmpty()) {
    const QString candidate =
        QDir(syncRepo).filePath(QStringLiteral("config.yaml"));
    const QFileInfo info(candidate);
    if (info.isFile() && info.isReadable()) {
      return info.absoluteFilePath();
    }
  }

  const QString xdg =
      QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
  return QDir(xdg).filePath(QStringLiteral("mytoolbox/config.yaml"));
}

bool canEdit(const QString &path) {
  const QFileInfo file(path);
  const QFileInfo directory(file.absolutePath());
  return file.isFile() && file.isReadable() && directory.isDir() &&
         directory.isWritable();
}

bool hasRemoteExclude(const QString &path, int configIndex,
                      const QString &configLocalPath,
                      const QString &configRemotePath, const QString &pattern) {
  QStringList lines;
  QFile::Permissions permissions;
  QString newline;
  if (!readConfig(path, &lines, &permissions, &newline, nullptr)) {
    return false;
  }
  return hasPattern(lines, {configIndex, configLocalPath, configRemotePath, {}},
                    pattern);
}

bool apply(const QString &path, const QVector<RcloneExcludeEdit> &edits,
           bool add, QString *error) {
  if (edits.isEmpty()) {
    return true;
  }
  if (!canEdit(path)) {
    if (error) {
      *error = QStringLiteral("MyToolbox config is not writable: %1").arg(path);
    }
    return false;
  }

  QLockFile lock(path + QStringLiteral(".dolphin-ignore.lock"));
  lock.setStaleLockTime(30000);
  if (!lock.tryLock(5000)) {
    if (error) {
      *error = QStringLiteral("Could not lock MyToolbox config for editing");
    }
    return false;
  }

  QStringList lines;
  QFile::Permissions permissions;
  QString newline;
  if (!readConfig(path, &lines, &permissions, &newline, error)) {
    return false;
  }

  QVector<RcloneExcludeEdit> ordered = edits;
  std::sort(ordered.begin(), ordered.end(),
            [](const auto &left, const auto &right) {
              return left.configIndex > right.configIndex;
            });
  for (const RcloneExcludeEdit &edit : ordered) {
    QStringList patterns = edit.patterns;
    patterns.removeDuplicates();
    for (const QString &pattern : patterns) {
      const bool ok = add ? addPattern(&lines, edit, pattern, error)
                          : removePattern(&lines, edit, pattern, error);
      if (!ok) {
        return false;
      }
    }
  }

  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
    if (error) {
      *error = QStringLiteral("Could not write %1: %2")
                   .arg(path, file.errorString());
    }
    return false;
  }
  file.setPermissions(permissions);
  const QByteArray output = lines.join(newline).toUtf8();
  if (file.write(output) != output.size() || !file.commit()) {
    if (error) {
      *error =
          QStringLiteral("Could not save %1: %2").arg(path, file.errorString());
    }
    return false;
  }
  return true;
}

} // namespace RcloneIgnore
