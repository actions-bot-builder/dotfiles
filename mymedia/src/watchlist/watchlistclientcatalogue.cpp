#include "watchlist/watchlistclient.h"
#include "watchlist/watchlistapicall.h"
#include "watchlist/watchlistclientinternal.h"
#include "watchlist/watchlistmodels.h"

#include "OAIAnimeRecommendation.h"
#include "OAIBatchUpdatePreview.h"
#include "OAIBatchUpdateShowsInput.h"
#include "OAIImdbPoster.h"
#include "OAIImdbSearchResult.h"
#include "OAIMetadataPreview.h"
#include "OAIReadingSearchResult.h"
#include "OAISeriesGraphOverride.h"
#include "OAISeriesGraphOverrides.h"
#include "OAISeriesGraphSearchResult.h"
#include "OAIUpdatedCount.h"

#include <common-qt/prelude.h>

using OpenAPI::OAIDefaultApi;
using OpenAPI::OAIHttpRequestWorker;

void WatchlistClient::checkSingleShowTvmaze(
    const QString &imdbId, std::function<void(bool success, const MediaItem &show)> callback) {
  const QString cleanId = imdbId.trimmed();
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("refreshItemMetadata"),
      &OAIDefaultApi::refreshItemMetadataSignalFull,
      &OAIDefaultApi::refreshItemMetadataSignalErrorFull,
      [cleanId](OAIDefaultApi *api) { api->refreshItemMetadata(cleanId); },
      [this, callback](const ApiCallResult &result, const OpenAPI::OAIMediaItem &apiItem) {
        if (!WatchlistClientInternal::isJsonObjectBody(result)) {
          m_serverOnline = result.httpStatus > 0;
          if (callback) {
            callback(false, MediaItem());
          }
          return;
        }
        m_serverOnline = true;
        const MediaItem currentShow = mediaItemFromApi(apiItem);
        updateCachedShow(currentShow);
        fetchShows();
        if (callback) {
          callback(true, currentShow);
        }
      },
      [this, callback](const ApiCallResult &result) {
        // A server-side error still proves the daemon answered; only a request
        // that never reached it means the client is offline.
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, MediaItem());
        }
      });
}

void WatchlistClient::batchUpdateShows(
    bool force, bool includeEnded, bool includeFuture,
    std::function<void(bool success, int updatedCount)> callback) {
  OpenAPI::OAIBatchUpdateShowsInput input;
  input.setForce(force);
  input.setIncludeEnded(includeEnded);
  input.setIncludeFuture(includeFuture);

  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("batchUpdateShows"),
      &OAIDefaultApi::batchUpdateShowsSignalFull, &OAIDefaultApi::batchUpdateShowsSignalErrorFull,
      [input](OAIDefaultApi *api) { api->batchUpdateShows(input); },
      [this, callback](const ApiCallResult &, const OpenAPI::OAIUpdatedCount &summary) {
        m_serverOnline = true;
        const int updatedCount = static_cast<int>(summary.getUpdatedCount());
        if (callback) {
          callback(true, updatedCount);
        }
        fetchShows();
      },
      [this, callback](const ApiCallResult &result) {
        // A server-side refusal still proves the daemon answered.
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, 0);
        }
      },
      // A full scan can run for minutes (the daemon paces provider requests),
      // so this must not inherit the short interactive timeout.
      30 * 60 * 1000);
}

