#pragma once

#include <QString>
#include <QStringList>

class QWidget;

/// Desktop actions every native app needs: open, reveal, trash, terminal and
/// clipboard helpers for paths.
///
/// The terminal launcher and trash implementation live here once instead of in
/// every app, including the shell quoting rules.
namespace CommonUi::ShellActions {

/// Opens `path` with the application the desktop associates with it;
/// directories open in the file manager.
/// No-op in unit-test, CI and offscreen runs.
void openFile(const QString &path);

/// Shows the desktop's "Open with…" chooser for `path`. False when this build
/// has no chooser available.
bool openWithDialog(const QString &path, QWidget *parent = nullptr);

/// Highlights `path` in the desktop's file manager (Dolphin, Nautilus, Thunar
/// and Nemo all serve org.freedesktop.FileManager1), or enters it when it is a
/// directory. No-op in unit-test, CI and offscreen runs.
void revealInFileManager(const QString &path);

/// Opens a terminal in `workingDirectory` (the current directory when empty)
/// and, when `command` is non-empty, runs it there through `sh -c`.
/// Tries $TERMINAL, then konsole, foot, kitty, wezterm, alacritty,
/// gnome-terminal, ptyxis, xfce4-terminal, xterm and x-terminal-emulator.
bool openTerminal(const QString &workingDirectory = QString(),
                  const QString &command = QString());

/// Starts `command` detached through `sh -c`, for launch actions and menu
/// entries that must not block the app. No-op under the test harness or a
/// headless session. Returns whether the process started.
bool runDetachedShellCommand(const QString &command,
                             const QString &workingDirectory = QString());

struct TrashResult {
  /// Paths the trash accepted, in input order.
  QStringList trashed;
  /// One "<path>: <reason>" entry per path that could not be trashed.
  QStringList failures;

  bool allSucceeded() const { return failures.isEmpty(); }
};

/// Moves every path to the freedesktop trash with QFile::moveToTrash().
///
/// A per-path failure ends up in `failures`; the caller reports it instead of
/// pretending the file is gone.
TrashResult moveToTrash(const QStringList &paths);

/// Copies `paths` to the clipboard as one shell-quoted argument per line,
/// ready to paste into a terminal.
void copyShellQuoted(const QStringList &paths);

/// Copies `paths` to the clipboard one per line, unquoted, for pasting into
/// file pickers and text fields.
void copyFilePaths(const QStringList &paths);

/// Quotes one value for POSIX shells: single quotes, with internal single
/// quotes expressed as `'\''`.
QString shellQuote(const QString &value);

}