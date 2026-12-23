#pragma once

#include "core/models.h"
#include "core/watchlistcache.h"

#include <QList>
#include <QSet>
#include <QString>

#include <functional>

/// Owns the local, offline-facing item state for one daemon destination: the
/// cached MediaItem snapshot, ignored ids, and the durable item outbox.
///
/// Network requests and mutation callbacks stay in WatchlistClient; this class
/// is the persistence and in-memory store boundary behind that facade.
class WatchlistRepository {
public:
  using ShowMutator = std::function<void(MediaItem &)>;
  using ShowPredicate = std::function<bool(const MediaItem &)>;

  explicit WatchlistRepository(const WatchlistCache::Store &store);

  const QList<MediaItem> &shows() const { return m_shows; }
  void setShows(const QList<MediaItem> &shows, bool persist);
  MediaItem *findShow(const QString &imdbId);
  const MediaItem *findShow(const QString &imdbId) const;
  bool updateShow(const MediaItem &show, bool persist = true);
  bool applyToShow(const QString &imdbId, const ShowMutator &mutator,
                   bool includeTrashed = true, bool persist = true);
  void removeShowsIf(const ShowPredicate &predicate, bool persist = true);
  QList<MediaItem> activeShows() const;
  QList<MediaItem> trash() const;
  bool saveShows() const;
  /// Loads the startup cache and overlays pending edits for `destination`.
  /// Returns true when the resulting snapshot is non-empty.
  bool loadShows(const QString &destination);
  /// Reads a standalone cached snapshot for read-only consumers on a worker
  /// thread (for example media history torrent rows).
  static QList<MediaItem> loadCachedSnapshot();

  const QSet<QString> &ignoredIds() const { return m_ignoredIds; }
  QSet<QString> allIgnoredIds() const;
  void replaceIgnoredIds(const QSet<QString> &ids) { m_ignoredIds = ids; }
  bool setIgnoredIds(const QSet<QString> &ids, bool persist);
  void setIgnoredId(const QString &id, bool ignored);

  void loadPendingItemEdits();
  bool pendingItemEditsValid() const { return m_pendingItemEditsValid; }
  const QList<WatchlistCache::PendingItemEdit> &pendingItemEdits() const {
    return m_pendingItemEdits;
  }
  bool appendPendingItemEdit(const WatchlistCache::PendingItemEdit &edit);
  bool replacePendingItemEdits(const QList<WatchlistCache::PendingItemEdit> &edits);
  void applyPendingItemEdits(QList<MediaItem> &items, const QString &destination) const;

private:
  const WatchlistCache::Store &m_store;
  QList<MediaItem> m_shows;
  QSet<QString> m_ignoredIds;
  QList<WatchlistCache::PendingItemEdit> m_pendingItemEdits;
  bool m_pendingItemEditsValid = true;
};
