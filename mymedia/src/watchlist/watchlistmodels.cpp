#include "watchlist/watchlistmodels.h"

#include "gen/apimodelfields.h"
#include "watchlist/watchordermodels.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonValue>
#include <common-qt/json_store.h>

namespace {

QString stringValue(const QJsonValue &value) {
  if (value.isString()) {
    return value.toString();
  }
  if (value.isBool()) {
    return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
  }
  if (value.isDouble()) {
    return QString::number(value.toDouble());
  }
  return {};
}

qint64 integerValue(const QJsonValue &value) {
  if (value.isString()) {
    return value.toString().toLongLong();
  }
  if (value.isBool() || value.isDouble()) {
    return value.toVariant().toLongLong();
  }
  return 0;
}

QStringList stringListValue(const QJsonValue &value) {
  QStringList values;
  const QJsonArray array = value.toArray();
  values.reserve(array.size());
  for (const QJsonValue &entry : array) {
    values.append(stringValue(entry));
  }
  return values;
}

QJsonValue dateTimeValue(const QDateTime &value) {
  return value.isValid() ? QJsonValue(value.toUTC().toString(Qt::ISODate)) : QJsonValue();
}

} // namespace

MediaItem mediaItemFromApi(const QJsonObject &api) {
  return MediaItem::fromJsonObject(api);
}

QJsonObject createItemInputFromMedia(const MediaItem &item) {
  QJsonObject input;
  input.insert(QStringLiteral("id"), item.id.trimmed());
  input.insert(QStringLiteral("type"), item.type);
  input.insert(QStringLiteral("title"), item.title.trimmed());
  if (!item.creator.trimmed().isEmpty()) {
    input.insert(QStringLiteral("creator"), item.creator.trimmed());
  }
  if (!item.releaseDate.isEmpty()) {
    input.insert(QStringLiteral("release_date"), item.releaseDate);
  }
  if (item.progress.has_value()) {
    input.insert(QStringLiteral("progress"), static_cast<qint64>(item.progress.value()));
  }
  if (item.totalUnits.has_value()) {
    input.insert(QStringLiteral("total_units"), static_cast<qint64>(item.totalUnits.value()));
  }
  if (!item.unitName.isEmpty()) {
    input.insert(QStringLiteral("unit_name"), item.unitName);
  }
  // A Kindle import has the date before the item exists: a separate patch
  // would race the create and 404.
  if (!item.lastRead.trimmed().isEmpty()) {
    input.insert(QStringLiteral("last_read"), item.lastRead.trimmed());
  }
  if (!item.notes.trimmed().isEmpty()) {
    input.insert(QStringLiteral("notes"), item.notes.trimmed());
  }
  if (!item.synopsis.trimmed().isEmpty()) {
    input.insert(QStringLiteral("synopsis"), item.synopsis.trimmed());
  }
  if (!item.coverUrl.isEmpty()) {
    input.insert(QStringLiteral("cover_url"), item.coverUrl);
  }
  const QStringList tags = CommonUi::normalizeTags(item.tags);
  if (!tags.isEmpty()) {
    input.insert(QStringLiteral("tags"), QJsonArray::fromStringList(tags));
  }
  if (!item.genres.isEmpty()) {
    input.insert(QStringLiteral("genres"), QJsonArray::fromStringList(item.genres));
  }
  if (item.completedAt.isValid()) {
    input.insert(QStringLiteral("completed_at"), dateTimeValue(item.completedAt));
  }
  input.insert(QStringLiteral("is_backlog"), item.isBacklog);
  input.insert(QStringLiteral("is_ignored"), item.isIgnored);
  input.insert(QStringLiteral("completed"), item.isCompleted());
  return input;
}

GameSearchResult gameSearchResultFromApi(const QJsonObject &api) {
  return CommonUi::JsonMapping::fromJson<GameSearchResult>(api);
}

BookSearchResult bookSearchResultFromApi(const QJsonObject &api) {
  return CommonUi::JsonMapping::fromJson<BookSearchResult>(api);
}

AniListMediaSearchResult readingSearchResultFromApi(const QJsonObject &api) {
  return CommonUi::JsonMapping::fromJson<AniListMediaSearchResult>(api);
}

RelatedTitle relatedTitleFromApi(const QJsonObject &api) {
  return CommonUi::JsonMapping::fromJson<RelatedTitle>(api);
}

RelatedItem relatedItemFromApi(const QJsonObject &api) {
  return CommonUi::JsonMapping::fromJson<RelatedItem>(api);
}

AniListRecommendation animeRecommendationFromApi(const QJsonObject &api) {
  return CommonUi::JsonMapping::fromJson<AniListRecommendation>(api);
}

AniListAiringSchedule animeAiringScheduleFromApi(const QJsonObject &api) {
  return CommonUi::JsonMapping::fromJson<AniListAiringSchedule>(api);
}

