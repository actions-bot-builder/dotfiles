#include "watchlist/watchlistclient.h"
#include <common-qt/perf_timer.h>
#include "watchlist/watchlistclientinternal.h"
#include "watchlist/watchlistapicall.h"
#include "core/watchlistcache.h"
#include "watchlist/watchlistmodels.h"

#include <QJsonArray>
#include <QJsonObject>
#include <common-qt/prelude.h>

#include <optional>

using namespace WatchlistClientInternal;

namespace {

QUrl eventsUrl(const Config &config) {
  QUrl url(config.resolvedWatchlistApiUrl());
  QString path = url.path();
  if (!path.endsWith('/')) {
    path.append('/');
  }
  url.setPath(path + QStringLiteral("events"));
  return url;
}

bool isOptionalLookup(const QString &endpoint) {
  return endpoint == QStringLiteral("listUntrackedMedia") ||
         endpoint == QStringLiteral("getSeriesGraphOverrides") ||
         // Airing data decorates a card; a slow or rate-limited AniList says
         // nothing the user can act on, and the card simply omits it.
         endpoint == QStringLiteral("getAnimeAiring");
}

/// A 404 on a request that names one item means the row no longer exists, which
/// is the state a delete asked for; the list refresh reconciles the UI. Only
/// item-scoped endpoints are matched: a missing watch order still reports.
bool isItemAlreadyGone(const ApiErrorInfo &error) {
  if (error.httpStatus != 404 || error.errorCode != QStringLiteral("ITEM_NOT_FOUND")) {
    return false;
  }
  static const QSet<QString> itemEndpoints = {
      QStringLiteral("deleteItem"),          QStringLiteral("restoreItem"),
      QStringLiteral("fullyIgnoreItem"),     QStringLiteral("patchItem"),
      QStringLiteral("setProgress"),         QStringLiteral("clearProgress"),
      QStringLiteral("setBacklog"),          QStringLiteral("refreshItemMetadata"),
  };
  return itemEndpoints.contains(error.endpoint);
}

}

WatchlistClient::WatchlistClient(const Config &config, QObject *parent)
    : WatchlistClient(config, WatchlistCache::fileStore(), parent) {}

