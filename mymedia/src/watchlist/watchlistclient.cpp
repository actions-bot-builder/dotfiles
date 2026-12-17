#include "OAIUntrackedMediaEntry.h"
#include "watchlist/watchlistclient.h"
#include <common-qt/perf_timer.h>
#include "watchlist/watchlistclientinternal.h"
#include "watchlist/watchlistapicall.h"
#include "core/watchlistcache.h"
#include "watchlist/watchlistmodels.h"

#include "OAIBatchUpdateShowsInput.h"
#include "OAICheckWatchOrdersInput.h"
#include "OAIHealthInfo.h"
#include "OAILANPeer.h"
#include "OAIMetadataPreview.h"
#include "OAIAnimeRecommendation.h"
#include "OAIReadingSearchResult.h"
#include "OAISetLANServingInput.h"
#include "OAIStatusInfo.h"
#include "OAIUpdatedCount.h"
#include "OAIWatchOrderRecord.h"

#include <common-qt/prelude.h>

using OpenAPI::OAIDefaultApi;
using OpenAPI::OAIHttpRequestWorker;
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
QString WatchlistLAN::mediaUrl(const QString &address, int port, const QString &itemId) {
  const QString host = address.trimmed();
  if (host.isEmpty() || port <= 0) {
    return {};
  }
  const QString encodedId = QString::fromUtf8(QUrl::toPercentEncoding(itemId.trimmed()));
  if (encodedId.isEmpty()) {
    return {};
  }
  return QStringLiteral("webdav://%1:%2/media/%3/").arg(host).arg(port).arg(encodedId);
}

WatchlistClient::WatchlistClient(const Config &config, QObject *parent)
    : WatchlistClient(config, WatchlistCache::fileStore(), parent) {}

