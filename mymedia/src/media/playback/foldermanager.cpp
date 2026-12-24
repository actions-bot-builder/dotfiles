#include "media/playback/foldermanager.h"
#include <common-qt/core.h>
#include <common-qt/file_lock.h>
#include "core/config.h"
#include <common-qt/prelude.h>


namespace {

/// True when `dir` is `marked` or sits anywhere beneath it. Both sides are
/// normalized, so a separator check is enough to keep `.../series` from
/// matching `.../series-old`.
bool isInsideDirectory(const QString &dir, const QString &marked) {
  const QString prefix = marked.endsWith(QLatin1Char('/')) ? marked : marked + QLatin1Char('/');
  return dir == marked || dir.startsWith(prefix);
}

QString canonicalOrClean(const QString &path) {
  return CommonUi::PathUtils::cleanCanonical(path);
}

bool canonicalPathIsInsideMarkedFolder(const QString &path, const QStringList &markedFolders) {
  const QString cleanPath = path.trimmed();
  if (cleanPath.isEmpty() || !QDir::isAbsolutePath(cleanPath)) {
    return false;
  }

  const QString target = canonicalOrClean(cleanPath);
  for (const QString &folder : markedFolders) {
    if (folder.trimmed().isEmpty()) {
      continue;
    }
    if (isInsideDirectory(target, canonicalOrClean(folder))) {
      return true;
    }
  }
  return false;
}

}
QString nearestMarkedDirectory(const QString &path, const QStringList &markedFolders) {
  const QString cleanPath = path.trimmed();
  if (cleanPath.isEmpty()) {
    return {};
  }

  QStringList marked;
  for (const QString &folder : markedFolders) {
    if (folder.trimmed().isEmpty()) {
      continue;
    }
    marked.append(canonicalOrClean(folder));
  }
  if (marked.isEmpty()) {
    return {};
  }

  // A missing file resolves from its folder; a missing folder from its parent.
  const QFileInfo target(cleanPath);
  QString dir = canonicalOrClean(target.isDir() ? cleanPath : target.absolutePath());
  while (!dir.isEmpty()) {
    const QFileInfo info(dir);
    if (info.isDir()) {
      bool isMarkedRoot = false;
      for (const QString &markedDir : std::as_const(marked)) {
        if (dir == markedDir) {
          isMarkedRoot = true;
          break;
        }
      }
      // Reaching a marked folder itself means the file's own folder was
      // deleted or renamed. Opening the marked root would not reveal the
      // recording, so this is not a reveal target at all.
      if (isMarkedRoot) {
        return {};
      }
      for (const QString &markedDir : std::as_const(marked)) {
        if (isInsideDirectory(dir, markedDir)) {
          return dir;
        }
      }
    }
    const QString parent = QFileInfo(dir).absolutePath();
    if (parent.isEmpty() || parent == dir) {
      break;
    }
    dir = QDir::cleanPath(parent);
  }
  return {};
}

bool pathIsInsideMarkedFolder(const QString &path, const QStringList &markedFolders) {
  const QString cleanPath = path.trimmed();
  if (cleanPath.isEmpty() || !QDir::isAbsolutePath(cleanPath)) {
    return false;
  }

  const QString target = QDir::cleanPath(cleanPath);
  for (const QString &folder : markedFolders) {
    if (folder.trimmed().isEmpty()) {
      continue;
    }
    const QString marked = QDir::cleanPath(folder.trimmed());
    if (QDir::isAbsolutePath(marked) && isInsideDirectory(target, marked)) {
      return true;
    }
  }
  return false;
}

QString revealTargetForPath(const QString &path, const QStringList &markedFolders) {
  const QString cleanPath = path.trimmed();
  if (cleanPath.isEmpty() || !QDir::isAbsolutePath(cleanPath)) {
    return {};
  }
  if (QFileInfo::exists(cleanPath) &&
      canonicalPathIsInsideMarkedFolder(cleanPath, markedFolders)) {
    return cleanPath;
  }
  return nearestMarkedDirectory(cleanPath, markedFolders);
}

FolderManager::FolderManager(QObject *parent) : QObject(parent) {
  load();
}

