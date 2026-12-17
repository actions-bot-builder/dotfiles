#include "watchlist/watchlistmodels.h"

#include "gen/apimodelfields.h"

#include "OAIAnimeAiringSchedule.h"
#include "OAIAnimeRecommendation.h"
#include "OAIBookSearchResult.h"
#include "OAICreateItemInput.h"
#include "OAIGameSearchResult.h"
#include "OAIImdbSearchResult.h"
#include "OAIMediaItem.h"
#include "OAIReadingSearchResult.h"
#include "OAIRelatedItem.h"
#include "OAIRelatedTitle.h"
#include "OAISeriesGraphSearchResult.h"
#include "OAISeriesGraphSeries.h"
#include "OAIWatchOrderRecord.h"

#include "watchlist/watchordermodels.h"

#include <QDateTime>
#include <common-qt/json_store.h>

MediaItem mediaItemFromApi(const OpenAPI::OAIMediaItem &api) {
  return MediaItem::fromJsonObject(api.asJsonObject());
}

OpenAPI::OAICreateItemInput createItemInputFromMedia(const MediaItem &item) {
  OpenAPI::OAICreateItemInput input;
  input.setId(item.id.trimmed());
  input.setType(item.type);
  input.setTitle(item.title.trimmed());
  if (!item.creator.trimmed().isEmpty()) {
    input.setCreator(item.creator.trimmed());
  }
  if (!item.releaseDate.isEmpty()) {
    input.setReleaseDate(item.releaseDate);
  }
  if (item.progress.has_value()) {
    input.setProgress(static_cast<qint64>(item.progress.value()));
  }
  if (item.totalUnits.has_value()) {
    input.setTotalUnits(static_cast<qint64>(item.totalUnits.value()));
  }
  if (!item.unitName.isEmpty()) {
    input.setUnitName(item.unitName);
  }
  // A Kindle import has the date before the item exists: a separate patch
  // would race the create and 404.
  if (!item.lastRead.trimmed().isEmpty()) {
    input.setLastRead(item.lastRead.trimmed());
  }
  if (!item.notes.trimmed().isEmpty()) {
    input.setNotes(item.notes.trimmed());
  }
  if (!item.synopsis.trimmed().isEmpty()) {
    input.setSynopsis(item.synopsis.trimmed());
  }
  if (!item.coverUrl.isEmpty()) {
    input.setCoverUrl(item.coverUrl);
  }
  const QStringList tags = CommonUi::normalizeTags(item.tags);
  if (!tags.isEmpty()) {
    input.setTags(tags);
  }
  if (!item.genres.isEmpty()) {
    input.setGenres(item.genres);
  }
  if (item.completedAt.isValid()) {
    input.setCompletedAt(item.completedAt.toUTC());
  }
  input.setIsBacklog(item.isBacklog);
  input.setIsIgnored(item.isIgnored);
  input.setCompleted(item.isCompleted());
  return input;
}

GameSearchResult gameSearchResultFromApi(const OpenAPI::OAIGameSearchResult &api) {
  return CommonUi::JsonMapping::fromJson<GameSearchResult>(api.asJsonObject());
}

BookSearchResult bookSearchResultFromApi(const OpenAPI::OAIBookSearchResult &api) {
  return CommonUi::JsonMapping::fromJson<BookSearchResult>(api.asJsonObject());
}

AniListMediaSearchResult readingSearchResultFromApi(
    const OpenAPI::OAIReadingSearchResult &api) {
  return CommonUi::JsonMapping::fromJson<AniListMediaSearchResult>(api.asJsonObject());
}

RelatedTitle relatedTitleFromApi(const OpenAPI::OAIRelatedTitle &api) {
  return CommonUi::JsonMapping::fromJson<RelatedTitle>(api.asJsonObject());
}

RelatedItem relatedItemFromApi(const OpenAPI::OAIRelatedItem &api) {
  return CommonUi::JsonMapping::fromJson<RelatedItem>(api.asJsonObject());
}

AniListRecommendation animeRecommendationFromApi(const OpenAPI::OAIAnimeRecommendation &api) {
  return CommonUi::JsonMapping::fromJson<AniListRecommendation>(api.asJsonObject());
}

AniListAiringSchedule animeAiringScheduleFromApi(
    const OpenAPI::OAIAnimeAiringSchedule &api) {
  return CommonUi::JsonMapping::fromJson<AniListAiringSchedule>(api.asJsonObject());
}

ImdbSearchResult imdbSearchResultFromApi(const OpenAPI::OAIImdbSearchResult &api) {
  return CommonUi::JsonMapping::fromJson<ImdbSearchResult>(api.asJsonObject());
}

