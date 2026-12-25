#include "seriesgraph/seriesgraphmodel.h"
#include <common-qt/prelude.h>
#include "core/config.h"
#include "app/styles.h"

#include <common-qt/design_tokens.h>
#include <common-qt/heatmap_grid_widget.h>
#include <common-qt/json_store.h>
#include <common-qt/theme.h>
#include <common-qt/widgets.h>

#include <common-qt/date_utils.h>

#include <QSet>

#include <algorithm>


QColor ratingColor(double rating) {
  return CommonUi::scoreColor(rating);
}

QList<SeriesGraphSeason> seriesGraphMergeUpcomingEpisodes(
    const QList<SeriesGraphSeason> &seasons, const AniListAiringSchedule &schedule,
    bool *changed) {
  if (changed) {
    *changed = false;
  }
  if (seasons.isEmpty() || schedule.upcoming.isEmpty()) {
    return seasons;
  }
  QList<SeriesGraphSeason> merged = seasons;
  SeriesGraphSeason &last = merged.last();
  QSet<int> known;
  for (const SeriesGraphEpisode &episode : last.episodes) {
    known.insert(episode.episodeNumber);
  }
  bool added = false;
  for (const AniListAiringEpisode &airing : schedule.upcoming) {
    if (airing.episode <= 0 || known.contains(airing.episode)) {
      continue;
    }
    SeriesGraphEpisode episode;
    episode.seasonNumber = last.seasonNumber;
    episode.episodeNumber = airing.episode;
    episode.airDate =
        airing.airDate().toString(QStringLiteral("yyyy-MM-dd"));
    episode.announced = true;
    last.episodes.append(episode);
    known.insert(airing.episode);
    added = true;
  }
  if (!added) {
    return seasons;
  }
  std::stable_sort(last.episodes.begin(), last.episodes.end(),
                   [](const SeriesGraphEpisode &left, const SeriesGraphEpisode &right) {
                     return left.episodeNumber < right.episodeNumber;
                   });
  if (changed) {
    *changed = true;
  }
  return merged;
}