// DATA CONTRACT: the watchlistd reads this file (name and bare-array
// format) to resolve local paths and gate LAN serving.
QString FolderManager::stateFilePath() {
  return Config::defaultDataDir() + "/marked_folders.json";
}

QStringList FolderManager::existingFoldersFromDisk() {
  FolderManager manager;
  QStringList folders;
  for (const QString &folder : manager.allFolders()) {
    const QString path = QDir::cleanPath(folder.trimmed());
    if (!path.isEmpty() && QFileInfo(path).isDir() && !folders.contains(path)) {
      folders.append(path);
    }
  }
  return folders;
}

void FolderManager::load() {
  m_folders.clear();
  const QString path = stateFilePath();
  CommonUi::FileLock lock(path + QStringLiteral(".lock"));
  if (!lock.held()) {
    return;
  }
  QFile file(path);
  if (!file.exists()) {
    return;
  }
  if (!file.open(QIODevice::ReadOnly)) {
    return;
  }
  QJsonParseError parseError;
  const QJsonDocument document = QJsonDocument::fromJson(file.readAll(), &parseError);
  if (parseError.error != QJsonParseError::NoError || !document.isArray()) {
    return;
  }
  const QJsonArray arr = document.array();
  for (const auto &val : arr) {
    if (!val.isString()) {
      m_folders.clear();
      return;
    }
  }
  for (const auto &val : arr) {
    const QString p = val.toString().trimmed();
    if (!p.isEmpty() && !m_folders.contains(p)) {
      m_folders.append(p);
    }
  }
}

bool FolderManager::save() {
  return setAllFolders(m_folders);
}

bool FolderManager::setAllFolders(const QList<QString> &folders) {
  QList<QString> cleaned;
  for (const QString &p : folders) {
    const QString clean = canonicalOrClean(p);
    if (!clean.isEmpty() && !cleaned.contains(clean)) {
      cleaned.append(clean);
    }
  }
  if (m_folders == cleaned) {
    return true;
  }

  // Apply only this edit to the current document: a settings dialog opened
  // before another process added a folder must not remove it on save.
  QList<QString> previous;
  for (const QString &p : std::as_const(m_folders)) {
    const QString clean = canonicalOrClean(p);
    if (!clean.isEmpty() && !previous.contains(clean)) {
      previous.append(clean);
    }
  }
  QList<QString> merged;
  const bool saved = CommonUi::JsonStore::updateArrayIf(
      stateFilePath(), [&](QJsonArray &current) {
        QList<QString> onDisk;
        for (const auto &val : std::as_const(current)) {
          if (!val.isString()) {
            return false;
          }
          const QString clean = canonicalOrClean(val.toString());
          if (!clean.isEmpty() && !onDisk.contains(clean)) {
            onDisk.append(clean);
          }
        }
        merged = CommonUi::JsonStore::mergeListEdit(onDisk, previous, cleaned);
        current = QJsonArray::fromStringList(merged);
        return true;
      });
  if (!saved) {
    return false;
  }
  if (m_folders != merged) {
    m_folders = merged;
    emit foldersChanged();
  }
  return true;
}

QList<QString> FolderManager::existingFolders() const {
  QList<QString> list;
  for (const QString &f : m_folders) {
    if (QFileInfo::exists(f) && QFileInfo(f).isDir()) {
      list.append(f);
    }
  }
  return list;
}

QList<QString> FolderManager::missingFolders() const {
  QList<QString> list;
  for (const QString &f : m_folders) {
    if (!QFileInfo::exists(f) || !QFileInfo(f).isDir()) {
      list.append(f);
    }
  }
  return list;
}

bool FolderManager::addFolder(const QString &path) {
  const QString clean = canonicalOrClean(path);
  if (!clean.isEmpty() && !m_folders.contains(clean)) {
    QList<QString> updated = m_folders;
    updated.append(clean);
    return setAllFolders(updated);
  }
  return false;
}

bool FolderManager::removeFolder(const QString &path) {
  QList<QString> updated = m_folders;
  if (updated.removeAll(path) > 0) {
    return setAllFolders(updated);
  }
  return false;
}
