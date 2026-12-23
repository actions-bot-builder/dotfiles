#include "common-qt/media_filename_parser.h"

#include "media_lua_logic.h"

#include <common-qt/prelude.h>

namespace CommonUi {

QString SeasonEpisode::code() const {
  if (!isValid()) {
    return {};
  }
  return QStringLiteral("S%1E%2")
      .arg(season, 2, 10, QLatin1Char('0'))
      .arg(episode, 2, 10, QLatin1Char('0'));
}

namespace {

QStringList parentFolderNames(const QString &fileNameOrPath) {
  QStringList folders;
  QString directory = QFileInfo(fileNameOrPath).absolutePath();
  while (!directory.isEmpty()) {
    const QString folder = QFileInfo(directory).fileName();
    if (!folder.isEmpty()) {
      folders.append(folder);
    }
    const QString parent = QFileInfo(directory).absolutePath();
    if (parent == directory) {
      break;
    }
    directory = parent;
  }
  return folders;
}

}

namespace MediaFilenameParser {

SeasonEpisode parseSeasonEpisode(const QString &fileNameOrPath) {
  const QString fileName = QFileInfo(fileNameOrPath).fileName();
  if (fileName.isEmpty()) {
    return {};
  }
  return MediaLuaLogic::parseSeasonEpisode(fileName, parentFolderNames(fileNameOrPath));
}

QString showTitle(const QString &fileNameOrPath) {
  const QString baseName = QFileInfo(fileNameOrPath).completeBaseName();
  return cleanTitle(MediaLuaLogic::showTitlePrefix(baseName));
}

QString cleanTitle(const QString &rawName) {
  QString query;
  int depth = 0;
  for (const QChar &character : rawName) {
    if (character == QLatin1Char('[') || character == QLatin1Char('(')) {
      ++depth;
      continue;
    }
    if (character == QLatin1Char(']') || character == QLatin1Char(')')) {
      depth = qMax(0, depth - 1);
      continue;
    }
    if (depth > 0) {
      continue;
    }
    const bool separator = character == QLatin1Char('.') || character == QLatin1Char('_') ||
                           character == QLatin1Char('-') || character == QLatin1Char('+');
    query.append(separator ? QLatin1Char(' ') : character);
  }
  return query.simplified();
}

bool isMediaFile(const QString &fileName) {
  return MediaLuaLogic::isMediaFile(fileName);
}

std::optional<int> releaseEpisodeNumber(const QString &fileNameOrPath) {
  return MediaLuaLogic::releaseEpisodeNumber(fileNameOrPath);
}

QString findNextEpisodeFile(const QString &currentPath, const QStringList &candidates) {
  if (QFileInfo(currentPath).fileName().isEmpty()) {
    return {};
  }
  return MediaLuaLogic::findNextEpisode(currentPath, parentFolderNames(currentPath), candidates);
}

bool resolveIncompleteDownload(QString &path) {
  if (!path.endsWith(QStringLiteral(".!qB"), Qt::CaseInsensitive)) {
    return false;
  }
  const QString completedPath = path.left(path.length() - 4);
  if (completedPath.isEmpty()) {
    return false;
  }
  if (QFileInfo::exists(completedPath) && !QFileInfo::exists(path)) {
    path = completedPath;
    return true;
  }
  return false;
}

}
}
