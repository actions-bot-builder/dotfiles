// SPDX-License-Identifier: GPL-3.0-or-later
#include "protectedfolders.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QStandardPaths>
#include <QUrl>

#include <kdirnotify.h>

namespace {

constexpr int kProtectctlStartTimeoutMs = 2000;
constexpr int kProtectctlFinishTimeoutMs = 5000;

QString cleanNoTrailingSlash(const QString &path) {
  QString clean = QDir::cleanPath(path.trimmed());
  while (clean.size() > 1 && clean.endsWith(QLatin1Char('/'))) {
    clean.chop(1);
  }
  return clean;
}

void bumpStatusRevision() {
  auto *app = QCoreApplication::instance();
  if (app == nullptr) {
    return;
  }
  const uint revision =
      app->property(ProtectedFolders::kStatusRevisionProperty).toUInt();
  app->setProperty(ProtectedFolders::kStatusRevisionProperty, revision + 1);
}

bool pathWithin(const QString &root, const QString &candidate) {
  const QString cleanRoot = cleanNoTrailingSlash(root);
  const QString cleanCandidate = cleanNoTrailingSlash(candidate);
  if (cleanRoot.isEmpty() || cleanCandidate.isEmpty()) {
    return false;
  }
  if (cleanCandidate == cleanRoot) {
    return true;
  }
  return cleanCandidate.startsWith(cleanRoot + QLatin1Char('/'));
}

} // namespace

namespace ProtectedFolders {

QString protectctlBinaryPath() {
  const QString override =
      qEnvironmentVariable("OMNITRAY_PROTECTCTL_BIN").trimmed();
  if (!override.isEmpty()) {
    return override;
  }
  const QString fromPath =
      QStandardPaths::findExecutable(QStringLiteral("omnitray-protectctl"));
  if (!fromPath.isEmpty()) {
    return fromPath;
  }
  const QString userLocal =
      QDir::homePath() +
      QStringLiteral("/.local/bin/omnitray-protectctl");
  if (QFileInfo(userLocal).isExecutable()) {
    return userLocal;
  }
  return {};
}

QString canonicalPathFor(const QString &path) {
  const QString clean = cleanNoTrailingSlash(path);
  if (clean.isEmpty()) {
    return {};
  }
  const QFileInfo info(clean);
  const QString canonical = info.canonicalFilePath();
  if (!canonical.isEmpty()) {
    return cleanNoTrailingSlash(canonical);
  }
  return cleanNoTrailingSlash(info.absoluteFilePath());
}

ProtectionStatus loadStatus() {
  ProtectionStatus status;
  QByteArray output;
  QString error;
  if (!runCommand({QStringLiteral("--json"), QStringLiteral("status")},
                  &error, &output)) {
    status.error = error;
    return status;
  }
  QJsonParseError parseError;
  const QJsonDocument document = QJsonDocument::fromJson(output, &parseError);
  if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
    status.error = parseError.error != QJsonParseError::NoError
                       ? parseError.errorString()
                       : QStringLiteral("omnitray-protectctl returned invalid JSON");
    return status;
  }
  const QJsonObject root = document.object();
  status.available = root.value(QStringLiteral("available")).toBool(false);
  status.tempSuffix = root.value(QStringLiteral("temp_suffix")).toString();
  status.degraded = root.value(QStringLiteral("degraded")).toBool(false);
  if (!status.available) {
    status.error = QStringLiteral("protection service is unavailable");
    return status;
  }
  const QJsonArray folders = root.value(QStringLiteral("folders")).toArray();
  for (const QJsonValue &value : folders) {
    if (!value.isObject()) {
      continue;
    }
    const QJsonObject object = value.toObject();
    ProtectedFolderInfo folder;
    folder.path = cleanNoTrailingSlash(
        object.value(QStringLiteral("path")).toString());
    folder.canonicalPath = cleanNoTrailingSlash(
        object.value(QStringLiteral("canonical_path")).toString());
    if (folder.canonicalPath.isEmpty()) {
      folder.canonicalPath = folder.path;
    }
    folder.state = object.value(QStringLiteral("state")).toString();
    folder.protectedFlag =
        object.value(QStringLiteral("protected")).toBool(false);
    folder.lastError = object.value(QStringLiteral("last_error")).toString();
    status.folders.append(folder);
  }
  return status;
}

bool isProtectedPath(const ProtectionStatus &status, const QString &path,
                     ProtectedFolderInfo *owner) {
  if (!status.available) {
    return false;
  }
  const QString target = canonicalPathFor(path);
  if (target.isEmpty()) {
    return false;
  }
  const ProtectedFolderInfo *best = nullptr;
  for (const ProtectedFolderInfo &folder : status.folders) {
    if (!folder.protectedFlag) {
      continue;
    }
    const QString root = folder.canonicalPath.isEmpty()
                             ? folder.path
                             : folder.canonicalPath;
    if (!pathWithin(root, target)) {
      continue;
    }
    if (best == nullptr || root.size() > best->canonicalPath.size()) {
      best = &folder;
    }
  }
  if (best == nullptr) {
    return false;
  }
  if (owner) {
    *owner = *best;
  }
  return true;
}

bool isProtectedRoot(const ProtectedFolderInfo &folder, const QString &path) {
  const QString target = canonicalPathFor(path);
  const QString root = folder.canonicalPath.isEmpty() ? folder.path
                                                      : folder.canonicalPath;
  return !target.isEmpty() && pathWithin(root, target) &&
         cleanNoTrailingSlash(root) == target;
}

bool runCommand(const QStringList &arguments, QString *error,
                QByteArray *standardOutput) {
  const QString binary = protectctlBinaryPath();
  if (binary.isEmpty()) {
    if (error) {
      *error = QStringLiteral("omnitray-protectctl is not installed");
    }
    return false;
  }
  QProcess process;
  process.start(binary, arguments);
  if (!process.waitForStarted(kProtectctlStartTimeoutMs)) {
    if (error) {
      *error = process.errorString();
    }
    return false;
  }
  const bool finished = process.waitForFinished(kProtectctlFinishTimeoutMs);
  if (!finished) {
    process.kill();
    process.waitForFinished(1000);
  }
  if (standardOutput) {
    *standardOutput = process.readAllStandardOutput();
  }
  if (!finished || process.exitStatus() != QProcess::NormalExit ||
      process.exitCode() != 0) {
    if (error) {
      const QString standardError =
          QString::fromLocal8Bit(process.readAllStandardError()).trimmed();
      const QString output =
          QString::fromLocal8Bit(process.readAllStandardOutput()).trimmed();
      *error = !standardError.isEmpty()
                   ? standardError
                   : !output.isEmpty()
                         ? output
                         : !finished
                               ? QStringLiteral("omnitray-protectctl timed out")
                               : QStringLiteral(
                                     "omnitray-protectctl exited with status %1")
                                     .arg(process.exitCode());
    }
    return false;
  }
  const QString command = arguments.value(0);
  if (command == QLatin1String("protect") ||
      command == QLatin1String("unprotect") ||
      command == QLatin1String("delete")) {
    bumpStatusRevision();
  }
  return true;
}

void notifyFilesRemoved(const QStringList &paths) {
  QList<QUrl> urls;
  urls.reserve(paths.size());
  for (const QString &path : paths) {
    if (!path.isEmpty()) {
      urls.append(QUrl::fromLocalFile(path));
    }
  }
  if (!urls.isEmpty()) {
    org::kde::KDirNotify::emitFilesRemoved(urls);
  }
}

} // namespace ProtectedFolders
