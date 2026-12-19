// SPDX-License-Identifier: GPL-3.0-or-later
#include "rclonelinkactionplugin.h"

#include "rclonehistory.h"
#include "rcloneignore.h"
#include "recoverhistorydialog.h"
#include "sharelinkdialog.h"

#include <KPluginFactory>

#include <KFileItemListProperties>
#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCursor>
#include <QDesktopServices>
#include <QDir>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QProcess>
#include <QSet>
#include <QStandardPaths>
#include <QUrl>

K_PLUGIN_CLASS_WITH_JSON(RcloneLinkActionPlugin, "rclonelinkactionplugin.json")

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
  if (urls.isEmpty()) {
    return {};
  }
  for (const QUrl &url : urls) {
    if (!url.isLocalFile() || url.toLocalFile().isEmpty()) {
      return {};
    }
  }

  const RootsConfig config = SyncRoots::load(rootsConfigPath());
  if (!config.hasRoots()) {
    return {};
  }

  QList<QAction *> result;
  const QString editConfigPath = RcloneIgnore::configPath(config);
  QMap<int, RcloneExcludeEdit> ignoreByRemote;
  QMap<int, RcloneExcludeEdit> unignoreByRemote;
  QSet<QString> selectedPaths;
  QMap<int, QString> remoteByConfigIndex;
  const bool configEditable = RcloneIgnore::canEdit(editConfigPath);
  int skippedSelections = 0;
  for (const QUrl &url : urls) {
    const QString localPath = url.toLocalFile();
    const QString normalizedPath =
        OverlayMatcher::normalizePathNoTrailingSlash(localPath);
    if (selectedPaths.contains(normalizedPath)) {
      continue;
    }
    selectedPaths.insert(normalizedPath);

    const RcloneLinkTarget target =
        RcloneLinks::resolvedTarget(config, localPath);
    if (!target.isValid()) {
      ++skippedSelections;
      continue;
    }
    const SyncRoot &root = config.roots.at(target.rootIndex);
    const QString relativePath = QDir::cleanPath(target.relativePath);
    if (root.configIndex < 0 || target.relativePath.isEmpty() ||
        relativePath == QStringLiteral(".") ||
        relativePath == QStringLiteral("..") ||
        relativePath.startsWith(QStringLiteral("../")) ||
        (root.historyEnabled &&
         RcloneHistory::isInternalPath(relativePath, root.historyDir))) {
      ++skippedSelections;
      continue;
    }

    const QString remoteName = root.remote.trimmed();
    if (!remoteName.isEmpty()) {
      remoteByConfigIndex.insert(root.configIndex, remoteName);
    }

    const QFileInfo selectedFile(localPath);
    const bool directoryLike = selectedFile.isDir();
    const bool isDirectory = directoryLike && !selectedFile.isSymLink();
    const QString pattern =
        relativePath + (isDirectory ? QStringLiteral("/**") : QString());
    QStringList directPatterns{pattern};
    if (directoryLike) {
      const QString recursivePattern = relativePath + QStringLiteral("/**");
      directPatterns.append(recursivePattern);
      directPatterns.append(QLatin1Char('/') + recursivePattern);
      directPatterns.append(QLatin1Char('/') + pattern);
      directPatterns.append(relativePath + QLatin1Char('/'));
      directPatterns.append(QLatin1Char('/') + relativePath + QLatin1Char('/'));
      directPatterns.append(relativePath);
      directPatterns.append(QLatin1Char('/') + relativePath);
    } else {
      directPatterns.append(QLatin1Char('/') + relativePath);
    }
    directPatterns.removeDuplicates();
    QStringList matchingDirectPatterns;
    for (const QString &candidate : directPatterns) {
      if (RcloneIgnore::hasRemoteExclude(
              editConfigPath, root.configIndex, root.configLocalPath,
              root.configRemotePath, candidate)) {
        matchingDirectPatterns.append(candidate);
      }
    }
    const bool directRule = !matchingDirectPatterns.isEmpty();
    // The host exports roots at startup and does not reload config in place.
    // Consult the live YAML rule too so a just-added exclusion immediately
    // offers Unignore even before MyToolbox is restarted.
    const bool excluded =
        RcloneLinks::isExcluded(root, target, localPath) || directRule;

    if (directRule && excluded) {
      RcloneExcludeEdit &edit = unignoreByRemote[root.configIndex];
      edit.configIndex = root.configIndex;
      edit.configLocalPath = root.configLocalPath;
      edit.configRemotePath = root.configRemotePath;
      edit.patterns.append(matchingDirectPatterns);
    } else if (!excluded) {
      RcloneExcludeEdit &edit = ignoreByRemote[root.configIndex];
      edit.configIndex = root.configIndex;
      edit.configLocalPath = root.configLocalPath;
      edit.configRemotePath = root.configRemotePath;
      edit.patterns.append(pattern);
    }
  }

  if (configEditable) {
    QVector<RcloneExcludeEdit> ignoreEdits;
    for (auto it = ignoreByRemote.cbegin(); it != ignoreByRemote.cend(); ++it) {
      ignoreEdits.append(it.value());
    }
    QVector<RcloneExcludeEdit> unignoreEdits;
    for (auto it = unignoreByRemote.cbegin(); it != unignoreByRemote.cend();
         ++it) {
      unignoreEdits.append(it.value());
    }
    const auto remoteSuffix =
        [&remoteByConfigIndex](const QVector<RcloneExcludeEdit> &edits) {
          QStringList remotes;
          for (const RcloneExcludeEdit &edit : edits) {
            const QString remote =
                remoteByConfigIndex.value(edit.configIndex).trimmed();
            if (!remote.isEmpty() && !remotes.contains(remote)) {
              remotes.append(remote);
            }
          }
          return remotes.isEmpty()
                     ? QString()
                     : QStringLiteral(" for %1")
                           .arg(remotes.join(QStringLiteral(", ")));
        };
    if (!ignoreEdits.isEmpty()) {
      auto *action = new QAction(
          QStringLiteral("Ignore selected%1").arg(remoteSuffix(ignoreEdits)),
          parentWidget);
      action->setIcon(QIcon::fromTheme(QStringLiteral("view-hidden")));
      action->setToolTip(
          skippedSelections == 0
              ? QStringLiteral("Add recursive folder or exact file exclusions for "
                               "selected items that are not already excluded.")
              : QStringLiteral("Add exclusions for resolvable items. Items outside "
                               "configured roots, at a root itself, in internal "
                               "history paths, or without a config mapping are skipped."));
      connect(action, &QAction::triggered, this,
              [this, editConfigPath, ignoreEdits, parentWidget]() {
                updateExcludes(editConfigPath, ignoreEdits, true, parentWidget);
              });
      result.append(action);
    }
    if (!unignoreEdits.isEmpty()) {
      auto *action = new QAction(
          QStringLiteral("Unignore selected%1").arg(remoteSuffix(unignoreEdits)),
          parentWidget);
      action->setIcon(QIcon::fromTheme(QStringLiteral("view-visible")));
      action->setToolTip(
          skippedSelections == 0
              ? QStringLiteral("Remove direct per-remote exclusions. Common or "
                               "broader matching rules remain in effect.")
              : QStringLiteral("Remove direct exclusions for resolvable items. "
                               "Common or broader matching rules remain in effect; "
                               "items outside configured roots, at a root itself, "
                               "in internal history paths, or without a config mapping are skipped."));
      connect(action, &QAction::triggered, this,
              [this, editConfigPath, unignoreEdits, parentWidget]() {
                updateExcludes(editConfigPath, unignoreEdits, false,
                               parentWidget);
              });
      result.append(action);
    }
  }

  if (urls.size() != 1) {
    return result;
  }
  const QString localPath = urls.first().toLocalFile();
  const RcloneLinkTarget target = RcloneLinks::trackedTarget(config, localPath);
  if (!target.isValid()) {
    return result;
  }
  const SyncRoot &root = config.roots.at(target.rootIndex);
  const QString relativePath = QDir::cleanPath(target.relativePath);
  if (root.historyEnabled &&
      RcloneHistory::isInternalPath(relativePath, root.historyDir)) {
    return result;
  }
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
                    localPath, root.remote, root.remoteRoot,
                    target.relativePath, root.rcloneConfig, root.backend,
                    config.linksDir, root.expireSupported, parentWidget);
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
      auto *action =
          new QAction(QStringLiteral("Recover from history…"), parentWidget);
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
  auto *action = new QAction(QStringLiteral("Share %1 link").arg(root.remote),
                             parentWidget);
  action->setIcon(QIcon::fromTheme(QStringLiteral("insert-link")));

  auto *menu = new QMenu(parentWidget);
  const QString id = RcloneLinks::entryId(
      RcloneLinks::remoteTarget(root.remoteRoot, target.relativePath));
  RcloneLinkEntry entry;
  RcloneLinks::readEntry(config.linksDir, id, &entry);

  auto *copyAction = menu->addAction(QStringLiteral("Copy link"));
  connect(copyAction, &QAction::triggered, this,
          [entry]() { QGuiApplication::clipboard()->setText(entry.url); });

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
              &QAction::triggered, this,
              [webUrl]() { QDesktopServices::openUrl(QUrl(webUrl)); });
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

  RcloneLinks::removeEntry(config.linksDir, RcloneLinks::entryId(remoteTarget));
}

void RcloneLinkActionPlugin::updateExcludes(
    const QString &configPath, const QVector<RcloneExcludeEdit> &edits,
    bool add, QWidget *parentWidget) const {
  QString error;
  if (!RcloneIgnore::apply(configPath, edits, add, &error)) {
    QMessageBox::warning(
        parentWidget,
        add ? QStringLiteral("Ignore failed")
            : QStringLiteral("Unignore failed"),
        error.isEmpty()
            ? QStringLiteral("Could not update MyToolbox exclusions.")
            : error);
    return;
  }

  QMessageBox::information(
      parentWidget,
      add ? QStringLiteral("Ignore rules saved")
          : QStringLiteral("Unignore rules saved"),
      QStringLiteral("The MyToolbox config was updated. Restart MyToolbox for "
                     "the change to take effect."));
}

#include "rclonelinkactionplugin.moc"
