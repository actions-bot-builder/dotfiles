// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <KDirWatch>
#include <QHash>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>

// Dolphin places entries and icons for tracked rclone roots.

class QJsonArray;

class PlacesIcons : public QObject {
public:
  PlacesIcons(const QString &bookmarksPath, const QString &dataPath, QObject *parent = nullptr);
  void setRoots(const QJsonArray &roots);
  void setMediaFolders(const QSet<QString> &folders);

private:
  void updateBookmarks();
  QString badgedIcon(const QString &original, const QString &syncBadge, bool media,
                     const QString &lastSettledBadge) const;

  QString m_bookmarksPath;
  QString m_iconDirectory;
  QString m_mediaIconDirectory;
  QString m_pausedIconDirectory;
  QHash<QString, QString> m_badges;
  QSet<QString> m_mediaFolders;
  bool m_hasRoots = false;
  KDirWatch m_watcher;
  QTimer m_refresh;
};
