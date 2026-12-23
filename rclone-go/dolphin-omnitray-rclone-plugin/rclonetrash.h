// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RCLONETRASH_H
#define RCLONETRASH_H

#include <QString>
#include <QStringList>
#include <QVector>

#include "rootsconfig.h"

// Trash listing and restore helpers for tracked rclone roots.

struct RcloneTrashItem {
  QString name;
  QString path;
  qint64 size = -1;
  bool directory = false;
  bool typeKnown = true;
  QString date;
  QString id;
  QString restorePath;
  bool restorable = false;
  QString restoreBlockedReason;
};

struct RcloneTrashResult {
  bool ok = false;
  QVector<RcloneTrashItem> items;
  QString notice;
  QString error;
};

struct RcloneTrashRestoreResult {
  bool ok = false;
  int restored = 0;
  QStringList errors;
};

namespace RcloneTrash {

struct RemoteTarget {
  QString remote;
  QString remoteRoot;
  QString backend;
  QString rcloneConfig;
  QString webUrl;
};

RemoteTarget targetForRoot(const SyncRoot &root);
QString remoteName(const RemoteTarget &target);
RcloneTrashResult list(const RemoteTarget &target);
RcloneTrashRestoreResult restore(const RemoteTarget &target,
                                 const QVector<RcloneTrashItem> &items);
QString formatSize(qint64 bytes);

} // namespace RcloneTrash

#endif // RCLONETRASH_H
