// Related-title fetch and related-items feed endpoints.

package watchlist

import (
	"context"
	"log/slog"
	"slices"
	"strings"
	"time"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func (server *watchlistServer) GetRelatedTitles(_ context.Context,
	request watchlistapi.GetRelatedTitlesRequestObject,
) (watchlistapi.GetRelatedTitlesResponseObject, error) {
	id := strings.TrimSpace(request.Id)
	if !relatedTitlesImdbPattern.MatchString(id) {
		return watchlistapi.GetRelatedTitles400JSONResponse{
			BadRequestJSONResponse: newBadRequest(apiErrorInvalidImdbId, "id must be an IMDb title id"),
		}, nil
	}
	if request.Params.CacheOnly != nil && *request.Params.CacheOnly {
		cached, _ := loadRelatedTitles(getBaseDir(), id)
		if cached.Related == nil {
			cached.Related = []watchlistapi.RelatedTitle{}
		}
		return watchlistapi.GetRelatedTitles200JSONResponse(
			attachCachedIMDbRatings(server.relatedRatings(), cached.Related)), nil
	}

	ctx, cancel := server.jobContext(2 * time.Minute)
	defer cancel()
	if _, ok := loadRelatedTitles(getBaseDir(), id); ok {
		server.refreshCachedRelatedTitles(ctx, id)
	} else if item := GetItem(id); item != nil && relatedTitlesEligible(*item) {
		if err := fetchRelatedTitleIfMissing(
			ctx, getBaseDir(), *item, server.wikidata().FetchRelatedTitles); err != nil {
			slog.Warn("Watchlist: related titles fetch failed", "id", id, "error", err)
		}
	}
	cached, _ := loadRelatedTitles(getBaseDir(), id)
	if cached.Related == nil {
		cached.Related = []watchlistapi.RelatedTitle{}
	}
	return watchlistapi.GetRelatedTitles200JSONResponse(
		attachIMDbRatings(ctx, server.relatedRatings(), cached.Related)), nil
}

// ListRelatedItems spends no Wikidata quota: it reads the sidecars and, for the
// rows still missing artwork, resolves the poster URL here so a client never
// runs a lookup of its own.
func (server *watchlistServer) ListRelatedItems(ctx context.Context,
	_ watchlistapi.ListRelatedItemsRequestObject,
) (watchlistapi.ListRelatedItemsResponseObject, error) {
	released := releasedRelatedItems(getBaseDir(), LoadItems(), time.Now().UTC())
	released = resolveRelatedFeedPosters(ctx, released, server.imdb().PosterURL)
	rememberRelatedFeedPosters(released)
	return watchlistapi.ListRelatedItems200JSONResponse(released), nil
}

func (server *watchlistServer) HideRelatedItem(
	_ context.Context, request watchlistapi.HideRelatedItemRequestObject,
) (watchlistapi.HideRelatedItemResponseObject, error) {
	id, badRequest := parseRequestID(request.Id)
	if badRequest != nil {
		return watchlistapi.HideRelatedItem400JSONResponse{BadRequestJSONResponse: *badRequest}, nil
	}
	if err := setHiddenRelated(id, true); err != nil {
		return watchlistapi.HideRelatedItem500JSONResponse{
			ServerErrorJSONResponse: newServerError(apiErrorHiddenUpdateFailed, err.Error()),
		}, nil
	}
	return watchlistapi.HideRelatedItem200Response{}, nil
}

func (server *watchlistServer) UnhideRelatedItem(
	_ context.Context, request watchlistapi.UnhideRelatedItemRequestObject,
) (watchlistapi.UnhideRelatedItemResponseObject, error) {
	id, badRequest := parseRequestID(request.Id)
	if badRequest != nil {
		return watchlistapi.UnhideRelatedItem400JSONResponse{BadRequestJSONResponse: *badRequest}, nil
	}
	if err := setHiddenRelated(id, false); err != nil {
		return watchlistapi.UnhideRelatedItem500JSONResponse{
			ServerErrorJSONResponse: newServerError(apiErrorHiddenUpdateFailed, err.Error()),
		}, nil
	}
	return watchlistapi.UnhideRelatedItem204Response{}, nil
}

// refreshCachedRelatedTitles upgrades a sidecar in place: it drops episodes
// stored by older versions and fills what Wikidata left out. It never waits on
// a fetch of the same title, since the rows on disk are what the dialog shows.
func (server *watchlistServer) refreshCachedRelatedTitles(ctx context.Context, id string) {
	cached, ok := loadRelatedTitles(getBaseDir(), id)
	if !ok {
		return
	}
	staleVersion := cached.Version < relatedTitlesRecordVersion
	if !staleVersion && !slices.ContainsFunc(cached.Related, relatedTitleNeedsArtwork) {
		return
	}
	lock := relatedTitleLock(id)
	if !lock.TryLock() {
		return
	}
	defer lock.Unlock()

	cached, ok = loadRelatedTitles(getBaseDir(), id)
	if !ok {
		return
	}
	staleVersion = cached.Version < relatedTitlesRecordVersion
	related, changed := server.wikidata().refineRelatedTitles(ctx, cached.Related, staleVersion)
	if !changed && !staleVersion {
		return
	}
	// Saving stamps the current version, which records that no episode is left.
	if err := saveRelatedTitles(getBaseDir(), id, related, cached.FetchedAt); err != nil {
		slog.Warn("Watchlist: failed to update related title metadata", "id", id, "error", err)
	}
}

func (server *watchlistServer) startRelatedTitleFetch(id string) {
	if !startWatchlistBackgroundJob() {
		return
	}
	ctx := server.daemonCtx
	if ctx == nil {
		ctx = context.Background()
	}
	go func() {
		defer finishWatchlistBackgroundJob()
		item := GetItem(id)
		if item == nil || !relatedTitlesEligible(*item) {
			return
		}
		if err := fetchRelatedTitleIfMissing(
			ctx, getBaseDir(), *item, server.wikidata().FetchRelatedTitles); err != nil {
			slog.Warn("Watchlist: related titles fetch failed", "id", id, "error", err)
		}
	}()
}
