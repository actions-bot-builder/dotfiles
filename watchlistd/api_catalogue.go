// Catalogue search endpoints (books, games, IMDb, SeriesGraph, AniList) and calendar sync.

package watchlist

import (
	"context"
	"errors"
	"log/slog"
	"strings"
	"time"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

func (server *watchlistServer) SearchGames(ctx context.Context, request watchlistapi.SearchGamesRequestObject) (watchlistapi.SearchGamesResponseObject, error) {
	results, err := server.gamesClient().SearchGames(ctx, request.Params.Q)
	if err != nil {
		slog.Error("IGDB search failed", "query", request.Params.Q, "error", err)
		return watchlistapi.SearchGames502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorIgdbError, err.Error())}, nil
	}
	return watchlistapi.SearchGames200JSONResponse(results), nil
}

type calendarSyncStatus string

const (
	calendarSyncStatusSkipped  calendarSyncStatus = "skipped"
	calendarSyncStatusDeferred calendarSyncStatus = "deferred"
	calendarSyncStatusSynced   calendarSyncStatus = "synced"
)

func (server *watchlistServer) SyncCalendar(_ context.Context, _ watchlistapi.SyncCalendarRequestObject) (watchlistapi.SyncCalendarResponseObject, error) {
	if !isCalendarSyncRequestRunning.CompareAndSwap(false, true) {
		return watchlistapi.SyncCalendar202JSONResponse{Status: string(calendarSyncStatusSkipped)}, nil
	}
	defer isCalendarSyncRequestRunning.Store(false)
	ctx, cancel := server.jobContext(5 * time.Minute)
	defer cancel()
	err := SyncCalendar(ctx, server.repoPath, true)
	if err != nil {
		if errors.Is(err, ErrCalendarPublishDeferred) {
			return watchlistapi.SyncCalendar202JSONResponse{Status: string(calendarSyncStatusDeferred)}, nil
		}
		slog.Error("Watchlist: failed to sync calendar", "error", err)
		return watchlistapi.SyncCalendar500JSONResponse{ServerErrorJSONResponse: newServerError(apiErrorCalendarSyncFailed, err.Error())}, nil
	}
	return watchlistapi.SyncCalendar200JSONResponse{Status: string(calendarSyncStatusSynced)}, nil
}

func (server *watchlistServer) openLibrary() *openLibraryClient {
	server.openLibraryOnce.Do(func() { server.openLibraryClient = newOpenLibraryClient() })
	return server.openLibraryClient
}

func (server *watchlistServer) imdb() *imdbClient {
	server.imdbOnce.Do(func() { server.imdbClient = newImdbClient() })
	return server.imdbClient
}

func (server *watchlistServer) wikidata() *wikidataClient {
	server.wikidataOnce.Do(func() {
		server.wikidataClient = newWikidataClient(server.imdb().Artwork)
	})
	return server.wikidataClient
}

func (server *watchlistServer) SearchImdb(ctx context.Context, request watchlistapi.SearchImdbRequestObject) (watchlistapi.SearchImdbResponseObject, error) {
	q := strings.TrimSpace(request.Params.Q)
	if q == "" {
		return watchlistapi.SearchImdb502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorInvalidQuery, "q is required")}, nil
	}
	results, err := server.imdb().Search(ctx, q)
	if err != nil {
		slog.Error("IMDb search failed", "query", q, "error", err)
		return watchlistapi.SearchImdb502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorImdbError, err.Error())}, nil
	}
	return watchlistapi.SearchImdb200JSONResponse(results), nil
}

func (server *watchlistServer) GetImdbPoster(ctx context.Context, request watchlistapi.GetImdbPosterRequestObject) (watchlistapi.GetImdbPosterResponseObject, error) {
	imdbID := strings.TrimSpace(lo.FromPtr(request.Params.ImdbId))
	title := strings.TrimSpace(lo.FromPtr(request.Params.Title))
	if imdbID == "" && title == "" {
		return watchlistapi.GetImdbPoster502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorInvalidQuery, "imdb_id or title is required")}, nil
	}
	image, err := server.imdb().PosterURL(ctx, imdbID, title)
	if err != nil {
		slog.Warn("IMDb poster lookup failed", "imdb", imdbID, "title", title, "error", err)
		return watchlistapi.GetImdbPoster502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorImdbError, err.Error())}, nil
	}
	poster := watchlistapi.ImdbPoster{}
	if image != "" {
		poster.ImageUrl = lo.ToPtr(image)
	}
	return watchlistapi.GetImdbPoster200JSONResponse(poster), nil
}

