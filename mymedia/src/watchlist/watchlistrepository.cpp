#include "watchlist/watchlistrepository.h"

#include <common-qt/json_store.h>

#include <QHash>
#include <QSet>
#include <algorithm>

WatchlistRepository::WatchlistRepository(const WatchlistCache::Store &store)
    : m_store(store) {}

void WatchlistRepository::setShows(const QList<MediaItem> &shows, bool persist) {
  // Views echo the client's own snapshot back through showsLoaded(); taking the
  // same object must not detach a shared list or re-squeeze it on every repaint.
  if (&m_shows != &shows) {
    m_shows = shows;
    m_shows.squeeze();
  }
  if (persist && !saveShows()) {
    // The caller-facing warning lives in WatchlistClient; keep the store quiet.
  }
}

MediaItem *WatchlistRepository::findShow(const QString &imdbId) {
  const auto found = std::find_if(m_shows.begin(), m_shows.end(), [&](const MediaItem &candidate) {
    return candidate.id.compare(imdbId, Qt::CaseInsensitive) == 0;
  });
  return found != m_shows.end() ? &*found : nullptr;
}

const MediaItem *WatchlistRepository::findShow(const QString &imdbId) const {
  const auto found = std::find_if(m_shows.cbegin(), m_shows.cend(),
                                  [&](const MediaItem &candidate) {
                                    return candidate.id.compare(imdbId, Qt::CaseInsensitive) == 0;
                                  });
  return found != m_shows.cend() ? &*found : nullptr;
}

bool WatchlistRepository::updateShow(const MediaItem &show, bool persist) {
  if (MediaItem *existing = findShow(show.id)) {
    const QString localPath = existing->localPath;
    *existing = show;
    if (existing->localPath.isEmpty()) {
      existing->localPath = localPath;
    }
  } else {
    m_shows.append(show);
  }
  if (persist && !saveShows()) {
    // Callers report persistence failures via WatchlistClient::saveCachedShows.
  }
  return true;
}

bool WatchlistRepository::applyToShow(const QString &imdbId, const ShowMutator &mutator,
                                      bool includeTrashed, bool persist) {
  const QString cleanId = imdbId.trimmed();
  for (MediaItem &show : m_shows) {
    if (show.id.compare(cleanId, Qt::CaseInsensitive) != 0) {
      continue;
    }
    if (!includeTrashed && show.isDeleted) {
      return false;
    }
    mutator(show);
    if (persist && !saveShows()) {
      // See updateShow.
    }
    return true;
  }
  return false;
}

void WatchlistRepository::removeShowsIf(const ShowPredicate &predicate, bool persist) {
  m_shows.removeIf(predicate);
  if (persist && !saveShows()) {
    // See updateShow.
  }
}

QList<MediaItem> WatchlistRepository::activeShows() const {
  QList<MediaItem> active;
  for (const MediaItem &show : m_shows) {
    if (!show.isDeleted) {
      active.append(show);
    }
  }
  return active;
}

QList<MediaItem> WatchlistRepository::trash() const {
  QList<MediaItem> deleted;
  for (const MediaItem &show : m_shows) {
    if (show.isDeleted) {
      deleted.append(show);
    }
  }
  return deleted;
}

bool WatchlistRepository::saveShows() const {
  return WatchlistCache::save(m_shows, QString(), m_store);
}

bool WatchlistRepository::loadShows(const QString &destination) {
  m_shows = WatchlistCache::load(QString(), m_store);
  applyPendingItemEdits(m_shows, destination);
  m_shows.squeeze();
  return !m_shows.isEmpty();
}

QList<MediaItem> WatchlistRepository::loadCachedSnapshot() {
  return WatchlistCache::load();
}

QSet<QString> WatchlistRepository::allIgnoredIds() const {
  QSet<QString> ignored = m_ignoredIds;
  for (const MediaItem &show : m_shows) {
    if (show.isIgnored) {
      ignored.insert(show.id.toLower());
    }
  }
  return ignored;
}

bool WatchlistRepository::setIgnoredIds(const QSet<QString> &ids, bool persist) {
  m_ignoredIds = ids;
  for (MediaItem &show : m_shows) {
    show.isIgnored = ids.contains(show.id.toLower());
  }
  return !persist || saveShows();
}

void WatchlistRepository::setIgnoredId(const QString &id, bool ignored) {
  const QString cleanId = id.trimmed().toLower();
  if (cleanId.isEmpty()) {
    return;
  }
  if (ignored) {
    m_ignoredIds.insert(cleanId);
  } else {
    m_ignoredIds.remove(cleanId);
  }
}

void WatchlistRepository::loadPendingItemEdits() {
  const WatchlistCache::PendingItemEditsLoad loaded =
      WatchlistCache::loadPendingItemEdits(QString(), m_store);
  m_pendingItemEdits = loaded.operations;
  m_pendingItemEditsValid = loaded.valid;
}

bool WatchlistRepository::appendPendingItemEdit(const WatchlistCache::PendingItemEdit &edit) {
  if (!m_pendingItemEditsValid) {
    return false;
  }
  QList<WatchlistCache::PendingItemEdit> updated = m_pendingItemEdits;
  updated.append(edit);
  if (!WatchlistCache::savePendingItemEdits(updated, QString(), m_store)) {
    return false;
  }
  m_pendingItemEdits = std::move(updated);
  return true;
}

bool WatchlistRepository::replacePendingItemEdits(
    const QList<WatchlistCache::PendingItemEdit> &edits) {
  m_pendingItemEdits = edits;
  return WatchlistCache::savePendingItemEdits(m_pendingItemEdits, QString(), m_store);
}

void WatchlistRepository::applyPendingItemEdits(QList<MediaItem> &items,
                                                const QString &destination) const {
  if (m_pendingItemEdits.isEmpty()) {
    return;
  }

  QHash<QString, QJsonObject> overlays;
  QSet<QString> presentIds;
  presentIds.reserve(items.size());
  for (const MediaItem &item : std::as_const(items)) {
    presentIds.insert(item.id.toLower());
  }

  // A create queued while the daemon was unreachable has no row in its
  // snapshot, so rebuild it from the entry before overlaying the rest.
  for (const WatchlistCache::PendingItemEdit &edit : m_pendingItemEdits) {
    if (edit.destination != destination) {
      continue;
    }
    const QString key = edit.itemId.toLower();
    QJsonObject &overlay = overlays[key];
    for (auto field = edit.fields.constBegin(); field != edit.fields.constEnd(); ++field) {
      overlay.insert(field.key(), field.value());
    }
    if (edit.op != WatchlistCache::PendingItemOp::Create || presentIds.contains(key)) {
      continue;
    }
    MediaItem created = MediaItem::fromJsonObject(edit.fields);
    created.isDeleted = false;
    presentIds.insert(created.id.toLower());
    items.append(std::move(created));
  }

  for (MediaItem &item : items) {
    const auto found = overlays.constFind(item.id.toLower());
    if (found == overlays.cend()) {
      continue;
    }
    // Apply only the queued fields: a full JSON round-trip would drop fields
    // the daemon overlays on read (provider scores) and the local path. The
    // daemon's derived evaluation predates the queued edit, so recompute it
    // locally until the edit is acknowledged.
    CommonUi::JsonMapping::readInto(*found, item, MediaItem::jsonFields());
    item.clearDerivedEvaluation();
    item.tags = normalizeTags(item.tags);
  }
}
