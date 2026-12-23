#pragma once

#include <QString>

namespace CommonUi {

/// Rotating copy-before-overwrite backups. `backup()` stores timestamped copies
/// in a per-app directory and retains only the newest files.
class FileBackup {
public:
  /// Default location: `$XDG_DATA_HOME/<appName>/backups`.
  static QString defaultBackupDirectory(const QString &appName);

  /// Copies `filePath` into `backupDirectory` (or the default directory) as
  /// `<fileName>.<epochMs>` and drops the oldest copies beyond `maxBackups`.
  /// Missing, empty or unreadable files are ignored and report false.
  static bool backup(const QString &filePath, const QString &appName, int maxBackups = 10,
                     const QString &backupDirectory = QString());
};

}
