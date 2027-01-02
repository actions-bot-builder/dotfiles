// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef OVERLAYICONOMNITRAYRCLONEPLUGIN_H
#define OVERLAYICONOMNITRAYRCLONEPLUGIN_H

#include <QHash>
#include <KOverlayIconPlugin>
#include <QFileSystemWatcher>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QUrl>

#include "overlaymatcher.h"
#include "rclonelinks.h"

class PlacesIcons;
class ProtectionBadgeController;

namespace OverlayIconOmniTrayRclonePluginInternals {
QString cleanFilePath(const QString &path);
QString existingWatchDirectory(const QString &path);
QString fileStateToken(const QString &path);
QSet<QString> loadMpvMarkedFolders(const QString &path);
}

/**
 * @brief Dolphin overlay icon plugin for omnitray-rclone-plugin and mpv-browser / mymedia.
 */
class OverlayIconOmniTrayRclonePlugin : public KOverlayIconPlugin {
  Q_PLUGIN_METADATA(IID "com.omnitray.rclone.overlayiconplugin" FILE
                        "overlayiconomnitrayrcloneplugin.json")
  Q_OBJECT

public:
  explicit OverlayIconOmniTrayRclonePlugin(QObject *parent = nullptr);
  QStringList getOverlays(const QUrl &url) override;

private Q_SLOTS:
  void reloadConfig();

private:
  void reloadConfigInternal(bool emitSignal);
  void loadRoots();
  void resetWatchPaths();
  void refreshIfStale();
  QHash<QString, QString> trackedFileStates() const;
  QStringList overlaysFor(const QUrl &url) const;
  bool isShared(const QString &localPath) const;

  QFileSystemWatcher m_watcher;
  QVector<SyncRoot> m_roots;
  QSet<QString> m_mpvFolders;
  QString m_jsonPath;
  QString m_pendingStatePath;
  QStringList m_mpvMarkedFoldersPaths;
  RootsConfig m_linkConfig;
  QSet<QString> m_sharedIds;
  QHash<QString, QString> m_trackedFileStates;
  QHash<QUrl, QStringList> m_overlayCache;
  PlacesIcons *m_placesIcons = nullptr;
  ProtectionBadgeController *m_protectionBadges = nullptr;
};

#endif // OVERLAYICONOMNITRAYRCLONEPLUGIN_H
