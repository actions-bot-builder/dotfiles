#pragma once

#include <QObject>
#include <QStringList>

// Reads and updates ignored media folders in the legacy settings file.

class SettingsManager : public QObject {
  Q_OBJECT
public:
  explicit SettingsManager(QObject *parent = nullptr);

  static QString settingsFilePath();
  static QString normalizeFolderPath(const QString &p);
  static bool isPathIgnored(const QString &filePath, const QString &dirPath,
                            const QStringList &ignoredFolders);
  void load();
  /// Writes the in-memory list as the whole document.
  bool save();

  const QStringList &ignoredFolders() const { return m_ignoredFolders; }
  /// Applies this list edit to the document on disk: entries the edit added or
  /// removed change, while entries another writer added since load() survive.
  /// Returns false, leaving memory untouched, when the document is unreadable
  /// or the write fails.
  bool setIgnoredFolders(const QStringList &folders);
  bool addIgnoredFolder(const QString &folderPath);
  bool removeIgnoredFolder(const QString &folderPath);
  bool isIgnored(const QString &filePath, const QString &dirPath) const;

signals:
  void settingsChanged();

private:
  QStringList m_ignoredFolders;
};
