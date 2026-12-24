package watchlist

import (
	"context"
	"encoding/json/jsontext"
	"errors"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

const testPaddingEventPayloadKey core.EventPayloadKey = "padding"

type patchFailureStore struct {
	*storage.JSONLStore
	appendErr            error
	appendAfterCommitErr error
	loadItemErr          error
	tagOverrideErr       error
}

func (store *patchFailureStore) LoadItem(ctx context.Context, id string) (*core.MediaItem, bool, error) {
	if store.loadItemErr != nil {
		return nil, false, store.loadItemErr
	}
	return store.JSONLStore.LoadItem(ctx, id)
}

func (store *patchFailureStore) Append(ctx context.Context, event core.Event) (core.Event, error) {
	if store.appendErr != nil {
		return core.Event{}, store.appendErr
	}
	appended, err := store.JSONLStore.Append(ctx, event)
	if err != nil {
		return appended, err
	}
	return appended, store.appendAfterCommitErr
}

func (store *patchFailureStore) SetTagOverrides(ctx context.Context, id string, tags []string) error {
	if store.tagOverrideErr != nil {
		return store.tagOverrideErr
	}
	return store.JSONLStore.SetTagOverrides(ctx, id, tags)
}

func TestPatchItemWriteAheadIntentRecoversAfterDefiniteAppendFailure(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000010"
	const path = "/api/items/" + id
	storage.SaveItem(core.MediaItem{ID: id, Title: "Original", Tags: ptr([]string{"Drama"})})
	providerItem := core.MediaItem{ID: id, Genres: ptr([]string{"Drama"})}
	require.True(t, storage.UpdateItemTVMazeMetadata(core.MediaItem{ID: id}, providerItem))
	handler := newTestHandler(t)

	core.SetEventStore(&patchFailureStore{JSONLStore: store, appendErr: errors.New("journal unavailable")})
	edit := patchRequestBody("queued-edit", core.PatchItemPayload{
		Notes: ptr("saved after retry"), Tags: ptr([]string{"Personal"}), Collection: ptr("Manga"),
	})
	response := doJSON(t, handler, http.MethodPatch, path, edit)
	requireStatus(t, response, http.StatusInternalServerError)
	before := do(t, handler, http.MethodGet, path, nil)
	requireStatus(t, before, http.StatusOK)
	item := decodeJSON[core.MediaItem](t, before)
	require.Equal(t, []string{"Drama"}, lo.FromPtr(item.Tags))
	require.Nil(t, item.Notes)
	require.Nil(t, item.Collection)

	core.SetEventStore(store)
	response = doJSON(t, handler, http.MethodPatch, path, edit)
	requireStatus(t, response, http.StatusOK)
	require.True(t, storage.UpdateItemTVMazeMetadata(core.MediaItem{ID: id}, providerItem))
	after := do(t, handler, http.MethodGet, path, nil)
	requireStatus(t, after, http.StatusOK)
	item = decodeJSON[core.MediaItem](t, after)
	require.Equal(t, "saved after retry", lo.FromPtr(item.Notes))
	require.Equal(t, "Manga", lo.FromPtr(item.Collection))
	require.Equal(t, []string{"Personal"}, lo.FromPtr(item.Tags))
}

func TestPendingPatchRecoversBeforeProgressMutation(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000011"
	storage.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeTV, Title: "Progress recovery"})

	core.SetEventStore(&patchFailureStore{JSONLStore: store, appendErr: errors.New("journal unavailable")})
	_, err := storage.PatchItemWithOperationID(id, core.PatchItemPayload{
		Progress: ptr(uint32(2)), Notes: ptr("note from pending edit"),
	}, "pending-progress")
	require.Error(t, err)
	require.Nil(t, storage.GetItem(id).Notes)

	core.SetEventStore(store)
	require.NoError(t, storage.SetProgress(id, core.SetProgressPayload{Progress: ptr(uint32(9))}))
	store.InvalidateCache()
	item := storage.GetItem(id)
	require.Equal(t, uint32(9), lo.FromPtr(item.Progress))
	require.Equal(t, "note from pending edit", lo.FromPtr(item.Notes))
}

