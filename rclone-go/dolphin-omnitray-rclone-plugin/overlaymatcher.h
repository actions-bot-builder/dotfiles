// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef OVERLAYMATCHER_H
#define OVERLAYMATCHER_H

#include <QFileInfo>
#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QString>
#include <QUrl>
#include <QVector>
#include <QtGlobal>

/**
 * @brief A precompiled, categorised exclude pattern.
 */
struct ExcludePattern {
  enum class Type {
    RootAnchored,
    DirGlob,
    ExactBasename,
    BasenameSuffix,
    BasenamePrefix,
    SimpleGlob,
  };

  Type type = Type::SimpleGlob;
  QString name;
  QRegularExpression re;
};

struct SyncSnapshotEntry {
  enum class Kind {
    File,
    Directory,
    Symlink,
  };

  Kind kind = Kind::File;
  qint64 size = 0;
  qint64 mtimeMs = 0;
  qint64 ctimeMs = 0;
};

/**
 * @brief A single sync root and its associated compiled exclude patterns.
 */
struct SyncRoot {
  QString path;
  int configIndex = -1;
  QString configLocalPath;
  QString configRemotePath;
  QString canonicalPath;
  QVector<ExcludePattern> patterns;
  QVector<ExcludePattern> commonPatterns;
  QSet<QString> conflicts;
  QString snapshotPath;
  QHash<QString, SyncSnapshotEntry> snapshotEntries;
  QSet<QString> pendingPaths;
  // Share-link metadata exported by the host app; empty for callers that only
  // need overlay emblems.
  QString remote;
  QString remoteRoot;
  QString backend;
  QString webUrl;
  QString rcloneConfig;
  bool linkSupported = false;
  bool expireSupported = false;
  bool unlinkSupported = false;
  bool historyEnabled = false;
  QString historyDir;
  qint64 historyRetentionNs = 0;
  QString historyTimestampUnit;
};

/**
 * @brief The sync root containing a path, and the path relative to it.
 */
struct RootResolution {
  int index = -1;
  QString localPath;
  QString relativePath;

  bool isValid() const { return index >= 0; }
};

namespace OverlayMatcher {

QString normalizePathNoTrailingSlash(const QString &path);
QString canonicalPathNoTrailingSlash(const QString &path);
bool isLiteralDirPattern(const QString &pattern);
ExcludePattern compileExcludePattern(const QString &pattern);
QVector<ExcludePattern> compileExcludePatterns(const QStringList &patterns);
bool isPathInRoot(const QString &localPath, const QString &rootPath);
QString relativePathFromRoot(const QString &localPath, const QString &rootPath);

/**
 * @brief Find the first root containing @p localPath, following the root's
 *        canonical path when Dolphin reports a symlinked location.
 */
RootResolution resolveRoot(const QString &localPath,
                           const QVector<SyncRoot> &roots);
bool matchesExclude(const QString &relativePath, const QString &fileName,
                    const ExcludePattern &pattern);
bool isMatchingMpvFolder(const QString &localPath,
                         const QSet<QString> &mpvFolders);

/**
 * @brief Resolve the overlay emblem name(s) for @p localPath given a set of
 * roots and marked MPV media folders.
 */
QStringList overlaysForLocalPath(const QString &localPath,
                                 const QVector<SyncRoot> &roots,
                                 const QSet<QString> &mpvFolders = {});

/**
 * @brief Convenience overload: convert a @c file:// URL and delegate to
 *        overlaysForLocalPath().
 */
QStringList overlaysForUrl(const QUrl &url, const QVector<SyncRoot> &roots,
                           const QSet<QString> &mpvFolders = {});

} // namespace OverlayMatcher

#endif // OVERLAYMATCHER_H
