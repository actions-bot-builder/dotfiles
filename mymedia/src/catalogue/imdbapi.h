#pragma once

#include "core/models.h"
#include <common-qt/network_image_cache.h>
#include <QObject>
#include <QPixmap>
#include <QPointer>
#include <QSet>
#include <QString>

#include <functional>

// IMDb suggestion and artwork client.

class WatchlistClient;

class ImdbApi : public QObject {
  Q_OBJECT
public:
  explicit ImdbApi(QObject *parent = nullptr);
  ~ImdbApi() override;

  /// The daemon owns IMDb: suggestions and poster URLs are its answers, while
  /// this class only caches the poster bytes they name.
  void setWatchlistClient(WatchlistClient *client);

  using SearchCallback = std::function<void(
      bool success, const QList<ImdbSearchResult> &results, const QString &error)>;
  /// With a callback, the result is delivered only to it and the legacy
  /// searchCompleted/searchFailed signals are not emitted.
  void search(const QString &query, SearchCallback callback = {});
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
  /// Thumbnails for rows currently visible in a watchlist panel; they are
  /// exempt from LRU eviction while painted.
  void setPinnedThumbnails(const QSet<QString> &imdbIds);
  bool isPosterInMemory(const QString &imdbId) const;
  bool isPosterOnDisk(const QString &imdbId) const;

  /// Whether IMDb/TVmaze can supply this ID's poster ("tt*" video IDs only).
  static bool isImdbPosterId(const QString &imdbId);

  /// Directory the downloaded artwork is cached in. A cache, never the synced
  /// config directory: every host can download the same bytes again.
  static QString posterCacheRoot();

signals:
  void searchCompleted(const QList<ImdbSearchResult> &results);
  void searchFailed(const QString &error);
  void posterLoaded(const QString &imdbId, const QPixmap &pixmap);
  void thumbnailLoaded(const QString &imdbId);

private:
  void lookupImdbPoster(const QString &imdbId, const QString &title);

  /// The widget owns the client, so it may outlive the callbacks queued here.
  QPointer<WatchlistClient> m_client;
  QString m_posterRoot;
  CommonUi::NetworkImageCache m_imageCache;
  QSet<QString> m_activeRequests;
};
