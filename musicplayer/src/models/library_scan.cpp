#include "library_scan.h"

#include "../metadata/tag_reader.h"

#include <common-qt/audio_format_info.h>

#include <QDir>
#include <QDirIterator>
#include <QFileInfo>
#include <QSet>

QList<TrackItem> scanAudioFolders(const QStringList &folders, const QStringList &ignoredFolders) {
  QList<TrackItem> tracks;
  QSet<QString> seenPaths;
  QStringList ignoredRoots;
  for (const QString &folder : ignoredFolders) {
    if (folder.trimmed().isEmpty()) continue;
    const QString canonical = QFileInfo(folder).canonicalFilePath();
    const QString root = QDir::cleanPath(canonical.isEmpty()
                                             ? QFileInfo(folder).absoluteFilePath()
                                             : canonical);
    if (!root.isEmpty()) ignoredRoots.append(root);
  }

  for (const QString &folder : folders) {
    if (!QDir(folder).exists()) {
      continue;
    }

    QStringList nameFilters;
    for (const QString &extension : CommonUi::AudioFormat::supportedExtensions()) {
      nameFilters.append(QStringLiteral("*.") + extension);
    }
    QDirIterator it(folder, nameFilters, QDir::Files, QDirIterator::Subdirectories);
    while (it.hasNext()) {
      const QString file = it.next();
      QFileInfo info(file);
      QString pathKey = info.canonicalFilePath();
      if (pathKey.isEmpty()) {
        pathKey = info.absoluteFilePath();
      }
      pathKey = QDir::cleanPath(pathKey);
      bool ignored = false;
      for (const QString &root : ignoredRoots) {
        if (pathKey == root || (root == QStringLiteral("/")
                                    ? pathKey.startsWith(QLatin1Char('/'))
                                    : pathKey.startsWith(root + QLatin1Char('/')))) {
          ignored = true;
          break;
        }
      }
      if (ignored) continue;
      if (seenPaths.contains(pathKey)) {
        continue;
      }
      seenPaths.insert(pathKey);

      TrackItem item;
      TagReader::readMetadata(file, item);
      tracks.append(item);
    }
  }

  return tracks;
}
