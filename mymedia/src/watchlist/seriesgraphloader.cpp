#include "watchlist/seriesgraphloader.h"
#include "watchlist/watchlistclient.h"

#include <QPointer>

SeriesGraphLoader::SeriesGraphLoader(QObject *parent) : QObject(parent) {}

void SeriesGraphLoader::setController(WatchlistClient *controller) {
  if (m_controller == controller) {
    return;
  }
  disconnect(m_watchOrdersUpdatedConn);
  disconnect(m_watchOrderUpdatedConn);
  disconnect(m_showsFetchCompletedConn);
  m_controller = controller;
  if (!m_controller) {
    return;
  }
  m_watchOrdersUpdatedConn = connect(
      m_controller, &WatchlistClient::watchOrdersUpdated, this,
      [this]() { retryAiringFetch(); });
  m_watchOrderUpdatedConn = connect(
      m_controller, &WatchlistClient::watchOrderUpdated, this,
      [this](const QString &, const WatchOrderRecord &) { retryAiringFetch(); });
  m_showsFetchCompletedConn = connect(
      m_controller, &WatchlistClient::showsFetchCompleted, this,
      [this](const QString &, bool) { retryAiringFetch(); });
}

void SeriesGraphLoader::setAnimeContext(const QString &title, quint64 anilistId) {
  m_animeTitle = title.trimmed();
  m_animeId = anilistId;
}

void SeriesGraphLoader::cancel() {
  m_loadSequence.invalidate();
  ++m_airingSeq;
  m_airingLoadToken = 0;
  m_airingWaiting = false;
  m_airingUsedTitleFallback = false;
  m_loadedSeasons.clear();
  m_showId = 0;
}

quint64 SeriesGraphLoader::resolvedAiringId() const {
  if (m_animeId > 0) {
    return m_animeId;
  }
  if (!m_controller || m_watchlistId.isEmpty()) {
    return 0;
  }
  return m_controller->airingAnilistIdFor(m_watchlistId);
}

void SeriesGraphLoader::startAiringFetch(quint64 loadToken) {
  if (!m_controller || m_animeTitle.isEmpty() || !m_loadSequence.isCurrent(loadToken)) {
    return;
  }
  // The watch-order snapshot names the actually airing season; wait for it
  // instead of sending a title-only lookup that would search AniList again.
  if (m_controller->listFetchPending()) {
    m_airingWaiting = true;
    return;
  }
  m_airingWaiting = false;
  const quint64 targetId = resolvedAiringId();
  m_airingUsedTitleFallback = targetId == 0;
  const quint64 requestSeq = ++m_airingSeq;
  const QPointer<SeriesGraphLoader> self(this);
  m_controller->fetchAnimeAiring(
      m_animeTitle, targetId,
      [self, loadToken, requestSeq](bool ok, const AniListAiringSchedule &schedule) {
        if (!self || !self->m_loadSequence.isCurrent(loadToken) ||
            self->m_airingSeq != requestSeq) {
          return;
        }
        if (!ok || schedule.isEmpty()) {
          return;
        }
        emit self->airingScheduleReady(schedule);
        if (self->m_loadedSeasons.isEmpty()) {
          return;
        }
        bool changed = false;
        const QList<SeriesGraphSeason> merged =
            seriesGraphMergeUpcomingEpisodes(self->m_loadedSeasons, schedule, &changed);
        if (changed) {
          self->m_loadedSeasons = merged;
          emit self->seasonsReady(self->m_loadedSeasons, self->m_loadedStartSeason);
        }
      });
}

void SeriesGraphLoader::retryAiringFetch() {
  if (!m_controller || m_airingLoadToken == 0 ||
      !m_loadSequence.isCurrent(m_airingLoadToken)) {
    return;
  }
  if (m_controller->listFetchPending()) {
    return;
  }
  if (m_airingWaiting) {
    startAiringFetch(m_airingLoadToken);
    return;
  }
  // A title-only fallback that later learned the real AniList id re-asks with
  // the id, so the daemon reuses its id-keyed cache and the right season.
  if (m_airingUsedTitleFallback && resolvedAiringId() > 0) {
    startAiringFetch(m_airingLoadToken);
  }
}

