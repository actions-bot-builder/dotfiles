#include "core/watchlistcache.h"

#include <common-qt/perf_timer.h>

#include <common-qt/prelude.h>

#include <QSet>

#include <cmath>

// IMPORTANT: not worth moving into watchlistd.

namespace {

constexpr quint64 kMaxExactJsonInteger = 9007199254740991ULL;

class FileStore : public WatchlistCache::Store {
public:
  bool exists(const QString &path) const override { return QFileInfo::exists(path); }

  QByteArray read(const QString &path) const override {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
      return {};
    }
    return file.readAll();
  }

  bool write(const QString &path, const QByteArray &data) const override {
    if (!QDir().mkpath(QFileInfo(path).absolutePath())) {
      return false;
    }
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
      return false;
    }
    if (file.write(data) != data.size()) {
      file.cancelWriting();
      return false;
    }
    return file.commit();
  }
};

bool hasOnlyKeys(const QJsonObject &object, const QSet<QString> &allowedKeys) {
  for (auto it = object.constBegin(); it != object.constEnd(); ++it) {
    if (!allowedKeys.contains(it.key())) {
      return false;
    }
  }
  return true;
}

QString pendingOpName(WatchlistCache::PendingItemOp op) {
  switch (op) {
  case WatchlistCache::PendingItemOp::Patch:
    return QStringLiteral("patch");
  case WatchlistCache::PendingItemOp::Progress:
    return QStringLiteral("progress");
  case WatchlistCache::PendingItemOp::ClearProgress:
    return QStringLiteral("clear_progress");
  case WatchlistCache::PendingItemOp::Backlog:
    return QStringLiteral("backlog");
  case WatchlistCache::PendingItemOp::Create:
    return QStringLiteral("create");
  case WatchlistCache::PendingItemOp::Delete:
    return QStringLiteral("delete");
  case WatchlistCache::PendingItemOp::Restore:
    return QStringLiteral("restore");
  }
  return QString();
}

std::optional<WatchlistCache::PendingItemOp> pendingOpFromName(const QString &name) {
  using Op = WatchlistCache::PendingItemOp;
  for (const Op op : {Op::Patch, Op::Progress, Op::ClearProgress, Op::Backlog, Op::Create,
                      Op::Delete, Op::Restore}) {
    if (pendingOpName(op) == name) {
      return op;
    }
  }
  return std::nullopt;
}

}
const WatchlistCache::Store &WatchlistCache::fileStore() {
  static const FileStore store;
  return store;
}

QString WatchlistCache::defaultPath() {
  return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation))
      .filePath(QStringLiteral("mymedia/watchlist_cache.json"));
}

QList<MediaItem> WatchlistCache::load(const QString &path, const Store &store) {
  CommonUi::PerfTimer timer("WatchlistCache::load", "MYMEDIA_PERF");
  QList<MediaItem> shows;
  const QByteArray bytes = store.read(path.isEmpty() ? defaultPath() : path);
  timer.detail("bytes", bytes.size());
  const QJsonDocument document = QJsonDocument::fromJson(bytes);
  if (!document.isArray()) {
    return shows;
  }
  for (const QJsonValue &value : document.array()) {
    if (value.isObject()) {
      shows.append(MediaItem::fromJsonObject(value.toObject()));
    }
  }
  timer.detail("items", shows.size());
  return shows;
}

QString WatchlistCache::pendingItemEditsPath() {
  return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation))
      .filePath(QStringLiteral("mymedia/pending_item_edits.json"));
}

WatchlistCache::PendingItemEditsLoad WatchlistCache::loadPendingItemEdits(
    const QString &path, const Store &store) {
  const QString resolvedPath = path.isEmpty() ? pendingItemEditsPath() : path;
  const QByteArray bytes = store.read(resolvedPath);
  if (bytes.isEmpty()) {
    PendingItemEditsLoad result;
    result.valid = !store.exists(resolvedPath);
    return result;
  }

  const QJsonDocument document = QJsonDocument::fromJson(bytes);
  if (!document.isObject()) {
    return {{}, false};
  }
  const QJsonObject object = document.object();
  const QJsonValue version = object.value(QStringLiteral("version"));
  // Version 1 held PATCHes only; its entries carry no op and replay as a patch.
  if (!version.isDouble() || (version.toInt() != 1 && version.toInt() != 2) ||
      !hasOnlyKeys(object, {QStringLiteral("version"), QStringLiteral("operations")})) {
    return {{}, false};
  }
  const QJsonValue operationsValue = object.value(QStringLiteral("operations"));
  if (!operationsValue.isArray()) {
    return {{}, false};
  }
  PendingItemEditsLoad result;
  QSet<QString> operationIds;
  for (const QJsonValue &value : operationsValue.toArray()) {
    if (!value.isObject()) {
      return {{}, false};
    }
    const QJsonObject operation = value.toObject();
    if (!hasOnlyKeys(operation, {QStringLiteral("operation_id"), QStringLiteral("item_id"),
                                 QStringLiteral("destination"), QStringLiteral("fields"),
                                 QStringLiteral("op")})) {
      return {{}, false};
    }
    const QString operationId = operation.value(QStringLiteral("operation_id")).toString();
    // Kept exactly as written: it is the request path a replay sends.
    const QString itemId = operation.value(QStringLiteral("item_id")).toString().trimmed();
    const QString destination = operation.value(QStringLiteral("destination")).toString().trimmed();
    const QJsonValue fieldsValue = operation.value(QStringLiteral("fields"));
    WatchlistCache::PendingItemOp op = WatchlistCache::PendingItemOp::Patch;
    if (operation.contains(QStringLiteral("op"))) {
      const std::optional<WatchlistCache::PendingItemOp> named =
          pendingOpFromName(operation.value(QStringLiteral("op")).toString());
      if (!named.has_value()) {
        return {{}, false};
      }
      op = *named;
    }
    if (operationId.trimmed().isEmpty() || operationId.size() > 128 || itemId.isEmpty() ||
        destination.isEmpty() || !fieldsValue.isObject() || fieldsValue.toObject().isEmpty() ||
        operationIds.contains(operationId)) {
      return {{}, false};
    }
    operationIds.insert(operationId);
    result.operations.append({operationId, itemId, destination, fieldsValue.toObject(), op});
  }
  return result;
}

