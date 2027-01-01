#pragma once

#include "core/models.h"
#include "rules/watchlistrule.h"
#include "watchorder/watchordermodels.h"
#include <common-qt/multi_token_filter_proxy_model.h>
#include <QAbstractListModel>
#include <QHash>
#include <QList>
#include <QMimeData>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVector>
#include <functional>
#include <limits>
#include <optional>


// Watchlist item and latest-watched models.

class WatchlistModel : public CommonUi::MultiTokenFilterProxyModel {
  Q_OBJECT
public:
  static constexpr const char *kNoTagsFilter = "NO TAGS";

  enum Roles {
    ImdbIdRole = Qt::UserRole + 1,
    TitleRole,
    LastWatchedSeasonRole,
    LatestSeasonRole,
    NextAirDateRole,
    StatusRole,
    HasNewSeasonRole,
    PriorityRole,
    LocalFolderRole,
    IsMovieRole,
    NotesRole,
    IsBacklogRole,
    IsIgnoredRole,
    TrackNextSeasonRole,
    PremiereStartedRole,
    PremiereSeasonRole,
    EvaluationSubtitleRole,
    EvaluationBadgeRole,
    EvaluationBadgeColorRole,
    EvaluationStripeColorRole,
    SynopsisRole,
    TypeRole,
    CreatorRole,
    ProgressRole,
    TotalUnitsRole,
    UnitNameRole,
    RemoteAvailabilityRole,
    AvailableAnywhereRole,
    LastWatchedAtRole,
    IsDeletedRole = Qt::UserRole + 30,
    /// Collection the item was filed into, from the local library state.
    CollectionRole = Qt::UserRole + 31,
    /// KOReader's last read date for the item, invalid when never read there.
    LastReadAtRole = Qt::UserRole + 32,
    /// The rule engine evaluated the item as "Up to date": nothing is pending.
    UpToDateRole = Qt::UserRole + 33,
    /// Theme ink for the remote availability text painted on a card.
    RemoteAvailabilityColorRole = Qt::UserRole + 34,
    /// The item's personal tags.
    TagsRole = Qt::UserRole + 35
  };

  explicit WatchlistModel(QObject *parent = nullptr);
  ~WatchlistModel() override;

  void setShows(QList<MediaItem> shows);
  void updateNotes(const QString &imdbId, const QString &notes);
  void updateSynopsis(const QString &imdbId, const QString &synopsis);
  void updateTags(const QString &imdbId, const QStringList &tags);
  void setBacklog(const QString &imdbId, bool backlog);
  void setIgnored(const QString &imdbId, bool ignored);
  void setTrackNextSeason(const QString &imdbId, bool track);
  void setProgress(const QString &imdbId, std::optional<quint32> progress, bool completed);
  void setStatus(const QString &imdbId, const QString &status);
  void setFilter(const QString &query, const QStringList &tagFilters);
  void setFilter(const QString &query, const QString &tagFilter = QString());
  /// Restricts rows to ids in the selected playlists. An enabled empty set
  /// intentionally matches no rows (for a selected empty playlist).
  void setPlaylistFilter(const QSet<QString> &matchingItemIds, bool enabled);


  void setCustomOrder(const QStringList &order);
  QStringList customOrder() const { return m_customOrder; }
  bool reorderShow(const QString &draggedId, int targetRow);
  bool reorderShowToFirst(const QString &imdbId);

  void setSortByAddedDate(bool enable);
  bool sortByAddedDate() const { return m_sortByAddedDate; }
  void setSortByRecentlyWatched(bool enable);
  bool sortByRecentlyWatched() const { return m_sortByRecentlyWatched; }
  void setSortByModifiedDate(bool enable);
  bool sortByModifiedDate() const { return m_sortByModifiedDate; }
  bool isCustomOrderEditable() const {
    return !m_sortByAddedDate && !m_sortByRecentlyWatched && !m_sortByModifiedDate;
  }

  void setLanPeerState(const QList<WatchlistLANPeer> &peers, bool connectFailed);
  QList<WatchlistLANPeer> currentLanPeers() const { return m_currentLanPeers; }

  void setShowLocalOnly(bool show);
  bool showLocalOnly() const { return m_showLocalOnly; }

  void setShowAvailableAnywhere(bool enable);
  bool showAvailableAnywhere() const { return m_showAvailableAnywhere; }

