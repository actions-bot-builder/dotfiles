#include "common-qt/tree_utils.h"

#include <common-qt/prelude.h>

namespace CommonUi::TreeUtils {

namespace {

struct TreeNode {
  QString name;
  bool isFile = false;
  QMap<QString, TreeNode> children;

  void insertPath(const QString &pathString, bool isDir) {
    const QString clean = QDir::cleanPath(pathString);
    QStringList parts = clean.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    if (clean.startsWith(QLatin1Char('/'))) {
      parts.prepend(QStringLiteral("/"));
    }

    TreeNode *current = this;
    const int total = parts.size();
    for (int i = 0; i < total; ++i) {
      const QString &part = parts[i];
      const bool isLast = (i == total - 1);
      if (!current->children.contains(part)) {
        TreeNode child;
        child.name = part;
        child.isFile = isLast && !isDir;
        current->children.insert(part, child);
      }
      current = &current->children[part];
    }
  }

  /// Collapses a directory whose only child is another directory into one
  /// `a/b/c` segment, which is what makes a deep source tree readable.
  void compress(bool isRoot = false) {
    for (auto it = children.begin(); it != children.end(); ++it) {
      it.value().compress();
    }

    if (!isRoot && !isFile && children.size() == 1) {
      const QString firstKey = children.firstKey();
      TreeNode childNode = children.take(firstKey);

      QString newName;
      if (name == QLatin1String("/")) {
        newName = QLatin1Char('/') + childNode.name;
      } else if (name.isEmpty()) {
        newName = childNode.name;
      } else {
        newName = name + QLatin1Char('/') + childNode.name;
      }

      name = newName;
      isFile = childNode.isFile;
      children = std::move(childNode.children);
    }
  }

  void renderLines(const QString &prefix, bool isLast, bool isRoot, QStringList &out) const {
    if (!isRoot) {
      const QString branch = isLast ? QStringLiteral("`-- ") : QStringLiteral("|-- ");
      const QString suffix = isFile ? QString() : QStringLiteral("/");
      out.append(prefix + branch + name + suffix);
    }

    QString newPrefix;
    if (isRoot) {
      newPrefix = QString();
    } else if (isLast) {
      newPrefix = prefix + QStringLiteral("    ");
    } else {
      newPrefix = prefix + QStringLiteral("|   ");
    }

    const int count = static_cast<int>(children.size());
    int index = 0;
    for (auto it = children.constBegin(); it != children.constEnd(); ++it, ++index) {
      it.value().renderLines(newPrefix, index == count - 1, false, out);
    }
  }
};

}
QString buildAsciiTree(const QList<QPair<QString, bool>> &paths) {
  if (paths.isEmpty()) {
    return QStringLiteral("No files selected");
  }

  TreeNode root;
  for (const auto &pair : paths) {
    root.insertPath(pair.first, pair.second);
  }
  root.compress(true);

  QStringList lines;
  root.renderLines(QString(), true, true, lines);
  if (lines.isEmpty()) {
    return QStringLiteral("No paths in tree");
  }
  return lines.join(QLatin1Char('\n'));
}

QList<DirectoryEntry> readDirectoryEntries(const QString &dirPath) {
  QList<DirectoryEntry> entries;
  if (QFileInfo(dirPath).isSymLink()) {
    return entries;
  }
  const QDir dir(dirPath);
  const QFileInfoList list =
      dir.entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot, QDir::DirsFirst);

  for (const QFileInfo &info : list) {
    const QString name = info.fileName();
    if (name.startsWith(QLatin1Char('.')) && name != QLatin1String(".env")) {
      continue;
    }
    // Keep directory symlinks visible as leaves. QFileInfo::isDir() follows
    // them, but the file tree must not expand through a link into an unrelated
    // or cyclic subtree.
    entries.append(DirectoryEntry{info.absoluteFilePath(), name, info.isDir() && !info.isSymLink()});
  }

  std::sort(entries.begin(), entries.end(), [](const DirectoryEntry &a, const DirectoryEntry &b) {
    if (a.isDir != b.isDir) {
      return a.isDir;
    }
    return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
  });

  return entries;
}

QStringList buildIgnorePatterns(const QStringList &rootPaths,
                                const QSet<QString> &excludedPaths) {
  QStringList patterns;

  for (const QString &excluded : excludedPaths) {
    const QFileInfo excludedInfo(excluded);
    const bool isDir =
        excludedInfo.isDir() || (!excludedInfo.exists() && !excludedInfo.fileName().contains('.'));
    const QString cleanExcluded = QDir::cleanPath(excluded);

    QString bestRoot;
    int bestRootLength = -1;
    bool isExactMatch = false;
    for (const QString &root : rootPaths) {
      const QString cleanRoot = QDir::cleanPath(root);
      if (cleanExcluded == cleanRoot) {
        if (cleanRoot.length() > bestRootLength) {
          bestRoot = cleanRoot;
          bestRootLength = cleanRoot.length();
          isExactMatch = true;
        }
      } else if (cleanExcluded.startsWith(cleanRoot + QLatin1Char('/'))) {
        if (cleanRoot.length() > bestRootLength) {
          bestRoot = cleanRoot;
          bestRootLength = cleanRoot.length();
          isExactMatch = false;
        }
      }
    }

    if (bestRootLength >= 0) {
      if (isExactMatch) {
        const QString pattern = isDir
                                    ? QStringLiteral("%1/**/*").arg(excludedInfo.fileName())
                                    : excludedInfo.fileName();
        if (!patterns.contains(pattern)) {
          patterns.append(pattern);
        }
      } else {
        QString relative = cleanExcluded.mid(bestRootLength + 1);
        while (relative.endsWith(QLatin1Char('/'))) {
          relative.chop(1);
        }
        if (!relative.isEmpty()) {
          const QString pattern = isDir ? QStringLiteral("%1/**/*").arg(relative) : relative;
          if (!patterns.contains(pattern)) {
            patterns.append(pattern);
          }
        }
      }
    } else {
      QString name = excludedInfo.fileName();
      if (name.isEmpty()) {
        name = excluded;
      }
      while (name.endsWith(QLatin1Char('/'))) {
        name.chop(1);
      }
      const QString pattern =
          isDir ? QStringLiteral("**/%1/**/*").arg(name) : QStringLiteral("**/%1").arg(name);
      if (!patterns.contains(pattern)) {
        patterns.append(pattern);
      }
    }
  }

  std::sort(patterns.begin(), patterns.end());
  return patterns;
}

}
