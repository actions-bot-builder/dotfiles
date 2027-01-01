// SPDX-License-Identifier: GPL-3.0-or-later
// Shared client for watchlistd protected folders through omnitray-protectctl.
#ifndef PROTECTEDFOLDERS_H
#define PROTECTEDFOLDERS_H

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>

/**
 * @brief One folder reported by omnitray-protectctl status --json.
 */
struct ProtectedFolderInfo {
  QString path;
  QString canonicalPath;
  QString state;
  bool protectedFlag = false;
  QString lastError;
};

/**
 * @brief Snapshot of the protection service state.
 */
struct ProtectionStatus {
  bool available = false;
  QString error;
  QString tempSuffix;
  bool degraded = false;
  QVector<ProtectedFolderInfo> folders;
};

namespace ProtectedFolders {

QString protectctlBinaryPath();
ProtectionStatus loadStatus();
QString canonicalPathFor(const QString &path);
bool isProtectedPath(const ProtectionStatus &status, const QString &path,
                     ProtectedFolderInfo *owner = nullptr);
bool isProtectedRoot(const ProtectedFolderInfo &folder, const QString &path);
bool runCommand(const QStringList &arguments, QString *error = nullptr,
                QByteArray *standardOutput = nullptr);

} // namespace ProtectedFolders

#endif // PROTECTEDFOLDERS_H
