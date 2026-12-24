#pragma once

#include "core/anilistmodels.h"
#include "core/models.h"
#include "catalogue/openlibraryclient.h"
#include <common-qt/api_error.h>
#include <common-qt/network_image_cache.h>

#include <QList>
#include <QObject>
#include <QPixmap>
#include <QSet>
#include <QString>

#include <functional>

/// Application-facing facade for catalogue lookups used by the add dialog,
/// recommendations, related titles, and the details presenter. Views and
/// presenters call these use cases instead of reaching into WatchlistClient.
class ImdbApi;
class WatchlistClient;

class CatalogueController : public QObject {
  Q_OBJECT
public:
  explicit CatalogueController(WatchlistClient *client, ImdbApi *imdbApi = nullptr,
                              QObject *parent = nullptr);

  bool hasClient() const { return m_client != nullptr; }

  /// Shared URL-keyed artwork cache for the recommendation, related-title and
  /// SeriesGraph dialogs. One cache means one NAM and one bounded RAM budget
  /// instead of a separate unbounded cache per dialog.
  CommonUi::NetworkImageCache *artworkCache() { return &m_artworkCache; }

  /// Provider-backed IMDb search and artwork cache used by the add dialog,
  /// watchlist cards, details view, related panel and bookmark import.
  using ImdbSearchCallback = std::function<void(
      bool success, const QList<ImdbSearchResult> &results, const QString &error)>;
  void searchImdb(const QString &query, ImdbSearchCallback callback = {});
  void ensurePoster(const QString &imdbId, const QString &title);
  void ensurePosterFor(const MediaItem &item);
  void fetchPoster(const QString &imdbId, const QString &imageUrl, bool isTemporary = false);
  void fetchSearchPoster(const QString &imdbId, const QString &imageUrl);
  void promoteSearchPoster(const QString &imdbId);
  QPixmap cachedPoster(const QString &imdbId) const;
  QPixmap cachedThumbnail(const QString &imdbId) const;
  void requestThumbnail(const QString &imdbId);
  QString cacheFilePath(const QString &imdbId) const;
  void pruneMemoryCache(const QSet<QString> &keepImdbIds);
  void setPinnedThumbnails(const QSet<QString> &imdbIds);

  /// Single book lookup (add dialog) and queued batch lookups (Kindle cover
  /// imports); queueDrained is forwarded as bookSearchQueueDrained.
  void searchBooks(const QString &query, OpenLibraryClient::SearchCallback callback);
  void enqueueBookSearch(const QString &query, OpenLibraryClient::SearchCallback callback);
  QString lastBookError() const;

  void searchReadingMedia(
      const QString &query, bool lightNovel,
      std::function<void(bool success, const QList<AniListMediaSearchResult> &results)> callback);
  void searchGames(
      const QString &query,
      std::function<void(bool success, const QList<GameSearchResult> &results)> callback);
  void fetchRecommendations(
      const QString &title, qint64 anilistId,
      std::function<void(bool success, const QList<AniListRecommendation> &results)> callback);
  QList<RelatedTitle> cachedRelatedTitles(const QString &imdbId) const;
  void loadCachedRelatedTitles(const QString &imdbId);
  void fetchRelatedTitles(
      const QString &imdbId,
      std::function<void(bool success, const QList<RelatedTitle> &results,
                         const CommonUi::ApiErrorInfo &error)> callback);

signals:
  void searchCompleted(const QList<ImdbSearchResult> &results);
  void searchFailed(const QString &error);
  void posterLoaded(const QString &imdbId, const QPixmap &pixmap);
  void thumbnailLoaded(const QString &imdbId);
  void artworkLoaded(const QString &key, const QPixmap &pixmap);
  void artworkThumbnailLoaded(const QString &key, const QPixmap &pixmap);
  void bookSearchQueueDrained(int failed, const QString &error);
  void relatedTitlesCacheLoaded(const QString &imdbId);

private:
  OpenLibraryClient *ensureBookClient();

  WatchlistClient *m_client = nullptr;
  ImdbApi *m_imdbApi = nullptr;
  OpenLibraryClient *m_bookClient = nullptr;
  CommonUi::NetworkImageCache m_artworkCache;
};
