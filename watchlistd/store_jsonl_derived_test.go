package watchlist

import (
	"context"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"errors"
	"os"
	"path/filepath"
	"testing"

	"github.com/stretchr/testify/require"
)

func writeDerivedMetadataForTest(t *testing.T, rootDir, body string) {
	t.Helper()
	require.NoError(t, os.WriteFile(filepath.Join(rootDir, derivedMetadataFilename), []byte(body), 0o644))
}

func readDerivedMetadataRawForTest(t *testing.T, rootDir string) map[string]map[string]jsontext.Value {
	t.Helper()
	data, err := os.ReadFile(filepath.Join(rootDir, derivedMetadataFilename))
	if errors.Is(err, os.ErrNotExist) {
		return map[string]map[string]jsontext.Value{}
	}
	require.NoError(t, err)
	var entries map[string]map[string]jsontext.Value
	require.NoError(t, json.Unmarshal(data, &entries))
	return entries
}

// A provider refresh owns only its own fields: a newer build's record member,
// another title's entry, and the user's suppressions must all survive.
func TestDerivedMetadataRefreshPreservesUnsupportedMembers(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := store.rootDir
	SaveItem(MediaItem{ID: "tt_future_refresh", Type: MediaTypeTV, Title: "Future Refresh"})

	writeDerivedMetadataForTest(t, baseDir, `{
		"tt_future_refresh": {"latest_season": 1, "future_member": {"keep": true},
			"suppressed_tags": ["DRAMA"]},
		"tt_future_other": {"latest_season": 9, "future_flag": true}
	}`)
	store.InvalidateCache()
	require.True(t, updateItemTVMazeMetadata(
		MediaItem{ID: "tt_future_refresh"},
		MediaItem{ID: "tt_future_refresh", TotalUnits: ptr(uint32(3)), Status: ptr(string(mediaStatusRunning))},
	))

	entries := readDerivedMetadataRawForTest(t, baseDir)
	require.Len(t, entries, 2)
	refresh := entries["tt_future_refresh"]
	require.Contains(t, refresh, "future_member")
	require.Contains(t, refresh, "suppressed_tags")
	var suppressed []string
	require.NoError(t, json.Unmarshal(refresh["suppressed_tags"], &suppressed))
	require.Equal(t, []string{"DRAMA"}, suppressed)

	other := entries["tt_future_other"]
	require.Contains(t, other, "future_flag")
	require.Equal(t, "9", string(other["latest_season"]))

	// The suppression still governs the tag merge after the refresh.
	store.InvalidateCache()
	overrides, err := store.TagOverrides(context.Background(), "tt_future_refresh")
	require.NoError(t, err)
	require.Equal(t, []string{"DRAMA"}, overrides)
}

// A corrupt entry must not cost every other title its manual suppression: the
// readable entries are salvaged into the rebuilt sidecar and the original bytes
// stay in the recovery directory.
func TestCorruptDerivedMetadataSalvagesReadableSuppressions(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := store.rootDir
	corrupt := `{
		"tt_keep_suppression": {"genres": ["Drama"], "suppressed_tags": ["DRAMA"]},
		"tt_undecodable": {"latest_season": {"shape": "from a newer build"}}
	}`
	writeDerivedMetadataForTest(t, baseDir, corrupt)

	overrides, err := store.TagOverrides(context.Background(), "tt_keep_suppression")
	require.NoError(t, err)
	require.Equal(t, []string{"DRAMA"}, overrides)

	entries, err := os.ReadDir(filepath.Join(baseDir, derivedMetadataRecoveryDirName))
	require.NoError(t, err)
	require.Len(t, entries, 1)
	preserved, err := os.ReadFile(filepath.Join(baseDir, derivedMetadataRecoveryDirName, entries[0].Name()))
	require.NoError(t, err)
	require.Equal(t, corrupt, string(preserved))

	// The rebuilt active sidecar keeps the readable entry for later reads.
	kept := readDerivedMetadataRawForTest(t, baseDir)
	require.Contains(t, kept, "tt_keep_suppression")
	require.NotContains(t, kept, "tt_undecodable")
}

// Tag edits must not report success when their suppression cannot be stored:
// the next attempt has to still see the removal and record it.
func TestTagMutationFailsWhenSuppressionCannotBeStored(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := store.rootDir

	SaveItem(MediaItem{ID: "tt_tag_retry", Type: MediaTypeTV, Title: "Tag Retry"})
	sidecar := `{"tt_tag_retry": {"genres": ["Drama", "Comedy"],
		"genre_tags": ["DRAMA", "COMEDY"], "latest_season": 2}}`
	writeDerivedMetadataForTest(t, baseDir, sidecar)
	store.InvalidateCache()
	require.Equal(t, []string{"DRAMA", "COMEDY"}, derefStrings(GetItem("tt_tag_retry").Tags))

	path := filepath.Join(baseDir, derivedMetadataFilename)
	require.NoError(t, os.Remove(path))
	require.NoError(t, os.Mkdir(path, 0o755))

	before, err := store.Load(context.Background())
	require.NoError(t, err)
	require.Error(t, UpdateTags("tt_tag_retry", UpdateTagsPayload{Tags: []string{"COMEDY"}}),
		"a suppression that could not be written must not report success")
	// Nothing was appended, so the removal the user asked for is still there for
	// the retry below to record. Reading the tags back would prove less: the
	// sidecar holding them is the directory this test made unreadable.
	after, err := store.Load(context.Background())
	require.NoError(t, err)
	require.Len(t, after, len(before), "a refused tag edit must not append an item event")

	require.NoError(t, os.Remove(path))
	writeDerivedMetadataForTest(t, baseDir, sidecar)
	require.NoError(t, UpdateTags("tt_tag_retry", UpdateTagsPayload{Tags: []string{"COMEDY"}}))
	overrides, err := store.TagOverrides(context.Background(), "tt_tag_retry")
	require.NoError(t, err)
	require.Equal(t, []string{"DRAMA"}, overrides)
	store.InvalidateCache()
	require.Equal(t, []string{"COMEDY"}, derefStrings(GetItem("tt_tag_retry").Tags))
}

