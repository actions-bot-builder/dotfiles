#pragma once

#include "core/config.h"
#include "core/models.h"
#include "core/openlibraryclient.h"
#include "core/watchlistcache.h"
#include "watchlist/seriesgraphmodel.h"
#include "watchlist/watchlistgateway.h"
#include "watchlist/watchordermodels.h"
#include "watchlist/watchlistrevisionstream.h"
#include <QDateTime>
#include <QHash>
#include <QJsonObject>
#include <QTimer>
#include <QObject>
#include <QQueue>
#include <QSet>
#include <functional>
#include <utility>

namespace OpenAPI {
class OAIPatchItemInput;
}

/// What happened to an item mutation. Offline-tolerant: an unreachable
/// server parks the command in the durable outbox, unlike a refusal.
enum class MutationOutcome {
  Applied,
  Offline,
  Rejected,
};

/// Provider metadata for an item that is not in the watchlist yet, resolved by
/// the daemon so the app never talks to TVMaze or OMDb itself.
struct MetadataPreview {
  QString synopsis;
  QStringList genres;
  QString posterUrl;
  QString status;
  std::optional<quint32> totalUnits;
};

namespace WatchlistLAN {
/// WebDAV URL Dolphin can browse for a title served by another machine.
QString mediaUrl(const QString &address, int port, const QString &itemId);
}

struct UntrackedMediaEntry {
  QString path;
  QString name;
  QString root;
  bool isFile = false;
};

/// One playlist the daemon stores, with the watchlist ids it holds. A playlist
/// file is the only source of truth: the client keeps a copy so the details
/// panel and the row menus can answer without a round trip.
struct PlaylistEntry {
  QString name;
  QStringList itemIds;

  bool contains(const QString &id) const { return itemIds.contains(id, Qt::CaseInsensitive); }
};

class WatchlistClient : public QObject {
  Q_OBJECT
public:
  explicit WatchlistClient(const Config &config, QObject *parent = nullptr);
  WatchlistClient(const Config &config, const WatchlistCache::Store &pendingEditStore,
                  QObject *parent = nullptr);

  void setConfig(const Config &config);
  void enableEventStream();
  bool isEventStreamActive() const { return m_revisionStream.isRunning(); }

