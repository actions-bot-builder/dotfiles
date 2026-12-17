#include "openrepositories.h"

#include <common-qt/json_store.h>

#include <common-qt/prelude.h>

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

OpenRepositories::OpenRepositories(QString storageFilePath)
    : m_values(std::move(storageFilePath),
               {.maxEntries = kMaxEntries,
                .duplicateMatch = Qt::CaseSensitive,
                .normalizer = normalizeRepositoryPath}) {}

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