SeriesGraphSearchResult seriesGraphSearchResultFromApi(
    const OpenAPI::OAISeriesGraphSearchResult &api) {
  return CommonUi::JsonMapping::fromJson<SeriesGraphSearchResult>(api.asJsonObject());
}

SeriesGraphSeries seriesGraphSeriesFromApi(const OpenAPI::OAISeriesGraphSeries &api) {
  SeriesGraphSeries series =
      CommonUi::JsonMapping::fromJson<SeriesGraphSeries>(api.asJsonObject());
  // 0 is not a season: a completed run opens at 1, and a partial answer must not
  // leave the graph pointing at nothing.
  if (series.startSeason == 0) {
    series.startSeason = 1;
  }
  return series;
}

WatchOrderRecord watchOrderRecordFromApi(const OpenAPI::OAIWatchOrderRecord &api) {
  WatchOrderRecord record;
  record.anilistId =
      api.is_anilist_id_Set() ? static_cast<quint64>(api.getAnilistId()) : 0;

  record.watchlistId = api.getWatchlistId();
  record.title = api.getTitle();
  if (api.is_last_checked_at_Set()) {
    record.lastCheckedAt = api.getLastCheckedAt();
  }
  record.manualOrder = api.is_manual_order_Set() && api.isManualOrder();
  record.airedUnits = api.is_aired_units_Set() ? api.getAiredUnits() : 0;
  record.continuation = api.getContinuation();
  record.mainWatchlistId = api.getMainWatchlistId();
  record.latestAiringAnilistId = api.is_latest_airing_anilist_id_Set()
                                     ? static_cast<quint64>(api.getLatestAiringAnilistId())
                                     : 0;
  const auto overrides = api.getOverrides();
  for (auto it = overrides.cbegin(); it != overrides.cend(); ++it) {
    QJsonObject values;
    for (auto value = it.value().cbegin(); value != it.value().cend(); ++value) {
      values.insert(value.key(), value.value());
    }
    record.overrides.insert(it.key(), values);
  }
  const QList<OpenAPI::OAIWatchOrderStoredEntry> items = api.getItems();
  record.entries.reserve(items.size());
  for (const OpenAPI::OAIWatchOrderStoredEntry &apiEntry : items) {
    WatchOrderStoredEntry entry;
    entry.node.id = static_cast<quint64>(apiEntry.getId());
    entry.node.idMal =
        apiEntry.is_id_mal_Set() ? static_cast<quint64>(apiEntry.getIdMal()) : 0;
    entry.node.titleRomaji = apiEntry.getTitleRomaji();
    entry.node.titleEnglish = apiEntry.getTitleEnglish();
    entry.node.siteUrl = apiEntry.getSiteUrl();
    entry.node.format = apiEntry.getFormat();
    entry.node.episodes = apiEntry.is_episodes_Set() ? apiEntry.getEpisodes() : 0;
    entry.node.status = apiEntry.getStatus();
    entry.node.startDate = apiEntry.getStartDate();
    entry.node.coverImage = apiEntry.getCoverImage();
    entry.section = watchOrderSectionFromKey(apiEntry.getSection());
    entry.anchorId =
        apiEntry.is_anchor_id_Set() ? static_cast<quint64>(apiEntry.getAnchorId()) : 0;
    entry.isNew = apiEntry.is_r_new_Set() && apiEntry.isRNew();
    entry.seen = apiEntry.is_seen_Set() && apiEntry.isSeen();
    entry.linkedWatchlistId = apiEntry.getLinkedWatchlistId();
    entry.season = apiEntry.is_season_Set() ? apiEntry.getSeason() : 0;
    entry.seasonStarted = apiEntry.is_season_started_Set() && apiEntry.isSeasonStarted();
    entry.hasSeasonOverride = apiEntry.is_has_season_override_Set() && apiEntry.isHasSeasonOverride();
    entry.ignored = apiEntry.is_ignored_Set() && apiEntry.isIgnored();
    entry.hasLinkOverride = apiEntry.is_has_link_override_Set() && apiEntry.isHasLinkOverride();
    entry.statusState = apiEntry.getStatusState();
    entry.statusText = apiEntry.getStatusText();
    entry.isNew = apiEntry.is_is_new_badge_Set() ? apiEntry.isIsNewBadge() : entry.isNew;
    entry.displayOrder = apiEntry.is_display_order_Set() ? apiEntry.getDisplayOrder() : 0;
    entry.missingEarlier = apiEntry.getMissingEarlier();
    record.entries.append(entry);
  }
  return record;
}