func TestNotesMutationReturnsStorageReadFailureInsteadOfNotFound(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000090"
	storage.SaveItem(core.MediaItem{ID: id, Title: "Read failure"})
	handler := newTestHandler(t)
	core.SetEventStore(&patchFailureStore{JSONLStore: store, loadItemErr: errors.New("journal read failed")})

	response := doJSON(t, handler, http.MethodPost, "/api/items/"+id+"/notes", core.UpdateNotesPayload{Notes: "keep"})
	requireStatus(t, response, http.StatusInternalServerError)
	require.Equal(t, string(core.ApiErrorItemSaveFailed), decodeJSON[watchlistapi.ApiError](t, response).Code)

	core.SetEventStore(store)
	item := storage.GetItem(id)
	require.NotNil(t, item)
	require.Nil(t, item.Notes, "a failed read must not be treated as an absent item and overwritten")
}

func TestUpsertDoesNotTreatStorageReadFailureAsMissingItem(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000093"
	storage.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeBook, Title: "Original"})
	core.SetEventStore(&patchFailureStore{JSONLStore: store, loadItemErr: errors.New("journal read failed")})

	require.False(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
		ID: id, Type: core.MediaTypeBook, Title: "Replacement",
	}))

	core.SetEventStore(store)
	item := storage.GetItem(id)
	require.NotNil(t, item)
	require.Equal(t, "Original", item.Title)
}

func TestDeleteDoesNotAcknowledgeStorageReadFailure(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000094"
	storage.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeBook, Title: "Keep me"})
	core.SetEventStore(&patchFailureStore{JSONLStore: store, loadItemErr: errors.New("journal read failed")})

	deleted, ok := storage.DeleteItemIfExists(id)
	require.False(t, ok, "a failed read must not be reported as a successful no-op deletion")
	require.False(t, deleted)

	core.SetEventStore(store)
	item := storage.GetItem(id)
	require.NotNil(t, item)
	require.Equal(t, "Keep me", item.Title)
}

func TestPendingPatchDoesNotOvertakeImportedProgress(t *testing.T) {
	store := setupEventStoreTest(t)
	localConfig := &core.StorageConfig{BaseDir: store.RootDir, StateDir: storage.LocalStateDir(), Store: store}
	const id = "tt7000022"
	storage.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeTV, Title: "Peer progress"})
	core.SetEventStore(&patchFailureStore{JSONLStore: store, appendErr: errors.New("journal unavailable")})
	edit := core.PatchItemPayload{Progress: ptr(uint32(2))}
	_, err := storage.PatchItemWithOperationID(id, edit, "older-progress")
	require.Error(t, err)

	peer, err := storage.NewJSONLStore(store.RootDir, "node-b")
	require.NoError(t, err)
	storage.SetStorageConfig(&core.StorageConfig{BaseDir: store.RootDir, StateDir: t.TempDir(), Store: peer})
	require.NoError(t, storage.SetProgress(id, core.SetProgressPayload{Progress: ptr(uint32(9))}))

	storage.SetStorageConfig(localConfig)
	_, err = storage.PatchItemWithOperationID(id, edit, "older-progress")
	require.ErrorIs(t, err, core.ErrOperationIDReused)
	_, err = storage.PatchItemWithOperationID(id, core.PatchItemPayload{Notes: ptr("after peer update")}, "later-edit")
	require.NoError(t, err)
	store.InvalidateCache()
	item := storage.GetItem(id)
	require.Equal(t, uint32(9), lo.FromPtr(item.Progress))
	require.Equal(t, "after peer update", lo.FromPtr(item.Notes))
}

func TestOversizedPatchLeavesItemAndOperationAvailable(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000012"
	const operation = "long-note"
	const oversizedNoteBytes = 17 << 20
	storage.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeBook, Title: "Bounded journal"})

	_, err := storage.PatchItemWithOperationID(id, core.PatchItemPayload{Notes: ptr(strings.Repeat("x", oversizedNoteBytes))}, operation)
	require.ErrorIs(t, err, storage.ErrInvalidItemPatch)
	require.Nil(t, storage.GetItem(id).Notes)

	_, err = storage.PatchItemWithOperationID(id, core.PatchItemPayload{Notes: ptr("shorter note")}, operation)
	require.NoError(t, err)
	store.InvalidateCache()
	require.Equal(t, "shorter note", lo.FromPtr(storage.GetItem(id).Notes))
}

