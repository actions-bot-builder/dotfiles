// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef RCLONELINKACTIONPLUGIN_H
#define RCLONELINKACTIONPLUGIN_H

#include <KAbstractFileItemActionPlugin>
#include <QList>
#include <QString>
#include <QVariantList>

#include "rclonelinks.h"

class QAction;
class QWidget;
class KFileItemListProperties;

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

private:
  QString rootsConfigPath() const;
  QAction *existingLinkAction(const RootsConfig &config,
                              const SyncRoot &root,
                              const RcloneLinkTarget &target,
                              QWidget *parentWidget) const;
  void unlink(const RootsConfig &config, const SyncRoot &root,
              const RcloneLinkTarget &target, QWidget *parentWidget) const;
};

#endif // RCLONELINKACTIONPLUGIN_H
