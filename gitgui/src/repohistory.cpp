#include "repohistory.h"

#include <common-qt/json_store.h>

#include <common-qt/prelude.h>

#include <utility>

namespace {

QString normalizeRepositoryPath(const QString &repositoryPath) {
  const QString trimmed = repositoryPath.trimmed();
  if (trimmed.isEmpty()) {
    return QString();
  }

  const QFileInfo info(trimmed);
  const QString canonicalPath = info.canonicalFilePath();
  if (!canonicalPath.isEmpty()) {
    return canonicalPath;
  }

  const QString absolutePath = info.absoluteFilePath();
  return QDir::cleanPath(absolutePath);
}

} // namespace

RepoHistory::RepoHistory(QString storageFilePath)
    : m_values(std::move(storageFilePath),
               {.maxEntries = kMaxEntries,
                .duplicateMatch = Qt::CaseSensitive,
                .normalizer = normalizeRepositoryPath}) {}

QString RepoHistory::defaultStorageFilePath() {
  return CommonUi::JsonStore::hostConfigPath(QStringLiteral("gitgui"),
                                             QStringLiteral("repositories.json"));
}

QStringList RepoHistory::load() const {
  return m_values.load();
}

bool RepoHistory::add(const QString &repositoryPath) {
  return m_values.remember(repositoryPath);
}
