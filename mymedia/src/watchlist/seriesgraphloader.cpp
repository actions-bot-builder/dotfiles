#include "watchlist/seriesgraphloader.h"
#include "watchlist/watchlistclient.h"

#include <QPointer>

SeriesGraphLoader::SeriesGraphLoader(QObject *parent) : QObject(parent) {}

void SeriesGraphLoader::setAnimeContext(const QString &title, quint64 anilistId) {
  m_animeTitle = title.trimmed();
  m_animeId = anilistId;
}

void SeriesGraphLoader::cancel() {
  m_loadSequence.invalidate();
  m_showId = 0;
}

void SeriesGraphLoader::load(const QString &searchTerm, quint32 watchedSeasons,
                             const QString &imdbId, qint64 overrideShowId,
                             const QString &watchlistId) {
  const QString term = searchTerm.trimmed();
  m_showId = 0;
  if (!m_client || term.isEmpty()) {
    emit statusChanged(QStringLiteral("SeriesGraph is unavailable."));
    return;
  }

  const quint64 token = m_loadSequence.next();
  emit statusChanged(QStringLiteral("Searching SeriesGraph for '%1'…").arg(term));

  // The reply outlives a panel that moved on or a dialog that closed, so the
  // callback holds a weak pointer instead of a raw `this`.
  const QPointer<SeriesGraphLoader> self(this);
  m_client->fetchSeriesGraph(
      term, imdbId, overrideShowId, watchlistId, m_animeTitle, m_animeId, watchedSeasons,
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
          if (series.airing.id > 0) {
            emit self->airingScheduleReady(series.airing);
          }
          emit self->seasonsReady(series.seasons, series.startSeason);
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
  if (!m_client) {
    if (done) {
      done({}, QStringLiteral("SeriesGraph is unavailable."));
    }
    return;
  }

  const quint64 token = m_searchSequence.next();
  const QPointer<SeriesGraphLoader> self(this);
  m_client->searchSeriesGraphShows(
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
