#pragma once

#include "core/anilistmodels.h"
#include "core/models.h"
#include "seriesgraph/seriesgraphmodel.h"

#include <QJsonObject>

// Watchlist domain structs and wire JSON conversion helpers.

struct WatchOrderRecord;

/// Domain structs <-> wire JSON objects. Generated requests keep responses as
/// JSON, so everything downstream decodes straight into the app's own structs.
MediaItem mediaItemFromApi(const QJsonObject &item);
QJsonObject createItemInputFromMedia(const MediaItem &item);
GameSearchResult gameSearchResultFromApi(const QJsonObject &result);
BookSearchResult bookSearchResultFromApi(const QJsonObject &result);
ImdbSearchResult imdbSearchResultFromApi(const QJsonObject &result);
AniListMediaSearchResult readingSearchResultFromApi(const QJsonObject &result);
RelatedTitle relatedTitleFromApi(const QJsonObject &result);
RelatedItem relatedItemFromApi(const QJsonObject &result);
AniListRecommendation animeRecommendationFromApi(const QJsonObject &result);
AniListAiringSchedule animeAiringScheduleFromApi(const QJsonObject &result);
SeriesGraphSearchResult seriesGraphSearchResultFromApi(const QJsonObject &result);
SeriesGraphSeries seriesGraphSeriesFromApi(const QJsonObject &series);
WatchOrderRecord watchOrderRecordFromApi(const QJsonObject &record);
