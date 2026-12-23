#include "core/settingsmanager.h"
#include <common-qt/json_store.h>
#include <common-qt/prelude.h>

namespace {

QStringList decodeIgnoredFolders(const QJsonObject &object) {
  QStringList folders;
  for (const auto &val : object.value(QStringLiteral("ignored_folders")).toArray()) {
    const QString path = SettingsManager::normalizeFolderPath(val.toString());
    if (!path.isEmpty() && !folders.contains(path)) {
      folders.append(path);
    }
  }
  return folders;
}

} // namespace

QString SettingsManager::normalizeFolderPath(const QString &p) {
  QString cleaned = QDir::cleanPath(p.trimmed());
  if (cleaned.size() > 1 && cleaned.endsWith('/')) {
    cleaned.chop(1);
  }
  return cleaned;
}

bool SettingsManager::isPathIgnored(const QString &filePath, const QString &dirPath,
                                    const QStringList &ignoredFolders) {
  const QString normFile = normalizeFolderPath(filePath);
  const QString normDir = normalizeFolderPath(dirPath);

  for (const QString &folder : ignoredFolders) {
    if (normDir == folder || normDir.startsWith(folder + "/")) {
      return true;
    }
    if (normFile == folder || normFile.startsWith(folder + "/")) {
      return true;
    }
  }
  return false;
}

SettingsManager::SettingsManager(QObject *parent) : QObject(parent) {
  load();
}

QString SettingsManager::settingsFilePath() {
  // Host-scoped so synced dotfiles do not leak ignore rules between machines.
  return CommonUi::JsonStore::hostConfigPath(QStringLiteral("mymedia"),
                                             QStringLiteral("ignores.json"));
}

void SettingsManager::load() {
  m_ignoredFolders.clear();
  const QJsonObject obj = CommonUi::JsonStore::read(settingsFilePath());
  const QJsonArray arr = obj.value("ignored_folders").toArray();
  for (const auto &val : arr) {
    const QString p = normalizeFolderPath(val.toString());
    if (!p.isEmpty() && !m_ignoredFolders.contains(p)) {
      m_ignoredFolders.append(p);
    }
  }
}

bool SettingsManager::save() {
  return CommonUi::JsonStore::updateIf(settingsFilePath(), [this](QJsonObject &obj) {
    obj.insert(QStringLiteral("ignored_folders"),
               QJsonArray::fromStringList(m_ignoredFolders));
    return true;
  });
}

bool SettingsManager::setIgnoredFolders(const QStringList &folders) {
  QStringList cleaned;
  for (const QString &f : folders) {
    const QString norm = normalizeFolderPath(f);
    if (!norm.isEmpty() && !cleaned.contains(norm)) {
      cleaned.append(norm);
    }
  }
  if (m_ignoredFolders == cleaned) {
    return true;
  }

  const QStringList before = m_ignoredFolders;
  QStringList merged;
  const bool saved = CommonUi::JsonStore::updateIf(
      settingsFilePath(), [&](QJsonObject &obj) {
        merged = CommonUi::JsonStore::mergeListEdit(decodeIgnoredFolders(obj), before, cleaned);
        obj.insert(QStringLiteral("ignored_folders"), QJsonArray::fromStringList(merged));
        return true;
      });
  if (!saved) {
    return false;
  }
  if (m_ignoredFolders != merged) {
    m_ignoredFolders = merged;
    emit settingsChanged();
  }
  return true;
}

bool SettingsManager::addIgnoredFolder(const QString &folderPath) {
  const QString norm = normalizeFolderPath(folderPath);
  if (norm.isEmpty() || m_ignoredFolders.contains(norm)) {
    return false;
  }
  QStringList updated = m_ignoredFolders;
  updated.append(norm);
  return setIgnoredFolders(updated);
}

bool SettingsManager::removeIgnoredFolder(const QString &folderPath) {
  const QString norm = normalizeFolderPath(folderPath);
  if (!m_ignoredFolders.contains(norm)) {
    return false;
  }
  QStringList updated = m_ignoredFolders;
  updated.removeAll(norm);
  return setIgnoredFolders(updated);
}

bool SettingsManager::isIgnored(const QString &filePath, const QString &dirPath) const {
  return isPathIgnored(filePath, dirPath, m_ignoredFolders);
}
