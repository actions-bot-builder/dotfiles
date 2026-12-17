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

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
	"github.com/stretchr/testify/require"
)

const testPaddingEventPayloadKey eventPayloadKey = "padding"

type patchFailureStore struct {
	*JSONLStore
	appendErr            error
	appendAfterCommitErr error
	loadItemErr          error
	tagOverrideErr       error
}

func (store *patchFailureStore) LoadItem(ctx context.Context, id string) (*MediaItem, bool, error) {
	if store.loadItemErr != nil {
		return nil, false, store.loadItemErr
	}
	return store.JSONLStore.LoadItem(ctx, id)
}

func (store *patchFailureStore) Append(ctx context.Context, event Event) (Event, error) {
	if store.appendErr != nil {
		return Event{}, store.appendErr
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
	SaveItem(MediaItem{ID: id, Title: "Original", Tags: ptr([]string{"Drama"})})
	providerItem := MediaItem{ID: id, Genres: ptr([]string{"Drama"})}
	require.True(t, updateItemTVMazeMetadata(MediaItem{ID: id}, providerItem))
	handler := newTestHandler(t)

	SetEventStore(&patchFailureStore{JSONLStore: store, appendErr: errors.New("journal unavailable")})
	edit := patchRequestBody("queued-edit", PatchItemPayload{
		Notes: ptr("saved after retry"), Tags: ptr([]string{"Personal"}), Collection: ptr("Manga"),
	})
	response := doJSON(t, handler, http.MethodPatch, path, edit)
	requireStatus(t, response, http.StatusInternalServerError)
	before := do(t, handler, http.MethodGet, path, nil)
	requireStatus(t, before, http.StatusOK)
	item := decodeJSON[MediaItem](t, before)
	require.Equal(t, []string{"Drama"}, lo.FromPtr(item.Tags))
	require.Nil(t, item.Notes)
	require.Nil(t, item.Collection)

	SetEventStore(store)
	response = doJSON(t, handler, http.MethodPatch, path, edit)
	requireStatus(t, response, http.StatusOK)
	require.True(t, updateItemTVMazeMetadata(MediaItem{ID: id}, providerItem))
	after := do(t, handler, http.MethodGet, path, nil)
	requireStatus(t, after, http.StatusOK)
	item = decodeJSON[MediaItem](t, after)
	require.Equal(t, "saved after retry", lo.FromPtr(item.Notes))
	require.Equal(t, "Manga", lo.FromPtr(item.Collection))
	require.Equal(t, []string{"Personal"}, lo.FromPtr(item.Tags))
}

func TestPendingPatchRecoversBeforeProgressMutation(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000011"
	SaveItem(MediaItem{ID: id, Type: MediaTypeTV, Title: "Progress recovery"})

	SetEventStore(&patchFailureStore{JSONLStore: store, appendErr: errors.New("journal unavailable")})
	_, err := PatchItemWithOperationID(id, PatchItemPayload{
		Progress: ptr(uint32(2)), Notes: ptr("note from pending edit"),
	}, "pending-progress")
	require.Error(t, err)
	require.Nil(t, GetItem(id).Notes)

	SetEventStore(store)
	require.NoError(t, SetProgress(id, SetProgressPayload{Progress: ptr(uint32(9))}))
	store.InvalidateCache()
	item := GetItem(id)
	require.Equal(t, uint32(9), lo.FromPtr(item.Progress))
	require.Equal(t, "note from pending edit", lo.FromPtr(item.Notes))
}

func TestNotesMutationReturnsStorageReadFailureInsteadOfNotFound(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000090"
	SaveItem(MediaItem{ID: id, Title: "Read failure"})
	handler := newTestHandler(t)
	SetEventStore(&patchFailureStore{JSONLStore: store, loadItemErr: errors.New("journal read failed")})

	response := doJSON(t, handler, http.MethodPost, "/api/items/"+id+"/notes", UpdateNotesPayload{Notes: "keep"})
	requireStatus(t, response, http.StatusInternalServerError)
	require.Equal(t, string(apiErrorItemSaveFailed), decodeJSON[watchlistapi.ApiError](t, response).Code)

	SetEventStore(store)
	item := GetItem(id)
	require.NotNil(t, item)
	require.Nil(t, item.Notes, "a failed read must not be treated as an absent item and overwritten")
}

func TestUpsertDoesNotTreatStorageReadFailureAsMissingItem(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000093"
	SaveItem(MediaItem{ID: id, Type: MediaTypeBook, Title: "Original"})
	SetEventStore(&patchFailureStore{JSONLStore: store, loadItemErr: errors.New("journal read failed")})

	require.False(t, AddOrUpdateItem(context.Background(), CreateItemPayload{
		ID: id, Type: MediaTypeBook, Title: "Replacement",
	}))

	SetEventStore(store)
	item := GetItem(id)
	require.NotNil(t, item)
	require.Equal(t, "Original", item.Title)
}

func TestDeleteDoesNotAcknowledgeStorageReadFailure(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000094"
	SaveItem(MediaItem{ID: id, Type: MediaTypeBook, Title: "Keep me"})
	SetEventStore(&patchFailureStore{JSONLStore: store, loadItemErr: errors.New("journal read failed")})

	deleted, ok := DeleteItemIfExists(id)
	require.False(t, ok, "a failed read must not be reported as a successful no-op deletion")
	require.False(t, deleted)

	SetEventStore(store)
	item := GetItem(id)
	require.NotNil(t, item)
	require.Equal(t, "Keep me", item.Title)
}

func TestPendingPatchDoesNotOvertakeImportedProgress(t *testing.T) {
	store := setupEventStoreTest(t)
	localConfig := &StorageConfig{BaseDir: store.rootDir, StateDir: localStateDir(), Store: store}
	const id = "tt7000022"
	SaveItem(MediaItem{ID: id, Type: MediaTypeTV, Title: "Peer progress"})
	SetEventStore(&patchFailureStore{JSONLStore: store, appendErr: errors.New("journal unavailable")})
	edit := PatchItemPayload{Progress: ptr(uint32(2))}
	_, err := PatchItemWithOperationID(id, edit, "older-progress")
	require.Error(t, err)

	peer, err := NewJSONLStore(store.rootDir, "node-b")
	require.NoError(t, err)
	SetStorageConfig(&StorageConfig{BaseDir: store.rootDir, StateDir: t.TempDir(), Store: peer})
	require.NoError(t, SetProgress(id, SetProgressPayload{Progress: ptr(uint32(9))}))

	SetStorageConfig(localConfig)
	_, err = PatchItemWithOperationID(id, edit, "older-progress")
	require.ErrorIs(t, err, errOperationIDReused)
	_, err = PatchItemWithOperationID(id, PatchItemPayload{Notes: ptr("after peer update")}, "later-edit")
	require.NoError(t, err)
	store.InvalidateCache()
	item := GetItem(id)
	require.Equal(t, uint32(9), lo.FromPtr(item.Progress))
	require.Equal(t, "after peer update", lo.FromPtr(item.Notes))
}

func TestOversizedPatchLeavesItemAndOperationAvailable(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000012"
	const operation = "long-note"
	const oversizedNoteBytes = 17 << 20
	SaveItem(MediaItem{ID: id, Type: MediaTypeBook, Title: "Bounded journal"})

	_, err := PatchItemWithOperationID(id, PatchItemPayload{Notes: ptr(strings.Repeat("x", oversizedNoteBytes))}, operation)
	require.ErrorIs(t, err, errInvalidItemPatch)
	require.Nil(t, GetItem(id).Notes)

	_, err = PatchItemWithOperationID(id, PatchItemPayload{Notes: ptr("shorter note")}, operation)
	require.NoError(t, err)
	store.InvalidateCache()
	require.Equal(t, "shorter note", lo.FromPtr(GetItem(id).Notes))
}

func TestEncodedJournalLimitIncludesTerminatingNewline(t *testing.T) {
	event := Event{ID: "boundary", NodeID: "node-a", Lamport: 1, Sequence: 1,
		Type: EventIgnoredAdd, ItemID: "tt7000012", Timestamp: time.Now().UTC(),
		Payload: eventPayloadData{testPaddingEventPayloadKey: jsontext.Value(`""`)},
	}
	emptyLine, err := encodeJournalLine(event)
	require.NoError(t, err)
	padding := strings.Repeat("x", maxEventLineBytes-len(emptyLine))
	event.Payload[testPaddingEventPayloadKey] = jsontext.Value(`"` + padding + `"`)
	line, err := encodeJournalLine(event)
	require.NoError(t, err)
	require.Len(t, line, maxEventLineBytes)
	event.Payload[testPaddingEventPayloadKey] = jsontext.Value(`"` + padding + `x"`)
	_, err = encodeJournalLine(event)
	require.ErrorIs(t, err, errEventLineTooLarge)
}

func TestSeasonProgressMutationRefreshesWarmCacheAfterPeerAppend(t *testing.T) {
	store := setupEventStoreTest(t)
	SaveItem(MediaItem{ID: "tt7000013", Type: MediaTypeTV, Title: "Peer progress", Progress: ptr(uint32(1))})
	warmed := GetItem("tt7000013")
	require.Equal(t, uint32(1), lo.FromPtr(warmed.Progress))

	peer, err := NewJSONLStore(store.rootDir, "node-b")
	require.NoError(t, err)
	peerItem := *warmed
	peerItem.Progress = ptr(uint32(3))
	event, err := buildItemEventWithEffects(warmed, peerItem, "", "", nil)
	require.NoError(t, err)
	_, err = peer.Append(context.Background(), event)
	require.NoError(t, err)

	require.NoError(t, setSeasonProgress("tt7000013", 2, true))
	store.InvalidateCache()
	item := GetItem("tt7000013")
	require.Equal(t, uint32(3), lo.FromPtr(item.Progress), "season marks must not lower progress imported since the cache warmed")
}

func TestOfflineSeasonMarkKeepsHigherImportedProgress(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000023"
	SaveItem(MediaItem{ID: id, Type: MediaTypeTV, Title: "Offline progress",
		Progress: ptr(uint32(1)), TotalUnits: ptr(uint32(4))})
	offline := GetItem(id)
	require.NotNil(t, offline)
	stalePayload, err := seasonProgressMutation(2, true)(offline)
	require.NoError(t, err)
	require.NoError(t, setSeasonProgress(id, 3, true))

	peer, err := NewJSONLStore(store.rootDir, "node-b")
	require.NoError(t, err)
	_, err = peer.Append(context.Background(), Event{
		Type: EventItemProgressSet, ItemID: id, Payload: stalePayload,
	})
	require.NoError(t, err)
	cold, err := NewJSONLStore(store.rootDir, "node-a")
	require.NoError(t, err)
	item, exists, err := cold.LoadItem(context.Background(), id)
	require.NoError(t, err)
	require.True(t, exists)
	require.Equal(t, uint32(3), lo.FromPtr(item.Progress))
}

func TestPatchRetryFinishesTagSuppressionAfterSidecarWriteFails(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000011"
	SaveItem(MediaItem{ID: id, Title: "Tag ordering", Tags: ptr([]string{"Drama"})})
	providerItem := MediaItem{ID: id, Genres: ptr([]string{"Drama"})}
	require.True(t, updateItemTVMazeMetadata(MediaItem{ID: id}, providerItem))
	SetEventStore(&patchFailureStore{JSONLStore: store, tagOverrideErr: errors.New("sidecar unavailable")})

	patch := PatchItemPayload{Notes: ptr("saved before the error"), Tags: ptr([]string{"Personal"})}
	_, err := PatchItemWithOperationID(id, patch, "tag-edit")
	require.Error(t, err)
	peer, err := NewJSONLStore(store.rootDir, "node-b")
	require.NoError(t, err)
	shared, found, err := peer.LoadItem(t.Context(), id)
	require.NoError(t, err)
	require.True(t, found)
	require.Equal(t, "saved before the error", lo.FromPtr(shared.Notes))
	require.Equal(t, []string{"Personal"}, lo.FromPtr(shared.Tags))

	SetEventStore(store)
	_, err = PatchItemWithOperationID(id, patch, "tag-edit")
	require.NoError(t, err)
	require.True(t, updateItemTVMazeMetadata(MediaItem{ID: id}, providerItem))
	store.InvalidateCache()
	require.Equal(t, []string{"Personal"}, lo.FromPtr(GetItem(id).Tags))
}

func TestPatchItemKeepsSidecarsWhenAppendMayHaveCommitted(t *testing.T) {
	store := setupEventStoreTest(t)
	const id = "tt7000012"
	const path = "/api/items/" + id
	SaveItem(MediaItem{ID: id, Title: "Uncertain append", Tags: ptr([]string{"Drama"})})
	providerItem := MediaItem{ID: id, Genres: ptr([]string{"Drama"})}
	require.True(t, updateItemTVMazeMetadata(MediaItem{ID: id}, providerItem))
	SetEventStore(&patchFailureStore{
		JSONLStore: store, appendAfterCommitErr: errors.New("lost acknowledgement after append"),
	})

	handler := newTestHandler(t)
	edited := doJSON(t, handler, http.MethodPatch, path, patchRequestBody("uncertain-append", PatchItemPayload{
		Notes: ptr("committed edit"), Tags: ptr([]string{"Personal"}), Collection: ptr("Manga"),
	}))
	requireStatus(t, edited, http.StatusOK)
	SetEventStore(store)
	require.True(t, updateItemTVMazeMetadata(MediaItem{ID: id}, providerItem))
	store.InvalidateCache()
	read := do(t, handler, http.MethodGet, path, nil)
	requireStatus(t, read, http.StatusOK)
	item := decodeJSON[MediaItem](t, read)
	require.Equal(t, "committed edit", lo.FromPtr(item.Notes))
	require.Equal(t, []string{"Personal"}, lo.FromPtr(item.Tags))
	require.Equal(t, "Manga", lo.FromPtr(item.Collection))
}

func TestConfiguredEventStoreOwnsWatchlistMutations(t *testing.T) {
	root := t.TempDir()
	store, err := NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	watchlistDir := filepath.Join(root, "watchlist")
	trashPath := filepath.Join(root, "trash.json")
	ignoredPath := filepath.Join(root, "ignored.json")
	useTestStorageWithStore(t, root, store)

	SaveItem(MediaItem{
		ID:      "tt1234567",
		Title:   "Event-backed show",
		AddedAt: time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC),
	})
	require.NoError(t, SetProgress("tt1234567", SetProgressPayload{Progress: ptr(uint32(2)), Completed: ptr(true)}))
	require.NoError(t, SetBacklog("tt1234567", UpdateBacklogPayload{Backlog: ptr(true)}))
	require.True(t, DeleteItem("tt1234567"))
	require.Nil(t, GetItem("tt1234567"))
	require.NotEmpty(t, LoadTrash())
	restored, err := RestoreItem("tt1234567")
	require.NoError(t, err)
	require.NotNil(t, restored)
	require.True(t, AddIgnored("tt7654321"))
	require.NoError(t, SetCustomOrder([]string{"tt1234567", "tt7654321"}))

	show := GetItem("tt1234567")
	require.NotNil(t, show)
	require.NotNil(t, show.CompletedAt)
	require.Equal(t, uint32(2), *show.Progress)
	require.NotNil(t, show.IsBacklog)
	require.True(t, *show.IsBacklog)
	require.Equal(t, []string{"tt1234567", "tt7654321"}, mustCustomOrder(t))

	require.True(t, FullyIgnoreItem("tt1234567"))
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
	types := make(map[EventType]bool)
	for _, event := range events {
		types[event.Type] = true
	}
	for _, eventType := range []EventType{
		EventItemUpsert,
		EventItemProgressSet,
		EventItemBacklogSet,
		EventItemDeleted,
		EventItemRestored,
		EventItemPurged,
		EventIgnoredAdd,
		EventCustomOrderSet,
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
	store, err := NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	useTestStorageWithStore(t, root, store)
	t.Cleanup(func() { SetStorageConfig(nil); SetEventStore(nil) })

	SaveItem(MediaItem{
		ID: "tt7000004", Title: "Example Series F", AddedAt: time.Now().UTC(),
		TotalUnits: ptr(uint32(5)),
	})
	require.NoError(t, SetProgress("tt7000004", SetProgressPayload{
		Progress: ptr(uint32(2)), Completed: ptr(true),
	}))
	show := GetItem("tt7000004")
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
	store, err := NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	useTestStorageWithStore(t, root, store)
	t.Cleanup(func() { SetStorageConfig(nil); SetEventStore(nil) })

	SaveItem(MediaItem{ID: "tt2575685", Title: "Patched", AddedAt: time.Now().UTC(),
		TotalUnits: ptr(uint32(4))})
	require.Nil(t, GetItem("tt2575685").ProgressUpdatedAt)

	patched, err := PatchItemWithOperationID("tt2575685", PatchItemPayload{Progress: ptr(uint32(3))}, "progress-mark")
	require.NoError(t, err)
	require.NotNil(t, patched)
	require.Equal(t, uint32(3), *patched.Progress)
	require.NotNil(t, patched.ProgressUpdatedAt)
	require.WithinDuration(t, time.Now().UTC(), *patched.ProgressUpdatedAt, time.Minute)

	// A patch that leaves progress alone must not look like a new mark.
	markedAt := *patched.ProgressUpdatedAt
	patched, err = PatchItemWithOperationID("tt2575685", PatchItemPayload{Status: statusPtr(mediaStatusRunning)}, "status-change")
	require.NoError(t, err)
	require.Equal(t, markedAt, *patched.ProgressUpdatedAt)
}

func TestTVMazeMetadataUsesSidecarInsteadOfJournalEvents(t *testing.T) {
	root := t.TempDir()
	store, err := NewJSONLStore(root, "node-a")
	require.NoError(t, err)
	useTestStorageWithStore(t, root, store)

	SaveItem(MediaItem{ID: "tt1234567", Title: "Example", AddedAt: time.Now().UTC()})
	before, err := store.Load(context.Background())
	require.NoError(t, err)
	require.Len(t, before, 1)

	genres := []string{"Drama"}
	require.True(t, updateItemTVMazeMetadata(
		MediaItem{ID: "tt1234567"},
		MediaItem{
			ID: "tt1234567", TvmazeID: ptr(uint64(42)), Status: statusPtr(mediaStatusRunning),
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
	order, err := LoadCustomOrder()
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
			store, err := NewJSONLStore(root, "node-a")
			require.NoError(t, err)
			useTestStorageWithStore(t, root, store)
			t.Cleanup(func() { SetStorageConfig(nil); SetEventStore(nil) })

			season := uint32(3)
			date := "2026-11-01"
			SaveItem(MediaItem{
				ID: "tt1000021", Title: "Pinned premiere", Type: MediaTypeTV,
				AddedAt:               time.Date(2026, 10, 1, 0, 0, 0, 0, time.UTC),
				PremiereStartedSeason: &season, PremiereStartedDate: &date,
				TotalUnits: ptr(uint32(3)),
			})

			if test.clear {
				require.NoError(t, ClearProgress("tt1000021"))
			} else {
				require.NoError(t, SetProgress("tt1000021", SetProgressPayload{Progress: ptr(uint32(3))}))
			}

			// The sidecar is the only thing that would remember the clear.
			require.NoError(t, os.Remove(filepath.Join(root, derivedMetadataFilename)))
			store.InvalidateCache()

			replayed := GetItem("tt1000021")
			require.NotNil(t, replayed)
			require.Nil(t, replayed.PremiereStartedSeason, "journal replay resurrected the premiere pin")
			require.Nil(t, replayed.PremiereStartedDate, "journal replay resurrected the premiere pin")
		})
	}
}

// Progress events written before the pin clear was journaled must keep replaying.
func TestProgressEventWithoutPremiereKeysStillReplays(t *testing.T) {
	state := emptyWatchlistState()
	state.Items["tt1000022"] = MediaItem{ID: "tt1000022", Title: "Legacy", Type: MediaTypeTV}
	event := Event{
		ID: "e1", Lamport: 1, Sequence: 1, NodeID: "node-a", Type: EventItemProgressSet,
		ItemID:    "tt1000022",
		Timestamp: time.Date(2026, 10, 1, 0, 0, 0, 0, time.UTC),
		Payload:   eventPayloadData{eventProgressKey: jsontext.Value("2")},
	}
	require.NoError(t, applyEvent(&state, event))
	require.Equal(t, uint32(2), *state.Items["tt1000022"].Progress)
}
