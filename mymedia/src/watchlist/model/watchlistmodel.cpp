#include "watchlist/model/watchlistmodel.h"
#include "watchlist/model/watchlistmodelinternal.h"

#include <common-qt/reorder_mime.h>
#include <common-qt/theme.h>
#include <common-qt/model_utils.h>
#include "core/config.h"
#include <common-qt/perf_timer.h>
#include "rules/watchlistrule.h"
#include <common-qt/prelude.h>

using WatchlistModelInternal::recentlyWatchedTime;

namespace {

const WatchlistLANPeer *peerForHostname(const QList<WatchlistLANPeer> &peers,
                                       const QString &hostname) {
  const auto it = std::find_if(peers.cbegin(), peers.cend(), [&hostname](const WatchlistLANPeer &peer) {
    return peer.hostname.compare(hostname, Qt::CaseInsensitive) == 0;
  });
  return it == peers.cend() ? nullptr : &*it;
}

/// `localPath` is resolved from the marked folders rather than stored, so it has
/// no table member and is compared on its own.
bool sameItemFields(const MediaItem &a, const MediaItem &b) {
  return a.localPath == b.localPath && a.hasDerivedEvaluation == b.hasDerivedEvaluation &&
         a.derivedRuleId == b.derivedRuleId && a.derivedPriority == b.derivedPriority &&
         a.derivedSortRank == b.derivedSortRank && a.derivedBadgeText == b.derivedBadgeText &&
         a.derivedSubtitle == b.derivedSubtitle &&
         CommonUi::JsonMapping::equals(a, b, MediaItem::jsonFields());
}

}
static QString localFolderForItem(const MediaItem &item) {
  // `localPath` is resolved from the current marked-folder scan. Playback
  // history is retained after files are removed, so it cannot establish that
  // this title is still available locally.
  if (!item.localPath.isEmpty() && QDir::isAbsolutePath(item.localPath)) {
    return item.localPath;
  }
  return {};
}

static QDateTime modifiedTime(const MediaItem &show) {
  return show.updatedAt.isValid() ? show.updatedAt : show.addedAt;
}

static bool compareWatchlistShows(const MediaItem &a, const MediaItem &b, bool sortByAddedDate,
                                  bool sortByRecentlyWatched, bool sortByModifiedDate,
                                  const QHash<QString, QDateTime> &lastWatchedCache,
                                  const QHash<QString, bool> &hasLocalFolder,
                                  const QHash<QString, int> &customOrderMap,
                                  const QHash<QString, int> &priorities,
                                  const QHash<QString, int> &sortRanks) {
  if (a.isDeleted != b.isDeleted) {
    return !a.isDeleted;
  }

  if (a.isIgnored != b.isIgnored) {
    return !a.isIgnored;
  }

  if (!a.isIgnored && !b.isIgnored &&
      (sortByRecentlyWatched || sortByModifiedDate || sortByAddedDate)) {
    const auto timestampOf = [&](const MediaItem &item) {
      if (sortByRecentlyWatched) {
        return recentlyWatchedTime(item, lastWatchedCache);
      }
      return sortByModifiedDate ? modifiedTime(item) : item.addedAt;
    };
    const QDateTime timeA = timestampOf(a);
    const QDateTime timeB = timestampOf(b);
    if (timeA.isValid() != timeB.isValid()) {
      return timeA.isValid();
    }
    if (timeA != timeB) {
      return timeA > timeB;
    }
    return a.title.compare(b.title, Qt::CaseInsensitive) < 0;
  }

  const int pA = priorities.value(a.id.toLower(), 4);
  const int pB = priorities.value(b.id.toLower(), 4);
  if (pA != pB) {
    return pA < pB;
  }

  const int rankA = customOrderMap.value(a.id.toLower(), std::numeric_limits<int>::max());
  const int rankB = customOrderMap.value(b.id.toLower(), std::numeric_limits<int>::max());
  if (rankA != rankB) {
    return rankA < rankB;
  }

  // Same tier and neither title was dragged: a rule may ask to sit at a
  // specific spot inside it (WATCHING (Backlog) before WATCHING (stale) before
  // BACKLOG). Unranked rules keep 0, so tiers without an explicit rank order
  // exactly as they did before, and the user's own arrangement still wins.
  const int rA = sortRanks.value(a.id.toLower(), 0);
  const int rB = sortRanks.value(b.id.toLower(), 0);
  if (rA != rB) {
    return rA < rB;
  }

  const bool localA = hasLocalFolder.value(a.id.toLower());
  const bool localB = hasLocalFolder.value(b.id.toLower());
  if (localA != localB) {
    return localA;
  }

  if (a.addedAt.isValid() && b.addedAt.isValid() && a.addedAt != b.addedAt) {
    return a.addedAt > b.addedAt;
  }
  return a.title.compare(b.title, Qt::CaseInsensitive) < 0;
}