void WatchlistClient::batchUpdatePreview(
    bool force, bool includeEnded, bool includeFuture,
    std::function<void(bool success, int trackedCount, int selectedCount)> callback) {
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("previewBatchUpdateShows"),
      &OAIDefaultApi::previewBatchUpdateShowsSignalFull,
      &OAIDefaultApi::previewBatchUpdateShowsSignalErrorFull,
      [force, includeEnded, includeFuture](OAIDefaultApi *api) {
        api->previewBatchUpdateShows(OpenAPI::OptionalParam<bool>(force),
                                     OpenAPI::OptionalParam<bool>(includeEnded),
                                     OpenAPI::OptionalParam<bool>(includeFuture));
      },
      [this, callback](const ApiCallResult &, const OpenAPI::OAIBatchUpdatePreview &preview) {
        m_serverOnline = true;
        if (callback) {
          callback(true, static_cast<int>(preview.getTrackedCount()),
                   static_cast<int>(preview.getSelectedCount()));
        }
      },
      [this, callback](const ApiCallResult &result) {
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, 0, 0);
        }
      });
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

  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("getMetadataPreview"),
      &OAIDefaultApi::getMetadataPreviewSignalFull,
      &OAIDefaultApi::getMetadataPreviewSignalErrorFull,
      [id, type](OAIDefaultApi *api) {
        api->getMetadataPreview(id, OpenAPI::OptionalParam<QString>(type));
      },
      [this, callback](const ApiCallResult &result,
                       const OpenAPI::OAIMetadataPreview &apiPreview) {
        if (!WatchlistClientInternal::isJsonObjectBody(result)) {
          m_serverOnline = result.httpStatus > 0;
          if (callback) {
            callback(false, MetadataPreview());
          }
          return;
        }
        m_serverOnline = true;
        MetadataPreview preview;
        preview.synopsis = apiPreview.getSynopsis();
        for (const QString &genre : apiPreview.getGenres()) {
          const QString trimmed = genre.trimmed();
          if (!trimmed.isEmpty()) {
            preview.genres.append(trimmed);
          }
        }
        preview.posterUrl = apiPreview.getPosterUrl();
        preview.status = apiPreview.getStatus();
        if (apiPreview.is_total_units_Set() && apiPreview.getTotalUnits() > 0) {
          preview.totalUnits = static_cast<quint32>(apiPreview.getTotalUnits());
        }
        if (callback) {
          callback(true, preview);
        }
      },
      [this, callback](const ApiCallResult &result) {
        // A provider 502 still means the daemon is reachable.
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, MetadataPreview());
        }
      },
      15000);
}

void WatchlistClient::ensureSynopsis(const QString &imdbId) {
  if (imdbId.isEmpty() || m_attemptedSynopsisIds.contains(imdbId) ||
      m_pendingSynopsisIds.contains(imdbId) || hasPendingCreateFor(imdbId)) {
    return;
  }

  for (const MediaItem &s : m_cachedShows) {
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
    for (const MediaItem &s : m_cachedShows) {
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
    // Recorded even for a refusal: the only refusal here is a row the user
    // deleted while the panel was open, and a fresh add clears this on its create.
    m_attemptedSynopsisIds.insert(imdbId);
    if (success && !show.synopsis.isEmpty()) {
      emit synopsisLoaded(imdbId, show.synopsis);
    }
  });
}

