#include "common-qt/chromium_bookmarks.h"

#include <common-qt/prelude.h>

#include <cmath>
#include <limits>

namespace CommonUi {

namespace {

constexpr qint64 kWebKitEpochOffsetUs = 11644473600000000LL;

qint64 parseChromiumTimestampMs(const QJsonValue &value) {
  qint64 raw = 0;
  if (value.isString()) {
    bool ok = false;
    raw = value.toString().trimmed().toLongLong(&ok);
    if (!ok || raw <= 0) {
      return 0;
    }
  } else if (value.isDouble()) {
    const double number = value.toDouble();
    if (!std::isfinite(number) || number <= 0 ||
        number > static_cast<double>(std::numeric_limits<qint64>::max())) {
      return 0;
    }
    raw = static_cast<qint64>(number);
  } else {
    return 0;
  }

  // Chromium's JSON uses microseconds since 1601. Chrome's extension API and
  // newer test fixtures may provide Unix milliseconds instead.
  if (raw > kWebKitEpochOffsetUs) {
    return (raw - kWebKitEpochOffsetUs) / 1000;
  }
  return raw;
}

void parseNode(const QJsonObject &node, const QString &currentPath, const QString &parentId,
               QList<BookmarkItem> &out) {
  const QString type = node.value(QStringLiteral("type")).toString();
  if (type == QLatin1String("url")) {
    const QString url = node.value(QStringLiteral("url")).toString();
    if (url.isEmpty()) {
      return;
    }
    const QString rawName = node.value(QStringLiteral("name")).toString();
    const QString title = rawName.isEmpty() ? url : rawName;
    BookmarkItem item;
    item.title = title;
    item.url = url;
    item.folderPath = currentPath;
    item.titleLower = title.toCaseFolded();
    item.urlLower = url.toCaseFolded();
    item.folderLower = currentPath.toCaseFolded();
    item.dateAdded = parseChromiumTimestampMs(node.value(QStringLiteral("date_added")));
    item.dateLastUsed =
        parseChromiumTimestampMs(node.value(QStringLiteral("date_last_used")));
    item.id = node.value(QStringLiteral("id")).toString();
    item.parentId = node.value(QStringLiteral("parent_id")).toString();
    if (item.parentId.isEmpty()) {
      item.parentId = parentId;
    }
    const QJsonValue syncing = node.value(QStringLiteral("syncing"));
    item.syncingKnown = syncing.isBool();
    item.syncing = syncing.toBool();
    const QJsonValue unmodifiable = node.value(QStringLiteral("unmodifiable"));
    if (unmodifiable.isString()) {
      item.unmodifiableKnown = true;
      item.unmodifiable = unmodifiable.toString() == QLatin1String("managed");
    } else if (unmodifiable.isBool()) {
      item.unmodifiableKnown = true;
      item.unmodifiable = unmodifiable.toBool();
    }
    item.folderType = node.value(QStringLiteral("folder_type")).toString();
    out.append(item);
  } else if (type == QLatin1String("folder")) {
    const QString folderName = node.value(QStringLiteral("name")).toString();
    const QString nextPath = currentPath.isEmpty()
                                 ? folderName
                                 : currentPath + QStringLiteral(" / ") + folderName;
    const QJsonArray children = node.value(QStringLiteral("children")).toArray();
    const QString nodeId = node.value(QStringLiteral("id")).toString();
    for (const QJsonValue &child : children) {
      if (child.isObject()) {
        parseNode(child.toObject(), nextPath, nodeId, out);
      }
    }
  }
}

}
QString ChromiumBookmarks::defaultBookmarksPath() {
  const QString configHome = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
  if (configHome.isEmpty()) {
    return {};
  }

  const QStringList candidates = {
      configHome + QStringLiteral("/BraveSoftware/Brave-Browser/Default/Bookmarks"),
      configHome + QStringLiteral("/google-chrome/Default/Bookmarks"),
      configHome + QStringLiteral("/chromium/Default/Bookmarks"),
      configHome + QStringLiteral("/microsoft-edge/Default/Bookmarks"),
      configHome + QStringLiteral("/vivaldi/Default/Bookmarks"),
  };
  for (const QString &candidate : candidates) {
    if (QFileInfo::exists(candidate)) {
      return candidate;
    }
  }
  return {};
}

QList<BookmarkItem> ChromiumBookmarks::load(const QString &jsonFilePath) {
  QFile file(jsonFilePath);
  if (!file.open(QIODevice::ReadOnly)) {
    return {};
  }
  const QByteArray rawData = file.readAll();
  file.close();

  const QJsonDocument document = QJsonDocument::fromJson(rawData);
  if (!document.isObject()) {
    return {};
  }

  QList<BookmarkItem> entries;
  const QJsonObject roots = document.object().value(QStringLiteral("roots")).toObject();
  for (auto it = roots.begin(); it != roots.end(); ++it) {
    if (it.value().isObject()) {
      parseNode(it.value().toObject(), QString(), {}, entries);
    }
  }
  return entries;
}

}
