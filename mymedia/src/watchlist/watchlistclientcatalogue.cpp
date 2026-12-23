#include "watchlist/watchlistapicall.h"
#include "watchlist/watchlistclient.h"
#include "watchlist/watchlistclientinternal.h"
#include "watchlist/watchlistmodels.h"

#include <common-qt/async_task.h>
#include <common-qt/prelude.h>

#include <QJsonArray>
#include <QJsonObject>
#include <optional>

using namespace WatchlistClientInternal;

void WatchlistClient::checkSingleShowTvmaze(
    const QString &imdbId, std::function<void(bool success, const MediaItem &show)> callback) {
  const QString cleanId = imdbId.trimmed();
  const auto failed = failReply(callback, MediaItem{});
  callApi(
      WatchlistApi::refreshItemMetadata(cleanId),
      [this, callback, failed](const ApiCallResult &result) {
        if (!isJsonObjectBody(result)) {
          failed(result);
          return;
        }
        const MediaItem currentShow = mediaItemFromApi(result.parsedJson().object());
        updateCachedShow(currentShow);
        fetchShows();
        if (callback) {
          callback(true, currentShow);
        }
      },
      failed);
}

void WatchlistClient::batchUpdateShows(
    bool force, bool includeEnded, bool includeFuture,
    std::function<void(bool success, int updatedCount)> callback) {
  const QJsonObject input{{QStringLiteral("force"), force},
                          {QStringLiteral("include_ended"), includeEnded},
                          {QStringLiteral("include_future"), includeFuture}};

  callApi(
      WatchlistApi::batchUpdateShows(input),
      [this, callback](const ApiCallResult &result) {
        const int updatedCount = static_cast<int>(
            result.parsedJson().object().value(QStringLiteral("updated_count")).toInteger());
        if (callback) {
          callback(true, updatedCount);
        }
        fetchShows();
      },
      // A server-side refusal still proves the daemon answered.
      failReply(callback, 0),
      // A full scan can run for minutes (the daemon paces provider requests),
      // so this must not inherit the short interactive timeout.
      30 * 60 * 1000);
}

void WatchlistClient::batchUpdatePreview(
    bool force, bool includeEnded, bool includeFuture,
    std::function<void(bool success, int trackedCount, int selectedCount)> callback) {
  callApi(
      WatchlistApi::previewBatchUpdateShows(force, includeEnded, includeFuture),
      [callback](const ApiCallResult &result) {
        const QJsonObject preview = result.parsedJson().object();
        if (callback) {
          callback(true,
                   static_cast<int>(preview.value(QStringLiteral("tracked_count")).toInteger()),
                   static_cast<int>(preview.value(QStringLiteral("selected_count")).toInteger()));
        }
      },
      failReply(callback, 0, 0));
}

void WatchlistClient::fetchMetadataPreview(
    const QString &imdbId, bool isMovie,
    std::function<void(bool success, const MetadataPreview &preview)> callback) {
  const QString id = imdbId.trimmed();
  if (id.isEmpty()) {
    if (callback) {
      callback(false, MetadataPreview());
    }
    return;
  }
  const QString type = isMovie ? QStringLiteral("movie") : QStringLiteral("tv");
  const auto failed = failReply(callback, MetadataPreview());
  callApi(
      WatchlistApi::getMetadataPreview(id, type),
      [callback, failed](const ApiCallResult &result) {
        if (!isJsonObjectBody(result)) {
          failed(result);
          return;
        }
        const QJsonObject apiPreview = result.parsedJson().object();
        MetadataPreview preview;
        preview.synopsis = apiPreview.value(QStringLiteral("synopsis")).toString();
        for (const QJsonValue &genre : apiPreview.value(QStringLiteral("genres")).toArray()) {
          const QString trimmed = genre.toString().trimmed();
          if (!trimmed.isEmpty()) {
            preview.genres.append(trimmed);
          }
        }
        preview.posterUrl = apiPreview.value(QStringLiteral("poster_url")).toString();
        preview.status = apiPreview.value(QStringLiteral("status")).toString();
        const qint64 totalUnits = apiPreview.value(QStringLiteral("total_units")).toInteger();
        if (totalUnits > 0) {
          preview.totalUnits = static_cast<quint32>(totalUnits);
        }
        if (callback) {
          callback(true, preview);
        }
      },
      // A provider 502 still means the daemon is reachable.
      failed, 15000);
}