void WatchlistClient::refreshShowMetadata(
    const QString &imdbId, std::function<void(bool success, const MediaItem &show)> callback) {
  const QString cleanId = imdbId.trimmed().toLower();
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("refreshItemMetadata"),
      &OAIDefaultApi::refreshItemMetadataSignalFull,
      &OAIDefaultApi::refreshItemMetadataSignalErrorFull,
      [cleanId](OAIDefaultApi *api) { api->refreshItemMetadata(cleanId); },
      [this, callback](const ApiCallResult &result, const OpenAPI::OAIMediaItem &apiItem) {
        if (!WatchlistClientInternal::isJsonObjectBody(result)) {
          m_serverOnline = result.httpStatus > 0;
          if (callback) {
            callback(false, MediaItem{});
          }
          return;
        }
        MediaItem refreshed = mediaItemFromApi(apiItem);
        updateCachedShow(refreshed);
        if (const MediaItem *cached = findCachedShow(refreshed.id)) {
          refreshed = *cached;
        }
        m_serverOnline = true;
        emit showsLoaded(m_cachedShows);
        if (callback) {
          callback(true, refreshed);
        }
      },
      [this, callback](const ApiCallResult &result) {
        // A server-side error still proves the daemon answered; only a request
        // that never reached it means the client is offline.
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, MediaItem{});
        }
      });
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

  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("searchGames"), &OAIDefaultApi::searchGamesSignalFull,
      &OAIDefaultApi::searchGamesSignalErrorFull,
      [clean](OAIDefaultApi *api) { api->searchGames(clean); },
      [this, callback](const ApiCallResult &,
                       const QList<OpenAPI::OAIGameSearchResult> &apiResults) {
        m_serverOnline = true;
        QList<GameSearchResult> results;
        for (const OpenAPI::OAIGameSearchResult &apiResult : apiResults) {
          GameSearchResult game = gameSearchResultFromApi(apiResult);
          if (game.id.isEmpty() || game.title.isEmpty()) {
            continue;
          }
          results.append(game);
        }
        if (callback) {
          callback(true, results);
        }
      },
      [this, callback](const ApiCallResult &result) {
        // A server-side error still proves the daemon answered; only a request
        // that never reached it means the client is offline.
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, {});
        }
      });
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

  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("searchImdb"), &OAIDefaultApi::searchImdbSignalFull,
      &OAIDefaultApi::searchImdbSignalErrorFull,
      [clean](OAIDefaultApi *api) { api->searchImdb(clean); },
      [this, callback](const ApiCallResult &,
                       const QList<OpenAPI::OAIImdbSearchResult> &apiResults) {
        m_serverOnline = true;
        QList<ImdbSearchResult> results;
        results.reserve(apiResults.size());
        for (const OpenAPI::OAIImdbSearchResult &apiResult : apiResults) {
          const ImdbSearchResult result = imdbSearchResultFromApi(apiResult);
          if (!result.imdbId.isEmpty() && !result.title.isEmpty()) {
            results.append(result);
          }
        }
        if (callback) {
          callback(true, results);
        }
      },
      [this, callback](const ApiCallResult &result) {
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, {});
        }
      });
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

  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("getImdbPoster"),
      &OAIDefaultApi::getImdbPosterSignalFull, &OAIDefaultApi::getImdbPosterSignalErrorFull,
      [id, cleanTitle](OAIDefaultApi *api) {
        api->getImdbPoster(
            id.isEmpty() ? OpenAPI::OptionalParam<QString>()
                         : OpenAPI::OptionalParam<QString>(id),
            cleanTitle.isEmpty() ? OpenAPI::OptionalParam<QString>()
                                 : OpenAPI::OptionalParam<QString>(cleanTitle));
      },
      [this, callback](const ApiCallResult &result, const OpenAPI::OAIImdbPoster &poster) {
        if (!WatchlistClientInternal::isJsonObjectBody(result)) {
          m_serverOnline = result.httpStatus > 0;
          if (callback) {
            callback(false, QString());
          }
          return;
        }
        m_serverOnline = true;
        if (callback) {
          callback(true, poster.is_image_url_Set() ? poster.getImageUrl() : QString());
        }
      },
      [this, callback](const ApiCallResult &result) {
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, QString());
        }
      });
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

  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("searchBooks"), &OAIDefaultApi::searchBooksSignalFull,
      &OAIDefaultApi::searchBooksSignalErrorFull,
      [clean](OAIDefaultApi *api) { api->searchBooks(clean); },
      [this, callback](const ApiCallResult &,
                       const QList<OpenAPI::OAIBookSearchResult> &apiResults) {
        m_serverOnline = true;
        QList<BookSearchResult> results;
        results.reserve(apiResults.size());
        for (const OpenAPI::OAIBookSearchResult &apiResult : apiResults) {
          BookSearchResult book = bookSearchResultFromApi(apiResult);
          if (book.id.isEmpty() || book.title.isEmpty()) {
            continue;
          }
          results.append(book);
        }
        callback(true, results, {});
      },
      [this, callback](const ApiCallResult &result) {
        // A server-side error still proves the daemon answered; only a request
        // that never reached it means the client is offline.
        m_serverOnline = result.httpStatus > 0;
        callback(false, {}, WatchlistGateway::describeFailure(QStringLiteral("searchBooks"), result));
      });
}

void WatchlistClient::searchSeriesGraphShows(
    const QString &query,
    std::function<void(bool success, const QList<SeriesGraphSearchResult> &results,
                       const CommonUi::ApiErrorInfo &error)> callback) {
  const QString clean = query.trimmed();
  if (clean.isEmpty()) {
    if (callback) {
      callback(false, {}, {});
    }
    return;
  }

  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("searchSeriesGraphShows"),
      &OAIDefaultApi::searchSeriesGraphShowsSignalFull,
      &OAIDefaultApi::searchSeriesGraphShowsSignalErrorFull,
      [clean](OAIDefaultApi *api) { api->searchSeriesGraphShows(clean); },
      [this, callback](const ApiCallResult &,
                       const QList<OpenAPI::OAISeriesGraphSearchResult> &apiResults) {
        m_serverOnline = true;
        QList<SeriesGraphSearchResult> results;
        results.reserve(apiResults.size());
        for (const OpenAPI::OAISeriesGraphSearchResult &apiResult : apiResults) {
          const SeriesGraphSearchResult result = seriesGraphSearchResultFromApi(apiResult);
          if (result.id <= 0 || result.name.isEmpty()) {
            continue;
          }
          results.append(result);
        }
        if (callback) {
          callback(true, results, {});
        }
      },
      [this, callback](const ApiCallResult &result) {
        // A provider 502 still means the daemon is reachable.
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, {},
                   WatchlistGateway::describeFailure(QStringLiteral("searchSeriesGraphShows"),
                                                     result));
        }
      },
      30'000);
}

