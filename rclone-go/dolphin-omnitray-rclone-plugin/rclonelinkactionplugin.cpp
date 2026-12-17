// SPDX-License-Identifier: GPL-3.0-or-later
#include "rclonelinkactionplugin.h"

#include "sharelinkdialog.h"
#include "rclonehistory.h"
#include "recoverhistorydialog.h"

#include <KPluginFactory>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCursor>
#include <QDesktopServices>
#include <QDir>
#include <QGuiApplication>
#include <QIcon>
#include <QFileInfo>
#include <KFileItemListProperties>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QStandardPaths>
#include <QUrl>

K_PLUGIN_CLASS_WITH_JSON(RcloneLinkActionPlugin,
                         "rclonelinkactionplugin.json")

RcloneLinkActionPlugin::RcloneLinkActionPlugin(QObject *parent,
                                               const QVariantList &args)
    : KAbstractFileItemActionPlugin(parent) {
  Q_UNUSED(args)
}

QString RcloneLinkActionPlugin::rootsConfigPath() const {
  const QString cacheDir =
      QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
  return QDir::cleanPath(
      cacheDir + QStringLiteral("/omnitray-rclone-plugin/dolphin_roots.json"));
}

QList<QAction *>
RcloneLinkActionPlugin::actions(const KFileItemListProperties &fileItemInfos,
                                QWidget *parentWidget) {
  const QList<QUrl> urls = fileItemInfos.urlList();
  if (urls.size() != 1 || !urls.first().isLocalFile()) {
    return {};
  }

  const QString localPath = urls.first().toLocalFile();
  if (localPath.isEmpty()) {
    return {};
  }

  const RootsConfig config = SyncRoots::load(rootsConfigPath());
  if (!config.hasRoots()) {
    return {};
  }

  const RcloneLinkTarget target = RcloneLinks::trackedTarget(config, localPath);
  if (!target.isValid()) {
    return {};
  }

  const SyncRoot &root = config.roots.at(target.rootIndex);
  const QString relativePath = QDir::cleanPath(target.relativePath);
  if (root.historyEnabled &&
      RcloneHistory::isInternalPath(relativePath, root.historyDir)) {
    return {};
  }
  QList<QAction *> result;
  if (root.linkSupported && config.hasLinks()) {
    RcloneLinkEntry entry;
    const QString id = RcloneLinks::entryId(
        RcloneLinks::remoteTarget(root.remoteRoot, target.relativePath));
    if (RcloneLinks::readEntry(config.linksDir, id, &entry)) {
      result.append(existingLinkAction(config, root, target, parentWidget));
    } else {
      auto *action = new QAction(
          QStringLiteral("Share %1 link").arg(root.remote), parentWidget);
      action->setIcon(QIcon::fromTheme(QStringLiteral("insert-link")));
      connect(action, &QAction::triggered, this,
              [this, localPath, config, root, target, parentWidget]() {
                auto *dialog = new ShareLinkDialog(
                    localPath, root.remote, root.remoteRoot, target.relativePath,
                    root.rcloneConfig, root.backend, config.linksDir,
                    root.expireSupported, parentWidget);
                dialog->setAttribute(Qt::WA_DeleteOnClose);
                dialog->open();
              });
      result.append(action);
    }
  }

  const QFileInfo selectedFile(localPath);
  if (root.historyEnabled && selectedFile.isFile() &&
      !selectedFile.isSymLink()) {
    const auto versions = RcloneHistory::versions(
        root.path, target.relativePath, root.historyDir);
    if (!versions.isEmpty()) {
      auto *action = new QAction(QStringLiteral("Recover from history…"), parentWidget);
      action->setIcon(QIcon::fromTheme(QStringLiteral("edit-undo")));
      connect(action, &QAction::triggered, this,
              [root, target, versions, parentWidget]() {
                auto *dialog = new RecoverHistoryDialog(
                    root.path, target.relativePath, versions, root.historyDir,
                    parentWidget);
                dialog->setAttribute(Qt::WA_DeleteOnClose);
                dialog->open();
              });
      result.append(action);
    }
  }
  return result;
}

QAction *RcloneLinkActionPlugin::existingLinkAction(
    const RootsConfig &config, const SyncRoot &root,
    const RcloneLinkTarget &target, QWidget *parentWidget) const {
  auto *action = new QAction(
      QStringLiteral("Share %1 link").arg(root.remote), parentWidget);
  action->setIcon(QIcon::fromTheme(QStringLiteral("insert-link")));

  auto *menu = new QMenu(parentWidget);
  const QString id = RcloneLinks::entryId(
      RcloneLinks::remoteTarget(root.remoteRoot, target.relativePath));
  RcloneLinkEntry entry;
  RcloneLinks::readEntry(config.linksDir, id, &entry);

  auto *copyAction = menu->addAction(QStringLiteral("Copy link"));
  connect(copyAction, &QAction::triggered, this, [entry]() {
    QGuiApplication::clipboard()->setText(entry.url);
  });

  if (root.unlinkSupported) {
    connect(menu->addAction(QStringLiteral("Unlink")), &QAction::triggered,
            this, [this, config, root, target, parentWidget]() {
              unlink(config, root, target, parentWidget);
            });
  } else {
    const QString webUrl = RcloneLinks::webLocationUrl(
        root.backend, root.webUrl, target.relativePath);
    if (!webUrl.isEmpty()) {
      connect(menu->addAction(QStringLiteral("Unlink in browser")),
              &QAction::triggered, this, [webUrl]() {
                QDesktopServices::openUrl(QUrl(webUrl));
              });
    }
  }

  action->setMenu(menu);
  return action;
}

void RcloneLinkActionPlugin::unlink(const RootsConfig &config,
                                    const SyncRoot &root,
                                    const RcloneLinkTarget &target,
                                    QWidget *parentWidget) const {
  const QString remoteTarget =
      RcloneLinks::remoteTarget(root.remoteRoot, target.relativePath);
  if (remoteTarget.isEmpty()) {
    return;
  }

  QApplication::setOverrideCursor(Qt::WaitCursor);
  QProcess process;
  process.start(RcloneLinks::rcloneBinaryPath(),
                RcloneLinks::linkArguments(root.rcloneConfig, remoteTarget,
                                           QString(), true));
  const bool started = process.waitForStarted(5000);
  const bool finished = started && process.waitForFinished(60000);
  QApplication::restoreOverrideCursor();

  if (!started || !finished || process.exitStatus() != QProcess::NormalExit ||
      process.exitCode() != 0) {
    const QString standardError =
        QString::fromLocal8Bit(process.readAllStandardError()).trimmed();
    QMessageBox::warning(
        parentWidget, QStringLiteral("Unlink failed"),
        standardError.isEmpty()
            ? QStringLiteral("rclone could not unlink %1.").arg(remoteTarget)
            : standardError);
    return;
  }

  RcloneLinks::removeEntry(config.linksDir,
                           RcloneLinks::entryId(remoteTarget));
}

#include "rclonelinkactionplugin.moc"