void WatchlistClient::ensureSynopsis(const QString &imdbId) {
  if (imdbId.isEmpty() || m_attemptedSynopsisIds.contains(imdbId) ||
      m_pendingSynopsisIds.contains(imdbId) || hasPendingCreateFor(imdbId)) {
    return;
  }

  for (const MediaItem &s : m_repository.shows()) {
    if (s.id.compare(imdbId, Qt::CaseInsensitive) == 0) {
      if (!s.synopsis.isEmpty()) {
        emit synopsisLoaded(imdbId, s.synopsis);
        return;
      }
      if (s.isMovie()) {
        ensureMovieSynopsis(imdbId);
        return;
      }
    }
  }

  requestSynopsis(imdbId);
}

void WatchlistClient::ensureMovieSynopsis(const QString &imdbId, bool force) {
  // The optimistic row is painted before its create reaches the daemon, so a
  // details panel opening on it would refresh an id the daemon does not have.
  // The create's own completion asks again once the item exists.
  if (imdbId.isEmpty() || m_pendingSynopsisIds.contains(imdbId) || hasPendingCreateFor(imdbId)) {
    return;
  }
  if (!force && m_attemptedSynopsisIds.contains(imdbId)) {
    return;
  }

  if (!force) {
    for (const MediaItem &s : m_repository.shows()) {
      if (s.id.compare(imdbId, Qt::CaseInsensitive) == 0 && !s.synopsis.isEmpty()) {
        emit synopsisLoaded(imdbId, s.synopsis);
        return;
      }
    }
  }

  requestSynopsis(imdbId);
}

void WatchlistClient::requestSynopsis(const QString &imdbId) {
  m_pendingSynopsisIds.insert(imdbId);
  refreshShowMetadata(imdbId, [this, imdbId](bool success, const MediaItem &show) {
    m_pendingSynopsisIds.remove(imdbId);
    // Recorded even for a refusal: the only refusal here is
    // a row the user deleted while the panel was open, and
    // a fresh add clears this on its create.
    m_attemptedSynopsisIds.insert(imdbId);
    if (success && !show.synopsis.isEmpty()) {
      emit synopsisLoaded(imdbId, show.synopsis);
    }
  });
}

void WatchlistClient::refreshShowMetadata(
    const QString &imdbId, std::function<void(bool success, const MediaItem &show)> callback) {
  const QString cleanId = imdbId.trimmed().toLower();
  const auto failed = failReply(callback, MediaItem{});
  callApi(
      WatchlistApi::refreshItemMetadata(cleanId),
      [this, callback, failed](const ApiCallResult &result) {
        if (!isJsonObjectBody(result)) {
          failed(result);
          return;
        }
        MediaItem refreshed = mediaItemFromApi(result.parsedJson().object());
        updateCachedShow(refreshed);
        if (const MediaItem *cached = findCachedShow(refreshed.id)) {
          refreshed = *cached;
        }
        emit showsLoaded(m_repository.shows());
        if (callback) {
          callback(true, refreshed);
        }
      },
      // A server-side error still proves the daemon answered; only a request
      // that never reached it means the client is offline.
      failed);
}

void WatchlistClient::refreshTvmaze(const QString &imdbId) {
  checkSingleShowTvmaze(imdbId, [this](bool, const MediaItem &) { fetchShows(); });
}

