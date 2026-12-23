// SPDX-License-Identifier: GPL-3.0-or-later
#include "rclonelinks.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QUrl>

namespace RcloneLinks {

RcloneLinkTarget trackedTarget(const RootsConfig &config,
                               const QString &localPath) {
  const RcloneLinkTarget target = resolvedTarget(config, localPath);
  if (!target.isValid() ||
      isExcluded(config.roots.at(target.rootIndex), target, localPath)) {
    return {};
  }
  return target;
}

RcloneLinkTarget resolvedTarget(const RootsConfig &config,
                                const QString &localPath) {
  const RootResolution resolution =
      OverlayMatcher::resolveRoot(localPath, config.roots);
  if (!resolution.isValid()) {
    return {};
  }

  RcloneLinkTarget target;
  target.rootIndex = resolution.index;
  target.relativePath = resolution.relativePath;
  return target;
}

bool isExcluded(const SyncRoot &root, const RcloneLinkTarget &target,
                const QString &localPath) {
  const QString fileName = QFileInfo(localPath).fileName();
  for (const ExcludePattern &pattern : root.patterns) {
    if (OverlayMatcher::matchesExclude(target.relativePath, fileName,
                                       pattern)) {
      return true;
    }
  }
  return false;
}

QString entryId(const QString &remoteTarget) {
  QString normalized = remoteTarget.trimmed();
  while (normalized.endsWith(QLatin1Char('/'))) {
    normalized.chop(1);
  }
  return QString::fromLatin1(
      QCryptographicHash::hash(normalized.toUtf8(), QCryptographicHash::Sha256)
          .toHex());
}

QString entryPath(const QString &linksDir, const QString &id) {
  if (linksDir.isEmpty() || id.isEmpty()) {
    return {};
  }
  return QDir(linksDir).filePath(id + QStringLiteral(".json"));
}

QString remoteTarget(const QString &remoteRoot, const QString &relativePath) {
  const QString root = remoteRoot.trimmed();
  if (root.isEmpty()) {
    return {};
  }
  if (relativePath.isEmpty()) {
    return root;
  }
  QString target = root;
  if (!target.endsWith(QLatin1Char('/'))) {
    target += QLatin1Char('/');
  }
  return target + relativePath;
}

QStringList linkArguments(const QString &rcloneConfig, const QString &target,
                          const QString &expire, bool unlink) {
  QStringList args;
  if (!rcloneConfig.isEmpty()) {
    args << QStringLiteral("--config") << rcloneConfig;
  }
  args << QStringLiteral("link");
  if (!expire.isEmpty()) {
    args << QStringLiteral("--expire") << expire;
  }
  if (unlink) {
    args << QStringLiteral("--unlink");
  }
  args << target;
  return args;
}

QStringList deleteArguments(const QString &rcloneConfig, const QString &target,
                            bool directory) {
  QStringList args;
  if (!rcloneConfig.isEmpty()) {
    args << QStringLiteral("--config") << rcloneConfig;
  }
  args << QStringLiteral("delete") << QStringLiteral("--max-delete=-1")
       << QStringLiteral("--max-delete-size=0");
  if (directory) {
    args << QStringLiteral("--rmdirs");
  }
  args << target;
  return args;
}

QStringList rmdirArguments(const QString &rcloneConfig,
                           const QString &target) {
  QStringList args;
  if (!rcloneConfig.isEmpty()) {
    args << QStringLiteral("--config") << rcloneConfig;
  }
  args << QStringLiteral("rmdir") << target;
  return args;
}

QString rcloneBinaryPath() {
  const QString override = qEnvironmentVariable("OMNITRAY_RCLONE_BIN");
  return override.isEmpty() ? QStringLiteral("rclone") : override;
}

bool parseLinkOutput(const QString &output, QString *link) {
  const QStringList lines = output.split(QLatin1Char('\n'));
  for (auto it = lines.crbegin(); it != lines.crend(); ++it) {
    const QString candidate = it->trimmed();
    if (candidate.isEmpty()) {
      continue;
    }
    if (link) {
      *link = candidate;
    }
    return true;
  }
  return false;
}

QString webLocationUrl(const QString &backend, const QString &webUrl,
                       const QString &relativePath) {
  const QString base = webUrl.trimmed();
  if (base.isEmpty() || relativePath.isEmpty()) {
    return base;
  }
  if (backend != QStringLiteral("dropbox") &&
      backend != QStringLiteral("jottacloud")) {
    return base;
  }

  QStringList encodedSegments;
  for (const QString &segment : relativePath.split(QLatin1Char('/'))) {
    encodedSegments.append(
        QString::fromLatin1(QUrl::toPercentEncoding(segment)));
  }

  QString location = base;
  if (!location.endsWith(QLatin1Char('/'))) {
    location += QLatin1Char('/');
  }
  return location + encodedSegments.join(QLatin1Char('/'));
}

QSet<QString> entryIds(const QString &linksDir) {
  QSet<QString> ids;
  if (linksDir.isEmpty()) {
    return ids;
  }

  const QDir dir(linksDir);
  const QStringList names =
      dir.entryList({QStringLiteral("*.json")}, QDir::Files);
  for (const QString &name : names) {
    const QString id = QFileInfo(name).completeBaseName();
    if (!id.isEmpty()) {
      ids.insert(id);
    }
  }
  return ids;
}

bool readEntry(const QString &linksDir, const QString &id,
               RcloneLinkEntry *entry) {
  const QString path = entryPath(linksDir, id);
  if (path.isEmpty() || entry == nullptr) {
    return false;
  }

  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return false;
  }
  const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
  file.close();
  if (!doc.isObject()) {
    return false;
  }

