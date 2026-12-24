#pragma once

#include "core/models.h"

#include <QList>
#include <QJsonObject>
#include <optional>

/// Offline copy of the daemon's shows, so the list survives a restart while the
/// daemon is down.
namespace WatchlistCache {

/// Bytes-in/bytes-out seam over the cache file. Tests substitute a mock to cover
/// the failure paths a real file rarely takes.
class Store {
public:
  virtual ~Store() = default;
  virtual bool exists(const QString &) const { return false; }
  virtual QByteArray read(const QString &path) const = 0;
  virtual bool write(const QString &path, const QByteArray &data) const = 0;
};

const Store &fileStore();

QString defaultPath();
QList<MediaItem> load(const QString &path = QString(), const Store &store = fileStore());
bool save(const QList<MediaItem> &shows, const QString &path = QString(),
          const Store &store = fileStore());

/// A reorder that has not reached the daemon, kept across restarts. The
/// destination keeps it from being sent to a server the user switched to, and
/// the generation lets a late reply clear only the send it belongs to.
struct PendingCustomOrder {
  QStringList order;
  /// Resolved watchlist API URL the order belongs to; required on disk.
  QString destination;
  /// Positive edit generation used to protect newer reorders from late replies.
  quint64 generation = 0;

  bool operator==(const PendingCustomOrder &) const = default;
};

/// Each command here is a single absolute request that reads only the item it
/// names, so one durable FIFO outbox can replay them all until the daemon
/// acknowledges each one. `fields` is the item-shaped delta the
/// cached list is overlaid with, and the request for a replay is rebuilt from it
/// too: a patch body, a create body, the progress pair, or the one flag
/// (`is_deleted`, `is_backlog`) that names the call.
///
/// Left out on purpose: the custom order (its own file, destination and
/// generation), the per-franchise watch-order edits (a different aggregate,
/// cached separately, and meaningless as an item delta), and the ignored list
/// (a second store — see WatchlistClient::setIgnored). Sharing this queue would
/// make `fields` mean three different things.
enum class PendingItemOp { Patch, Progress, ClearProgress, Backlog, Create, Delete, Restore };

/// One immutable item command in the durable outbox. Its ID stays stable across
/// retries so the daemon can recognize a PATCH whose reply was lost.
struct PendingItemEdit {
  QString operationId;
  QString itemId;
  /// Resolved API URL this operation belongs to. It must never be replayed to
  /// a different library after the user changes server configuration.
  QString destination;
  QJsonObject fields;
  PendingItemOp op = PendingItemOp::Patch;

  bool operator==(const PendingItemEdit &) const = default;
};

struct PendingItemEditsLoad {
  QList<PendingItemEdit> operations;
  bool valid = true;
};

QString pendingItemEditsPath();
PendingItemEditsLoad loadPendingItemEdits(const QString &path = QString(),
                                          const Store &store = fileStore());
bool savePendingItemEdits(const QList<PendingItemEdit> &operations,
                          const QString &path = QString(), const Store &store = fileStore());

QString pendingCustomOrderPath();
/// A malformed order (any element that is not a string, or no array at all) is
/// rejected whole instead of being sent as a shorter list.
std::optional<PendingCustomOrder> loadPendingCustomOrder(const QString &path = QString(),
                                                         const Store &store = fileStore());
bool savePendingCustomOrder(const PendingCustomOrder &pending, const QString &path = QString(),
                            const Store &store = fileStore());
bool clearPendingCustomOrder(const QString &path = QString(), const Store &store = fileStore());

}
