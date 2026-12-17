#pragma once

#include "core/anilistmodels.h"
#include "core/models.h"
#include "watchlist/seriesgraphmodel.h"

namespace OpenAPI {
class OAIMediaItem;
class OAICreateItemInput;
class OAIGameSearchResult;
class OAIBookSearchResult;
class OAIImdbSearchResult;
class OAIReadingSearchResult;
class OAIRelatedTitle;
class OAIRelatedItem;
class OAIAnimeRecommendation;
class OAIAnimeAiringSchedule;
class OAISeriesGraphSearchResult;
class OAISeriesGraphSeries;
class OAIWatchOrderRecord;
}
struct WatchOrderRecord;

/// Domain structs <-> generated wire models. The generated types stay out of
/// the rest of the app: everything downstream keeps talking MediaItem & co.
MediaItem mediaItemFromApi(const OpenAPI::OAIMediaItem &item);
OpenAPI::OAICreateItemInput createItemInputFromMedia(const MediaItem &item);
GameSearchResult gameSearchResultFromApi(const OpenAPI::OAIGameSearchResult &result);
BookSearchResult bookSearchResultFromApi(const OpenAPI::OAIBookSearchResult &result);
ImdbSearchResult imdbSearchResultFromApi(const OpenAPI::OAIImdbSearchResult &result);
AniListMediaSearchResult readingSearchResultFromApi(const OpenAPI::OAIReadingSearchResult &result);
RelatedTitle relatedTitleFromApi(const OpenAPI::OAIRelatedTitle &result);
RelatedItem relatedItemFromApi(const OpenAPI::OAIRelatedItem &result);
AniListRecommendation animeRecommendationFromApi(const OpenAPI::OAIAnimeRecommendation &result);
AniListAiringSchedule animeAiringScheduleFromApi(const OpenAPI::OAIAnimeAiringSchedule &result);
SeriesGraphSearchResult seriesGraphSearchResultFromApi(const OpenAPI::OAISeriesGraphSearchResult &result);
SeriesGraphSeries seriesGraphSeriesFromApi(const OpenAPI::OAISeriesGraphSeries &series);
WatchOrderRecord watchOrderRecordFromApi(const OpenAPI::OAIWatchOrderRecord &record);