/// The proxy's source: a list of row counts, nothing more. Every role is
/// answered by WatchlistModel::roleData(), which reads the MediaItem of that
/// row, so the model carries no duplicated per-row state to keep in sync.
class WatchlistModel::SourceModel : public QAbstractListModel {
public:
  explicit SourceModel(WatchlistModel *owner) : QAbstractListModel(owner), m_owner(owner) {}

  int rowCount(const QModelIndex &parent = QModelIndex()) const override {
    return parent.isValid() ? 0 : static_cast<int>(m_owner->m_allShows.size());
  }

  QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_owner->m_allShows.size()) {
      return {};
    }
    return m_owner->roleData(m_owner->m_allShows.at(index.row()), role);
  }

  Qt::ItemFlags flags(const QModelIndex &index) const override {
    if (!index.isValid()) {
      return Qt::NoItemFlags;
    }
    return Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsDragEnabled;
  }

  void rebuild() {
    beginResetModel();
    endResetModel();
  }

private:
  WatchlistModel *m_owner = nullptr;
};

WatchlistModel::WatchlistModel(QObject *parent) : CommonUi::MultiTokenFilterProxyModel(parent) {
  m_source = new SourceModel(this);
  setSourceModel(m_source);
  setSearchRoles({Qt::DisplayRole});
  setRowPredicate([this](int row, const QModelIndex &, const QStringList &tokens) {
    return matchesFilter(row, tokens);
  });
  connect(&RuleEngine::instance(), &RuleEngine::rulesChanged, this, [this]() {
    invalidateEvaluationCache();
    sortShows();
    applyFilter();
  });
  m_relayoutTimer = new QTimer(this);
  m_relayoutTimer->setSingleShot(true);
  m_relayoutTimer->setInterval(150);
  connect(m_relayoutTimer, &QTimer::timeout, this, [this]() {
    if (m_allShows.isEmpty()) {
      return;
    }
    sortShows();
    applyFilter();
  });
}

WatchlistModel::~WatchlistModel() = default;

void WatchlistModel::reloadAllRows() { m_source->rebuild(); }

int WatchlistModel::categoryFor(const MediaItem &item) const {
  if (item.isDeleted) {
    return 100;
  }
  if (item.isIgnored) {
    return 90;
  }
  return evaluationFor(item).priority;
}

void WatchlistModel::sortShows() {
  CommonUi::PerfTimer timer("WatchlistModel::sortShows", "MYMEDIA_PERF");
  QHash<QString, int> priorities;
  QHash<QString, int> sortRanks;
  QHash<QString, bool> hasLocalFolder;
  const bool dateSortEnabled =
      m_sortByRecentlyWatched || m_sortByModifiedDate || m_sortByAddedDate;
  const bool hasIgnoredItems = std::any_of(m_allShows.cbegin(), m_allShows.cend(),
                                           [](const MediaItem &show) { return show.isIgnored; });
  const bool cacheLocalFolders = !dateSortEnabled || hasIgnoredItems;
  priorities.reserve(m_allShows.size());
  sortRanks.reserve(m_allShows.size());
  if (cacheLocalFolders) {
    hasLocalFolder.reserve(m_allShows.size());
  }
  for (const MediaItem &show : std::as_const(m_allShows)) {
    const RuleEngine::EvaluationResult &evaluation = evaluationFor(show);
    const QString id = show.id.toLower();
    priorities.insert(id, evaluation.priority);
    sortRanks.insert(id, evaluation.sortRank);
    if (cacheLocalFolders) {
      hasLocalFolder.insert(id, !localFolderForItem(show).isEmpty());
    }
  }
  std::sort(m_allShows.begin(), m_allShows.end(),
            [this, &priorities, &sortRanks, &hasLocalFolder](const MediaItem &a,
                                                             const MediaItem &b) {
              return compareWatchlistShows(a, b, m_sortByAddedDate, m_sortByRecentlyWatched,
                                           m_sortByModifiedDate, m_lastWatchedCache,
                                           hasLocalFolder, m_customOrderMap, priorities,
                                           sortRanks);
            });
  timer.detail("items", m_allShows.size());
}