void WatchlistClient::fetchSeriesGraph(
    const QString &title, const QString &imdbId, qint64 showId, const QString &watchlistId,
    const QString &animeTitle, quint64 anilistId, quint32 watchedSeasons,
    std::function<void(bool success, const SeriesGraphSeries &series,
                       const CommonUi::ApiErrorInfo &error)> callback) {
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
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("getSeriesGraph"),
      &OAIDefaultApi::getSeriesGraphSignalFull, &OAIDefaultApi::getSeriesGraphSignalErrorFull,
      [cleanTitle, cleanImdbId, showId, cleanWatchlistId, cleanAnimeTitle, anilistId,
       watchedSeasons](OAIDefaultApi *api) {
        api->getSeriesGraph(
            cleanTitle,
            cleanImdbId.isEmpty() ? OpenAPI::OptionalParam<QString>()
                                  : OpenAPI::OptionalParam<QString>(cleanImdbId),
            showId > 0 ? OpenAPI::OptionalParam<qint64>(showId)
                       : OpenAPI::OptionalParam<qint64>(),
            cleanWatchlistId.isEmpty() ? OpenAPI::OptionalParam<QString>()
                                       : OpenAPI::OptionalParam<QString>(cleanWatchlistId),
            anilistId > 0 ? OpenAPI::OptionalParam<qint64>(static_cast<qint64>(anilistId))
                          : OpenAPI::OptionalParam<qint64>(),
            cleanAnimeTitle.isEmpty() ? OpenAPI::OptionalParam<QString>()
                                      : OpenAPI::OptionalParam<QString>(cleanAnimeTitle),
            watchedSeasons > 0
                ? OpenAPI::OptionalParam<qint32>(static_cast<qint32>(watchedSeasons))
                : OpenAPI::OptionalParam<qint32>());
      },
      [this, callback](const ApiCallResult &, const OpenAPI::OAISeriesGraphSeries &apiSeries) {
        m_serverOnline = true;
        if (callback) {
          callback(true, seriesGraphSeriesFromApi(apiSeries), {});
        }
      },
      [this, callback](const ApiCallResult &result) {
        // A provider 502 still means the daemon is reachable.
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, {},
                   WatchlistGateway::describeFailure(QStringLiteral("getSeriesGraph"), result));
        }
      },
      // Allow extra time for multi-step provider lookups on the daemon.
      60'000);
}

qint64 WatchlistClient::cachedSeriesGraphOverride(const QString &watchlistId) const {
  return m_seriesGraphOverrides.value(watchlistId.trimmed().toLower(), 0);
}

void WatchlistClient::fetchSeriesGraphOverrides(std::function<void(bool)> callback) {
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("getSeriesGraphOverrides"),
      &OAIDefaultApi::getSeriesGraphOverridesSignalFull,
      &OAIDefaultApi::getSeriesGraphOverridesSignalErrorFull,
      [](OAIDefaultApi *api) { api->getSeriesGraphOverrides(); },
      [this, callback](const ApiCallResult &, const OpenAPI::OAISeriesGraphOverrides &summary) {
        m_serverOnline = true;
        m_seriesGraphOverrides.clear();
        const QMap<QString, qint64> overrides = summary.getOverrides();
        for (auto it = overrides.cbegin(); it != overrides.cend(); ++it) {
          if (it.value() > 0) {
            m_seriesGraphOverrides.insert(it.key().trimmed().toLower(), it.value());
          }
        }
        if (callback) {
          callback(true);
        }
      },
      [this, callback](const ApiCallResult &result) {
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false);
        }
      });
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
  OpenAPI::OAISeriesGraphOverride body;
  body.setShowId(showId);
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("setSeriesGraphOverride"),
      &OAIDefaultApi::setSeriesGraphOverrideSignalFull,
      &OAIDefaultApi::setSeriesGraphOverrideSignalErrorFull,
      [cleanId, body](OAIDefaultApi *api) { api->setSeriesGraphOverride(cleanId, body); },
      [this, cleanId, showId, callback](const ApiCallResult &) {
        m_serverOnline = true;
        m_seriesGraphOverrides.insert(cleanId, showId);
        if (callback) {
          callback(true);
        }
      },
      [this, callback](const ApiCallResult &result) {
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false);
        }
      });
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
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("clearSeriesGraphOverride"),
      &OAIDefaultApi::clearSeriesGraphOverrideSignalFull,
      &OAIDefaultApi::clearSeriesGraphOverrideSignalErrorFull,
      [cleanId](OAIDefaultApi *api) { api->clearSeriesGraphOverride(cleanId); },
      [this, cleanId, callback](const ApiCallResult &) {
        m_serverOnline = true;
        m_seriesGraphOverrides.remove(cleanId);
        if (callback) {
          callback(true);
        }
      },
      [this, callback](const ApiCallResult &result) {
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false);
        }
      });
}