func TestEncodedJournalLimitIncludesTerminatingNewline(t *testing.T) {
	event := core.Event{ID: "boundary", NodeID: "node-a", Lamport: 1, Sequence: 1,
		Type: core.EventIgnoredAdd, ItemID: "tt7000012", Timestamp: time.Now().UTC(),
		Payload: core.EventPayloadData{testPaddingEventPayloadKey: jsontext.Value(`""`)},
	}
	emptyLine, err := storage.EncodeJournalLine(event)
	require.NoError(t, err)
	padding := strings.Repeat("x", storage.MaxEventLineBytes-len(emptyLine))
	event.Payload[testPaddingEventPayloadKey] = jsontext.Value(`"` + padding + `"`)
	line, err := storage.EncodeJournalLine(event)
	require.NoError(t, err)
	require.Len(t, line, storage.MaxEventLineBytes)
	event.Payload[testPaddingEventPayloadKey] = jsontext.Value(`"` + padding + `x"`)
	_, err = storage.EncodeJournalLine(event)
	require.ErrorIs(t, err, storage.ErrEventLineTooLarge)
}

func TestSeasonProgressMutationRefreshesWarmCacheAfterPeerAppend(t *testing.T) {
	store := setupEventStoreTest(t)
	storage.SaveItem(core.MediaItem{ID: "tt7000013", Type: core.MediaTypeTV, Title: "Peer progress", Progress: ptr(uint32(1))})
	warmed := storage.GetItem("tt7000013")
	require.Equal(t, uint32(1), lo.FromPtr(warmed.Progress))

	peer, err := storage.NewJSONLStore(store.RootDir, "node-b")
	require.NoError(t, err)
	peerItem := *warmed
	peerItem.Progress = ptr(uint32(3))
	event, err := storage.BuildItemEventWithEffects(warmed, peerItem, "", "", nil)
	require.NoError(t, err)
	_, err = peer.Append(context.Background(), event)
	require.NoError(t, err)

	require.NoError(t, storage.SetSeasonProgress("tt7000013", 2, true))
	store.InvalidateCache()
	item := storage.GetItem("tt7000013")
	require.Equal(t, uint32(3), lo.FromPtr(item.Progress), "season marks must not lower progress imported since the cache warmed")
}

func TestOfflineSeasonMarkKeepsHigherImportedProgress(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000023"
	storage.SaveItem(core.MediaItem{ID: id, Type: core.MediaTypeTV, Title: "Offline progress",
		Progress: ptr(uint32(1)), TotalUnits: ptr(uint32(4))})
	offline := storage.GetItem(id)
	require.NotNil(t, offline)
	stalePayload, err := storage.SeasonProgressMutation(2, true)(offline)
	require.NoError(t, err)
	require.NoError(t, storage.SetSeasonProgress(id, 3, true))

	peer, err := storage.NewJSONLStore(store.RootDir, "node-b")
	require.NoError(t, err)
	_, err = peer.Append(context.Background(), core.Event{
		Type: core.EventItemProgressSet, ItemID: id, Payload: stalePayload,
	})
	require.NoError(t, err)
	cold, err := storage.NewJSONLStore(store.RootDir, "node-a")
	require.NoError(t, err)
	item, exists, err := cold.LoadItem(context.Background(), id)
	require.NoError(t, err)
	require.True(t, exists)
	require.Equal(t, uint32(3), lo.FromPtr(item.Progress))
}

func TestPatchRetryFinishesTagSuppressionAfterSidecarWriteFails(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000011"
	storage.SaveItem(core.MediaItem{ID: id, Title: "Tag ordering", Tags: ptr([]string{"Drama"})})
	providerItem := core.MediaItem{ID: id, Genres: ptr([]string{"Drama"})}
	require.True(t, storage.UpdateItemTVMazeMetadata(core.MediaItem{ID: id}, providerItem))
	core.SetEventStore(&patchFailureStore{JSONLStore: store, tagOverrideErr: errors.New("sidecar unavailable")})

	patch := core.PatchItemPayload{Notes: ptr("saved before the error"), Tags: ptr([]string{"Personal"})}
	_, err := storage.PatchItemWithOperationID(id, patch, "tag-edit")
	require.Error(t, err)
	peer, err := storage.NewJSONLStore(store.RootDir, "node-b")
	require.NoError(t, err)
	shared, found, err := peer.LoadItem(t.Context(), id)
	require.NoError(t, err)
	require.True(t, found)
	require.Equal(t, "saved before the error", lo.FromPtr(shared.Notes))
	require.Equal(t, []string{"Personal"}, lo.FromPtr(shared.Tags))

	core.SetEventStore(store)
	_, err = storage.PatchItemWithOperationID(id, patch, "tag-edit")
	require.NoError(t, err)
	require.True(t, storage.UpdateItemTVMazeMetadata(core.MediaItem{ID: id}, providerItem))
	store.InvalidateCache()
	require.Equal(t, []string{"Personal"}, lo.FromPtr(storage.GetItem(id).Tags))
}