WatchlistClient::WatchlistClient(const Config &config,
                                 const WatchlistCache::Store &pendingEditStore,
                                 QObject *parent)
    : QObject(parent), m_gateway(QUrl(config.resolvedWatchlistApiUrl())),
      m_revisionStream(eventsUrl(config)) {
  m_pendingItemEditStore = &pendingEditStore;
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

void WatchlistClient::flushPendingCustomOrder() {
  if (m_hasPendingCustomOrder) {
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
  QList<MediaItem> active;
  for (const MediaItem &show : m_cachedShows) {
    if (!show.isDeleted) {
      active.append(show);
    }
  }
  return active;
}

QList<MediaItem> WatchlistClient::cachedTrash() const {
  QList<MediaItem> trash;
  for (const MediaItem &show : m_cachedShows) {
    if (show.isDeleted) {
      trash.append(show);
    }
  }
  return trash;
}

QSet<QString> WatchlistClient::cachedIgnoredIds() const {
  QSet<QString> ignored = m_cachedIgnoredIds;
  for (const MediaItem &show : m_cachedShows) {
    if (show.isIgnored) {
      ignored.insert(show.id.toLower());
    }
  }
  return ignored;
}

QStringList WatchlistClient::cachedCustomOrder() const {
  return m_cachedCustomOrder;
}

MediaItem *WatchlistClient::findCachedShow(const QString &imdbId) {
  const auto found =
      std::find_if(m_cachedShows.begin(), m_cachedShows.end(), [&](const MediaItem &candidate) {
        return candidate.id.compare(imdbId, Qt::CaseInsensitive) == 0;
      });
  return found != m_cachedShows.end() ? &*found : nullptr;
}

const MediaItem *WatchlistClient::findCachedShow(const QString &imdbId) const {
  const auto found =
      std::find_if(m_cachedShows.cbegin(), m_cachedShows.cend(), [&](const MediaItem &candidate) {
        return candidate.id.compare(imdbId, Qt::CaseInsensitive) == 0;
      });
  return found != m_cachedShows.cend() ? &*found : nullptr;
}

bool WatchlistClient::updateCachedShow(const MediaItem &show) {
  if (MediaItem *existing = findCachedShow(show.id)) {
    const QString localPath = existing->localPath;
    *existing = show;
    if (existing->localPath.isEmpty()) {
      existing->localPath = localPath;
    }
  } else {
    m_cachedShows.append(show);
  }
  ++m_localMutationSeq;
  saveCachedShows();
  return true;
}

bool WatchlistClient::applyToCachedShow(const QString &imdbId, const ItemMutator &mutator,
                                        bool includeTrashed) {
  const QString cleanId = imdbId.trimmed();
  for (MediaItem &show : m_cachedShows) {
    if (show.id.compare(cleanId, Qt::CaseInsensitive) != 0) {
      continue;
    }
    if (!includeTrashed && show.isDeleted) {
      return false;
    }
    mutator(show);
    ++m_localMutationSeq;
    saveCachedShows();
    return true;
  }
  return false;
}

void WatchlistClient::mutateItem(const QString &imdbId, const Mutation &mutation) {
  mutation.send([this, imdbId, mutation](const ApiCallResult &result) {
    const bool failed = result.failed();
    bool showedCachedValue = false;
    m_serverOnline = result.httpStatus > 0;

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
        emit showsLoaded(m_cachedShows);
        showedCachedValue = true;
      }
      if (outcome == MutationOutcome::Rejected && mutation.rejectedRollback) {
        mutation.rejectedRollback();
        emit showsLoaded(m_cachedShows);
      }
      if (mutation.repaintCachedValue && !refresh && !showedCachedValue) {
        emit showsLoaded(m_cachedShows);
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
      values.insert(id.trimmed().toLower());
    }
    return values;
  }();
  const QSet<QString> previous = m_cachedIgnoredIds;
  m_cachedIgnoredIds = normalized;
  for (MediaItem &show : m_cachedShows) {
    show.isIgnored = normalized.contains(show.id.toLower());
  }
  ++m_localMutationSeq;
  saveCachedShows();
  for (const QString &id : normalized - previous) {
    WatchlistApiCall::call(
        this, m_gateway, QStringLiteral("addIgnored"), &OAIDefaultApi::addIgnoredSignalFull,
        &OAIDefaultApi::addIgnoredSignalErrorFull,
        [id](OAIDefaultApi *api) { api->addIgnored(id); }, [](const ApiCallResult &) {});
  }
  for (const QString &id : previous - normalized) {
    WatchlistApiCall::call(
        this, m_gateway, QStringLiteral("removeIgnored"), &OAIDefaultApi::removeIgnoredSignalFull,
        &OAIDefaultApi::removeIgnoredSignalErrorFull,
        [id](OAIDefaultApi *api) { api->removeIgnored(id); }, [](const ApiCallResult &) {});
  }
  emit showsLoaded(m_cachedShows);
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
    m_serverOnline = result.httpStatus > 0;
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
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("setCustomOrder"), &OAIDefaultApi::setCustomOrderSignalFull,
      &OAIDefaultApi::setCustomOrderSignalErrorFull,
      [order](OAIDefaultApi *api) { api->setCustomOrder(order); }, settle, settle);
}

void WatchlistClient::saveCachedShows() const {
  if (!WatchlistCache::save(m_cachedShows)) {
    qWarning() << "WatchlistClient: could not write the offline watchlist cache";
  }
}

void WatchlistClient::cacheShows(const QList<MediaItem> &shows) {
  m_cachedShows = shows;
  m_cachedShows.squeeze();
  saveCachedShows();
}

void WatchlistClient::setCachedShowsInMemory(const QList<MediaItem> &shows) {
  m_cachedShows = shows;
  m_cachedShows.squeeze();
}

void WatchlistClient::loadCachedShows() {
  if (!m_cachedShows.isEmpty()) {
    return;
  }
  m_cachedShows = WatchlistCache::load();
  applyPendingItemEdits(m_cachedShows);
  if (!m_cachedShows.isEmpty()) {
    emit showsLoaded(m_cachedShows);
  }
}

QList<MediaItem> WatchlistClient::cachedShows() {
  return m_cachedShows;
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

QList<WatchOrderRecord> WatchlistClient::cachedWatchOrders() const {
  return m_cachedWatchOrders.values();
}

void WatchlistClient::fetchCustomOrder(std::function<void(const QStringList &)> callback) {
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("getCustomOrder"), &OAIDefaultApi::getCustomOrderSignalFull,
      &OAIDefaultApi::getCustomOrderSignalErrorFull,
      [](OAIDefaultApi *api) { api->getCustomOrder(); },
      [this, callback](const ApiCallResult &result, const QList<QString> &order) {
        m_serverOnline = result.httpStatus > 0;
        if (isJsonArrayBody(result) && !m_hasPendingCustomOrder) {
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
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("getIgnoredList"), &OAIDefaultApi::getIgnoredListSignalFull,
      &OAIDefaultApi::getIgnoredListSignalErrorFull,
      [](OAIDefaultApi *api) { api->getIgnoredList(); },
      [this, callback](const ApiCallResult &result, const QList<QString> &ids) {
        if (!isJsonArrayBody(result)) {
          m_serverOnline = result.httpStatus > 0;
          if (callback) {
            callback(m_cachedIgnoredIds);
          }
          return;
        }
        m_cachedIgnoredIds.clear();
        for (const QString &id : ids) {
          m_cachedIgnoredIds.insert(id.toLower());
        }
        m_serverOnline = true;
        if (callback) {
          callback(m_cachedIgnoredIds);
        }
      },
      [this, callback](const ApiCallResult &) {
        if (callback) {
          callback(m_cachedIgnoredIds);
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
  auto requestClock = std::make_shared<QElapsedTimer>();
  requestClock->start();

  auto settle = [this, mutationSeq](QList<MediaItem> activeList, const QString &revision,
                                    bool succeeded, qint64 requestMs, qint64 parseMs) {
    CommonUi::PerfTimer timer("WatchlistClient::fetchShows", "MYMEDIA_PERF");
    timer.detail("requestMs", requestMs);
    timer.detail("parseMs", parseMs);
    activeList.squeeze();
    timer.detail("items", activeList.size());
    // A snapshot started before a local edit must not undo that edit.
    const bool superseded = succeeded && mutationSeq != m_localMutationSeq;
    QElapsedTimer cacheClock;
    cacheClock.start();
    if (!superseded) {
      if (succeeded) {
        // An offline edit the daemon has not acknowledged outranks its snapshot;
        // the patch is replayed below instead of showing the old value.
        applyPendingItemEdits(activeList);
      }
      cacheShows(activeList);
    }
    timer.detail("cacheMs", cacheClock.elapsed());
    emit showsLoaded(superseded ? m_cachedShows : activeList);
    if (succeeded) {
      fetchWatchOrders();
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
    if (m_cachedShows.isEmpty()) {
      m_fetchInFlight = false;
      emit showsFetchCompleted(QString(), false);
      if (m_fetchQueued) {
        m_fetchQueued = false;
        fetchShows();
      }
      return;
    }
    // Never replace a good snapshot with an empty parsed response.
    settle(m_cachedShows, result.header(QStringLiteral("X-Watchlist-Revision")), false,
           requestClock->elapsed(), 0);
  };

  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("listItems"), &OAIDefaultApi::listItemsSignalFull,
      &OAIDefaultApi::listItemsSignalErrorFull,
      [](OAIDefaultApi *api) {
        api->listItems(OpenAPI::OptionalParam<bool>(true), OpenAPI::OptionalParam<QString>());
      },
      [this, settle, requestClock, failWithCache](const ApiCallResult &result,
                                                  const QList<OpenAPI::OAIMediaItem> &items) {
        if (!isJsonArrayBody(result)) {
          failWithCache(result);
          return;
        }
        QElapsedTimer parseClock;
        parseClock.start();
        QList<MediaItem> activeList;
        activeList.reserve(items.size());
        for (const OpenAPI::OAIMediaItem &item : items) {
          activeList.append(mediaItemFromApi(item));
        }
        m_serverOnline = true;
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
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("setLANServing"), &OAIDefaultApi::setLANServingSignalFull,
      &OAIDefaultApi::setLANServingSignalErrorFull,
      [enabled](OAIDefaultApi *api) {
        OpenAPI::OAISetLANServingInput input;
        input.setEnabled(enabled);
        api->setLANServing(input);
      },
      [this, callback](const ApiCallResult &) {
        m_serverOnline = true;
        if (callback) {
          callback(true);
        }
      },
      [this, callback](const ApiCallResult &result) {
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false);
        }
      });
}

void WatchlistClient::fetchUntrackedMedia(
    std::function<void(bool, const QList<UntrackedMediaEntry> &)> callback) {
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("listUntrackedMedia"),
      &OAIDefaultApi::listUntrackedMediaSignalFull, &OAIDefaultApi::listUntrackedMediaSignalErrorFull,
      [](OAIDefaultApi *api) { api->listUntrackedMedia(); },
      [callback](const ApiCallResult &result,
                 const QList<OpenAPI::OAIUntrackedMediaEntry> &rows) {
        if (!isJsonArrayBody(result)) {
          callback(false, {});
          return;
        }
        QList<UntrackedMediaEntry> entries;
        entries.reserve(rows.size());
        for (const auto &row : rows) {
          entries.append({row.getPath(), row.getName(), row.getRoot(), row.isIsFile()});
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
  OpenAPI::OAIDefaultApi *api = m_gateway.makeApi(30'000);
  m_gateway.callStarted(operation);
  const auto settle = [this, api, operation, done](const ApiCallResult &result) {
    api->deleteLater();
    m_gateway.callFinished(operation);
    m_serverOnline = result.httpStatus > 0;
    done(!result.failed(), WatchlistGateway::describeFailure(operation, result));
  };
  connect(api, &OAIDefaultApi::runMaintenanceSignalFull, this,
          [settle](OpenAPI::OAIHttpRequestWorker *worker, const OpenAPI::OAIMaintenanceAccepted &) {
            settle(ApiCallResult::fromWorker(worker));
          });
  connect(api, &OAIDefaultApi::runMaintenanceSignalErrorFull, this,
          [settle](OpenAPI::OAIHttpRequestWorker *worker, QNetworkReply::NetworkError,
                   const QString &) { settle(ApiCallResult::fromWorker(worker)); });
  api->runMaintenance(cleanAction);
}
