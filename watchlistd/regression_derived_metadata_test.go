package watchlist

import (
	"context"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"testing"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

// The sidecar must not persist user tags cleared by UpdateTags.
func TestDerivedMetadataSidecar(t *testing.T) {
	t.Run("stores genre tags, not user tags", func(t *testing.T) {
		tmp := t.TempDir()
		useTestStorage(t, tmp)
		storage.SaveItem(core.MediaItem{
			ID: "tt1000010", Title: "Tagged MediaItem",
			Genres: &[]string{"Drama"}, Tags: &[]string{"USER_TAG"},
		})
		require.True(t, storage.UpdateItemTVMazeMetadata(
			core.MediaItem{ID: "tt1000010"},
			core.MediaItem{ID: "tt1000010", Genres: &[]string{"Drama"}, Tags: &[]string{"DRAMA"}},
		))

		metadata, err := storage.ReadDerivedMetadata(tmp)
		require.NoError(t, err)
		require.Equal(t, []string{"DRAMA"}, *metadata["tt1000010"].GenreTags,
			"the sidecar must store genre-derived tags, never user tags")

		require.NoError(t, storage.UpdateTags("tt1000010", core.UpdateTagsPayload{Tags: []string{}}))
		store := core.CurrentEventStore().(*storage.JSONLStore)
		store.InvalidateCache()
		// The genre fallback applies, but cleared user tags must stay cleared.
		require.Equal(t, []string{"DRAMA"}, *storage.GetItem("tt1000010").Tags)
	})

	t.Run("does not resurrect cleared tags without genres", func(t *testing.T) {
		tmp := t.TempDir()
		useTestStorage(t, tmp)
		storage.SaveItem(core.MediaItem{ID: "tt1000011", Title: "Untagged MediaItem", Tags: &[]string{"USER_TAG"}})
		require.True(t, storage.UpdateItemTVMazeMetadata(core.MediaItem{ID: "tt1000011"},
			core.MediaItem{ID: "tt1000011", Tags: &[]string{"USER_TAG"}}))
		require.NoError(t, storage.UpdateTags("tt1000011", core.UpdateTagsPayload{Tags: []string{}}))

		store := core.CurrentEventStore().(*storage.JSONLStore)
		store.InvalidateCache()
		require.Nil(t, storage.GetItem("tt1000011").Tags, "cleared tags must stay cleared across reloads")
	})
}

// Watching clears the premiere marker in both journal and sidecar.
func TestPremiereMarkerNotResurrectedFromSidecar(t *testing.T) {
	cases := []struct {
		name    string
		watched bool
		compact bool
	}{
		{"watched", true, false},
		{"watched after compaction", true, true},
		{"unwatched", false, false},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			tmp := t.TempDir()
			useTestStorage(t, tmp)
			premiereSeason := uint32(1)
			premiereDate := "2026-10-18"
			storage.SaveItem(core.MediaItem{
				ID: "tt1000012", Title: "Pinned Premiere", Type: core.MediaTypeTV,
				PremiereStartedSeason: &premiereSeason, PremiereStartedDate: &premiereDate,
			})
			require.True(t, storage.UpdateItemTVMazeMetadata(
				core.MediaItem{ID: "tt1000012"},
				core.MediaItem{
					ID:                    "tt1000012",
					PremiereStartedSeason: &premiereSeason,
					PremiereStartedDate:   &premiereDate,
				},
			))

			store := core.CurrentEventStore().(*storage.JSONLStore)
			if test.watched {
				require.NoError(t, storage.SetProgress("tt1000012", core.SetProgressPayload{Progress: ptr(uint32(1))}))
			} else {
				require.NoError(t, storage.ClearProgress("tt1000012"))
			}
			if test.compact {
				compacted, err := store.Compact(context.Background(), true, 1)
				require.NoError(t, err)
				require.True(t, compacted)
			}

			store.InvalidateCache()
			updated := storage.GetItem("tt1000012")
			require.NotNil(t, updated)
			require.Nil(t, updated.PremiereStartedSeason, "reload must not resurrect the premiere marker")
			require.Nil(t, updated.PremiereStartedDate, "reload must not resurrect the premiere marker")
		})
	}
}

