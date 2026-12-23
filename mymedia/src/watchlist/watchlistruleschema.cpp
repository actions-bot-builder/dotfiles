#include "watchlist/watchlistrule.h"
#include "core/config.h"
#include <common-qt/date_utils.h>
#include "core/styles.h"
#include "watchlist/watchlistwording.h"

#include <common-qt/json_store.h>
#include <common-qt/prelude.h>

namespace RuleSchema {

const QList<FieldSpec> &fields() {
  // Builders read through these lambdas; evaluate() never names a field, so a
  // DSL name can only exist here (and therefore everywhere).
  static const QList<FieldSpec> specs = {
      {"type", "Media kind: movie, tv, book, manga, novel, game", FieldType::Text,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) { return QVariant(show.type); }},
      {"is_movie", "True for movies", FieldType::Boolean,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) { return QVariant(show.isMovie()); }},
      {"is_backlog", "True when queued in the backlog", FieldType::Boolean,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) { return QVariant(show.isBacklog); }},
      {"is_watched", "True when completed (alias of is_completed)", FieldType::Boolean,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) { return QVariant(show.isCompleted()); }},
      {"is_ignored", "True when the item is ignored", FieldType::Boolean,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) { return QVariant(show.isIgnored); }},
      {"is_deleted", "True when soft-deleted (trash)", FieldType::Boolean,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) { return QVariant(show.isDeleted); }},
      {"is_reading", "True for books, manga and novels", FieldType::Boolean,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) { return QVariant(show.isReading()); }},
      {"is_in_progress", "True when started but not finished", FieldType::Boolean,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) { return QVariant(show.isInProgress()); }},
      {"has_local_media", "True when a local file or folder exists", FieldType::Boolean,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) {
         return QVariant(!show.localPath.isEmpty());
       }},
      {"has_playback_history", "True once mpv has played the item", FieldType::Boolean,
       [](const MediaItem &, const QDateTime &lastPlayed, const QDateTime &) {
         return QVariant(lastPlayed.isValid());
       }},
      {"has_upcoming_release", "True when a release is scheduled with a known date",
       FieldType::Boolean,
       [](const MediaItem &show, const QDateTime &, const QDateTime &now) {
         // "TBA" is not a date: no badge can count down to it and the calendar
         // cannot place it, so it is never treated as a scheduled release.
         const QDate next = CommonUi::Dates::day(show.nextReleaseDate);
         return QVariant(next.isValid() && next >= now.date());
       }},
      {"is_completed", "True when finished", FieldType::Boolean,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) { return QVariant(show.isCompleted()); }},
      {"has_upcoming_premiere", "True when a TV premiere is announced", FieldType::Boolean,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) {
         return QVariant(show.hasIncomingPremiere());
       }},
      {"premiere_has_started", "True when the premiere date has passed", FieldType::Boolean,
       [](const MediaItem &show, const QDateTime &, const QDateTime &now) {
         return QVariant(show.premiereHasStarted(now.date()));
       }},
      {"track_next_season", "True when the user opted to track new seasons", FieldType::Boolean,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) { return QVariant(show.trackNextSeason); }},
      {"has_tracked_season_aired", "True when a tracked show's premiered season is still unwatched",
       FieldType::Boolean,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) {
         return QVariant(show.hasTrackedSeasonAired());
       }},
      {"season_aired_after_mark",
       "True when the newest episode aired after the user's last watched mark", FieldType::Boolean,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) {
         return QVariant(show.hasSeasonAiredAfterMark());
       }},
      {"is_watching_latest_season",
       "True when the newest playback is on the latest available season", FieldType::Boolean,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) {
         return QVariant(show.isWatchingLatestSeason());
       }},
      {"watched_seasons", "Units watched (seasons, chapters, pages)", FieldType::Integer,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) {
         return QVariant(static_cast<int>(show.progress.value_or(0)));
       }},
      {"latest_seasons", "Units available from metadata", FieldType::Integer,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) {
         return QVariant(static_cast<int>(show.totalUnits.value_or(0)));
       }},
      {"seasons_behind", "Available units minus watched units", FieldType::Integer,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) {
         const int watched = static_cast<int>(show.progress.value_or(0));
         const int latest = static_cast<int>(show.totalUnits.value_or(0));
         return QVariant(std::max(0, latest - watched));
       }},
      {"days_since_played", "Days since mpv playback (999999 if never)", FieldType::Integer,
       [](const MediaItem &, const QDateTime &lastPlayed, const QDateTime &now) {
         // Large sentinel when nothing was ever played, so "<= N" style rules
         // fail instead of matching.
         return QVariant(lastPlayed.isValid() ? static_cast<int>(lastPlayed.daysTo(now))
                                              : 999999);
       }},
      {"days_since_mark",
       "Days since the last watched mark, e.g. marking a season watched "
       "(999999 if never)",
       FieldType::Integer,
       [](const MediaItem &show, const QDateTime &, const QDateTime &now) {
         const QDateTime mark = show.lastWatchedMark();
         return QVariant(mark.isValid() ? static_cast<int>(mark.daysTo(now)) : 999999);
       }},
      {"days_until_next_release", "Days until the next scheduled release (999999 if none)",
       FieldType::Integer,
       [](const MediaItem &show, const QDateTime &, const QDateTime &now) {
         const QDate next = CommonUi::Dates::day(show.nextReleaseDate);
         if (!next.isValid()) {
           return QVariant(999999);
         }
         const int days = now.date().daysTo(next);
         return QVariant(days >= 0 ? days : 999999);
       }},
      {"progress", "Raw progress (same as watched_seasons)", FieldType::Integer,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) {
         return QVariant(static_cast<int>(show.progress.value_or(0)));
       }},
      {"total_units", "Raw total units (same as latest_seasons)", FieldType::Integer,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) {
         return QVariant(static_cast<int>(show.totalUnits.value_or(0)));
       }},
      {"status", "Provider or user status text", FieldType::Text,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) { return QVariant(show.status); }},
      {"tags", "User tags; match with contains", FieldType::Tags,
       [](const MediaItem &show, const QDateTime &, const QDateTime &) { return QVariant::fromValue(show.tags); }},
  };
  return specs;
}

