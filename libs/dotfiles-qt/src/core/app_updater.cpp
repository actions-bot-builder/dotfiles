#include <dotfiles-qt/app_updater.h>

#include <common-qt/json_store.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStandardPaths>

namespace DotfilesQt {
namespace {

QString pendingPath(const QString &appName) {
  return CommonUi::JsonStore::cachePath(appName,
                                        QStringLiteral("update.pending"));
}

QString updateScript(const QString &repoRoot) {
  QString nested =
      QDir(repoRoot).filePath(QStringLiteral("apps/scripts/app-update.sh"));
  if (QFileInfo(nested).isFile()) {
    return nested;
  }
  return QDir(repoRoot).filePath(QStringLiteral("scripts/app-update.sh"));
}

} // namespace

QString appUpdateLogPath(const QString &appName) {
  return CommonUi::JsonStore::cachePath(appName, QStringLiteral("update.log"));
}

QString appUpdateStatusPath(const QString &appName) {
  return appUpdateLogPath(appName) + QStringLiteral(".status");
}

bool appUpdateCheckoutAvailable(const QString &repoRoot) {
  return !repoRoot.isEmpty() && QFileInfo(updateScript(repoRoot)).isFile();
}

void markAppUpdatePending(const QString &appName) {
  if (!QDir().mkpath(CommonUi::JsonStore::cacheDir(appName))) {
    return;
  }
  QFile marker(pendingPath(appName));
  if (marker.open(QIODevice::WriteOnly)) {
    marker.write("1");
  }
}

bool appUpdatePending(const QString &appName) {
  return QFileInfo::exists(pendingPath(appName));
}

void clearAppUpdatePending(const QString &appName) {
  QFile::remove(pendingPath(appName));
}

AppUpdateStart startAppUpdate(const AppUpdateRequest &request) {
  AppUpdateStart start;
  start.logPath = appUpdateLogPath(request.appName);

  if (request.repoRoot.isEmpty()) {
    start.error =
        QStringLiteral("This build has no checkout it could update from.");
    return start;
  }
  const QString script = updateScript(request.repoRoot);
  if (!QFileInfo(script).isFile()) {
    start.error = QStringLiteral("%1 is missing.").arg(script);
    return start;
  }
  const QString bash = QStandardPaths::findExecutable(QStringLiteral("bash"));
  if (bash.isEmpty()) {
    start.error = QStringLiteral("bash could not be found.");
    return start;
  }
  if (!QDir().mkpath(CommonUi::JsonStore::cacheDir(request.appName))) {
    start.error = QStringLiteral("Could not create %1.")
                      .arg(CommonUi::JsonStore::cacheDir(request.appName));
    return start;
  }
  QFile logFile(start.logPath);
  if (!logFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
    start.error = QStringLiteral("Could not prepare %1.").arg(start.logPath);
    return start;
  }
  logFile.close();
  QFile::remove(appUpdateStatusPath(request.appName));

  const QString appDir =
      request.appDir.isEmpty() ? request.appName : request.appDir;
  const QStringList arguments{script, appDir, request.repoRoot, start.logPath,
                              request.relaunchBinary};

  // startDetached() does not wait for the child and keeps it out of this
  // process's lifetime; the extra setsid makes it a session of its own, so
  // nothing that stops this app (the install target's pkill, or a group signal)
  // can take the build down with it.
  qint64 pid = 0;
  const QString setsid =
      QStandardPaths::findExecutable(QStringLiteral("setsid"));
  if (!setsid.isEmpty()) {
    start.started = QProcess::startDetached(
        setsid, QStringList{bash} + arguments, request.repoRoot, &pid);
  }
  if (!start.started) {
    start.started =
        QProcess::startDetached(bash, arguments, request.repoRoot, &pid);
  }
  if (!start.started) {
    start.error = QStringLiteral("The updater could not be started.");
  }
  return start;
}

} // namespace DotfilesQt