void WatchlistClient::syncCalendar(std::function<void(bool success, bool deferred)> callback) {
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("syncCalendar"), &OAIDefaultApi::syncCalendarSignalFull,
      &OAIDefaultApi::syncCalendarSignalErrorFull, [](OAIDefaultApi *api) { api->syncCalendar(); },
      [callback](const ApiCallResult &result, const OpenAPI::OAIStatusInfo &info) {
        if (!WatchlistClientInternal::isJsonObjectBody(result)) {
          if (callback) {
            callback(false, false);
          }
          return;
        }
        const QString status = info.getStatus();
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

  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("searchReading"), &OAIDefaultApi::searchReadingSignalFull,
      &OAIDefaultApi::searchReadingSignalErrorFull,
      [clean, lightNovel](OAIDefaultApi *api) {
        api->searchReading(clean,
                           OpenAPI::OptionalParam<QString>(lightNovel ? QStringLiteral("novel")
                                                                      : QStringLiteral("manga")));
      },
      [this, callback](const ApiCallResult &,
                       const QList<OpenAPI::OAIReadingSearchResult> &apiResults) {
        m_serverOnline = true;
        QList<AniListMediaSearchResult> results;
        results.reserve(apiResults.size());
        for (const OpenAPI::OAIReadingSearchResult &apiResult : apiResults) {
          results.append(readingSearchResultFromApi(apiResult));
        }
        if (callback) {
          callback(true, results);
        }
      },
      [this, callback](const ApiCallResult &result) {
        // A server-side error still proves the daemon answered; only a request
        // that never reached it means the client is offline.
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, {});
        }
      },
      30'000);
}

bool WatchlistClient::hasCachedRelatedTitles(const QString &imdbId) const {
  const QString clean = imdbId.trimmed().toLower();
  if (clean.isEmpty()) {
    return false;
  }
  if (m_relatedTitlesCache.contains(clean)) {
    return true;
  }
  const QString configDir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
  const QString path = configDir + QStringLiteral("/mymedia/related_titles/") + clean + QStringLiteral(".json");
  if (QFileInfo::exists(path)) {
    const_cast<WatchlistClient *>(this)->cachedRelatedTitles(clean);
    return m_relatedTitlesCache.contains(clean);
  }
  return false;
}

QList<RelatedTitle> WatchlistClient::cachedRelatedTitles(const QString &imdbId) const {
  const QString clean = imdbId.trimmed().toLower();
  if (clean.isEmpty()) {
    return {};
  }
  if (!m_relatedTitlesCache.contains(clean)) {
    const QString configDir = QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation);
    const QString path = configDir + QStringLiteral("/mymedia/related_titles/") + clean + QStringLiteral(".json");
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) {
      const QJsonDocument doc = QJsonDocument::fromJson(file.readAll());
      if (doc.isObject()) {
        const QJsonArray related = doc.object().value(QStringLiteral("related")).toArray();
        QList<RelatedTitle> results;
        results.reserve(related.size());
        for (const QJsonValue &val : related) {
          if (val.isObject()) {
            const QJsonObject obj = val.toObject();
            RelatedTitle t;
            t.id = obj.value(QStringLiteral("id")).toString();
            t.title = obj.value(QStringLiteral("title")).toString();
            t.relation = obj.value(QStringLiteral("relation")).toString();
            t.year = obj.value(QStringLiteral("year")).toInt();
            t.type = obj.value(QStringLiteral("type")).toString();
            t.posterUrl = obj.value(QStringLiteral("poster_url")).toString();
            t.releaseDate = obj.value(QStringLiteral("release_date")).toString();
            t.imdbRating = obj.value(QStringLiteral("imdb_rating")).toDouble();
            t.imdbVotes = obj.value(QStringLiteral("imdb_votes")).toInteger();
            results.append(t);
          }
        }
        const_cast<WatchlistClient *>(this)->m_relatedTitlesCache.insert(clean, results);
      }
    }
  }
  return m_relatedTitlesCache.value(clean);
}