  QStringList remoteAvailableHosts(const QString &id) const;
  bool isAvailableRemotely(const QString &id) const;
  bool isAvailableAnywhere(const MediaItem &s) const;
  /// Directory supplied by the daemon's current marked-folder scan, if present.
  QString localFolderFor(const MediaItem &item) const;
  /// Roots from media settings used to resolve playback history actions.
  void setMarkedFolders(const QStringList &folders);
  QStringList markedFolders() const { return m_markedFolders; }


  QString lastWatchedPath(const QString &imdbId) const;
  bool lastPlaybackIsTorrent(const QString &imdbId) const;
  QString lastTorrentPath(const QString &imdbId) const;
  QString lastTorrentSource(const QString &imdbId) const;
  QString lastTorrentHash(const QString &imdbId) const;
  std::optional<qint64> lastTorrentFileID(const QString &imdbId) const;
  std::optional<double> lastTorrentPosition(const QString &imdbId) const;
  std::optional<double> lastWatchedPosition(const QString &imdbId, const QString &path) const;
  void notePlayed(const QString &imdbId, const QString &path);

  void setCategoryFilter(int category);
  int categoryFilter() const { return m_categoryFilter; }

  /// Plain search over the title, plus the `title:`, `notes:`, `all:` and
  /// `related:` field prefixes. `all:` widens the search to id, creator and
  /// notes; `relatedTitles` are the titles of the item's watch order rows and a
  /// `related:` term matches only those.
  static bool matchesSearch(const MediaItem &s, const QString &query,
                            const QStringList &relatedTitles = QStringList());
  bool matchesSearchQuery(const MediaItem &s) const;
  static bool matchesCategory(const MediaItem &s, int category);
  bool matchesItem(const MediaItem &s) const;
  bool isRecentlyWatched(const MediaItem &s) const;
  /// The same priority the list delegate paints, including daemon-derived rules.
  int priorityFor(const MediaItem &item) const;
  /// True when the item's matching rule is the "Up to date" catch-all tier.
  bool isUpToDate(const MediaItem &s) const;

  void markSessionDeleted(const QString &imdbId);
  void clearSessionDeleted(const QString &imdbId);
  bool isSessionDeleted(const QString &imdbId) const;
  bool hasSessionDeletedItems() const { return !m_sessionDeletedIds.isEmpty(); }

  Qt::ItemFlags flags(const QModelIndex &index) const override;
  Qt::DropActions supportedDropActions() const override;
  QStringList mimeTypes() const override;
  QMimeData *mimeData(const QModelIndexList &indexes) const override;
  bool canDropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column,
                       const QModelIndex &parent) const override;
  bool dropMimeData(const QMimeData *data, Qt::DropAction action, int row, int column,
                    const QModelIndex &parent) override;
  bool removeRows(int row, int count, const QModelIndex &parent = QModelIndex()) override;
  bool moveRows(const QModelIndex &sourceParent, int sourceRow, int count,
                const QModelIndex &destinationParent, int destinationChild) override;

  QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;
  /// Role data for one row of the unfiltered store (sourceModel()). Views that
  /// apply their own row filtering read through this instead of this proxy's
  /// rows, which carry the watchlist tab's search/category filters.
  QVariant dataForSourceRow(int sourceRow, int role) const;

  const MediaItem *showAt(int row) const;
  /// Valid only until the next reload, sort or filter. No mutable overload:
  /// callers use the ID-keyed setters or findShow()'s copy.
  const MediaItem *showById(const QString &imdbId) const;
  /// A copy of the show, for callers that will open a dialog, wait for a
  /// callback, or mutate the model before they are done with it. The pointers
  /// above point into the model's storage and are invalidated by any reload,
  /// sort or filter.
  [[nodiscard]] std::optional<MediaItem> findShow(const QString &imdbId) const;
  const MediaItem *itemAt(int row) const { return showAt(row); }
  QList<MediaItem> allShows() const { return m_allShows; }
  /// Returns the stored list by reference. Do not retain it across model updates.
  const QList<MediaItem> &allShowsRef() const { return m_allShows; }
  void setWatchOrderRecords(const QList<WatchOrderRecord> &records);
  void setWatchOrderRecordsById(const QHash<QString, WatchOrderRecord> &records);
  QStringList localMediaTitles() const;
  QStringList matchedTitles() const;
  int matchedCount() const { return rowCount(); }
  QSet<QString> allImdbIds() const;
  int totalCount() const { return m_allShows.size(); }
  int pendingCount() const;

signals:
  void customOrderChanged(const QStringList &order);

