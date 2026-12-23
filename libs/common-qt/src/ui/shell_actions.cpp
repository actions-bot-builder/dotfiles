#include <common-qt/shell_actions.h>

#include <common-qt/browser_launcher.h>
#include <common-qt/desktop_launch.h>
#include <common-qt/clipboard.h>

#include <common-qt/widgets.h>

#include "shell_actions_open_with.h"

#include <QDesktopServices>
#include <QFile>
#include <QFileInfo>
#include <QUrl>

namespace CommonUi::ShellActions {

namespace {

QString existingExecutable(const QString &name) {
  return QStandardPaths::findExecutable(name);
}

}

QString shellQuote(const QString &value) {
  return DesktopLaunch::shellQuote(value);
}

void openFile(const QString &path) {
  const QString clean = path.trimmed();
  if (clean.isEmpty() || CommonUi::externalLaunchSuppressed()) {
    return;
  }

  const QFileInfo target(clean);
  if (!target.exists()) {
    return;
  }

  // QDesktopServices asks the desktop for its association (xdg-open on most
  // sessions, the KDE platform theme on Plasma), so this needs no KIO linkage.
  QDesktopServices::openUrl(QUrl::fromLocalFile(target.absoluteFilePath()));
}

bool openWithDialog(const QString &path, QWidget *parent) {
  const QString clean = path.trimmed();
  if (clean.isEmpty() || CommonUi::externalLaunchSuppressed()) {
    return true;
  }

  return showOpenWithMenu(clean, parent);
}

void revealInFileManager(const QString &path) {
  const QString clean = path.trimmed();
  if (clean.isEmpty() || CommonUi::externalLaunchSuppressed()) {
    return;
  }

  const QFileInfo target(clean);
  if (!target.exists()) {
    return;
  }

  if (target.isDir()) {
    // Opening a directory should enter it; selecting is for file targets.
    QDesktopServices::openUrl(QUrl::fromLocalFile(target.absoluteFilePath()));
    return;
  }

  if (!DesktopLaunch::selectInFileManager(target.absoluteFilePath())) {
    // Without a FileManager1 provider, opening the containing folder is still
    // more useful than doing nothing.
    QDesktopServices::openUrl(QUrl::fromLocalFile(target.absolutePath()));
  }
}

bool openTerminal(const QString &workingDirectory, const QString &command) {
  // $TERMINAL is the user's own choice and wins over every built-in guess.
  for (const QString &candidate : DesktopLaunch::terminalCandidates()) {
    const QString program = existingExecutable(candidate);
    if (program.isEmpty()) {
      continue;
    }
    const DesktopLaunch::TerminalInvocation terminal =
        DesktopLaunch::terminalInvocation(program, workingDirectory, command);
    if (QProcess::startDetached(terminal.program, terminal.arguments, workingDirectory)) {
      return true;
    }
  }
  return false;
}

bool runDetachedShellCommand(const QString &command, const QString &workingDirectory) {
  if (command.trimmed().isEmpty() || CommonUi::externalLaunchSuppressed()) {
    return false;
  }
  return QProcess::startDetached(QStringLiteral("sh"), {QStringLiteral("-c"), command},
                                 workingDirectory);
}

TrashResult moveToTrash(const QStringList &paths) {
  TrashResult outcome;

  // QFile::moveToTrash implements the freedesktop trash spec in Qt itself, so
  // this works on a minimal KDE/Qt install without glib2's gio/gvfs helpers.
  for (const QString &path : paths) {
    QString errorPath;
    if (QFile::moveToTrash(path, &errorPath)) {
      outcome.trashed.append(path);
      continue;
    }

    QString reason = QStringLiteral("could not move the file to the trash");
    if (!QFileInfo::exists(path)) {
      reason = QStringLiteral("file does not exist");
    } else if (!errorPath.isEmpty() && errorPath != path) {
      reason = QStringLiteral("could not trash %1").arg(errorPath);
    }
    outcome.failures.append(QStringLiteral("%1: %2").arg(path, reason));
  }

  return outcome;
}

void copyShellQuoted(const QStringList &paths) {
  QStringList quoted;
  quoted.reserve(paths.size());
  for (const QString &path : paths) {
    quoted.append(shellQuote(path));
  }
  Clipboard::copyText(quoted.join(QLatin1Char('\n')));
}

void copyFilePaths(const QStringList &paths) {
  Clipboard::copyText(paths.join(QLatin1Char('\n')));
}

}