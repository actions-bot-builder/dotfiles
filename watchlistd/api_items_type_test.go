package watchlist

import (
	"net/http"
	"testing"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

// A film that a provider filed under TV arrives with the series' metadata: the
// Movie override must flip the medium and drop what only that series owned, or
// the details panel keeps reporting its seasons.
func TestPatchMovieOverrideClearsTheShowOnlyMetadata(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	const id = "tt6378710"
	addItem(t, handler, CreateItemPayload{
		ID: id, Type: MediaTypeTV, Title: "Villains", Tags: ptr([]string{"Heist"}),
	})
	_, err := PatchItemWithOperationID(id, PatchItemPayload{
		Status: new("Ended"), Synopsis: new("Another show's plot."), TotalUnits: new(uint32(2)),
	}, "manual-show-metadata")
	require.NoError(t, err)
	SaveItem(MediaItem{
		ID: id, Type: MediaTypeTV, Title: "Villains", Tags: ptr([]string{"Heist"}),
		TvmazeID: ptr(uint64(4242)), Status: ptr(string(mediaStatusEnded)), Synopsis: ptr("Another show's plot."),
		TotalUnits: ptr(uint32(2)), Progress: ptr(uint32(1)),
		LastAirDate: ptr("2026-10-01"), NextReleaseDate: ptr("2026-11-01"),
		NextReleaseUnit: ptr(uint32(2)), PremiereStartedSeason: ptr(uint32(1)),
		PremiereStartedDate: ptr("2026-09-01"),
	})

	response := doJSON(t, handler, http.MethodPatch, "/api/items/"+id, watchlistapi.PatchItemInput{
		OperationId: "movie-override", Type: ptr(watchlistapi.PatchItemInputTypeMovie),
	})
	requireStatus(t, response, http.StatusOK)

	stored := GetItem(id)
	require.NotNil(t, stored)
	require.Equal(t, MediaTypeMovie, stored.Type)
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

	store, ok := currentEventStore().(*JSONLStore)
	require.True(t, ok)
	store.InvalidateCache()
	stored = GetItem(id)
	require.NotNil(t, stored)
	require.Equal(t, MediaTypeMovie, stored.Type)
	require.Nil(t, stored.Status, "replay must not restore the former manual TV status")
	require.Nil(t, stored.Synopsis, "replay must not restore the former manual TV synopsis")
	require.Nil(t, stored.TotalUnits, "replay must not restore the former manual TV count")
}

func TestPatchTypeRejectsAMediumOnlyTheVideoKindsCanUse(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	const id = "tt9200031"
	addItem(t, handler, CreateItemPayload{ID: id, Type: MediaTypeTV, Title: "Typed Show"})

	for _, mediaType := range []watchlistapi.PatchItemInputType{"book", "anime"} {
		response := doJSON(t, handler, http.MethodPatch, "/api/items/"+id, watchlistapi.PatchItemInput{
			OperationId: "type-" + string(mediaType), Type: ptr(mediaType),
		})
		requireStatus(t, response, http.StatusBadRequest)
		require.Equal(t, MediaTypeTV, GetItem(id).Type)
	}

	response := doJSON(t, handler, http.MethodPatch, "/api/items/"+id, watchlistapi.PatchItemInput{
		OperationId: "type-movie", Type: ptr(watchlistapi.PatchItemInputTypeMovie),
	})
	requireStatus(t, response, http.StatusOK)
	require.Equal(t, MediaTypeMovie, GetItem(id).Type)

	// Unchecking the override hands the title back to the series pipeline.
	response = doJSON(t, handler, http.MethodPatch, "/api/items/"+id, watchlistapi.PatchItemInput{
		OperationId: "type-tv", Type: ptr(watchlistapi.PatchItemInputTypeTv),
	})
	requireStatus(t, response, http.StatusOK)
	require.Equal(t, MediaTypeTV, GetItem(id).Type)
}

func TestWatchOrderSeasonCountSupersedesManualMetadata(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	const id = "tt9200040"
	addItem(t, handler, CreateItemPayload{ID: id, Type: MediaTypeTV, Title: "Season Count"})
	_, err := PatchItemWithOperationID(id, PatchItemPayload{TotalUnits: new(uint32(2))}, "manual-season-count")
	require.NoError(t, err)

	err = updateItemWatchOrderState(id, func(item *MediaItem) {
		item.TotalUnits = new(uint32(3))
	})
	require.NoError(t, err)

	store, ok := currentEventStore().(*JSONLStore)
	require.True(t, ok)
	store.InvalidateCache()
	stored := GetItem(id)
	require.NotNil(t, stored)
	require.NotNil(t, stored.TotalUnits)
	require.Equal(t, uint32(3), *stored.TotalUnits,
		"replay must retain a newer watch-order count instead of restoring the earlier manual override")
}