  bool isServerOnline() const { return m_serverOnline; }
  void fetchShows();
  void fetchUntrackedMedia(std::function<void(bool, const QList<UntrackedMediaEntry> &)> callback);
  /// Queues a daemon control action; the names are the contract's enum.
  void runMaintenance(const QString &action, std::function<void(bool, const ApiErrorInfo &)> done);
  void fetchShowsForRevision(const QString &revision);
  void loadCachedShows();
  void fetchCustomOrder(std::function<void(const QStringList &)> callback);
  void fetchIgnoredIds(std::function<void(const QSet<QString> &)> callback);
  /// The playlists the daemon stores; `callback` runs with the current copy
  /// even when the fetch failed, so a caller can always repaint.
  void fetchPlaylists(std::function<void(bool success)> callback = nullptr);
  QList<PlaylistEntry> cachedPlaylists() const { return m_cachedPlaylists; }
  /// Creates, deletes or edits one playlist and reloads the copy on success.
  void createPlaylist(const QString &name,
                      std::function<void(bool success, const QString &error)> completion = {});
  void deletePlaylist(const QString &name,
                      std::function<void(bool success, const QString &error)> completion = {});
  void setPlaylistMembership(const QString &name, const QStringList &ids, bool present,
                             std::function<void(bool success, const QString &error)> completion = {});
  void flushPendingCustomOrder();
  void flushPendingRequests(int timeoutMs = 5000);
  QList<MediaItem> cachedShows();
  WatchOrderRecord cachedWatchOrder(const QString &watchlistId) const;
  QString mainWatchlistIdFor(const QString &itemId) const;
  QList<WatchOrderRecord> cachedWatchOrders() const;
  /// A list fetch is in flight, so a single-record request would duplicate it.
  bool listFetchPending() const {
    return m_fetchInFlight || m_watchOrdersFetchInFlight || m_watchOrdersFetchQueued;
  }
  void fetchWatchOrders(std::function<void(bool)> callback = nullptr);
  void addShow(const QString &imdbId, const QString &title,
               std::optional<quint32> currentSeason = std::nullopt, bool isMovie = false,
               bool watched = false, const QString &notes = QString(),
               const QStringList &tags = QStringList(), bool isBacklog = false,
               bool isIgnored = false, const QString &type = QString(),
               const QString &creator = QString(), const QDateTime &watchedAt = QDateTime(),
               std::function<void(bool success, bool offline)> completion = {});
  /// `completion` distinguishes a daemon refusal from an unreachable daemon.
  /// Both keep the item in the cached list; the refusal rolls the add back,
  /// while the offline add stays queued and is replayed when the daemon answers
  /// again, so the caller may treat `offline` as accepted.
  void addItem(MediaItem item,
               std::function<void(bool success, bool offline, const QString &error)> completion = {});
  /// `completion` runs once, after the reply has settled. An unreachable
  /// daemon marks the cached row immediately and keeps the command in the
  /// outbox, so the delete still reaches the daemon after a restart.
  void deleteShow(const QString &imdbId, std::function<void(MutationOutcome)> completion = {});
  void restoreShow(const QString &imdbId, std::function<void(MutationOutcome)> completion = {});
  void markWatched(const QString &imdbId, std::optional<quint32> season = std::nullopt,
                   bool completed = true);
  void setItemProgress(const MediaItem &item, quint32 progress);
  void setItemCompleted(const MediaItem &item, bool completed);
  void setItemStatus(const QString &id, const QString &status);
  void setWatchedSeason(const QString &imdbId, std::optional<quint32> season,
                        std::optional<quint32> totalUnits = std::nullopt);
  void toggleMovieWatched(const QString &imdbId);
  void updateNotes(const QString &imdbId, const QString &notes);
  void updateTitle(const QString &imdbId, const QString &title);
  void updateTags(const QString &imdbId, const QStringList &tags);
  void setBacklog(const QString &imdbId, bool backlog);
  /// This host's view of a shared title. The daemon stores them beside the
  /// watchlist; the client only shows the values a response carried back.
  void setItemCollection(const QString &imdbId, const QString &collection);
  void setItemPosterStatus(const QString &imdbId, const QString &posterStatus);
  void setItemKindleIgnored(const QString &imdbId, bool ignored);
  void setTrackNextSeason(const QString &imdbId, bool track);
  void setIgnored(const QString &imdbId, bool ignored);
  void fullyIgnoreShow(const QString &imdbId);
  /// Removes the item from both the active list and the trash, and clears the
  /// ignored tombstone so a later add starts from scratch.
  void permanentlyDeleteShow(const QString &imdbId,
                             std::function<void(MutationOutcome)> completion = {});
  void
  refreshShowMetadata(const QString &imdbId,
                      std::function<void(bool success, const MediaItem &show)> callback = nullptr);
  void refreshTvmaze(const QString &imdbId);
  /// Asks the daemon to scan every show matching the TVMaze heuristics in one
  /// request; `updatedCount` counts the series whose metadata changed.
  void batchUpdateShows(bool force, bool includeEnded, bool includeFuture,
                        std::function<void(bool success, int updatedCount)> callback = nullptr);
  /// Asks the daemon how many tracked series the next scan would refresh; the
  /// dialog shows these counts instead of re-deriving the daemon's heuristics.
  void batchUpdatePreview(
      bool force, bool includeEnded, bool includeFuture,
      std::function<void(bool success, int trackedCount, int selectedCount)> callback);
  void
  fetchMetadataPreview(const QString &imdbId, bool isMovie,
                       std::function<void(bool success, const MetadataPreview &preview)> callback);
  void checkSingleShowTvmaze(
      const QString &imdbId,
      std::function<void(bool success, const MediaItem &show)> callback = nullptr);
  void ensureSynopsis(const QString &imdbId);
  void ensureMovieSynopsis(const QString &imdbId, bool force = false);
  void
  searchGames(const QString &query,
              std::function<void(bool success, const QList<GameSearchResult> &results)> callback);
  /// IMDb suggestion titles, resolved by the daemon rather than the app.
  void searchImdb(const QString &query,
                  std::function<void(bool success, const QList<ImdbSearchResult> &results)>
                      callback);
  /// The poster URL IMDb knows for a title; the app downloads the bytes.
  void imdbPosterUrl(const QString &imdbId, const QString &title,
                     std::function<void(bool success, const QString &imageUrl)> callback);
  /// OpenLibrary lookups, also owned by the daemon. `error` carries the reason
  /// when the daemon or the catalogue refused the query.
  void searchBooks(const QString &query, OpenLibraryClient::Reply callback);
  OpenLibraryClient::Searcher bookSearcher();
  void searchSeriesGraphShows(
      const QString &query,
      std::function<void(bool success, const QList<SeriesGraphSearchResult> &results,
                         const CommonUi::ApiErrorInfo &error)> callback);
  void fetchSeriesGraph(
      const QString &title, const QString &imdbId, qint64 showId, const QString &watchlistId,
      const QString &animeTitle, quint64 anilistId, quint32 watchedSeasons,
      std::function<void(bool success, const SeriesGraphSeries &series,
                         const CommonUi::ApiErrorInfo &error)> callback);
  qint64 cachedSeriesGraphOverride(const QString &watchlistId) const;
  void fetchSeriesGraphOverrides(std::function<void(bool)> callback = nullptr);
  void setSeriesGraphOverride(const QString &watchlistId, qint64 showId,
                              std::function<void(bool)> callback = nullptr);
  void clearSeriesGraphOverride(const QString &watchlistId,
                                std::function<void(bool)> callback = nullptr);
  void syncCalendar(std::function<void(bool success, bool deferred)> callback = nullptr);
  /// AniList-backed lookups. The daemon owns the AniList client, so these are
  /// plain OpenAPI calls and never reach the AniList GraphQL endpoint.
  void searchReadingMedia(
      const QString &query, bool lightNovel,
      std::function<void(bool success, const QList<AniListMediaSearchResult> &results)> callback);
  /// `anilistId` skips the daemon's AniList title search when the show's entry
  /// is already known; pass 0 to resolve by title.
  void fetchRecommendations(
      const QString &title, qint64 anilistId,
      std::function<void(bool success, const QList<AniListRecommendation> &results)> callback);
  /// Reads cached relations; a missing entry is fetched by the daemon.
  void fetchRelatedTitles(
      const QString &imdbId,
      std::function<void(bool success, const QList<RelatedTitle> &results,
                         const CommonUi::ApiErrorInfo &error)> callback);
  /// The last answer for this title, painted while the daemon refreshes.
  QList<RelatedTitle> cachedRelatedTitles(const QString &imdbId) const;
  bool hasCachedRelatedTitles(const QString &imdbId) const;
  /// The daemon's recent-release feed, newest first.
  void fetchRelatedItems(std::function<void(bool success, const QList<RelatedItem> &items)> callback);
  /// Stores the user's medium override ("movie" or "tv"). The daemon drops
  /// the provider fields the other medium owned, and the next details refresh
  /// repaints from that corrected item.
  void setItemType(const QString &imdbId, const QString &type);
  /// Keeps a related title out of the daemon's release feed, by title id.
  /// The daemon persists the choice; it stays in force across restarts.
  void hideRelatedItem(const QString &imdbId,
                       std::function<void(bool success)> callback = nullptr);
  /// AniList's airing schedule for an anime, resolved by AniList id when given
  /// and by title otherwise. A finished show answers with an empty schedule;
  /// `success` is false only when the daemon cannot resolve the title or reach
  /// AniList.
  void fetchAnimeAiring(
      const QString &title, quint64 anilistId,
      std::function<void(bool success, const AniListAiringSchedule &schedule)> callback);
  /// `force` re-fetches the franchise from AniList instead of returning the
  /// stored record the daemon already has.
  void fetchWatchOrder(const QString &title, const QString &watchlistId, bool force,
                       std::function<void(bool success, const WatchOrderRecord &record)> callback);
  void patchWatchOrder(const QString &watchlistId, quint64 entryId, const QString &field,
                       const QString &value, bool clear,
                       std::function<void(bool success, const WatchOrderRecord &record)> callback = {});
  void setWatchOrderEntryWatched(
      const QString &watchlistId, quint64 entryId, bool watched,
      std::function<void(bool success, const WatchOrderRecord &record)> callback = {});
  /// Refreshes one title record; reports the cached record when offline.
  void refreshWatchOrder(const MediaItem &item,
                         std::function<void(bool success, const WatchOrderRecord &record)>
                             callback = nullptr);
  /// Runs the daemon's throttled bulk watch-order check. Prefer this over
  /// refreshing every anime individually: the daemon paces AniList requests.
  void checkAnimeWatchOrders(
      bool force,
      std::function<void(bool success, int updatedCount, const QStringList &failures)>
          callback = nullptr);
  // Asks the other mytoolbox machines on the LAN to start/stop serving their
  // media; this machine keeps its own server off.
  void setLANServing(bool enabled, std::function<void(bool success)> callback = nullptr);