func TestPatchItemKeepsSidecarsWhenAppendMayHaveCommitted(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000012"
	const path = "/api/items/" + id
	storage.SaveItem(core.MediaItem{ID: id, Title: "Uncertain append", Tags: ptr([]string{"Drama"})})
	providerItem := core.MediaItem{ID: id, Genres: ptr([]string{"Drama"})}
	require.True(t, storage.UpdateItemTVMazeMetadata(core.MediaItem{ID: id}, providerItem))
	core.SetEventStore(&patchFailureStore{
		JSONLStore: store, appendAfterCommitErr: errors.New("lost acknowledgement after append"),
	})

	handler := newTestHandler(t)
	edited := doJSON(t, handler, http.MethodPatch, path, patchRequestBody("uncertain-append", core.PatchItemPayload{
		Notes: ptr("committed edit"), Tags: ptr([]string{"Personal"}), Collection: ptr("Manga"),
	}))
	requireStatus(t, edited, http.StatusOK)
	core.SetEventStore(store)
	require.True(t, storage.UpdateItemTVMazeMetadata(core.MediaItem{ID: id}, providerItem))
	store.InvalidateCache()
	read := do(t, handler, http.MethodGet, path, nil)
	requireStatus(t, read, http.StatusOK)
	item := decodeJSON[core.MediaItem](t, read)
	require.Equal(t, "committed edit", lo.FromPtr(item.Notes))
	require.Equal(t, []string{"Personal"}, lo.FromPtr(item.Tags))
	require.Equal(t, "Manga", lo.FromPtr(item.Collection))
}

func TestConfiguredEventStoreOwnsWatchlistMutations(t *testing.T) {
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	watchlistDir := filepath.Join(root, "watchlist")
	trashPath := filepath.Join(root, "trash.json")
	ignoredPath := filepath.Join(root, "ignored.json")
	useTestStorageWithStore(t, root, store)

	storage.SaveItem(core.MediaItem{
		ID:      "tt1234567",
		Title:   "Event-backed show",
		AddedAt: time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC),
	})
	require.NoError(t, storage.SetProgress("tt1234567", core.SetProgressPayload{Progress: ptr(uint32(2)), Completed: ptr(true)}))
	require.NoError(t, storage.SetBacklog("tt1234567", core.UpdateBacklogPayload{Backlog: ptr(true)}))
	require.True(t, storage.DeleteItem("tt1234567"))
	require.Nil(t, storage.GetItem("tt1234567"))
	require.NotEmpty(t, storage.LoadTrash())
	restored, err := storage.RestoreItem("tt1234567")
	require.NoError(t, err)
	require.NotNil(t, restored)
	require.True(t, storage.AddIgnored("tt7654321"))
	require.NoError(t, storage.SetCustomOrder([]string{"tt1234567", "tt7654321"}))

	show := storage.GetItem("tt1234567")
	require.NotNil(t, show)
	require.NotNil(t, show.CompletedAt)
	require.Equal(t, uint32(2), *show.Progress)
	require.NotNil(t, show.IsBacklog)
	require.True(t, *show.IsBacklog)
	require.Equal(t, []string{"tt1234567", "tt7654321"}, mustCustomOrder(t))

	require.True(t, storage.FullyIgnoreItem("tt1234567"))
	state, err := store.LoadState(context.Background())
	require.NoError(t, err)
	require.Empty(t, state.Items)
	require.Empty(t, state.Trash)
	_, ignored := state.Ignored["tt1234567"]
	require.True(t, ignored)
	_, ignored = state.Ignored["tt7654321"]
	require.True(t, ignored)

	events, err := store.Load(context.Background())
	require.NoError(t, err)
	types := make(map[core.EventType]bool)
	for _, event := range events {
		types[event.Type] = true
	}
	for _, eventType := range []core.EventType{
		core.EventItemUpsert,
		core.EventItemProgressSet,
		core.EventItemBacklogSet,
		core.EventItemDeleted,
		core.EventItemRestored,
		core.EventItemPurged,
		core.EventIgnoredAdd,
		core.EventCustomOrderSet,
	} {
		require.True(t, types[eventType], "missing expected event %s", eventType)
	}
	for _, legacyPath := range []string{
		filepath.Join(watchlistDir, "tt1234567.json"), trashPath, ignoredPath,
		filepath.Join(root, "custom_order.json"),
	} {
		_, err := os.Stat(legacyPath)
		require.ErrorIs(t, err, os.ErrNotExist, "unexpected legacy storage file %q", legacyPath)
	}
}

