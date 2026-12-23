#pragma once

#include <QList>
#include <QPair>
#include <QSet>
#include <QString>
#include <QStringList>

namespace CommonUi {

/// One entry of a directory listing, for a file explorer.
struct DirectoryEntry {
  QString path;
  QString name;
  bool isDir = false;
};

namespace TreeUtils {

/// ASCII tree (`|--`, `` `-- ``) of the given paths, with single-child
/// directory chains compressed into one segment (`src/app/ui/`). Each pair is
/// (path, isDirectory). Returns a placeholder line for an empty selection.
QString buildAsciiTree(const QList<QPair<QString, bool>> &paths);

/// Directories and files under `dirPath`, dotfiles hidden (except `.env`), and
/// directories first in case-insensitive name order.
QList<DirectoryEntry> readDirectoryEntries(const QString &dirPath);

/// Compiles the excluded paths into gitignore-style patterns relative to the
/// most specific matching root. An excluded root becomes `name/**/*`; an
/// excluded path outside every root becomes `**\/name/**\/*`. Sorted and
/// deduplicated.
QStringList buildIgnorePatterns(const QStringList &rootPaths, const QSet<QString> &excludedPaths);

}
}