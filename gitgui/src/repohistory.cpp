#include "repohistory.h"

#include "repositorypaths.h"

#include <common-qt/json_store.h>

#include <common-qt/prelude.h>

#include <utility>

RepoHistory::RepoHistory(QString storageFilePath)
    : m_values(std::move(storageFilePath),
               {.maxEntries = kMaxEntries,
                .duplicateMatch = Qt::CaseSensitive,
                .normalizer = canonicalRepositoryPath}) {}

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