func TestProgressEventKeepsExplicitSeasonBelowTotal(t *testing.T) {
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	useTestStorageWithStore(t, root, store)
	t.Cleanup(func() { storage.SetStorageConfig(nil); core.SetEventStore(nil) })

	storage.SaveItem(core.MediaItem{
		ID: "tt7000004", Title: "Example Series F", AddedAt: time.Now().UTC(),
		TotalUnits: ptr(uint32(5)),
	})
	require.NoError(t, storage.SetProgress("tt7000004", core.SetProgressPayload{
		Progress: ptr(uint32(2)), Completed: ptr(true),
	}))
	show := storage.GetItem("tt7000004")
	require.Equal(t, uint32(2), *show.Progress)
	require.NotNil(t, show.CompletedAt)
	// Marking progress records when the user acknowledged the aired seasons;
	// the NEW SEASON rules date releases against it.
	require.NotNil(t, show.ProgressUpdatedAt)
	markedAt := *show.ProgressUpdatedAt
	require.WithinDuration(t, time.Now().UTC(), markedAt, time.Minute)

	// Replaying the journal must derive the same progress as the live
	// mutation; it used to raise the season to total_units on reload.
	store.InvalidateCache()
	state, err := store.LoadState(context.Background())
	require.NoError(t, err)
	require.Equal(t, uint32(2), *state.Items["tt7000004"].Progress,
		"an explicit season must survive journal replay")
	require.Equal(t, markedAt, *state.Items["tt7000004"].ProgressUpdatedAt,
		"the watched mark must survive journal replay")
}

// A patched progress is the user marking units watched too, so it moves the mark
// the season alerts compare against.
func TestPatchedProgressRecordsTheWatchedMark(t *testing.T) {
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	useTestStorageWithStore(t, root, store)
	t.Cleanup(func() { storage.SetStorageConfig(nil); core.SetEventStore(nil) })

	storage.SaveItem(core.MediaItem{ID: "tt2575685", Title: "Patched", AddedAt: time.Now().UTC(),
		TotalUnits: ptr(uint32(4))})
	require.Nil(t, storage.GetItem("tt2575685").ProgressUpdatedAt)

	patched, err := storage.PatchItemWithOperationID("tt2575685", core.PatchItemPayload{Progress: ptr(uint32(3))}, "progress-mark")
	require.NoError(t, err)
	require.NotNil(t, patched)
	require.Equal(t, uint32(3), *patched.Progress)
	require.NotNil(t, patched.ProgressUpdatedAt)
	require.WithinDuration(t, time.Now().UTC(), *patched.ProgressUpdatedAt, time.Minute)

	// A patch that leaves progress alone must not look like a new mark.
	markedAt := *patched.ProgressUpdatedAt
	patched, err = storage.PatchItemWithOperationID("tt2575685", core.PatchItemPayload{Status: statusPtr(core.MediaStatusRunning)}, "status-change")
	require.NoError(t, err)
	require.Equal(t, markedAt, *patched.ProgressUpdatedAt)
}

