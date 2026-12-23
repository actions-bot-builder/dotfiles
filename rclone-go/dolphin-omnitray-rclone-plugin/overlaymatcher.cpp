// SPDX-License-Identifier: GPL-3.0-or-later
#include "overlaymatcher.h"

#include <QDir>
#include <QFileDevice>
#include <QFileInfo>

namespace {

QRegularExpression globPatternToRegex(const QString &pattern) {
  QString re;
  re.reserve(pattern.size() * 2 + 8);
  re += QStringLiteral("\\A");

  for (int i = 0, n = pattern.size(); i < n; ++i) {
    const QChar c = pattern.at(i);

    if (c == QLatin1Char('*')) {
      if (i + 1 < n && pattern.at(i + 1) == QLatin1Char('*')) {
        re += QStringLiteral(".*");
        ++i;
      } else {
        re += QStringLiteral("[^/]*");
      }
    } else if (c == QLatin1Char('?')) {
      re += QStringLiteral("[^/]");
    } else if (c == QLatin1Char('[')) {
      int j = i + 1;
      if (j < n && (pattern.at(j) == QLatin1Char('!') ||
                    pattern.at(j) == QLatin1Char('^'))) {
        ++j;
      }
      if (j < n && pattern.at(j) == QLatin1Char(']')) {
        ++j;
      }
      while (j < n && pattern.at(j) != QLatin1Char(']')) {
        ++j;
      }

      if (j < n) {
        QString cls = pattern.mid(i, j - i + 1);
        if (cls.size() > 1 && cls.at(1) == QLatin1Char('!')) {
          cls[1] = QLatin1Char('^');
        }
        re += cls;
        i = j;
      } else {
        re += QRegularExpression::escape(QStringLiteral("["));
      }
    } else {
      re += QRegularExpression::escape(QString(c));
    }
  }

  re += QStringLiteral("\\z");
  return QRegularExpression(re);
}

bool matchesPending(const QString &relativePath,
                    const QSet<QString> &pendingPaths) {
  if (pendingPaths.isEmpty()) {
    return false;
  }
  if (relativePath.isEmpty()) {
    return true;
  }
  for (const QString &pendingPath : pendingPaths) {
    if (pendingPath.isEmpty() || pendingPath == relativePath ||
        pendingPath.startsWith(relativePath + QLatin1Char('/')) ||
        relativePath.startsWith(pendingPath + QLatin1Char('/'))) {
      return true;
    }
  }
  return false;
}

QString snapshotKeyForRelativePath(const QString &relativePath) {
  return relativePath.isEmpty() ? QStringLiteral(".") : relativePath;
}

bool localPathExistsForOverlay(const QFileInfo &info) {
  return info.exists() || info.isSymLink();
}

bool snapshotMatchesLocalPath(const QFileInfo &info,
                              const QString &relativePath,
                              const SyncRoot &root) {
  const auto it =
      root.snapshotEntries.constFind(snapshotKeyForRelativePath(relativePath));
  if (it == root.snapshotEntries.constEnd()) {
    return false;
  }

  const SyncSnapshotEntry &entry = it.value();
  const SyncSnapshotEntry::Kind localKind =
      info.isSymLink() ? SyncSnapshotEntry::Kind::Symlink
                       : (info.isDir() ? SyncSnapshotEntry::Kind::Directory
                                       : SyncSnapshotEntry::Kind::File);
  if (localKind != entry.kind) {
    return false;
  }
  if (entry.kind != SyncSnapshotEntry::Kind::Directory &&
      info.size() != entry.size) {
    return false;
  }
  if (info.lastModified().toMSecsSinceEpoch() != entry.mtimeMs) {
    return false;
  }
  if (info.fileTime(QFileDevice::FileMetadataChangeTime).toMSecsSinceEpoch() !=
      entry.ctimeMs) {
    return false;
  }
  return true;
}

} // anonymous namespace