  const QJsonObject obj = doc.object();
  RcloneLinkEntry parsed;
  parsed.remote = obj.value(QStringLiteral("remote")).toString();
  parsed.remoteRoot = obj.value(QStringLiteral("remote_root")).toString();
  parsed.remotePath = obj.value(QStringLiteral("remote_path")).toString();
  parsed.target = obj.value(QStringLiteral("target")).toString();
  parsed.backend = obj.value(QStringLiteral("backend")).toString();
  parsed.hostname = obj.value(QStringLiteral("hostname")).toString();
  parsed.localPath = obj.value(QStringLiteral("local_path")).toString();
  parsed.url = obj.value(QStringLiteral("url")).toString();
  parsed.createdAt = obj.value(QStringLiteral("created_at")).toString();
  parsed.expire = obj.value(QStringLiteral("expire")).toString();
  if (!parsed.isValid()) {
    return false;
  }

  if (entry) {
    *entry = parsed;
  }
  return true;
}

bool writeEntry(const QString &linksDir, const RcloneLinkEntry &entry) {
  if (linksDir.isEmpty() || !entry.isValid()) {
    return false;
  }

  QDir dir(linksDir);
  if (!dir.exists() && !dir.mkpath(QStringLiteral("."))) {
    return false;
  }

  QJsonObject obj{
      {QStringLiteral("remote"), entry.remote},
      {QStringLiteral("remote_root"), entry.remoteRoot},
      {QStringLiteral("remote_path"), entry.remotePath},
      {QStringLiteral("target"), entry.target},
      {QStringLiteral("backend"), entry.backend},
      {QStringLiteral("hostname"), entry.hostname},
      {QStringLiteral("local_path"), entry.localPath},
      {QStringLiteral("url"), entry.url},
      {QStringLiteral("created_at"), entry.createdAt},
  };
  if (!entry.expire.isEmpty()) {
    obj.insert(QStringLiteral("expire"), entry.expire);
  }

  const QString path = entryPath(linksDir, entryId(entry.target));
  QSaveFile file(path);
  if (!file.open(QIODevice::WriteOnly | QIODevice::Text)) {
    return false;
  }
  file.write(QJsonDocument(obj).toJson(QJsonDocument::Indented));
  return file.commit();
}

bool removeEntry(const QString &linksDir, const QString &id) {
  const QString path = entryPath(linksDir, id);
  if (path.isEmpty() || !QFileInfo::exists(path)) {
    return false;
  }
  return QFile::remove(path);
}

} // namespace RcloneLinks