func (server *watchlistServer) seriesGraph() *seriesGraphClient {
	server.seriesGraphOnce.Do(func() { server.seriesGraphClient = newSeriesGraphClient() })
	return server.seriesGraphClient
}

func (server *watchlistServer) SearchSeriesGraphShows(ctx context.Context, request watchlistapi.SearchSeriesGraphShowsRequestObject) (watchlistapi.SearchSeriesGraphShowsResponseObject, error) {
	q := strings.TrimSpace(request.Params.Q)
	if q == "" {
		return watchlistapi.SearchSeriesGraphShows502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorInvalidQuery, "q is required")}, nil
	}
	results, err := server.seriesGraph().SearchShows(ctx, q)
	if err != nil {
		slog.Error("SeriesGraph search failed", "query", q, "error", err)
		return watchlistapi.SearchSeriesGraphShows502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorSeriesgraphError, err.Error())}, nil
	}
	return watchlistapi.SearchSeriesGraphShows200JSONResponse(results), nil
}

// GetSeriesGraph resolves the show an item plots and returns its season
// ratings in one call, so the app never walks the provider's search, detail
// and ratings endpoints itself.
func (server *watchlistServer) GetSeriesGraph(ctx context.Context, request watchlistapi.GetSeriesGraphRequestObject) (watchlistapi.GetSeriesGraphResponseObject, error) {
	title := strings.TrimSpace(request.Params.Title)
	if title == "" {
		return watchlistapi.GetSeriesGraph502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorInvalidQuery, "title is required")}, nil
	}
	imdbID := strings.TrimSpace(lo.FromPtr(request.Params.ImdbId))
	overrideShowID := lo.FromPtr(request.Params.ShowId)
	if overrideShowID <= 0 {
		if itemID := cleanID(lo.FromPtr(request.Params.ItemId)); itemID != "" {
			overrideShowID = seriesGraphOverrideForItem(itemID) //nolint:contextcheck // local-state reads are synchronous file reads.
		}
	}

	show, err := server.seriesGraph().Resolve(ctx, title, imdbID, overrideShowID)
	if err != nil {
		if errors.Is(err, errSeriesGraphNotFound) {
			return watchlistapi.GetSeriesGraph502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorSeriesgraphNotFound, err.Error())}, nil
		}
		slog.Error("SeriesGraph lookup failed", "title", title, "error", err)
		return watchlistapi.GetSeriesGraph502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorSeriesgraphError, err.Error())}, nil
	}

	animeID := uint64(max(lo.FromPtr(request.Params.AnimeId), 0))
	animeTitle := strings.TrimSpace(lo.FromPtr(request.Params.AnimeTitle))

	// The airing lookup is independent of SeriesGraph ratings. Start it as soon
	// as the show is resolved so a slow AniList request overlaps the ratings
	// fetch instead of adding its latency after it.
	type airingLookupResult struct {
		schedule   *AniListAiringSchedule
		err        error
		durationMs int64
	}
	var airingResults chan airingLookupResult
	if animeID > 0 || animeTitle != "" {
		airingCtx, cancelAiring := context.WithCancel(ctx)
		defer cancelAiring()
		airingResults = make(chan airingLookupResult, 1)
		go func() {
			start := time.Now()
			schedule, scheduleErr := server.anilist().FetchAiringSchedule(airingCtx, animeID, animeTitle)
			airingResults <- airingLookupResult{
				schedule:   schedule,
				err:        scheduleErr,
				durationMs: time.Since(start).Milliseconds(),
			}
		}()
	}

	// A missing ratings list still leaves a resolved show to display; the app
	// treats empty seasons as "nothing to plot".
	seasonStart := time.Now()
	seasons, ratingsErr := server.seriesGraph().SeasonRatings(ctx, show.Id)
	seasonMs := time.Since(seasonStart).Milliseconds()
	if ratingsErr != nil {
		slog.Warn("SeriesGraph ratings failed", "show", show.Id, "error", ratingsErr)
		seasons = []watchlistapi.SeriesGraphSeason{}
	} else if seasons == nil {
		seasons = []watchlistapi.SeriesGraphSeason{}
	}

	series := watchlistapi.SeriesGraphSeries{
		Show:        show,
		Seasons:     seasons,
		StartSeason: seriesGraphStartSeason(lo.FromPtr(request.Params.WatchedSeasons), len(seasons)),
	}

	var airingMs int64
	if len(seasons) > 0 && airingResults != nil {
		result := <-airingResults
		airingMs = result.durationMs
		if result.err == nil && result.schedule != nil {
			series.Airing = lo.ToPtr(apiAiringSchedule(*result.schedule))
			series.Seasons = mergeUpcomingEpisodes(series.Seasons, result.schedule.Upcoming)
		}
	}
	slog.Debug("Watchlist: SeriesGraph phases", "title", title, "show_id", show.Id,
		"season_ratings_ms", seasonMs, "anilist_airing_ms", airingMs)
	return watchlistapi.GetSeriesGraph200JSONResponse(series), nil
}

