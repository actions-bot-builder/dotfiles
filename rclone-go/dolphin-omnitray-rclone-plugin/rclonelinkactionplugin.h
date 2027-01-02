// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RCLONELINKACTIONPLUGIN_H
#define RCLONELINKACTIONPLUGIN_H

#include <KAbstractFileItemActionPlugin>
#include <QList>
#include <QString>
#include <QUrl>
#include <QVariantList>
#include <QVector>

#include "rclonelinks.h"

class QAction;
class QWidget;
class KFileItemListProperties;
struct RcloneExcludeEdit;

/**
 * @brief Dolphin context-menu entry that shares tracked files through
 *        "rclone link" and manages links recorded in the dotfiles-sync
 *        checkout.
 */
class RcloneLinkActionPlugin : public KAbstractFileItemActionPlugin {
  Q_OBJECT

public:
  explicit RcloneLinkActionPlugin(QObject *parent,
                                  const QVariantList &args = QVariantList());

  QList<QAction *> actions(const KFileItemListProperties &fileItemInfos,
                           QWidget *parentWidget) override;

Q_SIGNALS:
  void protectedFilesRemoved(const QStringList &paths);

private:
  QList<QAction *> protectionActions(const QList<QUrl> &urls,
                                       QWidget *parentWidget);
  QString rootsConfigPath() const;
  void updateExcludes(const QString &configPath,
                      const QVector<RcloneExcludeEdit> &edits, bool add,
                      const QVector<RcloneRemoteDelete> &remoteDeletes,
                      QWidget *parentWidget) const;
  bool confirmDeleteRemoteFiles(QWidget *parentWidget) const;
  bool deleteRemoteItems(const QVector<RcloneRemoteDelete> &targets,
                         QWidget *parentWidget) const;
  QAction *existingLinkAction(const RootsConfig &config, const SyncRoot &root,
                              const RcloneLinkTarget &target,
                              QWidget *parentWidget) const;
  void unlink(const RootsConfig &config, const SyncRoot &root,
              const RcloneLinkTarget &target, QWidget *parentWidget) const;
};

#endif // RCLONELINKACTIONPLUGIN_H