func TestTVMazeMetadataUsesSidecarInsteadOfJournalEvents(t *testing.T) {
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	useTestStorageWithStore(t, root, store)

	storage.SaveItem(core.MediaItem{ID: "tt1234567", Title: "Example", AddedAt: time.Now().UTC()})
	before, err := store.Load(context.Background())
	require.NoError(t, err)
	require.Len(t, before, 1)

	genres := []string{"Drama"}
	require.True(t, storage.UpdateItemTVMazeMetadata(
		core.MediaItem{ID: "tt1234567"},
		core.MediaItem{
			ID: "tt1234567", TvmazeID: ptr(uint64(42)), Status: statusPtr(core.MediaStatusRunning),
			TotalUnits: ptr(uint32(3)), Genres: &genres, NextReleaseDate: ptr("2026-11-01"),
		},
	))
	after, err := store.Load(context.Background())
	require.NoError(t, err)
	require.Len(t, after, len(before), "derived metadata must not append to the event journal")
	require.FileExists(t, filepath.Join(root, "tvmaze_metadata.json"))

	store.InvalidateCache()
	state, err := store.LoadState(context.Background())
	require.NoError(t, err)
	show := state.Items["tt1234567"]
	require.Equal(t, uint64(42), *show.TvmazeID)
	require.Equal(t, "Running", *show.Status)
	require.Equal(t, uint32(3), *show.TotalUnits)
	require.Equal(t, "2026-11-01", *show.NextReleaseDate)
	require.NotNil(t, show.UpdatedAt,
		"a provider change must survive reload through the sidecar, not the journal")
}

func mustCustomOrder(t *testing.T) []string {
	t.Helper()
	order, err := storage.LoadCustomOrder()
	require.NoError(t, err)
	return order
}

// The premiere pin is cleared when the user marks the season watched. The
// sidecar is derived data: a journal that cannot replay the clear brings the pin
// back (with the client's "SEASON N STARTED" badge) as soon as that sidecar is
// rebuilt, e.g. after quarantine or on a peer that synced only the journal.
func TestProgressEventJournalsTheClearedPremierePin(t *testing.T) {
	for _, test := range []struct {
		name  string
		clear bool
	}{
		{name: "marked watched"},
		{name: "progress cleared", clear: true},
	} {
		t.Run(test.name, func(t *testing.T) {
			root := t.TempDir()
			store, err := storage.NewJSONLStore(root, "node-a")
			require.NoError(t, err)
			useTestStorageWithStore(t, root, store)
			t.Cleanup(func() { storage.SetStorageConfig(nil); core.SetEventStore(nil) })

			season := uint32(3)
			date := "2026-11-01"
			storage.SaveItem(core.MediaItem{
				ID: "tt1000021", Title: "Pinned premiere", Type: core.MediaTypeTV,
				AddedAt:               time.Date(2026, 10, 1, 0, 0, 0, 0, time.UTC),
				PremiereStartedSeason: &season, PremiereStartedDate: &date,
				TotalUnits: ptr(uint32(3)),
			})

			if test.clear {
				require.NoError(t, storage.ClearProgress("tt1000021"))
			} else {
				require.NoError(t, storage.SetProgress("tt1000021", core.SetProgressPayload{Progress: ptr(uint32(3))}))
			}

			// The sidecar is the only thing that would remember the clear.
			require.NoError(t, os.Remove(filepath.Join(root, storage.DerivedMetadataFilename)))
			store.InvalidateCache()

			replayed := storage.GetItem("tt1000021")
			require.NotNil(t, replayed)
			require.Nil(t, replayed.PremiereStartedSeason, "journal replay resurrected the premiere pin")
			require.Nil(t, replayed.PremiereStartedDate, "journal replay resurrected the premiere pin")
		})
	}
}

// Progress events written before the pin clear was journaled must keep replaying.
func TestProgressEventWithoutPremiereKeysStillReplays(t *testing.T) {
	state := core.EmptyWatchlistState()
	state.Items["tt1000022"] = core.MediaItem{ID: "tt1000022", Title: "Legacy", Type: core.MediaTypeTV}
	event := core.Event{
		ID: "e1", Lamport: 1, Sequence: 1, NodeID: "node-a", Type: core.EventItemProgressSet,
		ItemID:    "tt1000022",
		Timestamp: time.Date(2026, 10, 1, 0, 0, 0, 0, time.UTC),
		Payload:   core.EventPayloadData{core.EventProgressKey: jsontext.Value("2")},
	}
	require.NoError(t, core.ApplyEvent(&state, event))
	require.Equal(t, uint32(2), *state.Items["tt1000022"].Progress)
}
