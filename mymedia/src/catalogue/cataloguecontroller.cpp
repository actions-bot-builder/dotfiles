#include "watchlist/watchlistclient.h"
#include "catalogue/cataloguecontroller.h"

#include "core/imdbapi.h"

#include <common-qt/json_store.h>

#include <utility>

CatalogueController::CatalogueController(WatchlistClient *client, ImdbApi *imdbApi,
                                         QObject *parent)
    : QObject(parent), m_client(client), m_imdbApi(imdbApi), m_artworkCache(QString(), this) {
  m_artworkCache.setCacheDirectory(
      CommonUi::JsonStore::cachePath(QStringLiteral("mymedia"), QStringLiteral("catalogue_artwork")));
  m_artworkCache.setMaxImageWidth(188);
  m_artworkCache.setThumbnailSize(QSize(44, 64));
  m_artworkCache.setMemoryBudget(12LL * 1024 * 1024);
  m_artworkCache.setImageLoadedHandler(
      [this](const QString &key, const QPixmap &pixmap) { emit artworkLoaded(key, pixmap); });
  m_artworkCache.setThumbnailLoadedHandler([this](const QString &key, const QPixmap &pixmap) {
    emit artworkThumbnailLoaded(key, pixmap);
  });
  if (m_client) {
    connect(m_client, &WatchlistClient::relatedTitlesCacheLoaded, this,
            &CatalogueController::relatedTitlesCacheLoaded);
  }
  if (m_imdbApi) {
    connect(m_imdbApi, &ImdbApi::searchCompleted, this,
            &CatalogueController::searchCompleted);
    connect(m_imdbApi, &ImdbApi::searchFailed, this, &CatalogueController::searchFailed);
    connect(m_imdbApi, &ImdbApi::posterLoaded, this, &CatalogueController::posterLoaded);
    connect(m_imdbApi, &ImdbApi::thumbnailLoaded, this,
            &CatalogueController::thumbnailLoaded);
  }
}

void CatalogueController::searchImdb(const QString &query, ImdbSearchCallback callback) {
  if (m_imdbApi) {
    m_imdbApi->search(query, std::move(callback));
  } else if (callback) {
    callback(false, {}, QStringLiteral("Search unavailable."));
  } else {
    emit searchFailed(QStringLiteral("Search unavailable."));
  }
}

void CatalogueController::ensurePoster(const QString &imdbId, const QString &title) {
  if (m_imdbApi) {
    m_imdbApi->ensurePoster(imdbId, title);
  }
}

void CatalogueController::ensurePosterFor(const MediaItem &item) {
  if (m_imdbApi) {
    m_imdbApi->ensurePosterFor(item);
  }
}

void CatalogueController::fetchPoster(const QString &imdbId, const QString &imageUrl,
                                      bool isTemporary) {
  if (m_imdbApi) {
    m_imdbApi->fetchPoster(imdbId, imageUrl, isTemporary);
  }
}

void CatalogueController::fetchSearchPoster(const QString &imdbId, const QString &imageUrl) {
  if (m_imdbApi) {
    m_imdbApi->fetchSearchPoster(imdbId, imageUrl);
  }
}

void CatalogueController::promoteSearchPoster(const QString &imdbId) {
  if (m_imdbApi) {
    m_imdbApi->promoteSearchPoster(imdbId);
  }
}

QPixmap CatalogueController::cachedPoster(const QString &imdbId) const {
  return m_imdbApi ? m_imdbApi->cachedPoster(imdbId) : QPixmap();
}

QPixmap CatalogueController::cachedThumbnail(const QString &imdbId) const {
  return m_imdbApi ? m_imdbApi->cachedThumbnail(imdbId) : QPixmap();
}

void CatalogueController::requestThumbnail(const QString &imdbId) {
  if (m_imdbApi) {
    m_imdbApi->requestThumbnail(imdbId);
  }
}

QString CatalogueController::cacheFilePath(const QString &imdbId) const {
  return m_imdbApi ? m_imdbApi->cacheFilePath(imdbId) : QString();
}

void CatalogueController::pruneMemoryCache(const QSet<QString> &keepImdbIds) {
  if (m_imdbApi) {
    m_imdbApi->pruneMemoryCache(keepImdbIds);
  }
}

void CatalogueController::setPinnedThumbnails(const QSet<QString> &imdbIds) {
  if (m_imdbApi) {
    m_imdbApi->setPinnedThumbnails(imdbIds);
  }
}

OpenLibraryClient *CatalogueController::ensureBookClient() {
  if (!m_bookClient && m_client) {
    m_bookClient = new OpenLibraryClient(m_client->bookSearcher(), this);
    connect(m_bookClient, &OpenLibraryClient::queueDrained, this,
            &CatalogueController::bookSearchQueueDrained);
  }
  return m_bookClient;
}

void CatalogueController::searchBooks(const QString &query,
                                      OpenLibraryClient::SearchCallback callback) {
  if (OpenLibraryClient *client = ensureBookClient()) {
    client->searchBooks(query, std::move(callback));
  } else if (callback) {
    callback(false, {});
  }
}

void CatalogueController::enqueueBookSearch(const QString &query,
                                            OpenLibraryClient::SearchCallback callback) {
  if (OpenLibraryClient *client = ensureBookClient()) {
    client->enqueueSearch(query, std::move(callback));
  } else if (callback) {
    callback(false, {});
  }
}

QString CatalogueController::lastBookError() const {
  return m_bookClient ? m_bookClient->lastError() : QString();
}

void CatalogueController::searchReadingMedia(
    const QString &query, bool lightNovel,
    std::function<void(bool success, const QList<AniListMediaSearchResult> &results)> callback) {
  if (m_client) {
    m_client->searchReadingMedia(query, lightNovel, std::move(callback));
  } else if (callback) {
    callback(false, {});
  }
}

void CatalogueController::searchGames(
    const QString &query,
    std::function<void(bool success, const QList<GameSearchResult> &results)> callback) {
  if (m_client) {
    m_client->searchGames(query, std::move(callback));
  } else if (callback) {
    callback(false, {});
  }
}

void CatalogueController::fetchRecommendations(
    const QString &title, qint64 anilistId,
    std::function<void(bool success, const QList<AniListRecommendation> &results)> callback) {
  if (m_client) {
    m_client->fetchRecommendations(title, anilistId, std::move(callback));
  } else if (callback) {
    callback(false, {});
  }
}

QList<RelatedTitle> CatalogueController::cachedRelatedTitles(const QString &imdbId) const {
  return m_client ? m_client->cachedRelatedTitles(imdbId) : QList<RelatedTitle>();
}

void CatalogueController::loadCachedRelatedTitles(const QString &imdbId) {
  if (m_client) {
    m_client->loadCachedRelatedTitles(imdbId);
  }
}

void CatalogueController::fetchRelatedTitles(
    const QString &imdbId,
    std::function<void(bool success, const QList<RelatedTitle> &results,
                       const CommonUi::ApiErrorInfo &error)> callback) {
  if (m_client) {
    m_client->fetchRelatedTitles(imdbId, std::move(callback));
  } else if (callback) {
    callback(false, {}, {});
  }
}