  QList<MediaItem> cachedActiveShows() const;
  QList<MediaItem> cachedTrash() const;
  QSet<QString> cachedIgnoredIds() const;
  QStringList cachedCustomOrder() const;
  void cacheShows(const QList<MediaItem> &shows);
  void cacheWatchOrderRecord(const WatchOrderRecord &record);
  /// Replaces the in-memory snapshot without writing the disk cache —
  /// persistence belongs to `fetchShows()` and local mutations.
  void setCachedShowsInMemory(const QList<MediaItem> &shows);
  bool updateCachedShow(const MediaItem &show);
  void setIgnoredIds(const QSet<QString> &ignored);
  void setCustomOrder(const QStringList &order);

signals:
  void showsLoaded(const QList<MediaItem> &shows);
  void itemAddCompleted(const QString &imdbId, bool success, bool offline, const QString &error);
  void showsFetchCompleted(const QString &revision, bool succeeded);
  void watchOrderUpdated(const QString &watchlistId, const WatchOrderRecord &record);
  /// The whole cache changed at once: re-read it a single time.
  void watchOrdersUpdated();
  void synopsisLoaded(const QString &imdbId, const QString &synopsis);
  void playlistsUpdated();
  void requestFailed(const ApiErrorInfo &error);

private:
  using ItemMutator = std::function<void(MediaItem &)>;
  enum class RefreshPolicy { Never, OnSuccess, Always };

