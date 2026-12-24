#pragma once

#include "seriesgraph/seriesgraphmodel.h"

#include <common-qt/query_sequence.h>

#include <QObject>
#include <QString>

#include <functional>

class WatchlistClient;

/// Asks the daemon for a show's episode graph. The provider walk -- title
/// search, IMDb verification, season ratings and AniList's upcoming episodes --
/// lives in watchlistd; this class only sequences requests and reports progress.
/// A watchlist shares one loader between its inline panel and dialog; standalone
/// dialogs may own one for themselves.
class SeriesGraphLoader : public QObject {
  Q_OBJECT
public:
  explicit SeriesGraphLoader(QObject *parent = nullptr);

  void setController(WatchlistClient *controller);

  /// What AniList is airing for an anime: resolved by `anilistId` or, when it
  /// is 0, from the watch order record (`watchlistId`) or by `title`. Empty
  /// both leaves the graph as rated.
  void setAnimeContext(const QString &title, quint64 anilistId = 0);

  qint64 showId() const { return m_showId; }
  void load(const QString &searchTerm, quint32 watchedSeasons,
            const QString &imdbId = QString(), qint64 overrideShowId = 0,
            const QString &watchlistId = QString());
  void cancel();

  void searchShows(const QString &searchTerm,
                   std::function<void(QList<SeriesGraphSearchResult>, QString)> done);

signals:
  void statusChanged(const QString &status);
  /// The show actually plotted, so a view can show its title, year and
  /// synopsis rather than the local item's possibly different metadata.
  void showResolved(const SeriesGraphShow &show);
  void seasonsReady(const QList<SeriesGraphSeason> &seasons, quint32 startSeason);
  /// The schedule the upcoming cells came from, for a caption. Emitted just
  /// before `seasonsReady` when the lookup found one.
  void airingScheduleReady(const AniListAiringSchedule &schedule);
  void noMatchFound();

private:
  quint64 resolvedAiringId() const;
  void startAiringFetch(quint64 loadToken);
  void retryAiringFetch();

  WatchlistClient *m_controller = nullptr;
  QString m_animeTitle;
  quint64 m_animeId = 0;
  QString m_watchlistId;
  QList<SeriesGraphSeason> m_loadedSeasons;
  quint32 m_loadedStartSeason = 1;
  qint64 m_showId = 0;
  quint64 m_airingSeq = 0;
  quint64 m_airingLoadToken = 0;
  bool m_airingWaiting = false;
  bool m_airingUsedTitleFallback = false;
  QMetaObject::Connection m_watchOrdersUpdatedConn;
  QMetaObject::Connection m_watchOrderUpdatedConn;
  QMetaObject::Connection m_showsFetchCompletedConn;
  CommonUi::QuerySequence m_loadSequence;
  CommonUi::QuerySequence m_searchSequence;
};