int WatchlistModel::priorityFor(const MediaItem &item) const {
  return evaluationFor(item).priority;
}

const RuleEngine::EvaluationResult &WatchlistModel::evaluationFor(const MediaItem &item) const {
  const QString id = item.id.toLower();
  const auto found = m_evaluationCache.constFind(id);
  if (found != m_evaluationCache.constEnd()) {
    return found.value();
  }
  const auto localPlay = m_lastWatchedCache.constFind(id);
  const bool optimisticPlay = localPlay != m_lastWatchedCache.constEnd() &&
                              localPlay.value().isValid() &&
                              (!item.lastWatchedAt.isValid() || localPlay.value() > item.lastWatchedAt) &&
                              (!item.torrentLastWatchedAt.isValid() ||
                               localPlay.value() > item.torrentLastWatchedAt);
  if (!optimisticPlay) {
    if (auto derived = RuleEngine::instance().evaluateDerived(item)) {
      return m_evaluationCache.insert(id, *derived).value();
    }
  }
  return m_evaluationCache
      .insert(id, RuleEngine::instance().evaluate(item, WatchlistModelInternal::latestPlaybackTime(item, m_lastWatchedCache)))
      .value();
}

void WatchlistModel::invalidateEvaluationCache() {
  m_evaluationCache.clear();
  m_cachedPendingCount = -1;
}

void WatchlistModel::scheduleRelayout(int delayMs) {
  if (!m_relayoutTimer) {
    return;
  }
  m_relayoutTimer->start(std::max(0, delayMs));
}

void WatchlistModel::updateVisibleRows(const QSet<QString> &ids, const QVector<int> &roles) {
  if (ids.isEmpty()) {
    return;
  }
  for (int row = 0; row < rowCount(); ++row) {
    const MediaItem *itemPtr = showAt(row);
    if (!itemPtr)
      continue;
    const MediaItem &item = *itemPtr;
    if (!ids.contains(item.id.toLower())) {
      continue;
    }
    const QModelIndex idx = index(row, 0);
    emit dataChanged(idx, idx, roles);
  }
}

int WatchlistModel::indexOfShow(const QString &imdbId) const {
  for (int i = 0; i < m_allShows.size(); ++i) {
    if (m_allShows[i].id.compare(imdbId, Qt::CaseInsensitive) == 0) {
      return i;
    }
  }
  return -1;
}

const MediaItem *WatchlistModel::showById(const QString &imdbId) const {
  const int index = indexOfShow(imdbId);
  return index >= 0 ? &m_allShows[index] : nullptr;
}

MediaItem *WatchlistModel::mutableShowById(const QString &imdbId) {
  const int index = indexOfShow(imdbId);
  return index >= 0 ? &m_allShows[index] : nullptr;
}

std::optional<MediaItem> WatchlistModel::findShow(const QString &imdbId) const {
  const int index = indexOfShow(imdbId);
  if (index < 0) {
    return std::nullopt;
  }
  return m_allShows[index];
}

void WatchlistModel::rebuildCustomOrderFromShows() {
  m_customOrder.clear();
  m_customOrder.reserve(m_allShows.size());
  for (const MediaItem &s : m_allShows) {
    m_customOrder.append(s.id);
  }
}

void WatchlistModel::rebuildCustomOrderMap() {
  m_customOrderMap.clear();
  m_customOrderMap.reserve(m_customOrder.size());
  for (int i = 0; i < m_customOrder.size(); ++i) {
    m_customOrderMap.insert(m_customOrder[i].toLower(), i);
  }
}

void WatchlistModel::setCustomOrder(const QStringList &order) {
  m_customOrder = order;
  rebuildCustomOrderMap();
  if (!m_allShows.isEmpty()) {
    sortShows();
    applyFilter();
  }
}

QString WatchlistModel::localFolderFor(const MediaItem &item) const {
  return localFolderForItem(item);
}

void WatchlistModel::setMarkedFolders(const QStringList &folders) {
  if (m_markedFolders == folders) {
    return;
  }
  m_markedFolders = folders;
  if (!m_allShows.isEmpty()) {
    sortShows();
    applyFilter();
  }
}

