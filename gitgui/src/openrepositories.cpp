#include "openrepositories.h"

#include "repositorypaths.h"

#include <common-qt/json_store.h>

#include <common-qt/prelude.h>

OpenRepositories::OpenRepositories(QString storageFilePath)
    : m_values(std::move(storageFilePath),
               {.maxEntries = kMaxEntries,
                .duplicateMatch = Qt::CaseSensitive,
                .normalizer = canonicalRepositoryPath}) {}

QString OpenRepositories::defaultStorageFilePath() {
  return CommonUi::JsonStore::cachePath(QStringLiteral("gitgui"),
                                        QStringLiteral("open_repositories.json"));
}

QStringList OpenRepositories::load() const {
  return m_values.load();
}

bool OpenRepositories::save(const QStringList &repositories) {
  return m_values.save(repositories);
}
