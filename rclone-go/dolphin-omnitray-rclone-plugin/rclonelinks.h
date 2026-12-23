// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RCLONELINKS_H
#define RCLONELINKS_H

#include <QSet>
#include <QString>
#include <QStringList>

#include "rootsconfig.h"

/**
 * @brief The tracked root a context-menu action applies to.
 */
struct RcloneLinkTarget {
  int rootIndex = -1;
  QString relativePath;

  bool isValid() const { return rootIndex >= 0; }
};

/**
 * @brief One remote path to delete for an ignored local selection.
 */
struct RcloneRemoteDelete {
  QString remoteTarget;
  QString rcloneConfig;
  bool directory = false;
};

/**
 * @brief One recorded public link, shared through the dotfiles-sync checkout.
 */
struct RcloneLinkEntry {
  QString remote;
  QString remoteRoot;
  QString remotePath;
  QString target;
  QString backend;
  QString hostname;
  QString localPath;
  QString url;
  QString createdAt;
  QString expire;

  bool isValid() const { return !url.isEmpty() && !target.isEmpty(); }
};

namespace RcloneLinks {

/**
 * @brief Resolve the sync root for @p localPath unless an exclude pattern
 *        ignores it.
 */
RcloneLinkTarget trackedTarget(const RootsConfig &config,
                               const QString &localPath);
RcloneLinkTarget resolvedTarget(const RootsConfig &config,
                                const QString &localPath);
bool isExcluded(const SyncRoot &root, const RcloneLinkTarget &target,
                const QString &localPath);

QString entryId(const QString &remoteTarget);
QString entryPath(const QString &linksDir, const QString &id);
QString remoteTarget(const QString &remoteRoot, const QString &relativePath);

QStringList linkArguments(const QString &rcloneConfig, const QString &target,
                          const QString &expire, bool unlink);
QStringList deleteArguments(const QString &rcloneConfig, const QString &target,
                            bool directory);
QStringList rmdirArguments(const QString &rcloneConfig, const QString &target);
QString rcloneBinaryPath();
bool parseLinkOutput(const QString &output, QString *link);

/**
 * @brief Web location of @p relativePath, for backends whose URLs address files
 *        by path. Other backends fall back to @p webUrl unchanged.
 */
QString webLocationUrl(const QString &backend, const QString &webUrl,
                       const QString &relativePath);

/**
 * @brief Ids of every recorded link, so a caller can answer "is this shared?"
 *        without opening each record.
 */
QSet<QString> entryIds(const QString &linksDir);

bool readEntry(const QString &linksDir, const QString &id,
               RcloneLinkEntry *entry);
bool writeEntry(const QString &linksDir, const RcloneLinkEntry &entry);
bool removeEntry(const QString &linksDir, const QString &id);

} // namespace RcloneLinks

#endif // RCLONELINKS_H