bool WatchlistModel::showsEquivalent(const QList<MediaItem> &lhs,
                                     const QList<MediaItem> &rhs) const {
  if (lhs.size() != rhs.size()) {
    return false;
  }
  QHash<QString, const MediaItem *> byId;
  byId.reserve(rhs.size());
  for (const MediaItem &item : rhs) {
    byId.insert(item.id.toLower(), &item);
  }
  for (const MediaItem &item : lhs) {
    const auto found = byId.constFind(item.id.toLower());
    if (found == byId.constEnd() || !sameItemFields(item, *found.value())) {
      return false;
    }
  }
  return true;
}

void WatchlistModel::setShows(QList<MediaItem> shows) {
  CommonUi::PerfTimer timer("WatchlistModel::setShows", "MYMEDIA_PERF");
  QList<MediaItem> uniqueShows;
  uniqueShows.reserve(shows.size());
  QSet<QString> seenIds;
  for (const MediaItem &sourceShow : std::as_const(shows)) {
    const QString lowerId = sourceShow.id.toLower();
    if (lowerId.isEmpty() || seenIds.contains(lowerId)) {
      continue;
    }
    seenIds.insert(lowerId);
    MediaItem show = sourceShow;
    show.tags = normalizeTags(show.tags);
    uniqueShows.append(std::move(show));
  }
  timer.detail("items", uniqueShows.size());

  // Keep a recent local play visible until the daemon reports it back.
  for (const MediaItem &show : uniqueShows) {
    const QString id = show.id.toLower();
    const auto observed = m_lastWatchedCache.constFind(id);
    if (observed != m_lastWatchedCache.constEnd() &&
        (show.lastWatchedAt >= observed.value() || show.torrentLastWatchedAt >= observed.value())) {
      m_lastWatchedCache.remove(id);
      m_lastWatchedPathCache.remove(id);
    }
  }

  if (showsEquivalent(uniqueShows, m_allShows)) {
    timer.detail("skipped", true);
    return;
  }

  m_allShows = std::move(uniqueShows);
  m_allShows.squeeze();
  invalidateEvaluationCache();
  sortShows();
  applyFilter();
}

void WatchlistModel::setSortByAddedDate(bool enable) {
  if (m_sortByAddedDate != enable) {
    m_sortByAddedDate = enable;
    sortShows();
    applyFilter();
  }
}

void WatchlistModel::setSortByRecentlyWatched(bool enable) {
  if (m_sortByRecentlyWatched != enable) {
    m_sortByRecentlyWatched = enable;
    sortShows();
    applyFilter();
  }
}

void WatchlistModel::setSortByModifiedDate(bool enable) {
  if (m_sortByModifiedDate != enable) {
    m_sortByModifiedDate = enable;
    sortShows();
    applyFilter();
  }
}

void WatchlistModel::setCategoryFilter(int category) {
  const int clamped = std::clamp(category, 0, 3);
  if (m_categoryFilter != clamped) {
    m_categoryFilter = clamped;
    applyFilter();
  }
}

void WatchlistModel::setLanPeerState(const QList<WatchlistLANPeer> &peers, bool connectFailed) {
  m_currentLanPeers = peers;
  m_lanConnectFailed = connectFailed;
  QSet<QString> affectedIds;
  for (const MediaItem &s : m_allShows) {
    if (!s.remoteHosts.isEmpty()) {
      affectedIds.insert(s.id.toLower());
    }
  }
  updateVisibleRows(affectedIds, {RemoteAvailabilityRole, RemoteAvailabilityColorRole});
}

void WatchlistModel::setShowLocalOnly(bool show) {
  if (m_showLocalOnly != show) {
    m_showLocalOnly = show;
    applyFilter();
  }
}

void WatchlistModel::setPlaylistFilter(const QSet<QString> &matchingItemIds, bool enabled) {
  QSet<QString> normalizedIds;
  if (enabled) {
    for (const QString &id : matchingItemIds) {
      const QString clean = id.trimmed().toCaseFolded();
      if (!clean.isEmpty()) {
        normalizedIds.insert(clean);
      }
    }
  }
  if (m_playlistFilterEnabled == enabled && m_playlistFilterItemIds == normalizedIds) {
    return;
  }
  m_playlistFilterEnabled = enabled;
  m_playlistFilterItemIds = normalizedIds;
  applyFilter();
}

