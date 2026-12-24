#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

/// Nearest existing ancestor of `path` strictly inside one of `markedFolders`,
/// so a deleted episode whose folder is gone still resolves to a surviving
/// subfolder of the marked media root. A marked folder itself is never returned
/// (the file's own folder was deleted or renamed, and opening the root would not
/// reveal anything useful). Returns a canonical directory path, or empty when no
/// ancestor qualifies or `path` is empty.
QString nearestMarkedDirectory(const QString &path, const QStringList &markedFolders);

/// True when `path` is a marked folder or inside one. This is a lexical check
/// with no filesystem access, and matching respects path-component boundaries.
bool pathIsInsideMarkedFolder(const QString &path, const QStringList &markedFolders);

/// Path a "reveal this recorded file" request should open: the file while it
/// exists inside a marked folder, else nearestMarkedDirectory, else empty — a
/// deleted file whose containing folder is gone must not open anything.
QString revealTargetForPath(const QString &path, const QStringList &markedFolders);

class FolderManager : public QObject {
  Q_OBJECT
public:
  explicit FolderManager(QObject *parent = nullptr);

  static QString stateFilePath();
  static QStringList existingFoldersFromDisk();
  void load();
  bool save();

  const QList<QString> &allFolders() const { return m_folders; }
  /// Applies this list edit to the document on disk: folders this edit added or
  /// removed change, while folders another writer added since load() survive.
  /// Returns false, leaving memory untouched, when the document is unreadable
  /// or the write fails.
  bool setAllFolders(const QList<QString> &folders);
  QList<QString> existingFolders() const;
  QList<QString> missingFolders() const;

  bool addFolder(const QString &path);
  bool removeFolder(const QString &path);

signals:
  void foldersChanged();

private:
  QList<QString> m_folders;
};