// A permanent delete erases the provider entry too: re-adding the id creates a
// new watchlist entry, and the erased title's seasons, status and synopsis must
// not be laid back over it on the next load.
func TestPurgeForgetsDerivedMetadataSoAReAddStartsFresh(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := store.rootDir
	SaveItem(MediaItem{ID: "tt_purge_sidecar", Type: MediaTypeTV, Title: "Purge Sidecar"})
	writeDerivedMetadataForTest(t, baseDir, `{"tt_purge_sidecar": {
		"latest_season": 7, "status": "Running",
		"synopsis": "The show TVMaze described", "genres": ["Drama"]}}`)
	store.InvalidateCache()
	require.Equal(t, uint32(7), *GetItem("tt_purge_sidecar").TotalUnits)

	require.True(t, FullyIgnoreItem("tt_purge_sidecar"))
	require.True(t, RemoveIgnored("tt_purge_sidecar"))
	require.NotContains(t, readDerivedMetadataRawForTest(t, baseDir), "tt_purge_sidecar")

	// The same provider id is re-added as a film: nothing of the erased series
	// may survive the round trip through the sidecar.
	require.True(t, AddOrUpdateItem(t.Context(), CreateItemPayload{
		ID: "tt_purge_sidecar", Type: MediaTypeMovie, Title: "Purge Sidecar",
	}))
	store.InvalidateCache()
	readded := GetItem("tt_purge_sidecar")
	require.NotNil(t, readded)
	require.Nil(t, readded.TotalUnits)
	require.Nil(t, readded.Status)
	require.Nil(t, readded.Synopsis)
	require.NotContains(t, derefStrings(readded.Tags), "DRAMA")
}

// Correcting a show to a film drops the entry the show's provider wrote: the
// explicit clears only pin the fields the patch names, so anything else the
// sidecar owns (air dates here) would otherwise come back on the next load.
func TestMediumChangeForgetsDerivedMetadata(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := store.rootDir
	SaveItem(MediaItem{ID: "tt_type_sidecar", Type: MediaTypeTV, Title: "Type Sidecar"})
	writeDerivedMetadataForTest(t, baseDir, `{"tt_type_sidecar": {
		"latest_season": 5, "status": "Running", "next_air_date": "2026-12-01",
		"synopsis": "The show TVMaze described"}}`)
	store.InvalidateCache()
	require.Equal(t, "2026-12-01", *GetItem("tt_type_sidecar").NextReleaseDate)

	movie := MediaTypeMovie
	_, err := PatchItemWithOperationID("tt_type_sidecar", PatchItemPayload{Type: &movie}, "op-type-change")
	require.NoError(t, err)
	require.NotContains(t, readDerivedMetadataRawForTest(t, baseDir), "tt_type_sidecar")

	store.InvalidateCache()
	corrected := GetItem("tt_type_sidecar")
	require.Equal(t, MediaTypeMovie, corrected.Type)
	require.Nil(t, corrected.TotalUnits)
	require.Nil(t, corrected.NextReleaseDate)
	require.Nil(t, corrected.Status)
	require.Nil(t, corrected.Synopsis)
}

// Patching the medium the item already has is not a correction and must keep
// the provider entry: dropping it would erase seasons a refresh may not repeat.
func TestUnchangedMediumPatchKeepsDerivedMetadata(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := store.rootDir
	SaveItem(MediaItem{ID: "tt_same_type", Type: MediaTypeTV, Title: "Same Type"})
	writeDerivedMetadataForTest(t, baseDir, `{"tt_same_type": {"latest_season": 4}}`)
	store.InvalidateCache()

	tv := MediaTypeTV
	_, err := PatchItemWithOperationID("tt_same_type", PatchItemPayload{Type: &tv}, "op-same-type")
	require.NoError(t, err)
	require.Contains(t, readDerivedMetadataRawForTest(t, baseDir), "tt_same_type")

	store.InvalidateCache()
	require.Equal(t, uint32(4), *GetItem("tt_same_type").TotalUnits)
}

// Progress on a non-series must not invent a TVMaze entry for it: the next load
// would apply the series fields of a provider that never described the title.
func TestProgressDoesNotCreateDerivedMetadataForANonSeries(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := store.rootDir
	SaveItem(MediaItem{ID: "ol:OL_PROGRESS_BOOK", Type: MediaTypeBook, Title: "Progress Book"})

	require.NoError(t, SetProgress("ol:OL_PROGRESS_BOOK", SetProgressPayload{Progress: ptr(uint32(42))}))
	require.NotContains(t, readDerivedMetadataRawForTest(t, baseDir), "ol:ol_progress_book")
	store.InvalidateCache()
	require.Equal(t, uint32(42), *GetItem("ol:OL_PROGRESS_BOOK").Progress)
}

func derefStrings(values *[]string) []string {
	if values == nil {
		return nil
	}
	return *values
}