void WatchlistClient::searchGames(
    const QString &query,
    std::function<void(bool success, const QList<GameSearchResult> &results)> callback) {
  const QString clean = query.trimmed();
  if (clean.isEmpty()) {
    if (callback) {
      callback(false, {});
    }
    return;
  }

  callApi(
      WatchlistApi::searchGames(clean),
      [callback](const ApiCallResult &result) {
        QList<GameSearchResult> results =
            parseApiList<GameSearchResult>(result, gameSearchResultFromApi);
        results.removeIf(
            [](const GameSearchResult &game) { return game.id.isEmpty() || game.title.isEmpty(); });
        if (callback) {
          callback(true, results);
        }
      },
      // A server-side error still proves the daemon answered; only a request
      // that never reached it means the client is offline.
      failReply(callback, QList<GameSearchResult>{}));
}

void WatchlistClient::searchImdb(
    const QString &query,
    std::function<void(bool success, const QList<ImdbSearchResult> &results)> callback) {
  const QString clean = query.trimmed();
  if (clean.isEmpty()) {
    if (callback) {
      callback(false, {});
    }
    return;
  }

  callApi(
      WatchlistApi::searchImdb(clean),
      [callback](const ApiCallResult &result) {
        QList<ImdbSearchResult> results =
            parseApiList<ImdbSearchResult>(result, imdbSearchResultFromApi);
        results.removeIf([](const ImdbSearchResult &item) {
          return item.imdbId.isEmpty() || item.title.isEmpty();
        });
        if (callback) {
          callback(true, results);
        }
      },
      failReply(callback, QList<ImdbSearchResult>{}));
}

void WatchlistClient::imdbPosterUrl(
    const QString &imdbId, const QString &title,
    std::function<void(bool success, const QString &imageUrl)> callback) {
  const QString id = imdbId.trimmed();
  const QString cleanTitle = title.trimmed();
  if (id.isEmpty() && cleanTitle.isEmpty()) {
    if (callback) {
      callback(false, QString());
    }
    return;
  }

  const std::optional<QString> idParam = id.isEmpty() ? std::nullopt : std::optional<QString>(id);
  const std::optional<QString> titleParam =
      cleanTitle.isEmpty() ? std::nullopt : std::optional<QString>(cleanTitle);
  const auto failed = failReply(callback, QString());
  callApi(
      WatchlistApi::getImdbPoster(idParam, titleParam),
      [callback, failed](const ApiCallResult &result) {
        if (!isJsonObjectBody(result)) {
          failed(result);
          return;
        }
        if (callback) {
          callback(true,
                   result.parsedJson().object().value(QStringLiteral("image_url")).toString());
        }
      },
      failed);
}

OpenLibraryClient::Searcher WatchlistClient::bookSearcher() {
  return [this](const QString &query, OpenLibraryClient::Reply reply) {
    searchBooks(query, std::move(reply));
  };
}

void WatchlistClient::searchBooks(const QString &query, OpenLibraryClient::Reply callback) {
  const QString clean = query.trimmed();
  if (clean.isEmpty()) {
    callback(false, {}, {});
    return;
  }

  callApi(
      WatchlistApi::searchBooks(clean),
      [callback](const ApiCallResult &result) {
        QList<BookSearchResult> results =
            parseApiList<BookSearchResult>(result, bookSearchResultFromApi);
        results.removeIf(
            [](const BookSearchResult &book) { return book.id.isEmpty() || book.title.isEmpty(); });
        callback(true, results, {});
      },
      [callback](const ApiCallResult &result) {
        // A server-side error still proves the daemon answered; only a request
        // that never reached it means the client is offline.
        callback(false, {},
                 WatchlistGateway::describeFailure(QStringLiteral("searchBooks"), result));
      });
}

