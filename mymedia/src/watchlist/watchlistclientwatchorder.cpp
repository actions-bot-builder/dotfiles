#include "watchlist/watchlistapicall.h"
#include "watchlist/watchlistclient.h"
#include "watchlist/watchlistclientinternal.h"
#include "watchlist/watchlistmodels.h"

#include <common-qt/prelude.h>

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>

#include <optional>

using namespace WatchlistClientInternal;

void WatchlistClient::checkAnimeWatchOrders(
    bool force, std::function<void(bool, int, const QStringList &)> callback) {
  const QJsonObject input{{QStringLiteral("force"), force}};

  callApi(
      WatchlistApi::checkAnimeWatchOrders(std::optional<QJsonObject>(input)),
      [callback](const ApiCallResult &result) {
        if (!callback) {
          return;
        }
        const QJsonObject summary = result.parsedJson().object();
        QStringList failures;
        for (const QJsonValue &value : summary.value(QStringLiteral("failures")).toArray()) {
          failures.append(value.toString());
        }
        callback(true, static_cast<int>(summary.value(QStringLiteral("updated_count")).toInteger()),
                 failures);
      },
      failReply(callback, 0, QStringList{}),
      // A forced full scan walks AniList node by node; the daemon paces it.
      600'000);
}

void WatchlistClient::fetchAnimeAiring(
    const QString &title, quint64 anilistId,
    std::function<void(bool success, const AniListAiringSchedule &schedule)> callback) {
  const QString clean = title.trimmed();
  if (clean.isEmpty() && anilistId == 0) {
    if (callback) {
      callback(false, {});
    }
    return;
  }

  // The details panel and the series graph both ask about the anime on screen;
  // coalesce requests already in flight so the daemon sees one AniList lookup.
  // A later, sequential open still goes to the daemon: it owns the six-hour
  // airing cache and the GUI keeps no second copy with its own TTL.
  const QString key = anilistId > 0 ? QStringLiteral("id:%1").arg(anilistId)
                                    : QStringLiteral("title:%1").arg(clean.toCaseFolded());
  if (m_pendingAiringCalls.contains(key)) {
    if (callback) {
      m_pendingAiringCalls[key].append(std::move(callback));
    }
    return;
  }
  m_pendingAiringCalls.insert(key, {});
  if (callback) {
    m_pendingAiringCalls[key].append(std::move(callback));
  }
  const auto settle = [this, key](bool success, const AniListAiringSchedule &schedule) {
    const QList<std::function<void(bool, const AniListAiringSchedule &)>> callbacks =
        m_pendingAiringCalls.take(key);
    for (const auto &done : callbacks) {
      if (done) {
        done(success, schedule);
      }
    }
  };
  callApi(
      WatchlistApi::getAnimeAiring(
          anilistId > 0 ? std::optional<qint64>(static_cast<qint64>(anilistId)) : std::nullopt,
          clean.isEmpty() ? std::nullopt : std::optional<QString>(clean)),
      [settle](const ApiCallResult &result) {
        settle(true, animeAiringScheduleFromApi(result.parsedJson().object()));
      },
      [settle](const ApiCallResult &) {
        // A daemon that answered "no such anime" is online; only a transport
        // failure says otherwise. Qt reports a 404 as a network error too, so
        // having a status at all is what proves the daemon answered.
        settle(false, {});
      },
      30'000, true);
}

void WatchlistClient::fetchWatchOrder(
    const QString &title, const QString &watchlistId, bool force,
    std::function<void(bool success, const WatchOrderRecord &record)> callback) {
  const QString cleanTitle = title.trimmed();
  const QString cleanId = watchlistId.trimmed();
  if (cleanTitle.isEmpty() && cleanId.isEmpty()) {
    if (callback) {
      callback(false, {});
    }
    return;
  }

  const auto failed = failReply(callback, WatchOrderRecord{});
  callApi(
      WatchlistApi::getWatchOrder(
          cleanTitle.isEmpty() ? std::nullopt : std::optional<QString>(cleanTitle),
          cleanId.isEmpty() ? std::nullopt : std::optional<QString>(cleanId),
          std::optional<bool>(force)),
      [this, callback, cleanId, failed](const ApiCallResult &result) {
        if (!isJsonObjectBody(result)) {
          failed(result);
          return;
        }
        // The daemon verifies that the record belongs to the requested title
        // (RecordMatchesTitle), so this is always this show's watch order.
        const WatchOrderRecord record = watchOrderRecordFromApi(result.parsedJson().object());
        const QString key = record.watchlistId.isEmpty() ? cleanId : record.watchlistId;
        if (!key.isEmpty()) {
          applyWatchOrderRecord(key, record);
        }
        if (callback) {
          callback(true, record);
        }
      },
      // A server-side error still proves the daemon answered; only a request
      // that never reached it means the client is offline.
      failed, 90'000);
}

void WatchlistClient::fetchWatchOrders(std::function<void(bool)> callback) {
  ++m_watchOrdersFetchSeq;
  if (callback) {
    m_pendingWatchOrdersCallbacks.append(std::move(callback));
  }
  // SSE and every successful item load ask for the same snapshot; coalesce
  // them.
  if (m_watchOrdersFetchInFlight) {
    m_watchOrdersFetchQueued = true;
    return;
  }
  m_watchOrdersFetchInFlight = true;
  const quint64 seqAtStart = m_watchOrderMutationSeq;
  const auto settle = [this](bool success) {
    m_watchOrdersFetchInFlight = false;
    const QList<std::function<void(bool)>> callbacks = std::move(m_pendingWatchOrdersCallbacks);
    m_pendingWatchOrdersCallbacks.clear();
    for (const auto &done : callbacks) {
      done(success);
    }
    // One notification per snapshot, and also after a failure so a caller that
    // held back a per-record request retries.
    emit watchOrdersUpdated();
    if (m_watchOrdersFetchQueued) {
      m_watchOrdersFetchQueued = false;
      fetchWatchOrders();
    }
  };
  callApi(
      WatchlistApi::getWatchOrders(),
      [this, settle, seqAtStart](const ApiCallResult &result) {
        if (!isJsonArrayBody(result)) {
          settle(false);
          return;
        }
        QSet<QString> incoming;
        for (const WatchOrderRecord &record :
             parseApiList<WatchOrderRecord>(result, watchOrderRecordFromApi)) {
          if (record.watchlistId.isEmpty()) {
            continue;
          }
          const QString key = record.watchlistId.trimmed().toLower();
          incoming.insert(key);
          // A single-record reply newer than this snapshot wins over it.
          if (m_watchOrderKeySeq.value(key, 0) > seqAtStart) {
            continue;
          }
          storeWatchOrderRecord(key, record);
        }
        QStringList removedKeys;
        for (auto it = m_cachedWatchOrders.cbegin(); it != m_cachedWatchOrders.cend(); ++it) {
          if (!incoming.contains(it.key()) && m_watchOrderKeySeq.value(it.key(), 0) <= seqAtStart) {
            removedKeys.append(it.key());
          }
        }
        for (const QString &key : removedKeys) {
          m_cachedWatchOrders.remove(key);
          m_watchOrderKeySeq.remove(key);
        }
        settle(true);
      },
      [settle](const ApiCallResult &) { settle(false); }, 30'000);
}

void WatchlistClient::patchWatchOrder(
    const QString &watchlistId, quint64 entryId, const QString &field, const QString &value,
    bool clear, std::function<void(bool, const WatchOrderRecord &)> callback) {
  const QJsonObject input{{QStringLiteral("watchlist_id"), watchlistId.trimmed()},
                          {QStringLiteral("entry_id"), static_cast<qint64>(entryId)},
                          {QStringLiteral("field"), field},
                          {QStringLiteral("value"), value},
                          {QStringLiteral("clear"), clear}};

  const auto failed = failReply(callback, WatchOrderRecord{});
  callApi(
      WatchlistApi::patchWatchOrder(input),
      [this, callback, watchlistId, failed](const ApiCallResult &result) {
        if (!isJsonObjectBody(result)) {
          failed(result);
          return;
        }
        const WatchOrderRecord record = watchOrderRecordFromApi(result.parsedJson().object());
        applyWatchOrderRecord(watchlistId, record);
        if (callback) {
          callback(true, record);
        }
      },
      failed, 30'000);
}

void WatchlistClient::setWatchOrderEntryWatched(
    const QString &watchlistId, quint64 entryId, bool watched,
    std::function<void(bool, const WatchOrderRecord &)> callback) {
  const QJsonObject input{{QStringLiteral("watched"), watched}};
  const QString cleanId = watchlistId.trimmed();
  const auto failed = failReply(callback, WatchOrderRecord{});
  callApi(
      WatchlistApi::setWatchOrderEntryWatched(cleanId, static_cast<qint64>(entryId), input),
      [this, callback, cleanId, failed](const ApiCallResult &result) {
        if (!isJsonObjectBody(result)) {
          failed(result);
          return;
        }
        const WatchOrderRecord record = watchOrderRecordFromApi(result.parsedJson().object());
        applyWatchOrderRecord(cleanId, record);
        if (callback) {
          callback(true, record);
        }
      },
      failed, 30'000);
}

void WatchlistClient::refreshWatchOrder(
    const MediaItem &item,
    std::function<void(bool success, const WatchOrderRecord &record)> callback) {
  fetchWatchOrder(item.title, item.id, true,
                  [this, item, callback](bool success, const WatchOrderRecord &record) {
                    const WatchOrderRecord cached =
                        m_cachedWatchOrders.value(item.id.trimmed().toLower());
                    if (!success) {
                      if (callback) {
                        callback(false, cached);
                      }
                      return;
                    }
                    if (callback) {
                      callback(true, record);
                    }
                  });
}
