#include "watchlist/watchlistclient.h"
#include "watchlist/watchlistapicall.h"
#include "watchlist/watchlistclientinternal.h"
#include "watchlist/watchlistmodels.h"

#include "OAICheckWatchOrdersInput.h"
#include "OAIWatchOrderRecord.h"
#include "OAIWatchOrderPatchInput.h"
#include "OAISetWatchOrderEntryWatchedInput.h"

#include <common-qt/prelude.h>

#include <QSet>

using OpenAPI::OAIDefaultApi;
using OpenAPI::OAIHttpRequestWorker;

void WatchlistClient::checkAnimeWatchOrders(
    bool force, std::function<void(bool, int, const QStringList &)> callback) {
  OpenAPI::OAICheckWatchOrdersInput input;
  input.setForce(force);

  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("checkAnimeWatchOrders"),
      &OAIDefaultApi::checkAnimeWatchOrdersSignalFull,
      &OAIDefaultApi::checkAnimeWatchOrdersSignalErrorFull,
      [input](OAIDefaultApi *api) {
        api->checkAnimeWatchOrders(
            OpenAPI::OptionalParam<OpenAPI::OAICheckWatchOrdersInput>(input));
      },
      [this, callback](const ApiCallResult &, const OpenAPI::OAIUpdatedCount &summary) {
        m_serverOnline = true;
        if (callback) {
          const QStringList failures =
              summary.is_failures_Set() ? summary.getFailures() : QStringList();
          callback(true, static_cast<int>(summary.getUpdatedCount()), failures);
        }
      },
      [this, callback](const ApiCallResult &result) {
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, 0, {});
        }
      },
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

  // The daemon caches airing schedules (six hours, keyed by AniList id) and
  // paces AniList itself, so the GUI keeps no second copy with its own TTL.
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("getAnimeAiring"), &OAIDefaultApi::getAnimeAiringSignalFull,
      &OAIDefaultApi::getAnimeAiringSignalErrorFull,
      [clean, anilistId](OAIDefaultApi *api) {
        api->getAnimeAiring(anilistId > 0
                                ? OpenAPI::OptionalParam<qint64>(static_cast<qint64>(anilistId))
                                : OpenAPI::OptionalParam<qint64>(),
                            clean.isEmpty() ? OpenAPI::OptionalParam<QString>()
                                            : OpenAPI::OptionalParam<QString>(clean));
      },
      [this, callback](const ApiCallResult &,
                       const OpenAPI::OAIAnimeAiringSchedule &apiSchedule) {
        m_serverOnline = true;
        if (callback) {
          callback(true, animeAiringScheduleFromApi(apiSchedule));
        }
      },
      [this, callback](const ApiCallResult &result) {
        // A daemon that answered "no such anime" is online; only a transport
        // failure says otherwise. Qt reports a 404 as a network error too, so
        // having a status at all is what proves the daemon answered.
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, {});
        }
      },
      30'000);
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

  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("getWatchOrder"), &OAIDefaultApi::getWatchOrderSignalFull,
      &OAIDefaultApi::getWatchOrderSignalErrorFull,
      [cleanTitle, cleanId, force](OAIDefaultApi *api) {
        api->getWatchOrder(cleanTitle.isEmpty() ? OpenAPI::OptionalParam<QString>()
                                                : OpenAPI::OptionalParam<QString>(cleanTitle),
                           cleanId.isEmpty() ? OpenAPI::OptionalParam<QString>()
                                             : OpenAPI::OptionalParam<QString>(cleanId),
                           OpenAPI::OptionalParam<bool>(force));
      },
      [this, callback, cleanId](const ApiCallResult &result,
                                const OpenAPI::OAIWatchOrderRecord &apiRecord) {
        if (!WatchlistClientInternal::isJsonObjectBody(result)) {
          m_serverOnline = result.httpStatus > 0;
          if (callback) {
            callback(false, {});
          }
          return;
        }
        m_serverOnline = true;
        // The daemon verifies that the record belongs to the requested title
        // (RecordMatchesTitle), so this is always this show's watch order.
        const WatchOrderRecord record = watchOrderRecordFromApi(apiRecord);
        const QString key = record.watchlistId.isEmpty() ? cleanId : record.watchlistId;
        if (!key.isEmpty()) {
          applyWatchOrderRecord(key, record);
        }
        if (callback) {
          callback(true, record);
        }
      },
      [this, callback](const ApiCallResult &result) {
        // A server-side error still proves the daemon answered; only a request
        // that never reached it means the client is offline.
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, {});
        }
      },
      90'000);
}