// Derived metadata refresh must survive a reload.
func TestAddOrUpdateShowRefreshSyncsSidecarMetadata(t *testing.T) {
	tmp := t.TempDir()
	useTestStorage(t, tmp)

	previousClient, previousWikidataClient := core.HttpClient, catalogue.WikidataHTTPClient
	t.Cleanup(func() { core.HttpClient, catalogue.WikidataHTTPClient = previousClient, previousWikidataClient })
	stub := &http.Client{Transport: roundTripFunc(func(*http.Request) *http.Response {
		return &http.Response{
			StatusCode: http.StatusOK,
			Body: io.NopCloser(strings.NewReader(`{
				"id": 4242,
				"status": "Running",
				"genres": ["Drama"],
				"_embedded": {"seasons": [
					{"number": 1, "premiereDate": "2020-01-01", "endDate": "2020-03-01"},
					{"number": 2, "premiereDate": "2024-01-01", "endDate": "2024-03-01"}
				]}
			}`)),
			Header: make(http.Header),
		}
	})}
	core.HttpClient, catalogue.WikidataHTTPClient = stub, stub

	storage.SaveItem(core.MediaItem{ID: "tt1000015", Title: "Refresh Lockstep", TvmazeID: ptr(uint64(4242)), Type: core.MediaTypeTV})
	require.True(t, storage.UpdateItemTVMazeMetadata(core.MediaItem{ID: "tt1000015"},
		core.MediaItem{ID: "tt1000015", TotalUnits: ptr(uint32(1))}))

	store := core.CurrentEventStore().(*storage.JSONLStore)
	before, err := store.Load(context.Background())
	require.NoError(t, err)
	existing := make(map[string]struct{}, len(before))
	for _, event := range before {
		existing[event.ID] = struct{}{}
	}

	require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
		Type: core.MediaTypeTV, ID: "tt1000015", Title: "Refresh Lockstep",
	}))

	metadata, err := storage.ReadDerivedMetadata(tmp)
	require.NoError(t, err)
	require.Equal(t, uint32(2), *metadata["tt1000015"].LatestSeason,
		"the refresh path must update the sidecar with the new metadata")

	after, err := store.Load(context.Background())
	require.NoError(t, err)
	for _, event := range after {
		if _, known := existing[event.ID]; known {
			continue
		}
		if raw, ok := event.Payload[core.ItemUpsertItemKey]; ok {
			require.NotContains(t, string(raw), `"total_units":2`,
				"derived metadata must not be written to the journal")
		}
	}

	store.InvalidateCache()
	require.Equal(t, uint32(2), *storage.GetItem("tt1000015").TotalUnits,
		"reload must not downgrade to the stale sidecar value")
}

// A corrupt sidecar must be quarantined and rebuilt.
func TestCorruptDerivedMetadataSidecarIsQuarantinedAndRebuilt(t *testing.T) {
	tmp := t.TempDir()
	useTestStorage(t, tmp)

	storage.SaveItem(core.MediaItem{ID: "tt1000016", Title: "Corrupt Sidecar", Type: core.MediaTypeTV})
	corrupt := []byte("{\"tt1000016\": {\"latest_season\": ")
	require.NoError(t, os.WriteFile(filepath.Join(tmp, storage.DerivedMetadataFilename), corrupt, 0o644))

	require.True(t, storage.UpdateItemTVMazeMetadata(
		core.MediaItem{ID: "tt1000016"},
		core.MediaItem{ID: "tt1000016", TotalUnits: ptr(uint32(4)), Status: ptr(string(core.MediaStatusRunning))},
	))

	metadata, err := storage.ReadDerivedMetadata(tmp)
	require.NoError(t, err)
	require.Equal(t, uint32(4), *metadata["tt1000016"].LatestSeason)

	recoveryDir := filepath.Join(tmp, storage.DerivedMetadataRecoveryDirName)
	entries, err := os.ReadDir(recoveryDir)
	require.NoError(t, err)
	require.Len(t, entries, 1, "the corrupt sidecar must be preserved, not discarded")
	preserved, err := os.ReadFile(filepath.Join(recoveryDir, entries[0].Name()))
	require.NoError(t, err)
	require.Equal(t, corrupt, preserved)

	store := core.CurrentEventStore().(*storage.JSONLStore)
	store.InvalidateCache()
	require.Equal(t, uint32(4), *storage.GetItem("tt1000016").TotalUnits,
		"the rebuilt sidecar must survive a reload")
}