void WatchlistClient::searchSeriesGraphShows(
    const QString &query,
    std::function<void(bool success, const QList<SeriesGraphSearchResult> &results,
                       const CommonUi::ApiErrorInfo &error)>
        callback) {
  const QString clean = query.trimmed();
  if (clean.isEmpty()) {
    if (callback) {
      callback(false, {}, {});
    }
    return;
  }

  callApi(
      WatchlistApi::searchSeriesGraphShows(clean),
      [callback](const ApiCallResult &result) {
        QList<SeriesGraphSearchResult> results =
            parseApiList<SeriesGraphSearchResult>(result, seriesGraphSearchResultFromApi);
        results.removeIf([](const SeriesGraphSearchResult &item) {
          return item.id <= 0 || item.name.isEmpty();
        });
        if (callback) {
          callback(true, results, {});
        }
      },
      [callback](const ApiCallResult &result) {
        // A provider 502 still means the daemon is reachable.
        if (callback) {
          callback(
              false, {},
              WatchlistGateway::describeFailure(QStringLiteral("searchSeriesGraphShows"), result));
        }
      },
      30'000, true);
}

void WatchlistClient::fetchSeriesGraph(
    const QString &title, const QString &imdbId, qint64 showId, const QString &watchlistId,
    const QString &animeTitle, quint64 anilistId, quint32 watchedSeasons,
    std::function<void(bool success, const SeriesGraphSeries &series,
                       const CommonUi::ApiErrorInfo &error)>
        callback) {
  const QString cleanTitle = title.trimmed();
  const QString cleanImdbId = imdbId.trimmed();
  const QString cleanAnimeTitle = animeTitle.trimmed();
  if (cleanTitle.isEmpty()) {
    if (callback) {
      callback(false, {}, {});
    }
    return;
  }

  const QString cleanWatchlistId = watchlistId.trimmed();
  callApi(
      WatchlistApi::getSeriesGraph(
          cleanTitle, cleanImdbId.isEmpty() ? std::nullopt : std::optional<QString>(cleanImdbId),
          showId > 0 ? std::optional<qint64>(showId) : std::nullopt,
          cleanWatchlistId.isEmpty() ? std::nullopt : std::optional<QString>(cleanWatchlistId),
          anilistId > 0 ? std::optional<qint64>(static_cast<qint64>(anilistId)) : std::nullopt,
          cleanAnimeTitle.isEmpty() ? std::nullopt : std::optional<QString>(cleanAnimeTitle),
          watchedSeasons > 0 ? std::optional<qint64>(static_cast<qint64>(watchedSeasons))
                             : std::nullopt),
      [callback](const ApiCallResult &result) {
        if (callback) {
          callback(true, seriesGraphSeriesFromApi(result.parsedJson().object()), {});
        }
      },
      [callback](const ApiCallResult &result) {
        // A provider 502 still means the daemon is reachable.
        if (callback) {
          callback(false, {},
                   WatchlistGateway::describeFailure(QStringLiteral("getSeriesGraph"), result));
        }
      },
      // Allow extra time for multi-step provider lookups on the daemon.
      60'000, true);
}

qint64 WatchlistClient::cachedSeriesGraphOverride(const QString &watchlistId) const {
  return m_seriesGraphOverrides.value(watchlistId.trimmed().toLower(), 0);
}

void WatchlistClient::fetchSeriesGraphOverrides(std::function<void(bool)> callback) {
  callApi(
      WatchlistApi::getSeriesGraphOverrides(),
      [this, callback](const ApiCallResult &result) {
        m_seriesGraphOverrides.clear();
        const QJsonObject overrides =
            result.parsedJson().object().value(QStringLiteral("overrides")).toObject();
        for (auto it = overrides.cbegin(); it != overrides.cend(); ++it) {
          const qint64 showId = it.value().toVariant().toLongLong();
          if (showId > 0) {
            m_seriesGraphOverrides.insert(it.key().trimmed().toLower(), showId);
          }
        }
        if (callback) {
          callback(true);
        }
      },
      failReply(callback));
}

void WatchlistClient::setSeriesGraphOverride(const QString &watchlistId, qint64 showId,
                                             std::function<void(bool)> callback) {
  const QString cleanId = watchlistId.trimmed().toLower();
  if (cleanId.isEmpty() || showId <= 0) {
    if (callback) {
      callback(false);
    }
    return;
  }
  const QJsonObject body{{QStringLiteral("show_id"), showId}};
  callApi(
      WatchlistApi::setSeriesGraphOverride(cleanId, body),
      [this, cleanId, showId, callback](const ApiCallResult &) {
        m_seriesGraphOverrides.insert(cleanId, showId);
        if (callback) {
          callback(true);
        }
      },
      failReply(callback));
}

void WatchlistClient::clearSeriesGraphOverride(const QString &watchlistId,
                                               std::function<void(bool)> callback) {
  const QString cleanId = watchlistId.trimmed().toLower();
  if (cleanId.isEmpty()) {
    if (callback) {
      callback(false);
    }
    return;
  }
  callApi(
      WatchlistApi::clearSeriesGraphOverride(cleanId),
      [this, cleanId, callback](const ApiCallResult &) {
        m_seriesGraphOverrides.remove(cleanId);
        if (callback) {
          callback(true);
        }
      },
      failReply(callback));
}

void WatchlistClient::syncCalendar(std::function<void(bool success, bool deferred)> callback) {
  callApi(
      WatchlistApi::syncCalendar(),
      [callback](const ApiCallResult &result) {
        if (!isJsonObjectBody(result)) {
          if (callback) {
            callback(false, false);
          }
          return;
        }
        const QString status =
            result.parsedJson().object().value(QStringLiteral("status")).toString();
        if (callback) {
          callback(status != QStringLiteral("deferred") && status != QStringLiteral("skipped"),
                   status == QStringLiteral("deferred"));
        }
      },
      [callback](const ApiCallResult &result) {
        qWarning() << "[WatchlistClient] Calendar sync failed:" << result.error
                   << result.errorString << "HTTP status:" << result.httpStatus
                   << "response:" << result.body;
        if (callback) {
          callback(false, false);
        }
      },
      120'000);
}

void WatchlistClient::searchReadingMedia(
    const QString &query, bool lightNovel,
    std::function<void(bool success, const QList<AniListMediaSearchResult> &results)> callback) {
  const QString clean = query.trimmed();
  if (clean.isEmpty()) {
    if (callback) {
      callback(false, {});
    }
    return;
  }

  callApi(
      WatchlistApi::searchReading(clean,
                                  lightNovel ? QStringLiteral("novel") : QStringLiteral("manga")),
      [callback](const ApiCallResult &result) {
        const QList<AniListMediaSearchResult> results =
            parseApiList<AniListMediaSearchResult>(result, readingSearchResultFromApi);
        if (callback) {
          callback(true, results);
        }
      },
      // A server-side error still proves the daemon answered; only a request
      // that never reached it means the client is offline.
      failReply(callback, QList<AniListMediaSearchResult>{}), 30'000);
}

bool WatchlistClient::hasCachedRelatedTitles(const QString &imdbId) const {
  const QString clean = imdbId.trimmed().toLower();
  return !clean.isEmpty() &&
         (m_relatedTitlesCache.contains(clean) || m_relatedTitlesCacheLoading.contains(clean));
}

QList<RelatedTitle> WatchlistClient::cachedRelatedTitles(const QString &imdbId) const {
  const QString clean = imdbId.trimmed().toLower();
  if (clean.isEmpty()) {
    return {};
  }
  const auto cached = m_relatedTitlesCache.peek(clean);
  return cached ? *cached : QList<RelatedTitle>();
}

void WatchlistClient::loadCachedRelatedTitles(const QString &imdbId) {
  const QString clean = imdbId.trimmed().toLower();
  if (clean.isEmpty() || m_relatedTitlesCache.contains(clean) ||
      m_relatedTitlesCacheChecked.contains(clean) || m_relatedTitlesCacheLoading.contains(clean)) {
    return;
  }
  m_relatedTitlesCacheLoading.insert(clean);
  const auto recordFailure = [this, clean](const ApiCallResult &result) {
    m_relatedTitlesCacheLoading.remove(clean);
    // Only an answered request is final: offline and 5xx failures retry.
    if (result.httpStatus > 0 && result.httpStatus < 500) {
      m_relatedTitlesCacheChecked.insert(clean, true);
    }
  };
  callApi(
      WatchlistApi::getRelatedTitles(clean, true),
      [this, clean, recordFailure](const ApiCallResult &result) {
        if (!isJsonArrayBody(result)) {
          recordFailure(result);
          return;
        }
        const QList<RelatedTitle> results = parseApiList<RelatedTitle>(result, relatedTitleFromApi);
        m_relatedTitlesCache.insert(clean, results);
        m_relatedTitlesCacheChecked.remove(clean);
        m_relatedTitlesCacheLoading.remove(clean);
        emit relatedTitlesCacheLoaded(clean);
      },
      recordFailure, 60'000, false, /*reportFailure=*/false);
}

void WatchlistClient::fetchRelatedTitles(
    const QString &imdbId, std::function<void(bool success, const QList<RelatedTitle> &results,
                                              const CommonUi::ApiErrorInfo &error)>
                               callback) {
  const QString clean = imdbId.trimmed();
  if (clean.isEmpty()) {
    if (callback) {
      callback(false, {}, {});
    }
    return;
  }
  const QString cacheKey = clean.toLower();

  callApi(
      WatchlistApi::getRelatedTitles(clean, std::nullopt),
      [this, cacheKey, callback](const ApiCallResult &result) {
        if (!isJsonArrayBody(result)) {
          m_relatedTitlesCacheLoading.remove(cacheKey);
          if (callback) {
            callback(false, {},
                     WatchlistGateway::describeFailure(QStringLiteral("getRelatedTitles"), result));
          }
          return;
        }
        const QList<RelatedTitle> results = parseApiList<RelatedTitle>(result, relatedTitleFromApi);
        m_relatedTitlesCache.insert(cacheKey, results);
        m_relatedTitlesCacheChecked.remove(cacheKey);
        m_relatedTitlesCacheLoading.remove(cacheKey);
        if (callback) {
          callback(true, results, {});
        }
      },
      [this, cacheKey, callback](const ApiCallResult &result) {
        m_relatedTitlesCacheLoading.remove(cacheKey);
        // Any HTTP response still means the daemon is reachable.
        if (callback) {
          callback(false, {},
                   WatchlistGateway::describeFailure(QStringLiteral("getRelatedTitles"), result));
        }
      },
      60'000);
}

void WatchlistClient::fetchRelatedItems(
    std::function<void(bool success, const QList<RelatedItem> &items)> callback) {
  callApi(
      WatchlistApi::listRelatedItems(),
      [callback](const ApiCallResult &result) {
        const QList<RelatedItem> items = parseApiList<RelatedItem>(result, relatedItemFromApi);
        if (callback) {
          callback(true, items);
        }
      },
      // Keep what is already shown: an unreachable daemon is not an empty list.
      failReply(callback, QList<RelatedItem>{}), 60'000);
}

void WatchlistClient::hideRelatedItem(const QString &imdbId,
                                      std::function<void(bool success)> callback) {
  const QString cleanId = imdbId.trimmed();
  if (cleanId.isEmpty()) {
    if (callback) {
      callback(false);
    }
    return;
  }
  callApi(
      WatchlistApi::hideRelatedItem(cleanId),
      [callback](const ApiCallResult &) {
        if (callback) {
          callback(true);
        }
      },
      failReply(callback), 30'000);
}

void WatchlistClient::fetchRecommendations(
    const QString &title, qint64 anilistId,
    std::function<void(bool success, const QList<AniListRecommendation> &results)> callback) {
  const QString clean = title.trimmed();
  if (clean.isEmpty() && anilistId <= 0) {
    if (callback) {
      callback(false, {});
    }
    return;
  }

  const std::optional<qint64> idParam =
      anilistId > 0 ? std::optional<qint64>(anilistId) : std::nullopt;
  callApi(
      WatchlistApi::getAnimeRecommendations(idParam, std::optional<QString>(clean)),
      [callback](const ApiCallResult &result) {
        const QList<AniListRecommendation> results =
            parseApiList<AniListRecommendation>(result, animeRecommendationFromApi);
        if (callback) {
          callback(true, results);
        }
      },
      // A server-side error still proves the daemon answered; only a request
      // that never reached it means the client is offline.
      failReply(callback, QList<AniListRecommendation>{}), 45'000);
}
