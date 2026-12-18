// SPDX-License-Identifier: GPL-3.0-or-later
#include "rcloneignore.h"

#include <algorithm>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLockFile>
#include <QSaveFile>
#include <QStandardPaths>

namespace {

QStringList splitLines(const QString &text) {
  const QString newline = text.contains(QStringLiteral("\r\n"))
                              ? QStringLiteral("\r\n")
                              : QStringLiteral("\n");
  return text.split(newline, Qt::KeepEmptyParts);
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
    return {};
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

bool remoteIdentityMatches(const QStringList &lines, int start, int end,
                           const QString &expectedPath,
                           const QString &expectedRemote) {
  if (expectedPath.isEmpty() && expectedRemote.isEmpty()) {
    return true;
  }
  const int itemIndent = indentWidth(lines.at(start));
  QString path;
  QString remote;
  for (int i = start; i < end; ++i) {
    QString text = lines.at(i).trimmed();
    if (i == start && text.startsWith(QStringLiteral("- "))) {
      text = text.mid(2).trimmed();
    } else if (indentWidth(lines.at(i)) != itemIndent + 2) {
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
};

bool remoteRange(const QStringList &lines, int requestedIndex, int *start,
                 int *end) {
  int watcherIndent = -1;
  int remotesLine = -1;
  int remotesIndent = -1;
  for (int i = 0; i < lines.size(); ++i) {
    if (!isMeaningful(lines.at(i))) {
      continue;
    }
    const QString text = lines.at(i).trimmed();
    const int indent = indentWidth(lines.at(i));
    if (watcherIndent < 0 && indent == 0 &&
        (text == QStringLiteral("rclone_watcher:") ||
         text.startsWith(QStringLiteral("rclone_watcher: #")))) {
      watcherIndent = indent;
      continue;
    }
    if (watcherIndent >= 0 && indent == watcherIndent &&
        !text.startsWith(QStringLiteral("rclone_watcher:"))) {
      watcherIndent = -1;
    }
    if (watcherIndent >= 0 && indent > watcherIndent &&
        text.startsWith(QStringLiteral("remotes:"))) {
      remotesLine = i;
      remotesIndent = indent;
      break;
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
    if (indent <= remotesIndent) {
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
    if (indent <= remotesIndent) {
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
  const int wantedIndent = itemIndent + 2;
  for (int i = itemStart + 1; i < itemEnd; ++i) {
    if (!isMeaningful(lines.at(i)) ||
        indentWidth(lines.at(i)) != wantedIndent) {
      continue;
    }
    const QString trimmed = lines.at(i).trimmed();
    if (!trimmed.startsWith(QStringLiteral("args:"))) {
      continue;
    }
    const QString value = withoutComment(trimmed.mid(5)).trimmed();
    block->keyLine = i;
    block->indent = wantedIndent;
    block->endLine = itemEnd;
    for (int j = i + 1; j < itemEnd; ++j) {
      if (isMeaningful(lines.at(j)) &&
          indentWidth(lines.at(j)) <= wantedIndent) {
        block->endLine = j;
        break;
      }
    }
    if (value.isEmpty()) {
      return true;
    }
    if (value == QStringLiteral("[]") || value == QStringLiteral("null") ||
        value == QStringLiteral("~")) {
      block->inlineEmpty = true;
      return true;
    }
    return false;
  }
  return true;
}

bool collectExcludeLines(const QStringList &lines, const ArgsBlock &block,
                         const QString &pattern, QVector<int> *removeLines,
                         bool *found) {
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

  QStringList additions;
  const int indent =
      block.keyLine >= 0 ? block.indent + 2 : indentWidth(lines->at(start)) + 4;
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
    return config.configPath;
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