void SeriesGraphLoader::load(const QString &searchTerm, quint32 watchedSeasons,
                             const QString &imdbId, qint64 overrideShowId,
                             const QString &watchlistId) {
  const QString term = searchTerm.trimmed();
  m_showId = 0;
  if (!m_controller || term.isEmpty()) {
    emit statusChanged(QStringLiteral("SeriesGraph is unavailable."));
    return;
  }

  const quint64 token = m_loadSequence.next();
  ++m_airingSeq;
  m_airingLoadToken = 0;
  m_airingWaiting = false;
  m_airingUsedTitleFallback = false;
  m_loadedSeasons.clear();
  m_loadedStartSeason = 1;
  m_watchlistId = watchlistId.trimmed();
  emit statusChanged(QStringLiteral("Searching SeriesGraph for '%1'…").arg(term));

  // The reply outlives a panel that moved on or a dialog that closed, so the
  // callback holds a weak pointer instead of a raw `this`. SeriesGraph and
  // AniList are independent: the ratings render without waiting for airing.
  const QPointer<SeriesGraphLoader> self(this);
  m_controller->fetchSeriesGraph(
      term, imdbId, overrideShowId, watchlistId, QString(), 0, watchedSeasons,
      [self, token](bool ok, const SeriesGraphSeries &series, const CommonUi::ApiErrorInfo &error) {
        if (!self || !self->m_loadSequence.isCurrent(token)) {
          return;
        }
        if (!ok) {
          if (error.errorCode == QStringLiteral("SERIESGRAPH_NOT_FOUND")) {
            emit self->statusChanged(QStringLiteral("No matching series found on SeriesGraph."));
            emit self->noMatchFound();
            return;
          }
          const QString detail =
              error.message.isEmpty() ? QStringLiteral("no answer from the daemon") : error.message;
          emit self->statusChanged(QStringLiteral("SeriesGraph unavailable: %1").arg(detail));
          return;
        }

        self->m_showId = series.show.id;
        if (series.show.matchWarning()) {
          emit self->statusChanged(
              QString("Showing '%1' (ID: %2) — IMDb id %3 does not match this title's %4.")
                  .arg(series.show.name)
                  .arg(series.show.id)
                  .arg(series.show.imdbId.isEmpty() ? QStringLiteral("unknown")
                                                    : series.show.imdbId,
                       series.show.expectedImdbId));
        } else {
          emit self->statusChanged(
              QString("Found '%1' (ID: %2).").arg(series.show.name).arg(series.show.id));
        }
        emit self->showResolved(series.show);

        if (!series.seasons.isEmpty()) {
          self->m_loadedSeasons = series.seasons;
          self->m_loadedStartSeason = series.startSeason;
          if (series.airing.id > 0) {
            emit self->airingScheduleReady(series.airing);
          }
          emit self->seasonsReady(series.seasons, series.startSeason);
          if (series.airing.id == 0 && !self->m_animeTitle.isEmpty()) {
            self->m_airingLoadToken = token;
            self->startAiringFetch(token);
          }
        } else {
          emit self->statusChanged(QStringLiteral("No season ratings available for this series."));
        }
      });
}

void SeriesGraphLoader::searchShows(
    const QString &searchTerm,
    std::function<void(QList<SeriesGraphSearchResult>, QString)> done) {
  const QString term = searchTerm.trimmed();
  if (term.isEmpty()) {
    if (done) {
      done({}, QString());
    }
    return;
  }
  if (!m_controller) {
    if (done) {
      done({}, QStringLiteral("SeriesGraph is unavailable."));
    }
    return;
  }

  const quint64 token = m_searchSequence.next();
  const QPointer<SeriesGraphLoader> self(this);
  m_controller->searchSeriesGraphShows(
      term, [self, token, done = std::move(done)](bool ok,
                                                  const QList<SeriesGraphSearchResult> &results,
                                                  const CommonUi::ApiErrorInfo &error) {
        if (!self || !self->m_searchSequence.isCurrent(token) || !done) {
          return;
        }
        if (ok) {
          done(results, QString());
          return;
        }
        done({}, error.message.isEmpty() ? QStringLiteral("SeriesGraph unavailable")
                                         : error.message);
      });
}