void WatchlistModel::mutateAndResort(const QString &imdbId,
                                     const std::function<void(MediaItem &)> &mutate) {
  if (MediaItem *s = mutableShowById(imdbId)) {
    mutate(*s);
    s->clearDerivedEvaluation();
  }
  invalidateEvaluationCache();
  sortShows();
  applyFilter();
}

void WatchlistModel::markSessionDeleted(const QString &imdbId) {
  m_sessionDeletedIds.insert(imdbId.trimmed().toLower());
  mutateAndResort(imdbId.trimmed(), [](MediaItem &s) { s.isDeleted = true; });
}

void WatchlistModel::clearSessionDeleted(const QString &imdbId) {
  m_sessionDeletedIds.remove(imdbId.trimmed().toLower());
  mutateAndResort(imdbId.trimmed(), [](MediaItem &s) { s.isDeleted = false; });
}

bool WatchlistModel::isSessionDeleted(const QString &imdbId) const {
  return m_sessionDeletedIds.contains(imdbId.trimmed().toLower());
}

void WatchlistModel::setBacklog(const QString &imdbId, bool backlog) {
  mutateAndResort(imdbId, [backlog](MediaItem &s) { s.isBacklog = backlog; });
}

void WatchlistModel::setTrackNextSeason(const QString &imdbId, bool track) {
  mutateAndResort(imdbId, [track](MediaItem &s) { s.trackNextSeason = track; });
}

void WatchlistModel::setProgress(const QString &imdbId, std::optional<quint32> progress,
                                 bool completed) {
  mutateAndResort(imdbId, [progress, completed](MediaItem &s) {
    s.progress = (progress.has_value() && progress.value() > 0) ? progress : std::nullopt;
    const bool done =
        completed || (s.totalUnits.has_value() && s.totalUnits.value() > 0 &&
                      s.progress.has_value() && s.progress.value() >= s.totalUnits.value());
    s.completedAt = done ? QDateTime::currentDateTimeUtc() : QDateTime();
  });
}

void WatchlistModel::setStatus(const QString &imdbId, const QString &status) {
  mutateAndResort(imdbId, [status](MediaItem &s) { s.status = status.trimmed(); });
}

void WatchlistModel::setIgnored(const QString &imdbId, bool ignored) {
  mutateAndResort(imdbId, [ignored](MediaItem &s) { s.isIgnored = ignored; });
}

void WatchlistModel::updateNotes(const QString &imdbId, const QString &notes) {
  if (MediaItem *s = mutableShowById(imdbId)) {
    s->notes = notes;
    s->clearDerivedEvaluation();
  }
  invalidateEvaluationCache();
  updateVisibleRows({imdbId.trimmed().toLower()}, {NotesRole});
}

void WatchlistModel::updateSynopsis(const QString &imdbId, const QString &synopsis) {
  if (MediaItem *s = mutableShowById(imdbId)) {
    s->synopsis = synopsis;
    s->clearDerivedEvaluation();
  }
  invalidateEvaluationCache();
  updateVisibleRows({imdbId.trimmed().toLower()}, {SynopsisRole});
}

void WatchlistModel::updateTags(const QString &imdbId, const QStringList &tags) {
  if (MediaItem *s = mutableShowById(imdbId)) {
    s->tags = tags;
    s->clearDerivedEvaluation();
  }
  invalidateEvaluationCache();
  if (!m_tagFilters.isEmpty() || m_filterNoTags) {
    applyFilter();
    return;
  }
  updateVisibleRows({imdbId.trimmed().toLower()}, {TagsRole});
}

const MediaItem *WatchlistModel::showAt(int row) const {
  if (row < 0 || row >= rowCount()) {
    return nullptr;
  }
  const int allIndex = mapToSource(index(row, 0)).row();
  if (allIndex < 0 || allIndex >= m_allShows.size()) {
    return nullptr;
  }
  return &m_allShows[allIndex];
}

QSet<QString> WatchlistModel::allImdbIds() const {
  QSet<QString> ids;
  for (const auto &s : m_allShows) {
    if (!s.id.isEmpty()) {
      ids.insert(s.id.toLower());
    }
  }
  return ids;
}