  /// Shared shape for offline-tolerant item mutations: in-memory update,
  /// request, m_serverOnline flip, disk-cache reconcile when the request fails.
  struct Mutation {
    std::function<void(std::function<void(const ApiCallResult &)>)> send;
    /// Updates the cached row optimistically or on a retryable failure.
    ItemMutator cachedFallback;
    bool fallbackIncludesTrashed = true;
    /// The cached row takes the value as soon as the command is queued, before
    /// the daemon has answered.
    bool applyCachedNow = false;
    /// A lifecycle command changes the row itself, so the list repaints as soon
    /// as it is queued. A field edit does not: its details panel already shows
    /// the value, and rebuilding the list mid-edit would disturb the editor.
    bool repaintCachedValue = false;
    RefreshPolicy refresh = RefreshPolicy::OnSuccess;
    /// Undoes the optimistic change when the daemon refuses it (4xx). A refusal
    /// is final, so the cache must not keep a value the daemon never accepted.
    std::function<void()> rejectedRollback;
    /// Gets the raw result so a caller can describe a refusal; the outcome alone
    /// says nothing about why the daemon said no.
    std::function<void(MutationOutcome, const ApiCallResult &)> completion;
    /// Queued PATCH failures stay in the outbox. Their reconciliation fetch
    /// must not immediately replay a transient failure in a tight loop.
    bool suppressRefreshOnOffline = false;
    bool suppressRefreshOnOperationIdReuse = false;
  };

  bool applyToCachedShow(const QString &imdbId, const ItemMutator &mutator,
                         bool includeTrashed = true);
  MediaItem *findCachedShow(const QString &imdbId);
  const MediaItem *findCachedShow(const QString &imdbId) const;
  void mutateItem(const QString &imdbId, const Mutation &mutation);
  void patchItem(const QString &imdbId, const OpenAPI::OAIPatchItemInput &fields,
                 const ItemMutator &applyLocal, RefreshPolicy refresh, bool applyNow);
  void patchLocalItem(const QString &imdbId, OpenAPI::OAIPatchItemInput fields,
                      const ItemMutator &applyLocal);
  void requestSynopsis(const QString &imdbId);

