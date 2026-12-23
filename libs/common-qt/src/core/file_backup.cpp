#include "common-qt/file_backup.h"

#include <common-qt/prelude.h>

namespace CommonUi {

QString FileBackup::defaultBackupDirectory(const QString &appName) {
  QString dataHome = QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation);
  if (dataHome.isEmpty()) {
    dataHome = QDir::homePath() + QStringLiteral("/.local/share");
  }
  return QDir(dataHome).filePath(appName + QStringLiteral("/backups"));
}

bool FileBackup::backup(const QString &filePath, const QString &appName, int maxBackups,
                        const QString &backupDirectory) {
  QFileInfo info(filePath);
  if (!info.isFile() || info.size() == 0 || !info.isReadable()) {
    return false;
  }

  const QString directory =
      backupDirectory.isEmpty() ? defaultBackupDirectory(appName) : backupDirectory;
  QDir dir(directory);
  if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) {
    return false;
  }

  const QString fileName = info.fileName();
  const QString stamp = QString::number(QDateTime::currentMSecsSinceEpoch());
  // Two backups of the same file within one millisecond would collide and the
  // second copy() would fail (QFile::copy never overwrites), so the counter
  // keeps every copy of a burst.
  QString backupName = fileName + QLatin1Char('.') + stamp;
  for (int suffix = 1; QFileInfo::exists(dir.filePath(backupName)); ++suffix) {
    backupName = fileName + QLatin1Char('.') + stamp + QLatin1Char('-') + QString::number(suffix);
  }
  if (!QFile::copy(filePath, dir.filePath(backupName))) {
    return false;
  }

  // Keep only the newest copies of this one file.
  const QString prefix = fileName + QLatin1Char('.');
  QStringList siblings = dir.entryList({prefix + QStringLiteral("*")}, QDir::Files, QDir::Time);
  while (siblings.size() > qMax(1, maxBackups)) {
    QFile::remove(dir.filePath(siblings.takeLast()));
  }
  return true;
}

}