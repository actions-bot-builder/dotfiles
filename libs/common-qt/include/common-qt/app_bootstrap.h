#pragma once

#include <QString>
#include <QStringList>

#include <functional>

class QApplication;
class QWidget;

namespace CommonUi {

/// Everything an application's main() repeats around its window: the theme,
/// optional single-instance handover, shutdown signal watcher and event loop.
struct AppOptions {
  /// Application name and default socket id for single-instance mode.
  QString appId;
  /// Single-instance socket id when it differs from appId (an application
  /// renamed without losing its already-running-instance handover).
  QString socketId;
  /// Desktop file name; defaults to appId.
  QString desktopFileName;
  /// Icon named by the .desktop entry; also the bundled :/icons/<name> icon.
  QString iconName;
  QString handoverPayload;
  /// Creates the main window for this process.
  std::function<QWidget *()> makeWindow;
  /// Applies a payload received from a later launch; the window is already
  /// shown. Must survive the window's lifetime.
  std::function<void(QWidget *, const QString &payload)> onActivate;
  /// Payload applied to the freshly created window after show(), before the
  /// event loop starts. Usually the arguments this instance was started with.
  QString startupPayload;
  /// Create the main window without showing it and keep the process alive when
  /// the window is closed. A later launch activates and shows the same window,
  /// so a background start shares one backend with the visible UI.
  bool startHidden = false;
  std::function<void(QWidget *, const QString &payload)> onStartup;
  /// Runs on SIGTERM/SIGINT/SIGHUP before the event loop quits, so pending
  /// saves are flushed.
  std::function<void(QWidget *)> flushPendingSaves;
  /// Opt-in: the default keeps the desktop's general font, matching
  /// CommonUi::applyBrandingFont()'s contract in theme.h.
  bool applyBrandingFont = false;
};

/// Wires the pieces above and runs the event loop. Returns the process exit
/// code, or 0 immediately when another instance was already running.
int runSingleInstanceApp(QApplication &app, const AppOptions &options);

/// Uses the same application setup as runSingleInstanceApp(), but creates a
/// separate window for every process instead of handing launches to an
/// existing window.
int runMultiWindowApp(QApplication &app, const AppOptions &options);

/// QJsonArray of path strings, for file-manager handover payloads.
QString encodeFilePaths(const QStringList &paths);
QStringList decodeFilePaths(const QString &payload);

/// File managers pass either plain paths or file:// URLs, depending on whether
/// the desktop entry uses %f or %U.
QStringList localFilePathsFromArguments(const QStringList &arguments);

}
