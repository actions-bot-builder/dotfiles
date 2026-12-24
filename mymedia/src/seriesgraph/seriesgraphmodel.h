#pragma once

#include "core/anilistmodels.h"

#include <QColor>
#include <QList>
#include <QString>
#include <optional>

// SeriesGraph show, season and episode models.

namespace CommonUi {
class HeatmapGridWidget;
}

struct SeriesGraphEpisode {
  int episodeNumber = 0;
  int seasonNumber = 0;
  QString name;
  double rating = 0.0;
  int votes = 0;
  QString airDate;
  QString overview;
  QString tconst;
  /// Scheduled on AniList but unrated/unaired yet: rendered as upcoming rather than a gap.
  bool announced = false;
};

struct SeriesGraphSeason {
  int seasonNumber = 0;
  QList<SeriesGraphEpisode> episodes;
  double averageRating = 0.0;
};

struct SeriesGraphSearchResult {
  qint64 id = 0;
  QString name;
  QString originalName;
  double popularity = 0.0;
  QString firstAirDate;
  QString overview;
  QString posterUrl;
};

struct SeriesGraphShow {
  qint64 id = 0;
  QString name;
  QString year;
  QString synopsis;
  QString imdbId;
  QString expectedImdbId;
  bool imdbMatched = false;

  /// True when the item had an IMDb id and SeriesGraph selected a different
  /// show, so the title/year on screen is not necessarily the item's show.
  bool matchWarning() const { return !expectedImdbId.isEmpty() && !imdbMatched; }
};

/// One daemon answer: the show it resolved, its season ratings, the season to
/// open at, and -- for an anime -- the AniList schedule its upcoming cells came
/// from.
struct SeriesGraphSeries {
  SeriesGraphShow show;
  QList<SeriesGraphSeason> seasons;
  quint32 startSeason = 1;
  AniListAiringSchedule airing;
};

QString seriesGraphDisplayTitle(const SeriesGraphShow &show);
QString seriesGraphImdbId(const QString &itemId);
qint64 parseSeriesGraphShowId(const QString &text);
QColor ratingColor(double rating);
/// Adds AniList's announced episodes the provider does not carry yet to the
/// last season. `changed` reports whether any episode was added.
QList<SeriesGraphSeason> seriesGraphMergeUpcomingEpisodes(
    const QList<SeriesGraphSeason> &seasons, const AniListAiringSchedule &schedule,
    bool *changed = nullptr);
void populateSeriesGraphHeatmap(CommonUi::HeatmapGridWidget *grid,
                 const QList<SeriesGraphSeason> &seasons, quint32 startSeason,
                 int watchedSeason = 0, int watchedEpisode = 0,
                 quint32 watchedSeasons = 0,
                 bool watchedEpisodeFinished = false);
std::optional<SeriesGraphEpisode> seriesGraphEpisodeAt(
  const QList<SeriesGraphSeason> &seasons, quint32 startSeason, int episodeRow,
  int seasonColumn);
