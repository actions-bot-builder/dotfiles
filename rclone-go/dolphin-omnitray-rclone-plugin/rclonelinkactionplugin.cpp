// SPDX-License-Identifier: GPL-3.0-or-later
#include "rclonelinkactionplugin.h"

#include "protectedfolders.h"
#include "rclonehistory.h"
#include "rcloneignore.h"
#include "rclonetrash.h"
#include "recoverhistorydialog.h"
#include "sharelinkdialog.h"
#include "trashviewerdialog.h"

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
#include <QPushButton>
#include <QSet>
#include <QStandardPaths>
#include <QUrl>

K_PLUGIN_CLASS_WITH_JSON(RcloneLinkActionPlugin, "rclonelinkactionplugin.json")

namespace {

constexpr int kRcloneStartTimeoutMs = 5000;
constexpr int kRcloneFinishTimeoutMs = 5 * 60 * 1000;
constexpr int kKDialogFinishTimeoutMs = 5 * 60 * 1000;

bool runRclone(const QStringList &arguments, QString *error) {
  QProcess process;
  process.start(RcloneLinks::rcloneBinaryPath(), arguments);
  if (!process.waitForStarted(kRcloneStartTimeoutMs)) {
    if (error) {
      *error = process.errorString();
    }
    return false;
  }
  const bool finished = process.waitForFinished(kRcloneFinishTimeoutMs);
  if (!finished) {
    process.kill();
    process.waitForFinished(1000);
  }
  if (!finished || process.exitStatus() != QProcess::NormalExit ||
      process.exitCode() != 0) {
    if (error) {
      const QString standardError =
          QString::fromLocal8Bit(process.readAllStandardError()).trimmed();
      const QString standardOutput =
          QString::fromLocal8Bit(process.readAllStandardOutput()).trimmed();
      *error = !standardError.isEmpty()
                   ? standardError
                   : !standardOutput.isEmpty()
                         ? standardOutput
                         : !finished
                               ? QStringLiteral("rclone timed out.")
                               : QStringLiteral(
                                     "rclone exited with status %1.")
                                     .arg(process.exitCode());
    }
    return false;
  }
  return true;
}

} // namespace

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

  QList<QAction *> result = protectionActions(urls, parentWidget);
  const RootsConfig config = SyncRoots::load(rootsConfigPath());
  if (!config.hasRoots()) {
    return result;
  }

  const QString editConfigPath = RcloneIgnore::configPath(config);
  QMap<int, RcloneExcludeEdit> ignoreByRemote;
  QMap<int, RcloneExcludeEdit> unignoreByRemote;
  QMap<int, QVector<RcloneRemoteDelete>> deleteByRemote;
  QVector<RcloneRemoteDelete> ignoreDeletes;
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

    QString remoteName = root.remote.trimmed();
    if (remoteName.isEmpty()) {
      const QString rootRemote = root.remoteRoot.trimmed();
      const qsizetype colon = rootRemote.indexOf(QLatin1Char(':'));
      if (colon > 0) {
        remoteName = rootRemote.left(colon).trimmed();
      }
    }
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

    const QString remoteTarget =
        RcloneLinks::remoteTarget(root.remoteRoot, relativePath);
    if (!remoteTarget.isEmpty()) {
      if (excluded) {
        deleteByRemote[root.configIndex].append(
            {remoteTarget, root.rcloneConfig, isDirectory});
      } else {
        ignoreDeletes.append(
            {remoteTarget, root.rcloneConfig, isDirectory});
      }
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
              [this, editConfigPath, ignoreEdits, ignoreDeletes,
               parentWidget]() {
                updateExcludes(editConfigPath, ignoreEdits, true, ignoreDeletes,
                               parentWidget);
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
                updateExcludes(editConfigPath, unignoreEdits, false, {},
                               parentWidget);
              });
      result.append(action);
    }
  }

  for (auto it = deleteByRemote.cbegin(); it != deleteByRemote.cend(); ++it) {
    if (it.value().isEmpty()) {
      continue;
    }
    QString remote = remoteByConfigIndex.value(it.key()).trimmed();
    if (remote.isEmpty()) {
      const QString target = it.value().first().remoteTarget;
      remote = target.section(QLatin1Char(':'), 0, 0).trimmed();
    }
    if (remote.isEmpty()) {
      continue;
    }
    const QVector<RcloneRemoteDelete> targets = it.value();
    auto *action = new QAction(
        QStringLiteral("Delete in %1 remote").arg(remote), parentWidget);
    action->setIcon(QIcon::fromTheme(QStringLiteral("edit-delete")));
    action->setToolTip(QStringLiteral(
        "Permanently delete the selected ignored items from %1 without "
        "touching local files.").arg(remote));
    connect(action, &QAction::triggered, this,
            [this, targets, parentWidget]() {
              deleteRemoteItems(targets, parentWidget);
            });
    result.append(action);
  }

  if (urls.size() == 1) {
    const QString selectedPath = urls.first().toLocalFile();
    const RcloneLinkTarget rootTarget =
        RcloneLinks::resolvedTarget(config, selectedPath);
    if (rootTarget.isValid() && QFileInfo(selectedPath).isDir()) {
      const SyncRoot &root = config.roots.at(rootTarget.rootIndex);
      const QString remote = RcloneTrash::remoteName(
          RcloneTrash::targetForRoot(root));
      if (!remote.isEmpty()) {
        auto *action = new QAction(
            QStringLiteral("View trash in %1 remote").arg(remote),
            parentWidget);
        action->setIcon(QIcon::fromTheme(QStringLiteral("user-trash")));
        action->setToolTip(QStringLiteral(
            "Show trashed files and folders for %1 using metadata only "
            "(no downloads).").arg(remote));
        connect(action, &QAction::triggered, this,
                [config, rootTarget, parentWidget]() {
                  auto *dialog = new TrashViewerDialog(
                      config, rootTarget.rootIndex, parentWidget);
                  dialog->setAttribute(Qt::WA_DeleteOnClose);
                  dialog->open();
                });
        result.append(action);
      }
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

QList<QAction *> RcloneLinkActionPlugin::protectionActions(
    const QList<QUrl> &urls, QWidget *parentWidget) {
  const ProtectionStatus status = ProtectedFolders::loadStatus();
  if (!status.available) {
    return {};
  }

  QList<QAction *> result;
  QStringList selectedPaths;
  bool allProtected = true;
  bool includesProtectedRoot = false;
  ProtectedFolderInfo owner;
  bool haveOwner = false;
  for (const QUrl &url : urls) {
    const QString localPath = url.toLocalFile();
    selectedPaths.append(localPath);
    ProtectedFolderInfo pathOwner;
    if (!ProtectedFolders::isProtectedPath(status, localPath, &pathOwner)) {
      allProtected = false;
      continue;
    }
    if (!haveOwner) {
      owner = pathOwner;
      haveOwner = true;
    }
    if (ProtectedFolders::isProtectedRoot(pathOwner, localPath)) {
      includesProtectedRoot = true;
    }
  }

  if (allProtected && haveOwner) {
    auto *statusAction =
        new QAction(QStringLiteral("Protection status"), parentWidget);
    statusAction->setIcon(QIcon::fromTheme(QStringLiteral("security-high")));
    connect(statusAction, &QAction::triggered, this,
            [owner, parentWidget]() {
              QMessageBox::information(
                  parentWidget, QStringLiteral("Protected folder"),
                  QStringLiteral("%1 is deletion-protected.\n\nState: %2")
                      .arg(owner.path, owner.state));
            });
    result.append(statusAction);

    // Deleting a protected root itself is not allowed; the user must select
    // items inside it, or explicitly unprotect the folder.
    if (!includesProtectedRoot) {
      auto *deleteAction = new QAction(
          QStringLiteral("Delete protected file/folder…"), parentWidget);
      deleteAction->setIcon(QIcon::fromTheme(QStringLiteral("edit-delete")));
      const QStringList paths = selectedPaths;
      connect(deleteAction, &QAction::triggered, this,
              [this, paths, parentWidget]() {
                QStringList listed;
                for (const QString &path : paths) {
                  listed.append(QStringLiteral("• ") +
                                QDir::toNativeSeparators(path));
                }
                QMessageBox box(parentWidget);
                box.setIcon(QMessageBox::Warning);
                box.setWindowTitle(QStringLiteral("Delete protected media?"));
                box.setText(QStringLiteral(
                    "You are about to permanently delete the following "
                    "selection:"));
                box.setInformativeText(
                    listed.join(QLatin1Char('\n')) +
                    QStringLiteral("\n\nThis operation bypasses the normal "
                                   "media-folder deletion protection.\nThis "
                                   "cannot be undone through the protected-folder "
                                   "system."));
                box.setStandardButtons(QMessageBox::Cancel);
                QPushButton *deleteButton = box.addButton(
                    QStringLiteral("Delete permanently"),
                    QMessageBox::DestructiveRole);
                box.setDefaultButton(QMessageBox::Cancel);
                box.exec();
                if (box.clickedButton() != deleteButton) {
                  return;
                }
                QStringList arguments{QStringLiteral("delete"),
                                      QStringLiteral("--confirm")};
                arguments.append(paths);
                QString error;
                if (!ProtectedFolders::runCommand(arguments, &error)) {
                  QMessageBox::warning(
                      parentWidget, QStringLiteral("Delete failed"),
                      error.isEmpty()
                          ? QStringLiteral(
                                "Could not delete the protected selection.")
                          : error);
                } else {
                  ProtectedFolders::notifyFilesRemoved(paths);
                  Q_EMIT protectedFilesRemoved(paths);
                }
              });
      result.append(deleteAction);
    }

    if (urls.size() == 1) {
      const QString selectedPath = selectedPaths.first();
      const QFileInfo info(selectedPath);
      if (info.isDir() && !info.isSymLink()) {
        QString protectedRoot;
        for (const ProtectedFolderInfo &folder : status.folders) {
          if (!folder.protectedFlag ||
              folder.state != QStringLiteral("PROTECTED")) {
            continue;
          }
          if (ProtectedFolders::isProtectedRoot(folder, selectedPath)) {
            protectedRoot = folder.canonicalPath.isEmpty()
                                ? folder.path
                                : folder.canonicalPath;
            break;
          }
        }
        if (!protectedRoot.isEmpty()) {
          auto *action =
              new QAction(QStringLiteral("Unprotect folder"), parentWidget);
          action->setIcon(QIcon::fromTheme(QStringLiteral("security-low")));
          const QString path = selectedPath;
          connect(action, &QAction::triggered, this,
                  [path, parentWidget]() {
                    QString error;
                    if (!ProtectedFolders::runCommand(
                            {QStringLiteral("unprotect"), path}, &error)) {
                      QMessageBox::warning(
                          parentWidget, QStringLiteral("Unprotect failed"),
                          error);
                    }
                  });
          result.append(action);
        }
      }
    }
    return result;
  }

  if (urls.size() == 1) {
    const QString selectedPath = selectedPaths.first();
    const QFileInfo info(selectedPath);
    if (info.isDir() && !info.isSymLink()) {
      auto *action = new QAction(
          QStringLiteral("Protect against accidental deletions"), parentWidget);
      action->setIcon(QIcon::fromTheme(QStringLiteral("security-high")));
      const QString path = selectedPath;
      connect(action, &QAction::triggered, this,
              [path, parentWidget]() {
                QString error;
                if (!ProtectedFolders::runCommand(
                        {QStringLiteral("protect"), path}, &error)) {
                  QMessageBox::warning(parentWidget,
                                       QStringLiteral("Protect failed"),
                                       error);
                }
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

bool RcloneLinkActionPlugin::confirmDeleteRemoteFiles(
    QWidget *parentWidget) const {
  const QString overrideBinary = qEnvironmentVariable("OMNITRAY_KDIALOG_BIN");
  const QString binary = overrideBinary.isEmpty()
                             ? QStringLiteral("kdialog")
                             : overrideBinary;
  QProcess process;
  process.start(binary,
                {QStringLiteral("--title"), QStringLiteral("Ignore selected"),
                 QStringLiteral("--yesno"),
                 QStringLiteral("Delete remote files as well?"),
                 QStringLiteral("--yes-label"), QStringLiteral("Yes"),
                 QStringLiteral("--no-label"), QStringLiteral("No")});
  bool answered = false;
  bool confirmed = false;
  if (process.waitForStarted(kRcloneStartTimeoutMs)) {
    const bool finished = process.waitForFinished(kKDialogFinishTimeoutMs);
    if (finished && process.exitStatus() == QProcess::NormalExit &&
        (process.exitCode() == 0 || process.exitCode() == 1)) {
      answered = true;
      confirmed = process.exitCode() == 0;
    } else if (!finished) {
      process.kill();
      process.waitForFinished(1000);
    }
  }
  if (!answered) {
    return QMessageBox::question(
               parentWidget, QStringLiteral("Ignore selected"),
               QStringLiteral("Delete remote files as well?"),
               QMessageBox::Yes | QMessageBox::No, QMessageBox::No) ==
           QMessageBox::Yes;
  }
  return confirmed;
}

bool RcloneLinkActionPlugin::deleteRemoteItems(
    const QVector<RcloneRemoteDelete> &targets, QWidget *parentWidget) const {
  QStringList failures;
  QApplication::setOverrideCursor(Qt::WaitCursor);
  for (const RcloneRemoteDelete &target : targets) {
    QString error;
    if (!runRclone(RcloneLinks::deleteArguments(target.rcloneConfig,
                                                target.remoteTarget,
                                                target.directory),
                   &error)) {
      failures.append(QStringLiteral("%1: %2").arg(target.remoteTarget, error));
      continue;
    }
    if (target.directory &&
        !runRclone(RcloneLinks::rmdirArguments(target.rcloneConfig,
                                               target.remoteTarget),
                   &error)) {
      failures.append(QStringLiteral("%1: %2").arg(target.remoteTarget, error));
    }
  }
  QApplication::restoreOverrideCursor();
  if (!failures.isEmpty()) {
    QMessageBox::warning(
        parentWidget, QStringLiteral("Delete failed"),
        QStringLiteral("Could not delete remote files:\n\n%1")
            .arg(failures.join(QStringLiteral("\n\n"))));
    return false;
  }
  return true;
}

void RcloneLinkActionPlugin::updateExcludes(
    const QString &configPath, const QVector<RcloneExcludeEdit> &edits,
    bool add, const QVector<RcloneRemoteDelete> &remoteDeletes,
    QWidget *parentWidget) const {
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

  if (add && !remoteDeletes.isEmpty() &&
      confirmDeleteRemoteFiles(parentWidget)) {
    if (!deleteRemoteItems(remoteDeletes, parentWidget)) {
      return;
    }
  }

  QMessageBox::information(
      parentWidget,
      add ? QStringLiteral("Ignore rules saved")
          : QStringLiteral("Unignore rules saved"),
      QStringLiteral("The MyToolbox config was updated. Restart MyToolbox for "
                     "the change to take effect."));
}

#include "rclonelinkactionplugin.moc"