bool WatchlistCache::savePendingItemEdits(const QList<PendingItemEdit> &operations,
                                          const QString &path, const Store &store) {
  QJsonArray serializedOperations;
  QSet<QString> operationIds;
  for (const PendingItemEdit &operation : operations) {
    if (operation.operationId.trimmed().isEmpty() || operation.operationId.size() > 128 ||
        operation.itemId.trimmed().isEmpty() || operation.destination.trimmed().isEmpty() ||
        operation.fields.isEmpty() || operationIds.contains(operation.operationId)) {
      return false;
    }
    operationIds.insert(operation.operationId);
    serializedOperations.append(QJsonObject{
        {QStringLiteral("operation_id"), operation.operationId},
        {QStringLiteral("item_id"), operation.itemId.trimmed()},
        {QStringLiteral("destination"), operation.destination.trimmed()},
        {QStringLiteral("fields"), operation.fields},
        {QStringLiteral("op"), pendingOpName(operation.op)},
    });
  }
  const QJsonObject object{{QStringLiteral("version"), 2},
                           {QStringLiteral("operations"), serializedOperations}};
  return store.write(path.isEmpty() ? pendingItemEditsPath() : path,
                     QJsonDocument(object).toJson(QJsonDocument::Compact));
}

QString WatchlistCache::pendingCustomOrderPath() {
  return QDir(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation))
      .filePath(QStringLiteral("mymedia/pending_custom_order.json"));
}

std::optional<WatchlistCache::PendingCustomOrder>
WatchlistCache::loadPendingCustomOrder(const QString &path, const Store &store) {
  const QJsonDocument document = QJsonDocument::fromJson(
      store.read(path.isEmpty() ? pendingCustomOrderPath() : path));
  if (!document.isObject()) {
    return std::nullopt;
  }
  const QJsonObject object = document.object();
  if (!hasOnlyKeys(object, {QStringLiteral("order"), QStringLiteral("destination"),
                            QStringLiteral("generation")})) {
    return std::nullopt;
  }
  const QJsonValue order = object.value(QStringLiteral("order"));
  const QJsonValue destination = object.value(QStringLiteral("destination"));
  const QJsonValue generation = object.value(QStringLiteral("generation"));
  if (!order.isArray() || !destination.isString() ||
      destination.toString().trimmed().isEmpty() || !generation.isDouble() ||
      generation.toDouble() < 1 ||
      generation.toDouble() > static_cast<double>(kMaxExactJsonInteger) ||
      std::floor(generation.toDouble()) != generation.toDouble()) {
    return std::nullopt;
  }
  PendingCustomOrder pending;
  for (const QJsonValue &value : order.toArray()) {
    if (!value.isString()) {
      // Filtering the bad element would silently send a different order.
      return std::nullopt;
    }
    pending.order.append(value.toString());
  }
  pending.destination = destination.toString().trimmed();
  pending.generation = static_cast<quint64>(generation.toDouble());
  return pending;
}

bool WatchlistCache::savePendingCustomOrder(const PendingCustomOrder &pending, const QString &path,
                                            const Store &store) {
  if (pending.destination.trimmed().isEmpty() || pending.generation == 0 ||
      pending.generation > kMaxExactJsonInteger) {
    return false;
  }
  QJsonArray values;
  for (const QString &id : pending.order) {
    values.append(id);
  }
  const QJsonObject object{{QStringLiteral("order"), values},
                           {QStringLiteral("destination"), pending.destination.trimmed()},
                           {QStringLiteral("generation"), static_cast<double>(pending.generation)}};
  return store.write(path.isEmpty() ? pendingCustomOrderPath() : path,
                     QJsonDocument(object).toJson(QJsonDocument::Compact));
}

bool WatchlistCache::clearPendingCustomOrder(const QString &path, const Store &store) {
  return store.write(path.isEmpty() ? pendingCustomOrderPath() : path, QByteArrayLiteral("{}"));
}

bool WatchlistCache::save(const QList<MediaItem> &shows, const QString &path, const Store &store) {
  QJsonArray array;
  for (const MediaItem &show : shows) {
    QJsonObject object = show.toJsonObject(/*includeCacheFields=*/true);
    // The daemon resolves local paths, but keeping the last known one in the
    // offline copy preserves the badge while it is down.
    if (!show.localPath.isEmpty()) {
      object.insert(QStringLiteral("local_path"), show.localPath);
    }
    array.append(object);
  }
  return store.write(path.isEmpty() ? defaultPath() : path,
                     QJsonDocument(array).toJson(QJsonDocument::Compact));
}
