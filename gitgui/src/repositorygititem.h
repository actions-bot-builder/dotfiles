#pragma once

#include "gitquery.h"

#include <QDir>
#include <QFileInfo>
#include <QMetaType>
#include <QStringList>

/// A Git result together with the repository that owns its paths and commit.
struct RepositoryGitItem {
  QString repositoryRoot;
  GitItem item;

  QString canonicalRepositoryRoot() const {
    const QString canonical = QFileInfo(repositoryRoot).canonicalFilePath();
    return canonical.isEmpty() ? QDir::cleanPath(QFileInfo(repositoryRoot).absoluteFilePath())
                              : canonical;
  }

  /// History keys include the owning repository, so equal hashes and paths in
  /// two repositories remain separate. Working-tree keys also include rename
  /// source and state.
  QString identity() const {
    QStringList fields{canonicalRepositoryRoot(),
                       item.workingTree ? QStringLiteral("working") : item.commitHash,
                       item.filePath,
                       item.oldFilePath,
                       QString(item.status)};
    return fields.join(QChar(0));
  }
};

/// A commit group is scoped to one repository even when its hash matches one
/// seen in another repository.
struct RepositoryCommitGroup {
  QString repositoryRoot;
  GitCommitGroup group;

  QString identity() const {
    const QString canonical = QFileInfo(repositoryRoot).canonicalFilePath();
    const QString root = canonical.isEmpty()
                             ? QDir::cleanPath(QFileInfo(repositoryRoot).absoluteFilePath())
                             : canonical;
    return root + QChar(0) + group.commitHash;
  }
};

Q_DECLARE_METATYPE(RepositoryGitItem)
Q_DECLARE_METATYPE(RepositoryCommitGroup)