  void applyWatchOrderRecord(const QString &key, const WatchOrderRecord &record);
  /// Stores one record without notifying; returns false when the key is empty.
  bool storeWatchOrderRecord(const QString &key, const WatchOrderRecord &record);
  void postProgress(const QString &id, std::optional<quint32> progress, bool completed);
  void savePendingCustomOrder();
  /// Adds a queued create to the list before the daemon answers, reusing the
  /// trashed row's add date and local path when the id comes back from the
  /// trash.
  void applyOptimisticAdd(const MediaItem &item);
  bool persistPendingCustomOrder();
  /// The outbox entry a caller queues before sending: a fresh operation id, the
  /// resolved destination, and the item-shaped delta that both the cached list
  /// and the replayed request are built from.
  WatchlistCache::PendingItemEdit newPendingItemEdit(WatchlistCache::PendingItemOp op,
                                                     const QString &itemId,
                                                     const QJsonObject &fields) const;
  /// Persists the command and hands its callbacks to the replay loop, which is
  /// also the first send: nothing reaches the daemon except through the outbox,
  /// so a crash between the two cannot lose the change.
  bool queueItemEdit(const WatchlistCache::PendingItemEdit &edit, const Mutation &mutation);
  bool hasPendingCreateFor(const QString &itemId) const;
  /// The request an outbox entry replays.
  std::function<void(std::function<void(const ApiCallResult &)>)>
  itemEditSender(const WatchlistCache::PendingItemEdit &edit);
  /// Reads the outbox once at construction; a malformed file is left alone and
  /// blocks new queued commands until it is fixed.
  void loadPendingItemEdits();
  bool rememberPendingItemEdit(const WatchlistCache::PendingItemEdit &edit);
  void forgetPendingItemEdit(const QString &operationId);
  /// Drops the queued commands a destructive request for the same id supersedes,
  /// so a replay cannot recreate or edit the row after the user erased it.
  void dropPendingItemEditsFor(const QString &itemId);
  void applyPendingItemEdits(QList<MediaItem> &items) const;
  void fetchShowsForPendingItemEdits();
  bool isReplayableItemEdit(const WatchlistCache::PendingItemEdit &edit,
                            const QString &destination) const;
  const WatchlistCache::PendingItemEdit *nextPendingItemEdit(const QString &itemId) const;
  void resendPendingItemEdits();
  void sendPendingItemEdit(const WatchlistCache::PendingItemEdit &edit);
  bool persistPendingItemEdits(const QList<WatchlistCache::PendingItemEdit> &edits) const;
  void reportPendingItemEditStorageFailure(const QString &message);
  void finishPendingItemEdit(const WatchlistCache::PendingItemEdit &edit, const ApiCallResult &result);
  void saveCachedShows() const;

  WatchlistGateway m_gateway;
  WatchlistRevisionStream m_revisionStream;
  bool m_serverOnline = false;
  /// An API transport failure is waiting for a successful reply.
  bool m_daemonUnreachable = false;
  QList<MediaItem> m_cachedShows;
  QHash<QString, WatchOrderRecord> m_cachedWatchOrders;
  // Keeps a bulk response from overwriting a newer mutation.
  quint64 m_watchOrderMutationSeq = 0;
  QHash<QString, quint64> m_watchOrderKeySeq;
  bool m_watchOrdersFetchInFlight = false;
  bool m_watchOrdersFetchQueued = false;
  QList<std::function<void(bool)>> m_pendingWatchOrdersCallbacks;
  QSet<QString> m_pendingSynopsisIds;
  QSet<QString> m_attemptedSynopsisIds;
  QHash<QString, QList<RelatedTitle>> m_relatedTitlesCache;
  QHash<QString, qint64> m_seriesGraphOverrides;
  QStringList m_cachedCustomOrder;
  QSet<QString> m_cachedIgnoredIds;
  QList<PlaylistEntry> m_cachedPlaylists;
  QTimer m_customOrderSaveTimer;
  QStringList m_pendingCustomOrder;
  /// Server this order belongs to; an order is never sent to another one.
  QString m_pendingCustomOrderDestination;
  /// Bumped per edit so a late reply clears only the send it belongs to.
  quint64 m_pendingCustomOrderGeneration = 0;
  bool m_hasPendingCustomOrder = false;
  bool m_customOrderSendInFlight = false;
  /// Queued item commands in FIFO order. A newer edit never changes the body
  /// under an operation ID whose request may already have reached the daemon.
  QList<WatchlistCache::PendingItemEdit> m_pendingItemEdits;
  /// Covers the synchronous optimistic repaint before its create reaches the outbox.
  QSet<QString> m_createQueueingIds;
  const WatchlistCache::Store *m_pendingItemEditStore = nullptr;
  QHash<QString, Mutation> m_pendingItemEditMutations;
  bool m_pendingItemEditsValid = true;
  QSet<QString> m_inFlightItemEditIds;
  QSet<QString> m_blockedPendingItemEditIds;
  QString m_lastAppliedRevision;
  QString m_pendingRevision;
  bool m_fetchInFlight = false;
  bool m_fetchQueued = false;
  /// Bumped by local cache edits so a stale in-flight snapshot cannot undo them.
  quint64 m_localMutationSeq = 0;
};