QVariant WatchlistModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid()) {
    return {};
  }

  const MediaItem *s = showAt(index.row());
  if (!s) {
    return {};
  }

  return roleData(*s, role);
}

QVariant WatchlistModel::dataForSourceRow(int sourceRow, int role) const {
  if (sourceRow < 0 || sourceRow >= m_allShows.size()) {
    return {};
  }
  return roleData(m_allShows[sourceRow], role);
}

QVariant WatchlistModel::roleData(const MediaItem &item, int role) const {
  const MediaItem *s = &item;

  switch (role) {
  case Qt::DisplayRole:
  case TitleRole:
    return s->title;
  case TypeRole:
    return s->type;
  case CreatorRole:
    return s->creator;
  case ProgressRole:
  case LastWatchedSeasonRole:
    return s->progress.has_value() ? QVariant(s->progress.value()) : QVariant();
  case TotalUnitsRole:
  case LatestSeasonRole:
    return s->totalUnits.has_value() ? QVariant(s->totalUnits.value()) : QVariant();
  case UnitNameRole:
    return s->unitNameOrDefault();
  case ImdbIdRole:
    return s->id;
  case NextAirDateRole:
    return s->nextReleaseDate;
  case StatusRole:
    return s->status;
  case HasNewSeasonRole:
    return s->hasNewSeason();
  case PriorityRole:
    return evaluationFor(*s).priority;
  case LocalFolderRole:
    return localFolderFor(*s);
  case IsMovieRole:
    return s->isMovie();
  case NotesRole:
    return s->notes;
  case IsBacklogRole:
    return s->isBacklog;
  case IsIgnoredRole:
    return s->isIgnored;
  case TrackNextSeasonRole:
    return s->trackNextSeason;
  case PremiereStartedRole:
    return s->premiereHasStarted();
  case PremiereSeasonRole:
    return static_cast<int>(s->premiereSeasonForDisplay());
  case EvaluationSubtitleRole:
    return evaluationFor(*s).subtitle;
  case EvaluationBadgeRole:
    return evaluationFor(*s).badgeText;
  case EvaluationBadgeColorRole:
    return evaluationFor(*s).badgeColor;
  case EvaluationStripeColorRole:
    return evaluationFor(*s).stripeColor;
  case RemoteAvailabilityRole: {
    if (!localFolderFor(*s).isEmpty()) {
      return QString();
    }
    const QStringList hosts = s->remoteHosts;
    if (hosts.isEmpty()) {
      return QString();
    }

    QStringList parts;
    for (const QString &host : hosts) {
      const WatchlistLANPeer *peer = peerForHostname(m_currentLanPeers, host);
      if (!peer) {
        parts.append(QStringLiteral("%1 peer unavailable").arg(host));
      } else if (peer->serving) {
        parts.append(QStringLiteral("Serving from %1").arg(peer->hostname));
      } else if (m_lanConnectFailed) {
        parts.append(QStringLiteral("Failed connecting to %1").arg(peer->hostname));
      } else {
        parts.append(QStringLiteral("Available at %1").arg(peer->hostname));
      }
    }
    return parts.join(QStringLiteral(", "));
  }
  case RemoteAvailabilityColorRole: {
    if (!localFolderFor(*s).isEmpty()) {
      return QVariant();
    }
    const QStringList hosts = s->remoteHosts;
    if (hosts.isEmpty()) {
      return QVariant();
    }
    bool anyServing = false;
    bool anyFailed = false;
    bool anyUnavailable = false;
    for (const QString &host : hosts) {
      const WatchlistLANPeer *peer = peerForHostname(m_currentLanPeers, host);
      if (!peer) {
        anyUnavailable = true;
      } else if (peer->serving) {
        anyServing = true;
      } else if (m_lanConnectFailed) {
        anyFailed = true;
      }
    }
    if (anyFailed) {
      return QVariant::fromValue(CommonUi::themeColor(CommonUi::ColorRole::ErrorText));
    }
    if (anyServing) {
      return QVariant::fromValue(CommonUi::themeColor(CommonUi::ColorRole::Teal));
    }
    if (anyUnavailable) {
      return QVariant::fromValue(CommonUi::themeColor(CommonUi::ColorRole::DimText));
    }
    return QVariant::fromValue(CommonUi::themeColor(CommonUi::ColorRole::PrimaryText));
  }
  case AvailableAnywhereRole:
    return isAvailableAnywhere(*s);
  case LastWatchedAtRole:
    return recentlyWatchedTime(*s, m_lastWatchedCache);
  case SynopsisRole:
    return s->synopsis;
  case TagsRole:
    return s->tags;
  case IsDeletedRole:
    return s->isDeleted || isSessionDeleted(s->id);
  case CollectionRole:
    return s->collection;
  case LastReadAtRole:
    return s->lastReadAt();
  case UpToDateRole:
    return isUpToDate(*s);
  default:
    return {};
  }
}