func (server *watchlistServer) SearchBooks(ctx context.Context, request watchlistapi.SearchBooksRequestObject) (watchlistapi.SearchBooksResponseObject, error) {
	q := strings.TrimSpace(request.Params.Q)
	if q == "" {
		return watchlistapi.SearchBooks502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorInvalidQuery, "q is required")}, nil
	}
	results, err := server.openLibrary().SearchBooks(ctx, q, 10)
	if err != nil {
		slog.Error("OpenLibrary search failed", "query", q, "error", err)
		return watchlistapi.SearchBooks502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorOpenlibraryError, err.Error())}, nil
	}
	return watchlistapi.SearchBooks200JSONResponse(results), nil
}

func (server *watchlistServer) SearchAnime(ctx context.Context, request watchlistapi.SearchAnimeRequestObject) (watchlistapi.SearchAnimeResponseObject, error) {
	q := strings.TrimSpace(request.Params.Q)
	if q == "" {
		return watchlistapi.SearchAnime502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorInvalidQuery, "q is required")}, nil
	}
	results, err := server.anilist().SearchAnime(ctx, q)
	if err != nil {
		return watchlistapi.SearchAnime502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorAniList, err.Error())}, nil
	}
	apiResults := make([]watchlistapi.AnimeSearchResult, 0, len(results))
	for _, r := range results {
		title := strings.TrimSpace(r.TitleEnglish)
		if title == "" {
			title = r.TitleRomaji
		}
		result := watchlistapi.AnimeSearchResult{
			Id:           int64(r.ID),
			SiteUrl:      lo.ToPtr(r.SiteURL),
			Title:        title,
			TitleEnglish: lo.ToPtr(r.TitleEnglish),
			TitleRomaji:  lo.ToPtr(r.TitleRomaji),
		}
		if r.IDMal > 0 {
			result.IdMal = new(int64(r.IDMal))
		}
		apiResults = append(apiResults, result)
	}
	return watchlistapi.SearchAnime200JSONResponse(apiResults), nil
}

func (server *watchlistServer) SearchReading(ctx context.Context, request watchlistapi.SearchReadingRequestObject) (watchlistapi.SearchReadingResponseObject, error) {
	q := strings.TrimSpace(request.Params.Q)
	if q == "" {
		return watchlistapi.SearchReading502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorInvalidQuery, "q is required")}, nil
	}
	isNovel := request.Params.Format != nil && *request.Params.Format == watchlistapi.SearchReadingParamsFormatNovel
	results, err := server.anilist().SearchReadingMedia(ctx, q, isNovel)
	if err != nil {
		return watchlistapi.SearchReading502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorAniList, err.Error())}, nil
	}
	apiResults := make([]watchlistapi.ReadingSearchResult, 0, len(results))
	for _, r := range results {
		res := watchlistapi.ReadingSearchResult{
			Id:          r.ID,
			Title:       r.Title,
			CoverUrl:    lo.ToPtr(r.CoverURL),
			Description: lo.ToPtr(r.Description),
			Format:      lo.ToPtr(string(r.Format)),
			Status:      lo.ToPtr(string(r.Status)),
			StartDate:   lo.ToPtr(r.StartDate),
			Chapters:    lo.ToPtr(r.Chapters),
			Volumes:     lo.ToPtr(r.Volumes),
		}
		if len(r.Genres) > 0 {
			res.Genres = &r.Genres
		}
		apiResults = append(apiResults, res)
	}
	return watchlistapi.SearchReading200JSONResponse(apiResults), nil
}