void WatchlistClient::fetchRelatedTitles(
    const QString &imdbId,
    std::function<void(bool success, const QList<RelatedTitle> &results,
                       const CommonUi::ApiErrorInfo &error)> callback) {
  const QString clean = imdbId.trimmed();
  if (clean.isEmpty()) {
    if (callback) {
      callback(false, {}, {});
    }
    return;
  }
  const QString cacheKey = clean.toLower();

  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("getRelatedTitles"),
      &OAIDefaultApi::getRelatedTitlesSignalFull,
      &OAIDefaultApi::getRelatedTitlesSignalErrorFull,
      [clean](OAIDefaultApi *api) { api->getRelatedTitles(clean); },
      [this, cacheKey, callback](const ApiCallResult &,
                                 const QList<OpenAPI::OAIRelatedTitle> &apiResults) {
        m_serverOnline = true;
        QList<RelatedTitle> results;
        results.reserve(apiResults.size());
        for (const OpenAPI::OAIRelatedTitle &apiResult : apiResults) {
          results.append(relatedTitleFromApi(apiResult));
        }
        m_relatedTitlesCache.insert(cacheKey, results);
        if (callback) {
          callback(true, results, {});
        }
      },
      [this, callback](const ApiCallResult &result) {
        // Any HTTP response still means the daemon is reachable.
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, {},
                   WatchlistGateway::describeFailure(QStringLiteral("getRelatedTitles"), result));
        }
      },
      60'000);
}

void WatchlistClient::fetchRelatedItems(
    std::function<void(bool success, const QList<RelatedItem> &items)> callback) {
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("listRelatedItems"),
      &OAIDefaultApi::listRelatedItemsSignalFull,
      &OAIDefaultApi::listRelatedItemsSignalErrorFull,
      [](OAIDefaultApi *api) { api->listRelatedItems(); },
      [this, callback](const ApiCallResult &,
                       const QList<OpenAPI::OAIRelatedItem> &apiResults) {
        m_serverOnline = true;
        QList<RelatedItem> items;
        items.reserve(apiResults.size());
        for (const OpenAPI::OAIRelatedItem &apiResult : apiResults) {
          items.append(relatedItemFromApi(apiResult));
        }
        if (callback) {
          callback(true, items);
        }
      },
      [this, callback](const ApiCallResult &result) {
        // Keep what is already shown: an unreachable daemon is not an empty list.
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, {});
        }
      },
      60'000);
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
  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("hideRelatedItem"),
      &OAIDefaultApi::hideRelatedItemSignalFull,
      &OAIDefaultApi::hideRelatedItemSignalErrorFull,
      [cleanId](OAIDefaultApi *api) { api->hideRelatedItem(cleanId); },
      [this, callback](const ApiCallResult &) {
        m_serverOnline = true;
        if (callback) {
          callback(true);
        }
      },
      [this, callback](const ApiCallResult &result) {
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false);
        }
      },
      30'000);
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

  WatchlistApiCall::call(
      this, m_gateway, QStringLiteral("getAnimeRecommendations"),
      &OAIDefaultApi::getAnimeRecommendationsSignalFull,
      &OAIDefaultApi::getAnimeRecommendationsSignalErrorFull,
      [clean, anilistId](OAIDefaultApi *api) {
        OpenAPI::OptionalParam<qint64> idParam;
        if (anilistId > 0) {
          idParam = OpenAPI::OptionalParam<qint64>(anilistId);
        }
        api->getAnimeRecommendations(idParam, OpenAPI::OptionalParam<QString>(clean));
      },
      [this, callback](const ApiCallResult &,
                       const QList<OpenAPI::OAIAnimeRecommendation> &apiResults) {
        m_serverOnline = true;
        QList<AniListRecommendation> results;
        results.reserve(apiResults.size());
        for (const OpenAPI::OAIAnimeRecommendation &apiResult : apiResults) {
          results.append(animeRecommendationFromApi(apiResult));
        }
        if (callback) {
          callback(true, results);
        }
      },
      [this, callback](const ApiCallResult &result) {
        // A server-side error still proves the daemon answered; only a request
        // that never reached it means the client is offline.
        m_serverOnline = result.httpStatus > 0;
        if (callback) {
          callback(false, {});
        }
      },
      45'000);
}
