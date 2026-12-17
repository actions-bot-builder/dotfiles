#pragma once

#include <QString>

namespace DotfilesQt {

/// One "update this app from its checkout" run: a detached
/// `scripts/app-update.sh` that pulls the app checkout, runs `make install`
/// for the app, and relaunches it.
struct AppUpdateRequest {
  QString appName; ///< Cache directory and name shown in the dialog.
  QString appDir;  ///< Directory under the checkout root with an `install` target; defaults
                   ///< to appName.
  QString repoRoot;       ///< The dotfiles checkout to pull and build from.
  QString relaunchBinary; ///< Started again once the run is over.
};

struct AppUpdateStart {
  bool started = false;
  QString logPath; ///< Where the run writes its output, valid even when it did
                   ///< not start.
  QString error;   ///< Why the run could not be started.
};

/// Starts the run in a process the app does not own and does not wait for.
///
/// The install target stops the running app before replacing its binary
/// (make/ram-build.mk stop_running_app), so the run has to outlive it: it is
/// started detached, in its own session.
AppUpdateStart startAppUpdate(const AppUpdateRequest &request);

/// The output of the app's last run, and the file holding its exit status once
/// the run is over.
QString appUpdateLogPath(const QString &appName);
QString appUpdateStatusPath(const QString &appName);
/// Whether this build still has the source checkout script used by the updater.
bool appUpdateCheckoutAvailable(const QString &repoRoot);

/// Marks a run as in flight so the next start of the app (the relaunch the run
/// performs) shows what it printed. Cleared by whoever displayed it.
void markAppUpdatePending(const QString &appName);
bool appUpdatePending(const QString &appName);
void clearAppUpdatePending(const QString &appName);

} // namespace DotfilesQt