LatestWatchedModel::LatestWatchedModel(WatchlistModel *watchlist, QObject *parent)
    : QSortFilterProxyModel(parent), m_watchlist(watchlist) {
  setDynamicSortFilter(true);
  setSourceModel(watchlist->sourceModel());
  sort(0, Qt::AscendingOrder);
  connect(watchlist, &QAbstractItemModel::dataChanged, this,
          [this](const QModelIndex &, const QModelIndex &, const QVector<int> &roles) {
            if (rowCount() > 0) {
              emit dataChanged(index(0, 0), index(rowCount() - 1, 0), roles);
            }
            if (roles.isEmpty() || roles.contains(WatchlistModel::LastWatchedAtRole) ||
                roles.contains(WatchlistModel::LastReadAtRole) ||
                roles.contains(WatchlistModel::IsIgnoredRole) ||
                roles.contains(WatchlistModel::IsDeletedRole)) {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
              beginFilterChange();
              endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
              invalidateFilter();
#endif
              sort(0, Qt::AscendingOrder);
            }
          });
}

void LatestWatchedModel::refresh() {
#if QT_VERSION >= QT_VERSION_CHECK(6, 10, 0)
  beginFilterChange();
  endFilterChange(QSortFilterProxyModel::Direction::Rows);
#else
  invalidateFilter();
#endif
  sort(0, Qt::AscendingOrder);
  if (rowCount() > 0) {
    emit dataChanged(index(0, 0), index(rowCount() - 1, 0));
  }
}

QVariant LatestWatchedModel::data(const QModelIndex &index, int role) const {
  if (!index.isValid() || !m_watchlist) {
    return {};
  }
  return m_watchlist->dataForSourceRow(mapToSource(index).row(), role);
}

bool LatestWatchedModel::filterAcceptsRow(int sourceRow, const QModelIndex &) const {
  if (!m_watchlist) {
    return false;
  }
  const bool reading = m_watchlist->categoryFilter() == 2;
  if (reading) {
    const QString type = m_watchlist->dataForSourceRow(sourceRow, WatchlistModel::TypeRole)
                             .toString();
    if (!MediaItem::isReadingType(type)) {
      return false;
    }
    if (!m_watchlist->dataForSourceRow(sourceRow, WatchlistModel::LastReadAtRole)
             .toDateTime()
             .isValid()) {
      return false;
    }
  } else if (!m_watchlist->dataForSourceRow(sourceRow, WatchlistModel::LastWatchedAtRole)
                  .toDateTime()
                  .isValid()) {
    return false;
  }
  if (m_watchlist->dataForSourceRow(sourceRow, WatchlistModel::IsDeletedRole).toBool()) {
    return false;
  }
  return !m_watchlist->dataForSourceRow(sourceRow, WatchlistModel::IsIgnoredRole).toBool();
}

bool LatestWatchedModel::lessThan(const QModelIndex &left, const QModelIndex &right) const {
  if (!m_watchlist) {
    return false;
  }
  const auto momentOf = [this](const QModelIndex &index) {
    const int role = m_watchlist->categoryFilter() == 2 ? WatchlistModel::LastReadAtRole
                                                        : WatchlistModel::LastWatchedAtRole;
    return m_watchlist->dataForSourceRow(index.row(), role).toDateTime();
  };
  const QDateTime leftAt = momentOf(left);
  const QDateTime rightAt = momentOf(right);
  if (leftAt != rightAt) {
    return leftAt > rightAt;
  }
  const QString leftTitle =
      m_watchlist->dataForSourceRow(left.row(), WatchlistModel::TitleRole).toString();
  const QString rightTitle =
      m_watchlist->dataForSourceRow(right.row(), WatchlistModel::TitleRole).toString();
  return leftTitle.compare(rightTitle, Qt::CaseInsensitive) < 0;
}