const QList<OperatorSpec> &operators() {
  static const QList<OperatorSpec> specs = {
      {Operator::Equals, "equals", {"=="}},
      {Operator::NotEquals, "not_equals", {"!="}},
      {Operator::GreaterThan, "greater_than", {">"}},
      {Operator::GreaterEquals, "greater_equals", {">="}},
      {Operator::LessThan, "less_than", {"<"}},
      {Operator::LessEquals, "less_equals", {"<="}},
      {Operator::Contains, "contains", {}},
      {Operator::NotContains, "not_contains", {}},
  };
  return specs;
}

const QList<PlaceholderSpec> &placeholders() {
  static const QList<PlaceholderSpec> specs = {
      {"{title}", "Title of the media", [](const MediaItem &show, const QDateTime &) { return show.title; }},
      {"{imdb_id}", "Identifier (IMDb ID, OpenLibrary ID, etc.)", [](const MediaItem &show, const QDateTime &) { return show.id; }},
      {"{type}", "Media kind: movie, tv, book, manga, novel, game", [](const MediaItem &show, const QDateTime &) { return show.type; }},
      {"{creator}", "Creator, author, or director", [](const MediaItem &show, const QDateTime &) { return show.creator; }},
      {"{watched}", "Units watched (seasons, chapters, pages)", [](const MediaItem &show,
                       const QDateTime &) { return QString::number(show.progress.value_or(0)); }},
      {"{latest}", "Total units available from metadata", [](const MediaItem &show,
                      const QDateTime &) { return QString::number(show.totalUnits.value_or(0)); }},
      {"{progress}", "Raw progress count (alias of watched)", [](const MediaItem &show,
                        const QDateTime &) { return QString::number(show.progress.value_or(0)); }},
      {"{total_units}", "Total units count (alias of latest)",
       [](const MediaItem &show, const QDateTime &) {
         return QString::number(show.totalUnits.value_or(0));
       }},
      {"{unit_name}", "Unit name (Season, Chapter, Volume, Page)",
       [](const MediaItem &show, const QDateTime &) { return show.unitNameOrDefault(); }},
      {"{next_air}", "Next air date (DD/MM/YYYY)", [](const MediaItem &show,
                        const QDateTime &) { return CommonUi::Dates::dayMonthYear(show.nextReleaseDate); }},
      {"{next_release}", "Next release date (DD/MM/YYYY)",
       [](const MediaItem &show, const QDateTime &) {
         return CommonUi::Dates::dayMonthYear(show.nextReleaseDate);
       }},
      {"{last_air}", "Last air date (DD/MM/YYYY)", [](const MediaItem &show,
                        const QDateTime &) { return CommonUi::Dates::dayMonthYear(show.lastAirDate); }},
      {"{premiere_season}", "Upcoming or started premiere season number",
       [](const MediaItem &show, const QDateTime &) {
         return QString::number(show.premiereSeasonForDisplay());
       }},
      {"{last_played}", "Date last played (DD/MM/YYYY)",
       [](const MediaItem &, const QDateTime &lastPlayed) {
         return lastPlayed.isValid() ? lastPlayed.toString("dd/MM/yyyy") : QString();
       }},
      {"{status}", "Provider or user status text", [](const MediaItem &show, const QDateTime &) { return show.status; }},
      {"{notes}", "Personal notes", [](const MediaItem &show, const QDateTime &) { return show.notes; }},
      {"{synopsis}", "Overview / plot synopsis", [](const MediaItem &show, const QDateTime &) { return show.synopsis; }},
  };
  return specs;
}

