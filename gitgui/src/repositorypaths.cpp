#include "repositorypaths.h"

#include <QDir>
#include <QFileInfo>

QString canonicalRepositoryPath(const QString &repositoryPath) {
  const QString trimmed = repositoryPath.trimmed();
  if (trimmed.isEmpty()) {
    return {};
  }

  const QFileInfo info(trimmed);
  const QString canonicalPath = info.canonicalFilePath();
  if (!canonicalPath.isEmpty()) {
    return canonicalPath;
  }
  return QDir::cleanPath(info.absoluteFilePath());
}

QHash<QString, QString> repositoryDisplayNames(const QStringList &repositoryRoots) {
  QStringList roots;
  for (const QString &repositoryRoot : repositoryRoots) {
    const QString canonical = canonicalRepositoryPath(repositoryRoot);
    if (!canonical.isEmpty() && !roots.contains(canonical)) {
      roots.append(canonical);
    }
  }

  QHash<QString, int> nameCounts;
  for (const QString &root : roots) {
    const QString name = QFileInfo(root).fileName();
    nameCounts[name] = nameCounts.value(name) + 1;
  }

  QHash<QString, QString> names;
  for (const QString &root : roots) {
    QString name = QFileInfo(root).fileName();
    if (nameCounts.value(name) > 1) {
      name += QStringLiteral(" — %1").arg(QFileInfo(root).absolutePath());
    }
    names.insert(root, name);
  }
  return names;
}
