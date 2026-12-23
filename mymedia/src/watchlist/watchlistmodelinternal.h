#pragma once

#include "core/models.h"

#include <QDateTime>
#include <QHash>

// Shared playback-time helpers for watchlist models.

namespace WatchlistModelInternal {

/// The newest known playback time, including the optimistic local play mark.
inline QDateTime latestPlaybackTime(const MediaItem &show,
                                     const QHash<QString, QDateTime> &lastWatchedCache) {
  QDateTime time = lastWatchedCache.value(show.id.toLower());
  if (show.lastWatchedAt.isValid() && (!time.isValid() || show.lastWatchedAt > time)) {
    time = show.lastWatchedAt;
  }
  if (show.torrentLastWatchedAt.isValid() &&
      (!time.isValid() || show.torrentLastWatchedAt > time)) {
    time = show.torrentLastWatchedAt;
  }
  return time;
}

/// Recent-watch sorting also includes a manual completion.
inline QDateTime recentlyWatchedTime(const MediaItem &show,
                                     const QHash<QString, QDateTime> &lastWatchedCache) {
  QDateTime time = latestPlaybackTime(show, lastWatchedCache);
  if (show.completedAt.isValid() && (!time.isValid() || show.completedAt > time)) {
    time = show.completedAt;
  }
  return time;
}

}