const FieldSpec *field(const QString &name) {
  const QString wanted = name.trimmed().toLower();
  for (const auto &spec : fields()) {
    if (spec.name == wanted) {
      return &spec;
    }
  }
  return nullptr;
}

const OperatorSpec *op(const QString &name) {
  const QString wanted = name.trimmed().toLower();
  for (const auto &spec : operators()) {
    if (spec.name == wanted) {
      return &spec;
    }
    for (const auto &alias : spec.aliases) {
      if (alias == wanted) {
        return &spec;
      }
    }
  }
  return nullptr;
}

const PlaceholderSpec *placeholder(const QString &token) {
  for (const auto &spec : placeholders()) {
    if (spec.token == token) {
      return &spec;
    }
  }
  return nullptr;
}

QStringList fieldNames() {
  QStringList names;
  names.reserve(fields().size());
  for (const auto &spec : fields()) {
    names.append(spec.name);
  }
  return names;
}

QStringList operatorNames() {
  QStringList names;
  names.reserve(operators().size());
  for (const auto &spec : operators()) {
    names.append(spec.name);
  }
  return names;
}

QStringList placeholderTokens() {
  QStringList tokens;
  tokens.reserve(placeholders().size());
  for (const auto &spec : placeholders()) {
    tokens.append(spec.token);
  }
  return tokens;
}

bool operatorApplies(FieldType type, const QString &operatorName) {
  const OperatorSpec *spec = op(operatorName);
  if (!spec) {
    return false;
  }
  switch (type) {
  case FieldType::Boolean:
    return spec->op == Operator::Equals || spec->op == Operator::NotEquals;
  case FieldType::Integer:
    return spec->op != Operator::Contains && spec->op != Operator::NotContains;
  case FieldType::Text:
  case FieldType::Tags:
    return spec->op == Operator::Equals || spec->op == Operator::NotEquals ||
           spec->op == Operator::Contains || spec->op == Operator::NotContains;
  }
  return false;
}

QStringList operatorNamesFor(const QString &fieldName) {
  const FieldSpec *spec = field(fieldName);
  if (!spec) {
    return operatorNames();
  }
  QStringList names;
  for (const auto &candidate : operators()) {
    if (operatorApplies(spec->type, candidate.name)) {
      names.append(candidate.name);
    }
  }
  return names;
}

}