namespace OverlayMatcher {

QString normalizePathNoTrailingSlash(const QString &path) {
  if (path.isEmpty()) {
    return path;
  }
  QString cleaned = QDir::cleanPath(path);
  if (cleaned.size() > 1 && cleaned.endsWith(QLatin1Char('/'))) {
    cleaned.chop(1);
  }
  return cleaned;
}

QString canonicalPathNoTrailingSlash(const QString &path) {
  if (path.isEmpty()) {
    return path;
  }
  const QFileInfo info(path);
  if (info.exists() || info.isSymLink()) {
    const QString canonical = info.canonicalFilePath();
    if (!canonical.isEmpty()) {
      return normalizePathNoTrailingSlash(canonical);
    }
  }
  return QString();
}

bool isMatchingMpvFolder(const QString &normLocal,
                         const QSet<QString> &mpvFolders) {
  if (mpvFolders.isEmpty() || normLocal.isEmpty()) {
    return false;
  }
  if (mpvFolders.contains(normLocal)) {
    return true;
  }
  const QString canonical = canonicalPathNoTrailingSlash(normLocal);
  if (!canonical.isEmpty()) {
    if (mpvFolders.contains(canonical)) {
      return true;
    }
    for (const QString &folder : mpvFolders) {
      if (canonicalPathNoTrailingSlash(folder) == canonical) {
        return true;
      }
    }
  }
  return false;
}

bool isLiteralDirPattern(const QString &pattern) {
  return !pattern.contains(QLatin1Char('*')) &&
         !pattern.contains(QLatin1Char('?')) &&
         !pattern.contains(QLatin1Char('['));
}

ExcludePattern compileExcludePattern(const QString &pattern) {
  const QString pat = pattern.trimmed();
  ExcludePattern ep;
  ep.name = pat;

  if (pat.startsWith(QLatin1Char('/')) && pat.endsWith(QLatin1Char('/')) &&
      pat.length() > 1) {
    ep.type = ExcludePattern::Type::RootAnchored;
    ep.name = pat.mid(1, pat.length() - 2);
    return ep;
  }

  if (pat.endsWith(QStringLiteral("/**"))) {
    QString dirPart = pat.left(pat.length() - 3);
    const bool rootAnchored = dirPart.startsWith(QLatin1Char('/'));
    if (rootAnchored) {
      dirPart.remove(0, 1);
    }

    if (!dirPart.isEmpty() && isLiteralDirPattern(dirPart)) {
      ep.type = rootAnchored ? ExcludePattern::Type::RootAnchored
                             : ExcludePattern::Type::DirGlob;
      ep.name = dirPart;
      return ep;
    }
  }

  if (!pat.contains(QLatin1Char('/')) && isLiteralDirPattern(pat)) {
    ep.type = ExcludePattern::Type::ExactBasename;
    ep.name = pat;
    return ep;
  }

  if (pat.startsWith(QLatin1Char('*')) && !pat.contains(QLatin1Char('/'))) {
    const QString suffix = pat.mid(1);
    if (!suffix.isEmpty() && isLiteralDirPattern(suffix)) {
      ep.type = ExcludePattern::Type::BasenameSuffix;
      ep.name = suffix;
      return ep;
    }
  }

  if (pat.endsWith(QLatin1Char('*')) && !pat.contains(QLatin1Char('/'))) {
    const QString prefix = pat.left(pat.length() - 1);
    if (!prefix.isEmpty() && isLiteralDirPattern(prefix)) {
      ep.type = ExcludePattern::Type::BasenamePrefix;
      ep.name = prefix;
      return ep;
    }
  }

  ep.type = ExcludePattern::Type::SimpleGlob;
  ep.re = globPatternToRegex(pat);
  return ep;
}

QVector<ExcludePattern> compileExcludePatterns(const QStringList &patterns) {
  QVector<ExcludePattern> out;
  out.reserve(patterns.size());
  for (const QString &raw : patterns) {
    const QString trimmed = raw.trimmed();
    if (!trimmed.isEmpty()) {
      out.append(compileExcludePattern(trimmed));
    }
  }
  return out;
}

bool isPathInRoot(const QString &localPath, const QString &rootPath) {
  const QString normLocal = normalizePathNoTrailingSlash(localPath);
  const QString normRoot = normalizePathNoTrailingSlash(rootPath);

  if (!normLocal.startsWith(normRoot)) {
    return false;
  }
  if (normLocal.length() > normRoot.length() &&
      normLocal.at(normRoot.length()) != QLatin1Char('/')) {
    return false;
  }
  return true;
}

QString relativePathFromRoot(const QString &localPath,
                             const QString &rootPath) {
  const QString normLocal = normalizePathNoTrailingSlash(localPath);
  const QString normRoot = normalizePathNoTrailingSlash(rootPath);

  if (!isPathInRoot(normLocal, normRoot)) {
    return QString();
  }
  if (normLocal.length() == normRoot.length()) {
    return QString();
  }
  return normLocal.mid(normRoot.length() + 1);
}

bool matchesExclude(const QString &relativePath, const QString &fileName,
                    const ExcludePattern &pattern) {
  switch (pattern.type) {
  case ExcludePattern::Type::RootAnchored:
    return relativePath == pattern.name ||
           relativePath.startsWith(pattern.name + QLatin1Char('/'));

  case ExcludePattern::Type::DirGlob:
    return relativePath == pattern.name ||
           relativePath.startsWith(pattern.name + QLatin1Char('/')) ||
           relativePath.endsWith(QLatin1Char('/') + pattern.name) ||
           relativePath.contains(QLatin1Char('/') + pattern.name +
                                 QLatin1Char('/'));

  case ExcludePattern::Type::ExactBasename:
    return !fileName.isEmpty() && fileName == pattern.name;

  case ExcludePattern::Type::BasenameSuffix:
    return !fileName.isEmpty() && fileName.endsWith(pattern.name);

  case ExcludePattern::Type::BasenamePrefix:
    return !fileName.isEmpty() && fileName.startsWith(pattern.name);

  case ExcludePattern::Type::SimpleGlob:
    if (pattern.name.contains(QLatin1Char('/'))) {
      return !relativePath.isEmpty() &&
             pattern.re.match(relativePath).hasMatch();
    }
    return !fileName.isEmpty() && pattern.re.match(fileName).hasMatch();
  }

  return false;
}

RootResolution resolveRoot(const QString &localPath,
                           const QVector<SyncRoot> &roots) {
  const QString normLocal = normalizePathNoTrailingSlash(localPath);
  if (normLocal.isEmpty()) {
    return {};
  }

  for (int i = 0; i < roots.size(); ++i) {
    const SyncRoot &root = roots.at(i);
    const QString &normRoot = root.path;
    QString activePath = normLocal;
    QString activeRoot = normRoot;

    bool inRoot = normLocal.startsWith(normRoot) &&
                  (normLocal.length() == normRoot.length() ||
                   normLocal.at(normRoot.length()) == QLatin1Char('/'));

    if (!inRoot && !root.canonicalPath.isEmpty()) {
      if (normLocal.startsWith(root.canonicalPath) &&
          (normLocal.length() == root.canonicalPath.length() ||
           normLocal.at(root.canonicalPath.length()) == QLatin1Char('/'))) {
        inRoot = true;
        activeRoot = root.canonicalPath;
      }
    }

    if (!inRoot) {
      const QString canonicalLocal = canonicalPathNoTrailingSlash(normLocal);
      if (!canonicalLocal.isEmpty()) {
        const QString &rootTarget =
            !root.canonicalPath.isEmpty() ? root.canonicalPath : normRoot;
        if (canonicalLocal.startsWith(rootTarget) &&
            (canonicalLocal.length() == rootTarget.length() ||
             canonicalLocal.at(rootTarget.length()) == QLatin1Char('/'))) {
          inRoot = true;
          activePath = canonicalLocal;
          activeRoot = rootTarget;
        }
      }
    }

    if (!inRoot) {
      continue;
    }

    RootResolution resolution;
    resolution.index = i;
    resolution.localPath = activePath;
    if (activePath.length() != activeRoot.length()) {
      resolution.relativePath = activePath.mid(activeRoot.length() + 1);
    }
    return resolution;
  }

  return {};
}

QStringList overlaysForLocalPath(const QString &localPath,
                                 const QVector<SyncRoot> &roots,
                                 const QSet<QString> &mpvFolders) {
  const QString normLocal = normalizePathNoTrailingSlash(localPath);
  if (normLocal.isEmpty()) {
    return {};
  }

  const bool isMpvFolder = isMatchingMpvFolder(normLocal, mpvFolders);
  const RootResolution resolution = resolveRoot(normLocal, roots);

  if (resolution.isValid()) {
    const SyncRoot &root = roots.at(resolution.index);
    const QString &relativePath = resolution.relativePath;
    const QString fileName = QFileInfo(resolution.localPath).fileName();

    if (!relativePath.isEmpty() && root.conflicts.contains(relativePath)) {
      return isMpvFolder
                 ? QStringList{QStringLiteral("omnitray-rclone-emblem-conflict"),
                               QStringLiteral("omnitray-rclone-emblem-media")}
                 : QStringList{QStringLiteral("omnitray-rclone-emblem-conflict")};
    }

    for (const ExcludePattern &ep : root.patterns) {
      if (matchesExclude(relativePath, fileName, ep)) {
        return isMpvFolder
                   ? QStringList{QStringLiteral("omnitray-rclone-emblem-excluded"),
                                 QStringLiteral("omnitray-rclone-emblem-media")}
                   : QStringList{QStringLiteral("omnitray-rclone-emblem-excluded")};
      }
    }

    if (matchesPending(relativePath, root.pendingPaths)) {
      return isMpvFolder
                 ? QStringList{QStringLiteral("omnitray-rclone-emblem-pending"),
                               QStringLiteral("omnitray-rclone-emblem-media")}
                 : QStringList{QStringLiteral("omnitray-rclone-emblem-pending")};
    }

    const QFileInfo localInfo(resolution.localPath);
    if (localPathExistsForOverlay(localInfo) &&
        !snapshotMatchesLocalPath(localInfo, relativePath, root)) {
      return isMpvFolder
                 ? QStringList{QStringLiteral("omnitray-rclone-emblem-pending"),
                               QStringLiteral("omnitray-rclone-emblem-media")}
                 : QStringList{QStringLiteral("omnitray-rclone-emblem-pending")};
    }

    return isMpvFolder
               ? QStringList{QStringLiteral("omnitray-rclone-emblem-media"),
                             QStringLiteral("omnitray-rclone-emblem-tracked")}
               : QStringList{QStringLiteral("omnitray-rclone-emblem-tracked")};
  }

  if (isMpvFolder) {
    return {QStringLiteral("omnitray-rclone-emblem-media")};
  }

  return {};
}

QStringList overlaysForUrl(const QUrl &url,
                           const QVector<SyncRoot> &roots,
                           const QSet<QString> &mpvFolders) {
  if (!url.isLocalFile()) {
    return {};
  }
  return overlaysForLocalPath(url.toLocalFile(), roots, mpvFolders);
}

} // namespace OverlayMatcher