void WatchlistClient::fetchWatchOrders(std::function<void(bool)> callback) {
  if (callback) {
    m_pendingWatchOrdersCallbacks.append(std::move(callback));
  }
  // SSE and every successful item load ask for the same snapshot; coalesce them.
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
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("getWatchOrders"), &OAIDefaultApi::getWatchOrdersSignalFull,
      &OAIDefaultApi::getWatchOrdersSignalErrorFull,
      [](OAIDefaultApi *api) { api->getWatchOrders(); },
      [this, settle, seqAtStart](const ApiCallResult &result,
                                 const QList<OpenAPI::OAIWatchOrderRecord> &records) {
        if (!WatchlistClientInternal::isJsonArrayBody(result)) {
          m_serverOnline = result.httpStatus > 0;
          settle(false);
          return;
        }
        m_serverOnline = true;
        QSet<QString> incoming;
        for (const auto &apiRecord : records) {
          const WatchOrderRecord record = watchOrderRecordFromApi(apiRecord);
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
      [this, settle](const ApiCallResult &result) {
        m_serverOnline = result.httpStatus > 0;
        settle(false);
      },
      30'000);
}

void WatchlistClient::patchWatchOrder(
    const QString &watchlistId, quint64 entryId, const QString &field, const QString &value,
    bool clear, std::function<void(bool, const WatchOrderRecord &)> callback) {
  OpenAPI::OAIWatchOrderPatchInput input;
  input.setWatchlistId(watchlistId.trimmed());
  input.setEntryId(static_cast<qint64>(entryId));
  input.setField(field);
  input.setValue(value);
  input.setClear(clear);

  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("patchWatchOrder"), &OAIDefaultApi::patchWatchOrderSignalFull,
      &OAIDefaultApi::patchWatchOrderSignalErrorFull,
      [input](OAIDefaultApi *api) { api->patchWatchOrder(input); },
      [this, callback, watchlistId](const ApiCallResult &result,
                                    const OpenAPI::OAIWatchOrderRecord &apiRecord) {
        if (!WatchlistClientInternal::isJsonObjectBody(result)) {
          m_serverOnline = result.httpStatus > 0;
          if (callback) {
            callback(false, {});
          }
          return;
        }
        m_serverOnline = true;
        const WatchOrderRecord record = watchOrderRecordFromApi(apiRecord);
        applyWatchOrderRecord(watchlistId, record);
        if (callback) {
          callback(true, record);
        }
      },
      [this, callback](const ApiCallResult &result) {
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, {});
        }
      },
      30'000);
}

void WatchlistClient::setWatchOrderEntryWatched(
    const QString &watchlistId, quint64 entryId, bool watched,
    std::function<void(bool, const WatchOrderRecord &)> callback) {
  OpenAPI::OAISetWatchOrderEntryWatchedInput input;
  input.setWatched(watched);
  const QString cleanId = watchlistId.trimmed();
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("setWatchOrderEntryWatched"),
      &OAIDefaultApi::setWatchOrderEntryWatchedSignalFull,
      &OAIDefaultApi::setWatchOrderEntryWatchedSignalErrorFull,
      [cleanId, entryId, input](OAIDefaultApi *api) {
        api->setWatchOrderEntryWatched(cleanId, static_cast<qint64>(entryId), input);
      },
      [this, callback, cleanId](const ApiCallResult &result,
                                const OpenAPI::OAIWatchOrderRecord &apiRecord) {
        if (!WatchlistClientInternal::isJsonObjectBody(result)) {
          m_serverOnline = result.httpStatus > 0;
          if (callback) {
            callback(false, {});
          }
          return;
        }
        m_serverOnline = true;
        const WatchOrderRecord record = watchOrderRecordFromApi(apiRecord);
        applyWatchOrderRecord(cleanId, record);
        if (callback) {
          callback(true, record);
        }
      },
      [this, callback](const ApiCallResult &result) {
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, {});
        }
      },
      30'000);
}

void WatchlistClient::refreshWatchOrder(
    const MediaItem &item,
    std::function<void(bool success, const WatchOrderRecord &record)> callback) {
  fetchWatchOrder(item.title, item.id, true,
                  [this, item, callback](bool success, const WatchOrderRecord &record) {
    const WatchOrderRecord cached = m_cachedWatchOrders.value(item.id.trimmed().toLower());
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
