#pragma once

#include <QHash>
#include <QString>
#include <QStringList>

/// Normalises a repository path for identity and cache keys. Empty input stays
/// empty; otherwise symlinks are resolved when possible, falling back to a
/// clean absolute path for paths that do not exist yet.
QString canonicalRepositoryPath(const QString &repositoryPath);

/// Display names keyed by canonical repository root. Repositories sharing a
/// directory name get their parent path appended.
QHash<QString, QString> repositoryDisplayNames(const QStringList &repositoryRoots);