func (server *watchlistServer) GetAnimeRecommendations(ctx context.Context, request watchlistapi.GetAnimeRecommendationsRequestObject) (watchlistapi.GetAnimeRecommendationsResponseObject, error) {
	id := int(lo.FromPtr(request.Params.Id))
	if id <= 0 {
		if title := lo.FromPtr(request.Params.Title); title != "" {
			if resolved, err := server.anilist().resolveAnimeByTitle(ctx, title); err == nil && resolved != nil {
				id = int(resolved.ID)
			}
		}
	}
	if id <= 0 {
		// The contract declares an array; the zero value is a nil slice and
		// would encode as null.
		return make(watchlistapi.GetAnimeRecommendations200JSONResponse, 0), nil
	}
	results, err := server.anilist().FetchRecommendations(ctx, id)
	if err != nil {
		return watchlistapi.GetAnimeRecommendations502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorAniList, err.Error())}, nil
	}
	lookup := loadRecommendationLookup(ctx)
	apiResults := make([]watchlistapi.AnimeRecommendation, 0, len(results))
	for _, r := range results {
		rec := watchlistapi.AnimeRecommendation{
			Id:            int64(r.ID),
			IdMal:         lo.ToPtr(int64(r.IDMal)),
			Title:         r.Title,
			TitleEnglish:  lo.ToPtr(r.TitleEnglish),
			TitleRomaji:   lo.ToPtr(r.TitleRomaji),
			CoverImageUrl: lo.ToPtr(r.CoverImageURL),
			AverageScore:  lo.ToPtr(r.AverageScore),
			Rating:        lo.ToPtr(r.Rating),
			Format:        lo.ToPtr(string(r.Format)),
			SiteUrl:       lo.ToPtr(r.SiteURL),
		}
		if len(r.Genres) > 0 {
			rec.Genres = &r.Genres
		}
		inWatchlist, targetURL := lookup.resolve(r)
		rec.InWatchlist = &inWatchlist
		if targetURL != "" {
			rec.TargetUrl = &targetURL
		}
		apiResults = append(apiResults, rec)
	}
	return watchlistapi.GetAnimeRecommendations200JSONResponse(apiResults), nil
}

func apiAiringEpisode(episode AniListAiringEpisode) watchlistapi.AiringEpisode {
	return watchlistapi.AiringEpisode{
		Episode:         episode.Episode,
		AiringAt:        episode.AiringAt,
		TimeUntilAiring: episode.TimeUntilAiring,
	}
}

func apiAiringSchedule(schedule AniListAiringSchedule) watchlistapi.AnimeAiringSchedule {
	converted := watchlistapi.AnimeAiringSchedule{
		Id:       int64(schedule.ID),
		Title:    schedule.Title,
		Status:   lo.EmptyableToPtr(string(schedule.Status)),
		Format:   lo.EmptyableToPtr(string(schedule.Format)),
		SiteUrl:  lo.EmptyableToPtr(schedule.SiteURL),
		Episodes: lo.EmptyableToPtr(schedule.Episodes),
	}
	if schedule.IDMal > 0 {
		converted.IdMal = lo.ToPtr(int64(schedule.IDMal))
	}
	if schedule.Next != nil {
		converted.Next = lo.ToPtr(apiAiringEpisode(*schedule.Next))
	}
	if len(schedule.Upcoming) > 0 {
		upcoming := make([]watchlistapi.AiringEpisode, 0, len(schedule.Upcoming))
		for _, episode := range schedule.Upcoming {
			upcoming = append(upcoming, apiAiringEpisode(episode))
		}
		converted.Upcoming = &upcoming
	}
	return converted
}

// GetAnimeAiring reports when AniList will air an anime's remaining episodes,
// which is the only provider that knows about episodes IMDb has not indexed yet.
func (server *watchlistServer) GetAnimeAiring(_ context.Context, request watchlistapi.GetAnimeAiringRequestObject) (watchlistapi.GetAnimeAiringResponseObject, error) {
	ctx, cancel := server.jobContext(30 * time.Second)
	defer cancel()

	id := uint64(max(lo.FromPtr(request.Params.Id), 0))

	title := strings.TrimSpace(lo.FromPtr(request.Params.Title))
	if id == 0 && title == "" {
		return watchlistapi.GetAnimeAiring502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorInvalidQuery, "id or title is required")}, nil
	}

	schedule, err := server.anilist().FetchAiringSchedule(ctx, id, title)
	if err != nil {
		return watchlistapi.GetAnimeAiring502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorAniList, err.Error())}, nil
	}
	if schedule == nil {
		return watchlistapi.GetAnimeAiring502JSONResponse{BadGatewayJSONResponse: newBadGateway(apiErrorAnilistNotFound, "no AniList anime matched this query")}, nil
	}
	return watchlistapi.GetAnimeAiring200JSONResponse(apiAiringSchedule(*schedule)), nil
}