void populateSeriesGraphHeatmap(CommonUi::HeatmapGridWidget *grid,
                               const QList<SeriesGraphSeason> &seasons, quint32 startSeason,
                               int watchedSeason, int watchedEpisode,
                               quint32 watchedSeasons,
                               bool watchedEpisodeFinished) {
  if (!grid) {
    return;
  }

  QList<SeriesGraphSeason> visibleSeasons;
  int maxEpisodes = 0;
  for (const SeriesGraphSeason &season : seasons) {
    if (static_cast<quint32>(season.seasonNumber) < startSeason) {
      continue;
    }
    visibleSeasons.append(season);
    maxEpisodes = qMax(maxEpisodes, season.episodes.size());
  }

  QStringList episodeHeaders;
  for (int episode = 0; episode < maxEpisodes; ++episode) {
    episodeHeaders.append(QStringLiteral("E%1").arg(episode + 1));
  }

  QStringList seasonHeaders;
  QList<CommonUi::HeatmapGridWidget::Cell> cells;
  const bool hasEpisodeHistory = watchedSeason > 0 && watchedEpisode > 0;
  // REGRESSION GUARD: Use token alpha (~70) so slashed-watched cells stay
  // recognizable without obscuring high-rating digits (9.0 / 9.2).
  QColor watchedOverlayColor = CommonUi::themeColor(CommonUi::ColorRole::Accent).darker(135);
  watchedOverlayColor.setAlpha(CommonUi::DesignTokens::Heatmap::WatchedOverlayAlpha);
  for (int seasonIndex = 0; seasonIndex < visibleSeasons.size(); ++seasonIndex) {
    const SeriesGraphSeason &season = visibleSeasons.at(seasonIndex);
    seasonHeaders.append(QStringLiteral("S%1").arg(season.seasonNumber));
    for (int episodeIndex = 0; episodeIndex < season.episodes.size(); ++episodeIndex) {
      const SeriesGraphEpisode &episode = season.episodes.at(episodeIndex);
      CommonUi::HeatmapGridWidget::Cell cell;
      cell.row = episodeIndex;
      cell.col = seasonIndex;
      cell.value = episode.rating;
      cell.displayText = episode.rating > 0.0 ? QString::number(episode.rating, 'f', 1)
                                               : QStringLiteral("-");
      cell.textColor = CommonUi::scoreInkColor(episode.rating);
      cell.dashedBorder = episode.announced;
      const bool watchedByEpisode =
          hasEpisodeHistory &&
          (episode.seasonNumber < watchedSeason ||
           (episode.seasonNumber == watchedSeason &&
            (episode.episodeNumber < watchedEpisode ||
             (episode.episodeNumber == watchedEpisode && watchedEpisodeFinished))));
      const bool watchedBySeason =
          !hasEpisodeHistory && watchedSeasons > 0 && episode.seasonNumber > 0 &&
          static_cast<quint32>(episode.seasonNumber) <= watchedSeasons;
      if (watchedByEpisode || watchedBySeason) {
        cell.overlayColor = watchedOverlayColor;
        cell.diagonalLine = true;
      }
      const QString episodeName = episode.name.isEmpty() ? QStringLiteral("Episode") : episode.name;
      const QString rating = episode.rating > 0.0 ? QString::number(episode.rating, 'f', 1)
                                                   : QStringLiteral("-");
      cell.tooltip = QStringLiteral("S%1E%2: %3 · ★ %4 (%5 reviews)")
                         .arg(episode.seasonNumber)
                         .arg(episode.episodeNumber)
                         .arg(episodeName, rating)
                         .arg(episode.votes);
      const QDate airDate = CommonUi::Dates::day(episode.airDate);
      if (episode.announced) {
        cell.tooltip += airDate.isValid()
                            ? QStringLiteral(" · airs %1")
                                  .arg(airDate.toString(QStringLiteral("d MMM yyyy")))
                            : QStringLiteral(" · not aired yet");
      } else if (airDate.isValid()) {
        cell.tooltip += QStringLiteral(" · aired %1")
                            .arg(airDate.toString(QStringLiteral("d MMM yyyy")));
      }
      cells.append(cell);
    }
  }

  grid->setData(episodeHeaders, seasonHeaders, cells);
  grid->setTransposed(true);
  grid->setColorRamp([](double rating) { return ratingColor(rating); });
  grid->setMarkedColor(CommonUi::themeColor(CommonUi::ColorRole::Error));

  int markedRow = -1;
  int markedCol = -1;
  if (watchedSeason > 0 && watchedEpisode > 0) {
    for (int col = 0; col < visibleSeasons.size(); ++col) {
      const SeriesGraphSeason &season = visibleSeasons.at(col);
      if (season.seasonNumber != watchedSeason) {
        continue;
      }
      for (int row = 0; row < season.episodes.size(); ++row) {
        if (season.episodes.at(row).episodeNumber == watchedEpisode) {
          markedRow = row;
          markedCol = col;
          break;
        }
      }
      break;
    }
  }
  grid->setMarkedCoordinate(markedRow, markedCol);
}

std::optional<SeriesGraphEpisode> seriesGraphEpisodeAt(
    const QList<SeriesGraphSeason> &seasons, quint32 startSeason, int episodeRow,
    int seasonColumn) {
  int visibleColumn = 0;
  for (const SeriesGraphSeason &season : seasons) {
    if (static_cast<quint32>(season.seasonNumber) < startSeason) {
      continue;
    }
    if (visibleColumn++ != seasonColumn) {
      continue;
    }
    if (episodeRow >= 0 && episodeRow < season.episodes.size()) {
      return season.episodes.at(episodeRow);
    }
    return std::nullopt;
  }
  return std::nullopt;
}

QString seriesGraphDisplayTitle(const SeriesGraphShow &show) {
  QString name = show.name.trimmed();
  if (show.year.isEmpty()) {
    return name;
  }
  return QStringLiteral("%1 (%2)").arg(name, show.year);
}

QString seriesGraphImdbId(const QString &itemId) {
  static const QRegularExpression imdbId(QStringLiteral("^tt\\d+$"),
                                         QRegularExpression::CaseInsensitiveOption);
  const QString id = itemId.trimmed();
  return imdbId.match(id).hasMatch() ? id : QString();
}

qint64 parseSeriesGraphShowId(const QString &text) {
  static const QRegularExpression digits(QStringLiteral(R"((\d{2,}))"));
  const auto match = digits.match(text);
  if (!match.hasMatch()) {
    return 0;
  }
  bool ok = false;
  const qint64 id = match.captured(1).toLongLong(&ok);
  return ok && id > 0 ? id : 0;
}
