// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RCLONEHISTORY_H
#define RCLONEHISTORY_H

#include <QDateTime>
#include <QString>
#include <QVector>

// Lists archived versions of tracked files from rclone history.

struct RcloneHistoryVersion {
  QString path;
  qint64 epochNs = 0;
  qint64 size = 0;
  QDateTime archivedAt() const;
};

namespace RcloneHistory {
QVector<RcloneHistoryVersion> versions(const QString &root,
                                       const QString &relativePath,
                                       const QString &historyDirectory = QString());
bool isInternalPath(const QString &relativePath,
                    const QString &historyDirectory = QString());
}

#endif // RCLONEHISTORY_H
