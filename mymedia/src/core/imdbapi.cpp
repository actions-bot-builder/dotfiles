#include "core/imdbapi.h"
#include "watchlist/watchlistclient.h"

#include <common-qt/prelude.h>
#include <QPointer>

ImdbApi::ImdbApi(QObject *parent) : QObject(parent), m_imageCache(QString(), this) {
  m_posterRoot = posterCacheRoot();
  QDir().mkpath(m_posterRoot);
  QDir().mkpath(m_posterRoot + "/thumbnails");
  QDir().mkpath(m_posterRoot + "/providers/thumbnails");

  m_imageCache.setMaxImageWidth(360);
  m_imageCache.setThumbnailSize(QSize(64, 88));
  m_imageCache.setMemoryBudget(16LL * 1024 * 1024);
  m_imageCache.setDiskPathResolver([this](const QString &id, bool isThumbnail) {
    const bool imdbId = isImdbPosterId(id);
    const QString base = imdbId ? m_posterRoot : m_posterRoot + "/providers";
    // IMDb IDs contain only `tt` and digits. Other provider IDs are opaque and
    // can contain path syntax, so encode their bytes as one safe filename.
    const QString filename = imdbId ? id : QString::fromLatin1(id.toUtf8().toHex());
    return isThumbnail ? base + "/thumbnails/" + filename + ".jpg"
                       : base + "/" + filename + ".jpg";
  });

  m_imageCache.setImageLoadedHandler(
      [this](const QString &id, const QPixmap &pm) { emit posterLoaded(id, pm); });
  m_imageCache.setThumbnailLoadedHandler(
      [this](const QString &id, const QPixmap &) { emit thumbnailLoaded(id); });
}

ImdbApi::~ImdbApi() = default;

// Provider artwork is a cache, not library state: ~/.config/mymedia is the
// version-controlled configuration, so downloaded posters would grow its history
// with binaries this machine can always download again.
QString ImdbApi::posterCacheRoot() {
  return CommonUi::JsonStore::cachePath(QStringLiteral("mymedia"), QStringLiteral("posters"));
}

void ImdbApi::setWatchlistClient(WatchlistClient *client) {
  m_client = client;
}

bool ImdbApi::isImdbPosterId(const QString &imdbId) {
  const QString id = imdbId.trimmed().toLower();
  if (!id.startsWith(QStringLiteral("tt")) || id.size() == 2) {
    return false;
  }
  for (qsizetype i = 2; i < id.size(); ++i) {
    if (id.at(i) < QLatin1Char('0') || id.at(i) > QLatin1Char('9')) {
      return false;
    }
  }
  return true;
}

QString ImdbApi::cacheFilePath(const QString &imdbId) const {
  return m_imageCache.diskPath(imdbId);
}

QPixmap ImdbApi::cachedPoster(const QString &imdbId) const {
  return m_imageCache.cached(imdbId);
}

QPixmap ImdbApi::cachedThumbnail(const QString &imdbId) const {
  return m_imageCache.cachedThumbnail(imdbId);
}

void ImdbApi::requestThumbnail(const QString &imdbId) {
  m_imageCache.requestThumbnail(imdbId);
}

void ImdbApi::pruneMemoryCache(const QSet<QString> &keepImdbIds) {
  m_imageCache.pruneMemory(keepImdbIds);
}

void ImdbApi::setPinnedThumbnails(const QSet<QString> &imdbIds) {
  m_imageCache.setPinnedThumbnails(imdbIds);
}

bool ImdbApi::isPosterInMemory(const QString &imdbId) const {
  return m_imageCache.isInMemory(imdbId);
}

bool ImdbApi::isPosterOnDisk(const QString &imdbId) const {
  return m_imageCache.isOnDisk(imdbId);
}

void ImdbApi::ensurePoster(const QString &imdbId, const QString &title) {
  const QString id = imdbId.trimmed().toLower();
  if (!isImdbPosterId(id) || m_activeRequests.contains(id)) {
    return;
  }

  if (isPosterInMemory(id) || isPosterOnDisk(id) || m_imageCache.isTransient(id)) {
    return;
  }

  m_activeRequests.insert(id);
  lookupImdbPoster(id, title);
}

void ImdbApi::ensurePosterFor(const MediaItem &item) {
  if (item.isTV() || item.isMovie()) {
    ensurePoster(item.id, item.title);
  } else if (!item.coverUrl.isEmpty() && cachedPoster(item.id).isNull()) {
    fetchSearchPoster(item.id, item.coverUrl);
  }
}

void ImdbApi::lookupImdbPoster(const QString &imdbId, const QString &title) {
  const QString id = imdbId.trimmed().toLower();
  if (!m_client) {
    m_activeRequests.remove(id);
    return;
  }
  const QPointer<ImdbApi> guard(this);
  m_client->imdbPosterUrl(id, title, [guard, id](bool success, const QString &imageUrl) {
    if (!guard) {
      return;
    }
    guard->m_activeRequests.remove(id);
    if (!success || imageUrl.isEmpty()) {
      return;
    }
    guard->fetchPoster(id, imageUrl, false);
  });
}

void ImdbApi::fetchPoster(const QString &imdbId, const QString &imageUrl, bool isTemporary) {
  m_imageCache.request(QUrl(imageUrl), imdbId, !isTemporary);
}

void ImdbApi::fetchSearchPoster(const QString &imdbId, const QString &imageUrl) {
  fetchPoster(imdbId, imageUrl, true);
}

void ImdbApi::promoteSearchPoster(const QString &imdbId) {
  m_imageCache.promoteToPermanent(imdbId);
}

void ImdbApi::search(const QString &query, SearchCallback callback) {
  const QString clean = query.trimmed().left(38);
  if (clean.isEmpty()) {
    if (callback) {
      callback(true, {}, {});
    } else {
      emit searchCompleted({});
    }
    return;
  }
  if (!m_client) {
    const QString error = QStringLiteral("Watchlist daemon is not running.");
    if (callback) {
      callback(false, {}, error);
    } else {
      emit searchFailed(error);
    }
    return;
  }
  const QPointer<ImdbApi> guard(this);
  m_client->searchImdb(
      clean, [guard, callback](bool success, const QList<ImdbSearchResult> &results) {
        if (!guard) {
          return;
        }
        if (callback) {
          callback(success, results,
                   success ? QString() : QStringLiteral("IMDb search failed"));
          return;
        }
        if (success) {
          emit guard->searchCompleted(results);
        } else {
          emit guard->searchFailed(QStringLiteral("IMDb search failed"));
        }
      });
}
