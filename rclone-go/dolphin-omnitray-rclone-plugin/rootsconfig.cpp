// SPDX-License-Identifier: GPL-3.0-or-later
#include "rootsconfig.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>

namespace {

QString cleanPath(const QString &path) {
  const QString trimmed = path.trimmed();
  return trimmed.isEmpty() ? QString() : QDir::cleanPath(trimmed);
}

bool validHistoryDirectory(const QString &path) {
  const QString clean = cleanPath(path);
  if (clean.isEmpty()) {
    return false;
  }
  if (QDir::isAbsolutePath(clean)) {
    return true;
  }
  return clean != QStringLiteral(".") && clean != QStringLiteral("..") &&
         !clean.startsWith(QStringLiteral("../"));
}

QStringList stringList(const QJsonValue &value) {
  QStringList result;
  for (const QJsonValue &entry : value.toArray()) {
    const QString text = entry.toString().trimmed();
    if (!text.isEmpty()) {
      result.append(text);
    }
  }
  return result;
}

// Pending paths are relative to the root, so "./dir" and "dir" must land on
// the same key.
QSet<QString> relativePathSet(const QJsonValue &value) {
  QSet<QString> paths;
  for (const QString &text : stringList(value)) {
    const QString cleaned = QDir::cleanPath(text);
    if (cleaned != QStringLiteral(".")) {
      paths.insert(cleaned);
    }
  }
  return paths;
}

} // namespace

namespace SyncRoots {

RootsConfig load(const QString &path) {
  RootsConfig config;
  if (path.isEmpty()) {
    return config;
  }

  QFile file(path);
  if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
    return config;
  }

  QJsonParseError parseError;
  const QJsonDocument doc =
      QJsonDocument::fromJson(file.readAll(), &parseError);
  file.close();
  if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
    return config;
  }

  config.parsed = true;
  const QJsonObject rootDoc = doc.object();
  config.configPath =
      cleanPath(rootDoc.value(QStringLiteral("config_path")).toString());
  config.pendingStatePath =
      cleanPath(rootDoc.value(QStringLiteral("pending_state_path")).toString());
  config.linksDir =
      cleanPath(rootDoc.value(QStringLiteral("links_dir")).toString());
  config.rawRoots = rootDoc.value(QStringLiteral("roots")).toArray();

  for (const QJsonValue &value : config.rawRoots) {
    const QJsonObject obj = value.toObject();

    SyncRoot root;
    root.path = cleanPath(obj.value(QStringLiteral("path")).toString());
    if (root.path.isEmpty()) {
      continue;
    }
    root.canonicalPath =
        OverlayMatcher::canonicalPathNoTrailingSlash(root.path);
    root.configIndex = obj.value(QStringLiteral("config_index")).toInt(-1);
    root.configLocalPath =
        obj.value(QStringLiteral("config_local_path")).toString();
    root.configRemotePath =
        obj.value(QStringLiteral("config_remote_path")).toString();
    root.patterns = OverlayMatcher::compileExcludePatterns(
        stringList(obj.value(QStringLiteral("excludes"))));
    root.commonPatterns = OverlayMatcher::compileExcludePatterns(
        stringList(obj.value(QStringLiteral("common_excludes"))));
    const QStringList conflicts =
        stringList(obj.value(QStringLiteral("conflicts")));
    root.conflicts = QSet<QString>(conflicts.begin(), conflicts.end());
    root.pendingPaths = relativePathSet(obj.value(QStringLiteral("pending")));
    root.snapshotPath =
        cleanPath(obj.value(QStringLiteral("snapshot_path")).toString());

    root.remote = obj.value(QStringLiteral("remote")).toString().trimmed();
    root.remoteRoot =
        obj.value(QStringLiteral("remote_root")).toString().trimmed();
    root.backend = obj.value(QStringLiteral("backend")).toString().trimmed();
    root.webUrl = obj.value(QStringLiteral("web_url")).toString().trimmed();
    root.rcloneConfig =
        cleanPath(obj.value(QStringLiteral("rclone_config")).toString());

    const QJsonObject link = obj.value(QStringLiteral("link")).toObject();
    root.linkSupported = link.value(QStringLiteral("supported")).toBool();
    root.expireSupported = link.value(QStringLiteral("expire")).toBool();
    root.unlinkSupported = link.value(QStringLiteral("unlink")).toBool();

    const QJsonObject history = obj.value(QStringLiteral("history")).toObject();
    root.historyEnabled = history.value(QStringLiteral("enabled")).toBool();
    root.historyDir =
        cleanPath(history.value(QStringLiteral("dir")).toString());
    root.historyRetentionNs =
        history.value(QStringLiteral("retention_ns")).toInteger();
    root.historyTimestampUnit =
        history.value(QStringLiteral("timestamp_unit")).toString();
    if (root.historyEnabled &&
        (!validHistoryDirectory(root.historyDir) ||
         root.historyTimestampUnit != QStringLiteral("nanoseconds") ||
         root.historyRetentionNs <= 0)) {
      root.historyEnabled = false;
    }

    config.roots.append(root);
  }

  return config;
}

} // namespace SyncRoots
