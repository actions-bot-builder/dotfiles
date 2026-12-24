package watchlist

import (
	"net/http"
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

// A film that a provider filed under TV arrives with the series' metadata: the
// Movie override must flip the medium and drop what only that series owned, or
// the details panel keeps reporting its seasons.
func TestPatchMovieOverrideClearsTheShowOnlyMetadata(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	const id = "tt6378710"
	addItem(t, handler, core.CreateItemPayload{
		ID: id, Type: core.MediaTypeTV, Title: "Villains", Tags: ptr([]string{"Heist"}),
	})
	_, err := storage.PatchItemWithOperationID(id, core.PatchItemPayload{
		Status: new("Ended"), Synopsis: new("Another show's plot."), TotalUnits: new(uint32(2)),
	}, "manual-show-metadata")
	require.NoError(t, err)
	storage.SaveItem(core.MediaItem{
		ID: id, Type: core.MediaTypeTV, Title: "Villains", Tags: ptr([]string{"Heist"}),
		TvmazeID: ptr(uint64(4242)), Status: ptr(string(core.MediaStatusEnded)), Synopsis: ptr("Another show's plot."),
		TotalUnits: ptr(uint32(2)), Progress: ptr(uint32(1)),
		LastAirDate: ptr("2026-10-01"), NextReleaseDate: ptr("2026-11-01"),
		NextReleaseUnit: ptr(uint32(2)), PremiereStartedSeason: ptr(uint32(1)),
		PremiereStartedDate: ptr("2026-09-01"),
	})

	response := doJSON(t, handler, http.MethodPatch, "/api/items/"+id, watchlistapi.PatchItemInput{
		OperationId: "movie-override", Type: ptr(watchlistapi.PatchItemInputTypeMovie),
	})
	requireStatus(t, response, http.StatusOK)

	stored := storage.GetItem(id)
	require.NotNil(t, stored)
	require.Equal(t, core.MediaTypeMovie, stored.Type)
	require.Nil(t, stored.TvmazeID)
	require.Nil(t, stored.Status)
	require.Nil(t, stored.Synopsis)
	require.Nil(t, stored.LastAirDate)
	require.Nil(t, stored.NextReleaseDate)
	require.Nil(t, stored.NextReleaseUnit)
	require.Nil(t, stored.PremiereStartedSeason)
	require.Nil(t, stored.PremiereStartedDate)
	require.Nil(t, stored.Progress)
	require.Nil(t, stored.TotalUnits)
	require.Equal(t, []string{"Heist"}, *stored.Tags, "user tags are not provider metadata")

	store, ok := core.CurrentEventStore().(*storage.JSONLStore)
	require.True(t, ok)
	store.InvalidateCache()
	stored = storage.GetItem(id)
	require.NotNil(t, stored)
	require.Equal(t, core.MediaTypeMovie, stored.Type)
	require.Nil(t, stored.Status, "replay must not restore the former manual TV status")
	require.Nil(t, stored.Synopsis, "replay must not restore the former manual TV synopsis")
	require.Nil(t, stored.TotalUnits, "replay must not restore the former manual TV count")
}

func TestPatchTypeRejectsAMediumOnlyTheVideoKindsCanUse(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	const id = "tt9200031"
	addItem(t, handler, core.CreateItemPayload{ID: id, Type: core.MediaTypeTV, Title: "Typed Show"})

	for _, mediaType := range []watchlistapi.PatchItemInputType{"book", "anime"} {
		response := doJSON(t, handler, http.MethodPatch, "/api/items/"+id, watchlistapi.PatchItemInput{
			OperationId: "type-" + string(mediaType), Type: ptr(mediaType),
		})
		requireStatus(t, response, http.StatusBadRequest)
		require.Equal(t, core.MediaTypeTV, storage.GetItem(id).Type)
	}

	response := doJSON(t, handler, http.MethodPatch, "/api/items/"+id, watchlistapi.PatchItemInput{
		OperationId: "type-movie", Type: ptr(watchlistapi.PatchItemInputTypeMovie),
	})
	requireStatus(t, response, http.StatusOK)
	require.Equal(t, core.MediaTypeMovie, storage.GetItem(id).Type)

	// Unchecking the override hands the title back to the series pipeline.
	response = doJSON(t, handler, http.MethodPatch, "/api/items/"+id, watchlistapi.PatchItemInput{
		OperationId: "type-tv", Type: ptr(watchlistapi.PatchItemInputTypeTv),
	})
	requireStatus(t, response, http.StatusOK)
	require.Equal(t, core.MediaTypeTV, storage.GetItem(id).Type)
}

func TestWatchOrderSeasonCountSupersedesManualMetadata(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	const id = "tt9200040"
	addItem(t, handler, core.CreateItemPayload{ID: id, Type: core.MediaTypeTV, Title: "Season Count"})
	_, err := storage.PatchItemWithOperationID(id, core.PatchItemPayload{TotalUnits: new(uint32(2))}, "manual-season-count")
	require.NoError(t, err)

	err = storage.UpdateItemWatchOrderState(id, func(item *core.MediaItem) {
		item.TotalUnits = new(uint32(3))
	})
	require.NoError(t, err)

	store, ok := core.CurrentEventStore().(*storage.JSONLStore)
	require.True(t, ok)
	store.InvalidateCache()
	stored := storage.GetItem(id)
	require.NotNil(t, stored)
	require.NotNil(t, stored.TotalUnits)
	require.Equal(t, uint32(3), *stored.TotalUnits,
		"replay must retain a newer watch-order count instead of restoring the earlier manual override")
}
