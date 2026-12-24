// Related-title fetch and related-items feed endpoints.

package app

import (
	"context"
	"log/slog"
	"slices"
	"strings"
	"time"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchlistpkg "github.com/actions-bot-builder/dotfiles/watchlistd/watchlist"
	relatedpkg "github.com/actions-bot-builder/dotfiles/watchlistd/watchlist/related"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func (server *WatchlistServer) GetRelatedTitles(_ context.Context,
	request watchlistapi.GetRelatedTitlesRequestObject,
) (watchlistapi.GetRelatedTitlesResponseObject, error) {
	id := strings.TrimSpace(request.Id)
	if !catalogue.RelatedTitlesImdbPattern.MatchString(id) {
		return watchlistapi.GetRelatedTitles400JSONResponse{
			BadRequestJSONResponse: core.NewBadRequest(core.ApiErrorInvalidImdbId, "id must be an IMDb title id"),
		}, nil
	}
	if request.Params.CacheOnly != nil && *request.Params.CacheOnly {
		cached, _ := relatedpkg.LoadRelatedTitles(core.GetBaseDir(), id)
		if cached.Related == nil {
			cached.Related = []watchlistapi.RelatedTitle{}
		}
		return watchlistapi.GetRelatedTitles200JSONResponse(
			relatedpkg.AttachCachedIMDbRatings(server.relatedRatings(), cached.Related)), nil
	}

	ctx, cancel := server.jobContext(2 * time.Minute)
	defer cancel()
	if _, ok := relatedpkg.LoadRelatedTitles(core.GetBaseDir(), id); ok {
		server.refreshCachedRelatedTitles(ctx, id)
	} else if item := storage.GetItem(id); item != nil && relatedpkg.RelatedTitlesEligible(*item) {
		if err := relatedpkg.FetchRelatedTitleIfMissing(
			ctx, core.GetBaseDir(), *item, server.wikidata().FetchRelatedTitles); err != nil {
			slog.Warn("Watchlist: related titles fetch failed", "id", id, "error", err)
		}
	}
	cached, _ := relatedpkg.LoadRelatedTitles(core.GetBaseDir(), id)
	if cached.Related == nil {
		cached.Related = []watchlistapi.RelatedTitle{}
	}
	return watchlistapi.GetRelatedTitles200JSONResponse(
		relatedpkg.AttachIMDbRatings(ctx, server.relatedRatings(), cached.Related)), nil
}

// ListRelatedItems spends no Wikidata quota: it reads the sidecars and, for the
// rows still missing artwork, resolves the poster URL here so a client never
// runs a lookup of its own.
func (server *WatchlistServer) ListRelatedItems(ctx context.Context,
	_ watchlistapi.ListRelatedItemsRequestObject,
) (watchlistapi.ListRelatedItemsResponseObject, error) {
	released := relatedpkg.ReleasedRelatedItems(core.GetBaseDir(), storage.LoadItems(), time.Now().UTC())
	released = relatedpkg.ResolveRelatedFeedPosters(ctx, released, server.imdb().PosterURL)
	relatedpkg.RememberRelatedFeedPosters(released)
	return watchlistapi.ListRelatedItems200JSONResponse(released), nil
}

func (server *WatchlistServer) HideRelatedItem(
	_ context.Context, request watchlistapi.HideRelatedItemRequestObject,
) (watchlistapi.HideRelatedItemResponseObject, error) {
	id, badRequest := parseRequestID(request.Id)
	if badRequest != nil {
		return watchlistapi.HideRelatedItem400JSONResponse{BadRequestJSONResponse: *badRequest}, nil
	}
	if err := watchlistpkg.SetHiddenRelated(id, true); err != nil {
		return watchlistapi.HideRelatedItem500JSONResponse{
			ServerErrorJSONResponse: core.NewServerError(core.ApiErrorHiddenUpdateFailed, err.Error()),
		}, nil
	}
	return watchlistapi.HideRelatedItem200Response{}, nil
}

func (server *WatchlistServer) UnhideRelatedItem(
	_ context.Context, request watchlistapi.UnhideRelatedItemRequestObject,
) (watchlistapi.UnhideRelatedItemResponseObject, error) {
	id, badRequest := parseRequestID(request.Id)
	if badRequest != nil {
		return watchlistapi.UnhideRelatedItem400JSONResponse{BadRequestJSONResponse: *badRequest}, nil
	}
	if err := watchlistpkg.SetHiddenRelated(id, false); err != nil {
		return watchlistapi.UnhideRelatedItem500JSONResponse{
			ServerErrorJSONResponse: core.NewServerError(core.ApiErrorHiddenUpdateFailed, err.Error()),
		}, nil
	}
	return watchlistapi.UnhideRelatedItem204Response{}, nil
}

// refreshCachedRelatedTitles upgrades a sidecar in place: it drops episodes
// stored by older versions and fills what Wikidata left out. It never waits on
// a fetch of the same title, since the rows on disk are what the dialog shows.
func (server *WatchlistServer) refreshCachedRelatedTitles(ctx context.Context, id string) {
	cached, ok := relatedpkg.LoadRelatedTitles(core.GetBaseDir(), id)
	if !ok {
		return
	}
	staleVersion := cached.Version < relatedpkg.RelatedTitlesRecordVersion
	if !staleVersion && !slices.ContainsFunc(cached.Related, catalogue.RelatedTitleNeedsArtwork) {
		return
	}
	lock := relatedpkg.RelatedTitleLock(id)
	if !lock.TryLock() {
		return
	}
	defer lock.Unlock()

	cached, ok = relatedpkg.LoadRelatedTitles(core.GetBaseDir(), id)
	if !ok {
		return
	}
	staleVersion = cached.Version < relatedpkg.RelatedTitlesRecordVersion
	related, changed := server.wikidata().RefineRelatedTitles(ctx, cached.Related, staleVersion)
	if !changed && !staleVersion {
		return
	}
	// Saving stamps the current version, which records that no episode is left.
	if err := relatedpkg.SaveRelatedTitles(core.GetBaseDir(), id, related, cached.FetchedAt); err != nil {
		slog.Warn("Watchlist: failed to update related title metadata", "id", id, "error", err)
	}
}

func (server *WatchlistServer) startRelatedTitleFetch(id string) {
	if !core.StartWatchlistBackgroundJob() {
		return
	}
	ctx := server.DaemonCtx
	if ctx == nil {
		ctx = context.Background()
	}
	go func() {
		defer core.FinishWatchlistBackgroundJob()
		item := storage.GetItem(id)
		if item == nil || !relatedpkg.RelatedTitlesEligible(*item) {
			return
		}
		if err := relatedpkg.FetchRelatedTitleIfMissing(
			ctx, core.GetBaseDir(), *item, server.wikidata().FetchRelatedTitles); err != nil {
			slog.Warn("Watchlist: related titles fetch failed", "id", id, "error", err)
		}
	}()
}
