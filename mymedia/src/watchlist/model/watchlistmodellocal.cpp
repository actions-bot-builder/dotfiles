#include "watchlist/model/watchlistmodel.h"


#include <common-qt/prelude.h>


static QVector<int> playbackHistoryRoles() {
  return {WatchlistModel::LocalFolderRole,
          WatchlistModel::AvailableAnywhereRole,
          WatchlistModel::PriorityRole,
          WatchlistModel::EvaluationSubtitleRole,
          WatchlistModel::EvaluationBadgeRole,
          WatchlistModel::EvaluationBadgeColorRole,
          WatchlistModel::EvaluationStripeColorRole,
          WatchlistModel::LastWatchedAtRole};
}

QString WatchlistModel::lastWatchedPath(const QString &imdbId) const {
  const QString cleanId = imdbId.trimmed().toLower();
  const QString cached = m_lastWatchedPathCache.value(cleanId);
  if (!cached.isEmpty()) {
    return cached;
  }
  if (const MediaItem *item = showById(imdbId)) {
    return item->lastWatchedPath;
  }
  return {};
}

bool WatchlistModel::lastPlaybackIsTorrent(const QString &imdbId) const {
  const MediaItem *item = showById(imdbId);
  // A stream record the torrent player cannot reopen (a LAN play that an older
  // build misfiled, or a bare stream URL) must not shadow the recorded file.
  if (!item || !item->hasResumableTorrentPlayback()) {
    return false;
  }
  const QString cleanId = imdbId.trimmed().toLower();
  const QDateTime localAt =
      m_lastWatchedCache.value(cleanId, item->lastWatchedAt);
  const bool hasLocal = localAt.isValid() || item->hasLocalPlayback();
  if (!hasLocal) {
    return true;
  }
  if (!item->torrentLastWatchedAt.isValid()) {
    return false;
  }
  return !localAt.isValid() || item->torrentLastWatchedAt >= localAt;
}

QString WatchlistModel::lastTorrentPath(const QString &imdbId) const {
  const MediaItem *item = showById(imdbId);
  return item ? item->torrentLastWatchedPath : QString();
}

QString WatchlistModel::lastTorrentSource(const QString &imdbId) const {
  const MediaItem *item = showById(imdbId);
  return item ? item->torrentLastWatchedSource : QString();
}

QString WatchlistModel::lastTorrentHash(const QString &imdbId) const {
  const MediaItem *item = showById(imdbId);
  return item ? item->torrentLastWatchedHash : QString();
}

std::optional<qint64> WatchlistModel::lastTorrentFileID(const QString &imdbId) const {
  const MediaItem *item = showById(imdbId);
  return item ? item->torrentLastWatchedFileID : std::nullopt;
}

std::optional<double> WatchlistModel::lastTorrentPosition(const QString &imdbId) const {
  const MediaItem *item = showById(imdbId);
  return item ? item->torrentLastWatchedPosition : std::nullopt;
}

std::optional<double> WatchlistModel::lastWatchedPosition(const QString &imdbId,
                                                          const QString &path) const {
  const QString cleanId = imdbId.trimmed().toLower();
  if (m_lastWatchedPathCache.contains(cleanId) &&
      QDir::cleanPath(m_lastWatchedPathCache.value(cleanId)) != QDir::cleanPath(path)) {
    return std::nullopt;
  }
  const MediaItem *item = showById(imdbId);
  if (!item || !item->lastWatchedPosition.has_value()) {
    return std::nullopt;
  }
  if (QDir::cleanPath(item->lastWatchedPath) != QDir::cleanPath(path)) {
    return std::nullopt;
  }
  return item->lastWatchedPosition;
}

void WatchlistModel::notePlayed(const QString &imdbId, const QString &path) {
  const QString cleanId = imdbId.trimmed().toLower();
  if (cleanId.isEmpty()) {
    return;
  }
  m_lastWatchedCache.insert(cleanId, QDateTime::currentDateTimeUtc());
  if (!path.trimmed().isEmpty()) {
    m_lastWatchedPathCache.insert(cleanId, path);
  }
  invalidateEvaluationCache();
  updateVisibleRows({cleanId}, playbackHistoryRoles());
  scheduleRelayout();
}

QStringList WatchlistModel::localMediaTitles() const {
  QStringList titles;
  titles.reserve(m_allShows.size());
  for (const MediaItem &show : m_allShows) {
    if (show.isReading()) {
      continue;
    }
    const QString title = show.title.trimmed();
    if (!title.isEmpty()) {
      titles.append(title);
    }
  }
  return titles;
}

QStringList WatchlistModel::remoteAvailableHosts(const QString &id) const {
  const MediaItem *item = showById(id.trimmed());
  return item ? item->remoteHosts : QStringList{};
}

bool WatchlistModel::isAvailableRemotely(const QString &id) const {
  return !remoteAvailableHosts(id).isEmpty();
}

bool WatchlistModel::isAvailableAnywhere(const MediaItem &s) const {
  return !localFolderFor(s).isEmpty() || !s.remoteHosts.isEmpty();
}

void WatchlistModel::setShowAvailableAnywhere(bool enable) {
  if (m_showAvailableAnywhere != enable) {
    m_showAvailableAnywhere = enable;
    applyFilter();
  }
}