ImdbSearchResult imdbSearchResultFromApi(const QJsonObject &api) {
  return CommonUi::JsonMapping::fromJson<ImdbSearchResult>(api);
}

SeriesGraphSearchResult seriesGraphSearchResultFromApi(const QJsonObject &api) {
  return CommonUi::JsonMapping::fromJson<SeriesGraphSearchResult>(api);
}

SeriesGraphSeries seriesGraphSeriesFromApi(const QJsonObject &api) {
  SeriesGraphSeries series = CommonUi::JsonMapping::fromJson<SeriesGraphSeries>(api);
  // 0 is not a season: a completed run opens at 1, and a partial answer must not
  // leave the graph pointing at nothing.
  if (series.startSeason == 0) {
    series.startSeason = 1;
  }
  return series;
}

WatchOrderRecord watchOrderRecordFromApi(const QJsonObject &api) {
  WatchOrderRecord record;
  record.anilistId = static_cast<quint64>(integerValue(api.value(QStringLiteral("anilist_id"))));
  record.watchlistId = stringValue(api.value(QStringLiteral("watchlist_id")));
  record.title = stringValue(api.value(QStringLiteral("title")));
  if (api.contains(QStringLiteral("last_checked_at")) &&
      api.value(QStringLiteral("last_checked_at")).isString()) {
    record.lastCheckedAt = QDateTime::fromString(
        api.value(QStringLiteral("last_checked_at")).toString(), Qt::ISODate);
  }
  record.manualOrder = api.value(QStringLiteral("manual_order")).toBool();
  record.airedUnits =
      static_cast<int>(integerValue(api.value(QStringLiteral("aired_units"))));
  record.continuation = stringValue(api.value(QStringLiteral("continuation")));
  record.mainWatchlistId = stringValue(api.value(QStringLiteral("main_watchlist_id")));
  record.latestAiringAnilistId = static_cast<quint64>(
      integerValue(api.value(QStringLiteral("latest_airing_anilist_id"))));
  record.overrides = api.value(QStringLiteral("overrides")).toObject();

  const QJsonArray items = api.value(QStringLiteral("items")).toArray();
  record.entries.reserve(items.size());
  for (const QJsonValue &value : items) {
    if (!value.isObject()) {
      continue;
    }
    const QJsonObject item = value.toObject();
    WatchOrderStoredEntry entry;
    entry.node.id = static_cast<quint64>(integerValue(item.value(QStringLiteral("id"))));
    entry.node.idMal =
        static_cast<quint64>(integerValue(item.value(QStringLiteral("id_mal"))));
    entry.node.titleRomaji = stringValue(item.value(QStringLiteral("title_romaji")));
    entry.node.titleEnglish = stringValue(item.value(QStringLiteral("title_english")));
    entry.node.siteUrl = stringValue(item.value(QStringLiteral("site_url")));
    entry.node.format = stringValue(item.value(QStringLiteral("format")));
    entry.node.episodes =
        static_cast<int>(integerValue(item.value(QStringLiteral("episodes"))));
    entry.node.status = stringValue(item.value(QStringLiteral("status")));
    entry.node.startDate = stringValue(item.value(QStringLiteral("start_date")));
    entry.node.coverImage = stringValue(item.value(QStringLiteral("cover_image")));
    entry.section = watchOrderSectionFromKey(
        stringValue(item.value(QStringLiteral("section"))));
    entry.anchorId =
        static_cast<quint64>(integerValue(item.value(QStringLiteral("anchor_id"))));
    entry.isNew = item.value(QStringLiteral("new")).toBool();
    if (item.value(QStringLiteral("is_new_badge")).isBool()) {
      entry.isNew = item.value(QStringLiteral("is_new_badge")).toBool();
    }
    entry.seen = item.value(QStringLiteral("seen")).toBool();
    entry.linkedWatchlistId =
        stringValue(item.value(QStringLiteral("linked_watchlist_id")));
    entry.season =
        static_cast<int>(integerValue(item.value(QStringLiteral("season"))));
    entry.seasonStarted = item.value(QStringLiteral("season_started")).toBool();
    entry.hasSeasonOverride =
        item.value(QStringLiteral("has_season_override")).toBool();
    entry.ignored = item.value(QStringLiteral("ignored")).toBool();
    entry.hasLinkOverride =
        item.value(QStringLiteral("has_link_override")).toBool();
    entry.statusState = stringValue(item.value(QStringLiteral("status_state")));
    entry.statusText = stringValue(item.value(QStringLiteral("status_text")));
    entry.displayOrder =
        static_cast<int>(integerValue(item.value(QStringLiteral("display_order"))));
    entry.missingEarlier =
        stringListValue(item.value(QStringLiteral("missing_earlier")));
    record.entries.append(entry);
  }
  return record;
}
