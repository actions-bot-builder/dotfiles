// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RCLONEIGNORE_H
#define RCLONEIGNORE_H

#include <QString>
#include <QStringList>
#include <QVector>

#include "rootsconfig.h"

// Exclude-pattern editor model for rclone roots.

struct RcloneExcludeEdit {
  int configIndex = -1;
  QString configLocalPath;
  QString configRemotePath;
  QStringList patterns;
};

namespace RcloneIgnore {

QString configPath(const RootsConfig &config);
bool canEdit(const QString &path);
bool hasRemoteExclude(const QString &path, int configIndex,
                      const QString &configLocalPath,
                      const QString &configRemotePath, const QString &pattern);
bool apply(const QString &path, const QVector<RcloneExcludeEdit> &edits,
           bool add, QString *error = nullptr);

} // namespace RcloneIgnore

#endif // RCLONEIGNORE_H