private:
  void reloadAllRows();
  void applyFilter();
  bool matchesFilter(int sourceRow, const QStringList &tokens) const;
  /// Whitespace-delimited terms, split into the plain title haystack and the
  /// `title:`, `notes:`, `all:` and `related:` field constraints.
  struct SearchQuery {
    QStringList plainTerms;
    QStringList titleTerms;
    QStringList notesTerms;
    QStringList relatedTerms;
    /// `all:` — title, id, creator and the personal notes.
    QStringList allTerms;

    bool isEmpty() const {
      return plainTerms.isEmpty() && titleTerms.isEmpty() && notesTerms.isEmpty() &&
             relatedTerms.isEmpty() && allTerms.isEmpty();
    }
  };
  static SearchQuery parseSearchQuery(const QString &query);
  static bool matchesParsedQuery(const MediaItem &s, const SearchQuery &query,
                                 const QStringList &relatedTitles);
  QStringList relatedTitlesFor(const MediaItem &item) const;
  void sortShows();
  void rebuildCustomOrderMap();
  void rebuildCustomOrderFromShows();
  void invalidateEvaluationCache();
  void scheduleRelayout(int delayMs = 150);
  void updateVisibleRows(const QSet<QString> &ids, const QVector<int> &roles);
  bool showsEquivalent(const QList<MediaItem> &lhs, const QList<MediaItem> &rhs) const;
  const RuleEngine::EvaluationResult &evaluationFor(const MediaItem &item) const;
  /// Drag-and-drop sort tier: deleted, ignored, then the matched rule's priority.
  int categoryFor(const MediaItem &item) const;
  /// Role data for one item. Named apart from QAbstractProxyModel::itemData
  /// (a one-argument virtual) so the overload does not hide it.
  QVariant roleData(const MediaItem &item, int role) const;
  void mutateAndResort(const QString &imdbId, const std::function<void(MediaItem &)> &mutate);
  MediaItem *mutableShowById(const QString &imdbId);
  const MediaItem *sameCategoryAt(int row, int category) const;
  int indexOfShow(const QString &imdbId) const;

  /// Source model the filter proxy reads: one row per MediaItem, in the order
  /// m_allShows holds them. It owns no per-row items -- roleData() answers
  /// every role straight from the MediaItem -- so a rebuild is one model reset
  /// instead of one row insertion, and one rowsInserted signal, per title.
  class SourceModel;

  QList<MediaItem> m_allShows;
  SourceModel *m_source = nullptr;
  QString m_query;
  SearchQuery m_searchQuery;
  QHash<QString, WatchOrderRecord> m_watchOrderRecords;
  QStringList m_tagFilters;
  bool m_filterNoTags = false;
  QSet<QString> m_playlistFilterItemIds;
  bool m_playlistFilterEnabled = false;
  QHash<QString, QDateTime> m_lastWatchedCache;
  QHash<QString, QString> m_lastWatchedPathCache;
  QStringList m_markedFolders;
  QList<WatchlistLANPeer> m_currentLanPeers;
  bool m_lanConnectFailed = false;
  bool m_sortByAddedDate = false;
  bool m_sortByRecentlyWatched = false;
  bool m_sortByModifiedDate = false;
  bool m_showLocalOnly = false;
  bool m_showAvailableAnywhere = false;
  int m_categoryFilter = 0;
  QSet<QString> m_sessionDeletedIds;
  QStringList m_customOrder;
  QHash<QString, int> m_customOrderMap;
  mutable QHash<QString, RuleEngine::EvaluationResult> m_evaluationCache;
  mutable int m_cachedPendingCount = -1;
  QTimer *m_relayoutTimer = nullptr;
};

/// A second, independent view of the watchlist's store: every title with
/// playback or marked-watched history, newest first (or read books/manga/novels
/// by last read date when the Books & Manga category is active). It reads the
/// unfiltered store, so it ignores the watchlist tab's search, tag, and
/// availability filters and its sort choice.
class LatestWatchedModel : public QSortFilterProxyModel {
  Q_OBJECT
public:
  explicit LatestWatchedModel(WatchlistModel *watchlist, QObject *parent = nullptr);

  QVariant data(const QModelIndex &index, int role = Qt::DisplayRole) const override;

  /// Re-runs the filter and order after the category pill changed which medium
  /// the panel lists (playback history for video, reading log for books).
  void refresh();

protected:
  bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;
  bool lessThan(const QModelIndex &left, const QModelIndex &right) const override;

private:
  WatchlistModel *m_watchlist = nullptr;
};
