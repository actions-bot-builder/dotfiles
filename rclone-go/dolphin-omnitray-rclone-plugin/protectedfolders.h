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

// Dynamic property bumped on QCoreApplication after successful mutating
// commands so in-process observers (the Dolphin badge) can refresh.
inline constexpr const char *kStatusRevisionProperty =
    "omnitrayProtectionStatusRevision";

QString protectctlBinaryPath();
ProtectionStatus loadStatus();
QString canonicalPathFor(const QString &path);
bool isProtectedPath(const ProtectionStatus &status, const QString &path,
                     ProtectedFolderInfo *owner = nullptr);
bool isProtectedRoot(const ProtectedFolderInfo &folder, const QString &path);
bool runCommand(const QStringList &arguments, QString *error = nullptr,
                QByteArray *standardOutput = nullptr);

// Tell Dolphin's directory listers that locally deleted paths are gone.
void notifyFilesRemoved(const QStringList &paths);

} // namespace ProtectedFolders

#endif // PROTECTEDFOLDERS_H
