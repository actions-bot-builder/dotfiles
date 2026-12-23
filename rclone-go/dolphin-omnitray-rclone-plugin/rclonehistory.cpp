// SPDX-License-Identifier: GPL-3.0-or-later
#include "rclonehistory.h"

#include <algorithm>

#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>

QDateTime RcloneHistoryVersion::archivedAt() const {
  return QDateTime::fromMSecsSinceEpoch(epochNs / 1000000);
}

QVector<RcloneHistoryVersion> RcloneHistory::versions(
    const QString &root, const QString &relativePath,
    const QString &historyDirectory) {
  const QString cleanRelative = QDir::cleanPath(relativePath);
  const QFileInfo relative(cleanRelative);
  const QString originalName = relative.fileName();
  if (originalName.isEmpty() || QDir::isAbsolutePath(relativePath) ||
      cleanRelative == QStringLiteral("..") ||
      cleanRelative.startsWith(QStringLiteral("../")) ||
      RcloneHistory::isInternalPath(cleanRelative, historyDirectory)) {
    return {};
  }

  QString configuredDirectory = historyDirectory.trimmed();
  if (configuredDirectory.isEmpty()) {
    configuredDirectory = QStringLiteral(".history");
  }
  const QString historyRoot =
      QDir::isAbsolutePath(configuredDirectory)
          ? QDir::cleanPath(configuredDirectory)
          : QDir(root).filePath(configuredDirectory);
  QString parent = historyRoot;
  const QFileInfo historyRootInfo(historyRoot);
  if (historyRootInfo.isSymLink()) {
    return {};
  }
  for (const QString &part : relative.path().split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
    parent = QDir(parent).filePath(part);
    const QFileInfo parentInfo(parent);
    if (parentInfo.isSymLink()) {
      return {};
    }
    if (!parentInfo.exists()) {
      return {};
    }
  }
  const QDir directory(parent);
  const QString prefix = originalName + QLatin1Char('.');
  const QRegularExpression epochPattern(QStringLiteral("^[0-9]{19}$"));
  QVector<RcloneHistoryVersion> result;
  const QFileInfoList entries = directory.entryInfoList(
      QDir::Files | QDir::NoDotAndDotDot | QDir::NoSymLinks,
      QDir::NoSort);
  for (const QFileInfo &entry : entries) {
    if (!entry.fileName().startsWith(prefix) || entry.isSymLink() ||
        !entry.isFile()) {
      continue;
    }
    const QString suffix = entry.fileName().mid(prefix.size());
    if (!epochPattern.match(suffix).hasMatch()) {
      continue;
    }
    bool ok = false;
    const qint64 epoch = suffix.toLongLong(&ok);
    if (!ok || epoch <= 0) {
      continue;
    }
    result.append({entry.absoluteFilePath(), epoch, entry.size()});
  }
  std::sort(result.begin(), result.end(), [](const auto &left, const auto &right) {
    return left.epochNs > right.epochNs;
  });
  return result;
}

bool RcloneHistory::isInternalPath(const QString &relativePath,
                                   const QString &historyDirectory) {
  const QString cleanRelative = QDir::cleanPath(relativePath);
  if (cleanRelative == QStringLiteral(".history") ||
      cleanRelative.startsWith(QStringLiteral(".history/"))) {
    return true;
  }

  QString configuredDirectory = historyDirectory.trimmed();
  if (configuredDirectory.isEmpty() ||
      QDir::isAbsolutePath(configuredDirectory)) {
    return false;
  }
  configuredDirectory = QDir::cleanPath(configuredDirectory);
  return cleanRelative == configuredDirectory ||
         cleanRelative.startsWith(configuredDirectory + QLatin1Char('/'));
}