WatchlistClient::WatchlistClient(const Config &config,
                                 const WatchlistCache::Store &pendingEditStore,
                                 QObject *parent)
    : QObject(parent), m_gateway(QUrl(config.resolvedWatchlistApiUrl())),
      m_revisionStream(eventsUrl(config)), m_repository(pendingEditStore) {
  m_customOrderSaveTimer.setSingleShot(true);
  m_customOrderSaveTimer.setInterval(10'000);
  connect(&m_customOrderSaveTimer, &QTimer::timeout, this,
          &WatchlistClient::savePendingCustomOrder);
  connect(&m_revisionStream, &WatchlistRevisionStream::revisionChanged, this,
          &WatchlistClient::fetchShowsForRevision);
  connect(&m_revisionStream, &WatchlistRevisionStream::connectionStatusChanged, this,
          [this](bool connected) {
            // The daemon can reconnect with the same revision while our edits
            // are still on disk. A fresh snapshot lets the outbox replay them.
            if (connected) {
              fetchShowsForPendingItemEdits();
            }
          });
  if (const auto pending = WatchlistCache::loadPendingCustomOrder()) {
    m_pendingCustomOrder = pending->order;
    m_pendingCustomOrderDestination = pending->destination;
    m_pendingCustomOrderGeneration = pending->generation;
    m_hasPendingCustomOrder = true;
    m_customOrderSaveTimer.start();
  }
  loadPendingItemEdits();
  connect(&m_gateway, &WatchlistGateway::reachabilityChanged, this,
          [this](bool serverOnline) {
            m_serverOnline = serverOnline;
            // An ordinary API reply can also signal recovery, including when
            // the event stream is disabled. The list fetch can handle its own reply.
            if (serverOnline && std::exchange(m_daemonUnreachable, false) && !m_fetchInFlight) {
              fetchShowsForPendingItemEdits();
            }
          });
  connect(&m_gateway, &WatchlistGateway::requestFailed, this, [this](const ApiErrorInfo &error) {
    if (isOptionalLookup(error.endpoint)) {
      qDebug() << "Watchlist: optional lookup failed" << error.endpoint << error.message;
      return;
    }
    if (isItemAlreadyGone(error)) {
      qDebug() << "Watchlist: request for an item that is already gone" << error.endpoint;
      return;
    }
    m_serverOnline = error.httpStatus > 0;
    if (!m_serverOnline) {
      m_daemonUnreachable = true;
    }
    emit requestFailed(error);
  });
}

void WatchlistClient::callApi(const WatchlistApi::Request &request, ApiReply onSuccess,
                              ApiReply onFailure, int timeoutMs, bool interactive,
                              bool reportFailure) {
  WatchlistApiCall::call(
      this, m_gateway, request,
      [this, onSuccess = std::move(onSuccess)](const ApiCallResult &result) {
        m_serverOnline = true;
        if (onSuccess) {
          onSuccess(result);
        }
      },
      [this, onFailure = std::move(onFailure)](const ApiCallResult &result) {
        if (!result.localWriteBlocked) {
          m_serverOnline = result.httpStatus > 0;
        }
        if (onFailure) {
          onFailure(result);
        }
      },
      timeoutMs, interactive, reportFailure);
}

void WatchlistClient::setConfig(const Config &config) {
  m_gateway.setBaseUrl(QUrl(config.resolvedWatchlistApiUrl()));
  m_revisionStream.setStreamUrl(eventsUrl(config));
  // An order queued for the previous server must wait for that server, not be
  // submitted to the new one; when the configuration switches back, resume.
  if (m_hasPendingCustomOrder &&
      m_pendingCustomOrderDestination == m_gateway.baseUrl().toString()) {
    m_customOrderSaveTimer.start();
  }
  resendPendingItemEdits();
}

void WatchlistClient::enableEventStream() {
  m_revisionStream.start();
}

void WatchlistClient::setWriteGate(WatchlistGateway::WriteGate gate,
                                   const QString &blockedReason) {
  m_gateway.setWriteGate(gate, blockedReason);
}

void WatchlistClient::setContractRevision(const QString &revision) {
  m_gateway.setContractRevision(revision);
}

void WatchlistClient::flushPendingCustomOrder() {
  if (m_hasPendingCustomOrder &&
      m_gateway.writeGate() == WatchlistGateway::WriteGate::Allowed) {
    m_customOrderSaveTimer.stop();
    savePendingCustomOrder();
  }
}

void WatchlistClient::flushPendingRequests(int timeoutMs) {
  // The stream never finishes; left open it would starve the shutdown wait.
  m_revisionStream.stop();
  flushPendingCustomOrder();
  m_gateway.waitForPendingWrites(timeoutMs);
}

QList<MediaItem> WatchlistClient::cachedActiveShows() const {
  return m_repository.activeShows();
}

QList<MediaItem> WatchlistClient::cachedTrash() const {
  return m_repository.trash();
}

QSet<QString> WatchlistClient::cachedIgnoredIds() const {
  return m_repository.allIgnoredIds();
}

QStringList WatchlistClient::cachedCustomOrder() const {
  return m_cachedCustomOrder;
}

MediaItem *WatchlistClient::findCachedShow(const QString &imdbId) {
  return m_repository.findShow(imdbId);
}

const MediaItem *WatchlistClient::findCachedShow(const QString &imdbId) const {
  return m_repository.findShow(imdbId);
}

bool WatchlistClient::updateCachedShow(const MediaItem &show) {
  m_repository.updateShow(show, false);
  ++m_localMutationSeq;
  saveCachedShows();
  return true;
}

bool WatchlistClient::applyToCachedShow(const QString &imdbId, const ItemMutator &mutator,
                                        bool includeTrashed) {
  if (!m_repository.applyToShow(imdbId, mutator, includeTrashed, false)) {
    return false;
  }
  ++m_localMutationSeq;
  saveCachedShows();
  return true;
}

void WatchlistClient::mutateItem(const QString &imdbId, const Mutation &mutation) {
  mutation.send([this, imdbId, mutation](const ApiCallResult &result) {
    const bool failed = result.failed();
    bool showedCachedValue = false;
    if (!result.localWriteBlocked) {
      m_serverOnline = result.httpStatus > 0;
    }

    const MutationOutcome outcome =
        !failed ? MutationOutcome::Applied
                : (isRefusalStatus(result.httpStatus) ? MutationOutcome::Rejected
                                                      : MutationOutcome::Offline);
    const bool operationIdReused =
        result.parsedJson().isObject() &&
        result.parsedJson().object().value(QStringLiteral("code")).toString() ==
            QStringLiteral("OPERATION_ID_REUSED");

    const bool rejected = outcome == MutationOutcome::Rejected;
    const bool refreshRequested = rejected || mutation.refresh == RefreshPolicy::Always ||
                                  (mutation.refresh == RefreshPolicy::OnSuccess && !failed);
    const bool refresh = refreshRequested &&
                         !(outcome == MutationOutcome::Offline &&
                           mutation.suppressRefreshOnOffline) &&
                         !(operationIdReused && mutation.suppressRefreshOnOperationIdReuse);
    if (failed) {
      if (outcome == MutationOutcome::Offline && mutation.cachedFallback) {
        applyToCachedShow(imdbId, mutation.cachedFallback, mutation.fallbackIncludesTrashed);
        // The command is parked in the outbox, so no fetch follows to show the
        // cached value: paint it now or the row keeps the daemon's old state
        // until the daemon answers again.
        emit showsLoaded(m_repository.shows());
        showedCachedValue = true;
      }
      if (outcome == MutationOutcome::Rejected && mutation.rejectedRollback) {
        mutation.rejectedRollback();
        emit showsLoaded(m_repository.shows());
      }
      if (mutation.repaintCachedValue && !refresh && !showedCachedValue) {
        emit showsLoaded(m_repository.shows());
      }
    }
    // Settle the mutation before refetching: an acknowledged edit must stop
    // counting as pending, or the fetch that follows would replay it.
    if (mutation.completion) {
      mutation.completion(outcome, result);
    }
    if (refresh) {
      fetchShows();
    }
  });
}

void WatchlistClient::setIgnoredIds(const QSet<QString> &ignored) {
  const QSet<QString> normalized = [&ignored]() {
    QSet<QString> values;
    for (const QString &id : ignored) {
      const QString clean = id.trimmed().toLower();
      if (!clean.isEmpty()) {
        values.insert(clean);
      }
    }
    return values;
  }();
  const QSet<QString> previous = m_repository.ignoredIds();
  if (normalized == previous) {
    return;
  }
  m_repository.setIgnoredIds(normalized, false);
  ++m_localMutationSeq;
  saveCachedShows();
  for (const QString &id : normalized - previous) {
    WatchlistApiCall::call(this, m_gateway, WatchlistApi::addIgnored(id),
                           [](const ApiCallResult &) {});
  }
  for (const QString &id : previous - normalized) {
    WatchlistApiCall::call(this, m_gateway, WatchlistApi::removeIgnored(id),
                           [](const ApiCallResult &) {});
  }
  emit showsLoaded(m_repository.shows());
}

void WatchlistClient::setCustomOrder(const QStringList &order) {
  m_cachedCustomOrder = order;
  m_pendingCustomOrder = order;
  m_pendingCustomOrderDestination = m_gateway.baseUrl().toString();
  m_pendingCustomOrderGeneration =
      m_hasPendingCustomOrder ? m_pendingCustomOrderGeneration + 1 : 1;
  m_hasPendingCustomOrder = true;
  if (!persistPendingCustomOrder()) {
    qWarning() << "WatchlistClient: could not persist the pending custom order";
  }
  m_customOrderSaveTimer.start();
}

bool WatchlistClient::persistPendingCustomOrder() {
  if (!m_hasPendingCustomOrder) {
    return true;
  }
  WatchlistCache::PendingCustomOrder pending;
  pending.order = m_pendingCustomOrder;
  pending.destination = m_pendingCustomOrderDestination;
  pending.generation = m_pendingCustomOrderGeneration;
  return WatchlistCache::savePendingCustomOrder(pending);
}

void WatchlistClient::savePendingCustomOrder() {
  if (!m_hasPendingCustomOrder || m_customOrderSendInFlight) {
    return;
  }
  const QString destination = m_gateway.baseUrl().toString();
  if (m_pendingCustomOrderDestination != destination) {
    // The order belongs to a server this client no longer talks to. Keep the
    // file untouched until the configuration points there again.
    return;
  }
  if (!persistPendingCustomOrder()) {
    qWarning() << "WatchlistClient: could not persist the pending custom order";
  }

  const QStringList order = m_pendingCustomOrder;
  const quint64 generation = m_pendingCustomOrderGeneration;
  m_customOrderSendInFlight = true;
  auto settle = [this, order, generation](const ApiCallResult &result) {
    m_customOrderSendInFlight = false;
    const bool retryable = result.failed() && !isRefusalStatus(result.httpStatus);
    if (retryable) {
      if (m_hasPendingCustomOrder && m_pendingCustomOrderGeneration == generation) {
        // Nothing newer replaced this order: keep it durable and try again.
        persistPendingCustomOrder();
      }
      if (m_hasPendingCustomOrder) {
        m_customOrderSaveTimer.start();
      }
      return;
    }
    // Acknowledged, or refused for good: clear only the generation that reply
    // belongs to, never a reorder the user made while it was in flight.
    if (m_hasPendingCustomOrder && m_pendingCustomOrderGeneration == generation) {
      m_hasPendingCustomOrder = false;
      m_pendingCustomOrder.clear();
      m_pendingCustomOrderDestination.clear();
      if (!WatchlistCache::clearPendingCustomOrder()) {
        qWarning() << "WatchlistClient: could not clear the committed custom order";
      }
    }
    if (m_hasPendingCustomOrder) {
      // A newer reorder is already waiting; send it now instead of after the
      // debounce delay that belongs to user edits.
      QTimer::singleShot(0, this, &WatchlistClient::savePendingCustomOrder);
    }
  };
  callApi(WatchlistApi::setCustomOrder(QJsonArray::fromStringList(order)), settle, settle);
}

void WatchlistClient::saveCachedShows() const {
  if (!m_repository.saveShows()) {
    qWarning() << "WatchlistClient: could not write the offline watchlist cache";
  }
}

void WatchlistClient::cacheShows(const QList<MediaItem> &shows) {
  m_repository.setShows(shows, false);
  saveCachedShows();
}

void WatchlistClient::setCachedShowsInMemory(const QList<MediaItem> &shows) {
  m_repository.setShows(shows, false);
}

void WatchlistClient::loadCachedShows() {
  if (!m_repository.shows().isEmpty()) {
    return;
  }
  if (m_repository.loadShows(m_gateway.baseUrl().toString())) {
    emit showsLoaded(m_repository.shows());
  }
}

QList<MediaItem> WatchlistClient::cachedShows() {
  return m_repository.shows();
}

WatchOrderRecord WatchlistClient::cachedWatchOrder(const QString &watchlistId) const {
  return m_cachedWatchOrders.value(watchlistId.trimmed().toLower());
}

QString WatchlistClient::mainWatchlistIdFor(const QString &itemId) const {
  const QString wanted = itemId.trimmed();
  if (wanted.isEmpty()) {
    return {};
  }
  // A child's own record may be the only one linking back to its franchise.
  const WatchOrderRecord own = cachedWatchOrder(wanted);
  if (!own.mainWatchlistId.trimmed().isEmpty() &&
      own.mainWatchlistId.compare(wanted, Qt::CaseInsensitive) != 0) {
    return own.mainWatchlistId;
  }
  for (const WatchOrderRecord &record : m_cachedWatchOrders) {
    for (const WatchOrderStoredEntry &entry : record.entries) {
      if (!entry.ignored && entry.linkedWatchlistId.compare(wanted, Qt::CaseInsensitive) == 0 &&
          !record.watchlistId.isEmpty() &&
          record.watchlistId.compare(wanted, Qt::CaseInsensitive) != 0) {
        return record.watchlistId;
      }
    }
  }
  return {};
}

quint64 WatchlistClient::airingAnilistIdFor(const QString &itemId) const {
  const QString clean = itemId.trimmed();
  if (clean.isEmpty()) {
    return 0;
  }
  const auto recordId = [](const WatchOrderRecord &record) {
    return record.latestAiringAnilistId > 0 ? record.latestAiringAnilistId : record.anilistId;
  };
  const quint64 ownId = recordId(cachedWatchOrder(clean));
  if (ownId > 0) {
    return ownId;
  }
  const QString mainId = mainWatchlistIdFor(clean);
  return mainId.isEmpty() ? 0 : recordId(cachedWatchOrder(mainId));
}

bool WatchlistClient::storeWatchOrderRecord(const QString &key, const WatchOrderRecord &record) {
  const QString cleanKey = key.trimmed().toLower();
  if (cleanKey.isEmpty()) {
    return false;
  }
  ++m_watchOrderMutationSeq;
  m_watchOrderKeySeq.insert(cleanKey, m_watchOrderMutationSeq);
  m_cachedWatchOrders.insert(cleanKey, record);
  return true;
}

void WatchlistClient::applyWatchOrderRecord(const QString &key, const WatchOrderRecord &record) {
  if (storeWatchOrderRecord(key, record)) {
    emit watchOrderUpdated(key.trimmed(), record);
  }
}

void WatchlistClient::cacheWatchOrderRecord(const WatchOrderRecord &record) {
  applyWatchOrderRecord(record.watchlistId, record);
}

void WatchlistClient::fetchCustomOrder(std::function<void(const QStringList &)> callback) {
  callApi(
      WatchlistApi::getCustomOrder(),
      [this, callback](const ApiCallResult &result) {
        if (isJsonArrayBody(result) && !m_hasPendingCustomOrder) {
          QStringList order;
          const QJsonArray array = result.parsedJson().array();
          order.reserve(array.size());
          for (const QJsonValue &value : array) {
            order.append(value.toString());
          }
          m_cachedCustomOrder = order;
        }
        if (callback) {
          callback(m_hasPendingCustomOrder ? m_pendingCustomOrder : m_cachedCustomOrder);
        }
      },
      [this, callback](const ApiCallResult &) {
        if (callback) {
          callback(m_hasPendingCustomOrder ? m_pendingCustomOrder : m_cachedCustomOrder);
        }
      });
}

void WatchlistClient::fetchIgnoredIds(std::function<void(const QSet<QString> &)> callback) {
  callApi(
      WatchlistApi::getIgnoredList(),
      [this, callback](const ApiCallResult &result) {
        if (!isJsonArrayBody(result)) {
          if (callback) {
            callback(m_repository.ignoredIds());
          }
          return;
        }
        QSet<QString> ignored;
        for (const QJsonValue &id : result.parsedJson().array()) {
          ignored.insert(id.toString().toLower());
        }
        m_repository.replaceIgnoredIds(ignored);
        if (callback) {
          callback(m_repository.ignoredIds());
        }
      },
      [this, callback](const ApiCallResult &) {
        if (callback) {
          callback(m_repository.ignoredIds());
        }
      });
}

void WatchlistClient::fetchShows() {
  if (m_fetchInFlight) {
    m_fetchQueued = true;
    return;
  }
  m_fetchInFlight = true;
  const quint64 mutationSeq = m_localMutationSeq;
  const quint64 outboxRemovalSeq = m_outboxRemovalSeq;
  const quint64 watchOrdersSeqAtStart = m_watchOrdersFetchSeq;
  auto requestClock = std::make_shared<QElapsedTimer>();
  requestClock->start();

  auto settle = [this, mutationSeq, outboxRemovalSeq,
                 watchOrdersSeqAtStart](QList<MediaItem> activeList, const QString &revision,
                                        bool succeeded, qint64 requestMs, qint64 parseMs) {
    CommonUi::PerfTimer timer("WatchlistClient::fetchShows", "MYMEDIA_PERF");
    timer.detail("requestMs", requestMs);
    timer.detail("parseMs", parseMs);
    activeList.squeeze();
    timer.detail("items", activeList.size());
    // A snapshot started before a local edit or an outbox acknowledgement
    // must not undo the newer server/cache state.
    const bool superseded = succeeded &&
                            (mutationSeq != m_localMutationSeq ||
                             outboxRemovalSeq != m_outboxRemovalSeq);
    QElapsedTimer cacheClock;
    cacheClock.start();
    if (!superseded && succeeded) {
      // An offline edit the daemon has not acknowledged outranks its snapshot;
      // the patch is replayed below instead of showing the old value.
      applyPendingItemEdits(activeList);
      cacheShows(activeList);
    }
    timer.detail("cacheMs", cacheClock.elapsed());
    // Emit the repository's snapshot so views do not copy a second full list
    // back into the cache just to repaint from the same data.
    emit showsLoaded(m_repository.shows());
    if (succeeded) {
      // Startup starts the watch-order snapshot alongside the items fetch; do
      // not queue a second copy when that request settled or was already asked
      // for while the items were loading.
      if (m_watchOrdersFetchSeq == watchOrdersSeqAtStart) {
        fetchWatchOrders();
      }
      if (!superseded) {
        resendPendingItemEdits();
      }
    }
    m_fetchInFlight = false;
    if (succeeded && !superseded && !revision.isEmpty()) {
      m_lastAppliedRevision = revision;
    }
    if (superseded) {
      m_fetchQueued = true;
    }
    emit showsFetchCompleted(revision, succeeded);

    const bool revisionPending = !m_pendingRevision.isEmpty();
    const bool fetchPending = m_fetchQueued;
    const bool needsRevisionFetch = succeeded && !revision.isEmpty() && revisionPending &&
                                    m_pendingRevision != m_lastAppliedRevision;
    if (succeeded) {
      m_pendingRevision.clear();
    }
    m_fetchQueued = false;
    if (needsRevisionFetch || fetchPending) {
      fetchShows();
    }
  };

  auto failWithCache = [this, settle, requestClock](const ApiCallResult &result) {
    m_serverOnline = result.httpStatus > 0;
    if (m_repository.shows().isEmpty()) {
      m_fetchInFlight = false;
      emit showsFetchCompleted(QString(), false);
      if (m_fetchQueued) {
        m_fetchQueued = false;
        fetchShows();
      }
      return;
    }
    // Never replace a good snapshot with an empty parsed response.
    settle(m_repository.shows(), result.header(QStringLiteral("X-Watchlist-Revision")), false,
           requestClock->elapsed(), 0);
  };

  callApi(
      WatchlistApi::listItems(true, std::nullopt),
      [this, settle, requestClock, failWithCache](const ApiCallResult &result) {
        if (!isJsonArrayBody(result)) {
          failWithCache(result);
          return;
        }
        QElapsedTimer parseClock;
        parseClock.start();
        const QJsonArray items = result.parsedJson().array();
        QList<MediaItem> activeList;
        activeList.reserve(items.size());
        for (const QJsonValue &item : items) {
          activeList.append(mediaItemFromApi(item.toObject()));
        }
        settle(activeList, result.header(QStringLiteral("X-Watchlist-Revision")), true,
               requestClock->elapsed(), parseClock.elapsed());
      },
      failWithCache);
}

void WatchlistClient::fetchShowsForRevision(const QString &revision) {
  if (revision.isEmpty() || revision == m_lastAppliedRevision) {
    return;
  }
  if (revision == m_pendingRevision) {
    if (!m_fetchInFlight) {
      fetchShows();
    }
    return;
  }
  m_pendingRevision = revision;
  if (!m_fetchInFlight) {
    fetchShows();
  }
}

void WatchlistClient::setLANServing(bool enabled, std::function<void(bool)> callback) {
  callApi(
      WatchlistApi::setLANServing(QJsonObject{{QStringLiteral("enabled"), enabled}}),
      [callback](const ApiCallResult &) {
        if (callback) {
          callback(true);
        }
      },
      failReply(callback));
}

void WatchlistClient::fetchUntrackedMedia(
    std::function<void(bool, const QList<UntrackedMediaEntry> &)> callback) {
  WatchlistApiCall::call(
      this, m_gateway, WatchlistApi::listUntrackedMedia(),
      [callback](const ApiCallResult &result) {
        if (!isJsonArrayBody(result)) {
          callback(false, {});
          return;
        }
        const QJsonArray rows = result.parsedJson().array();
        QList<UntrackedMediaEntry> entries;
        entries.reserve(rows.size());
        for (const QJsonValue &value : rows) {
          const QJsonObject row = value.toObject();
          entries.append({row.value(QStringLiteral("path")).toString(),
                          row.value(QStringLiteral("name")).toString(),
                          row.value(QStringLiteral("root")).toString(),
                          row.value(QStringLiteral("is_file")).toBool()});
        }
        callback(true, entries);
      },
      [callback](const ApiCallResult &) { callback(false, {}); }, 15000);
}

void WatchlistClient::runMaintenance(const QString &action,
                                     std::function<void(bool, const ApiErrorInfo &)> done) {
  const QString cleanAction = action.trimmed();
  if (cleanAction.isEmpty()) {
    return;
  }
  // Failures go to the callback, not a toast: the menu already reports them.
  const QString operation = QStringLiteral("runMaintenance");
  callApi(
      WatchlistApi::runMaintenance(cleanAction),
      [done](const ApiCallResult &) {
        done(true, ApiErrorInfo());
      },
      [operation, done](const ApiCallResult &result) {
        done(false, WatchlistGateway::describeFailure(operation, result));
      },
      30'000, false, false);
}
