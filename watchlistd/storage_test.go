package watchlist

import (
	"bytes"
	"context"
	"encoding/json/v2"
	"fmt"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

func TestWatchlistFileLockHelper(t *testing.T) {
	dir := os.Getenv("WATCHLIST_TEST_LOCK_DIR")
	if dir == "" {
		return
	}
	if mutation := os.Getenv("WATCHLIST_TEST_MUTATION"); mutation != "" {
		useTestStorage(t, filepath.Dir(dir))
		switch mutation {
		case "notes":
			require.NoError(t, storage.UpdateNotes("tt1000029", core.UpdateNotesPayload{Notes: "kept note"}))
		case "tags":
			require.NoError(t, storage.UpdateTags("tt1000029", core.UpdateTagsPayload{Tags: []string{"kept tag"}}))
		case "ignored-one":
			storage.AddIgnored("tt1000030")
		case "ignored-two":
			storage.AddIgnored("tt1000031")
		default:
			require.Failf(t, "unknown child mutation", "%s", mutation)
		}
		return
	}
	release, err := core.AcquireWatchlistLock(dir)
	require.NoError(t, err)
	release()
}

func TestWatchlistMutationsSerializeAcrossProcesses(t *testing.T) {
	root := t.TempDir()
	dir := filepath.Join(root, "watchlist")
	useTestStorage(t, root)
	storage.SaveItem(core.MediaItem{ID: "tt1000029", Title: "Concurrent process test"})

	mutations := []string{"notes", "tags", "ignored-one", "ignored-two"}
	commands := make([]*exec.Cmd, 0, len(mutations))
	outputs := make([]*bytes.Buffer, 0, len(mutations))
	for _, mutation := range mutations {
		cmd := exec.Command(os.Args[0], "-test.run=^TestWatchlistFileLockHelper$")
		cmd.Env = append(os.Environ(), "WATCHLIST_TEST_LOCK_DIR="+dir, "WATCHLIST_TEST_MUTATION="+mutation)
		var output bytes.Buffer
		cmd.Stdout = &output
		cmd.Stderr = &output
		commands = append(commands, cmd)
		outputs = append(outputs, &output)
	}
	for _, cmd := range commands {
		require.NoError(t, cmd.Start())
	}
	for i, cmd := range commands {
		require.NoError(t, cmd.Wait(), outputs[i].String())
	}
	store, ok := core.CurrentEventStore().(*storage.JSONLStore)
	require.True(t, ok)
	store.InvalidateCache()

	got := storage.GetItem("tt1000029")
	require.NotNil(t, got)
	require.Equal(t, "kept note", *got.Notes)
	require.Equal(t, []string{"kept tag"}, *got.Tags)
	require.ElementsMatch(t, []string{"tt1000030", "tt1000031"}, storage.LoadIgnored())
}

func TestWatchlistFileLockSerializesProcesses(t *testing.T) {
	dir := t.TempDir()
	release, err := core.AcquireWatchlistLock(dir)
	require.NoError(t, err)

	cmd := exec.Command(os.Args[0], "-test.run=^TestWatchlistFileLockHelper$")
	cmd.Env = append(os.Environ(), "WATCHLIST_TEST_LOCK_DIR="+dir)
	var output strings.Builder
	cmd.Stdout = &output
	cmd.Stderr = &output
	require.NoError(t, cmd.Start())

	done := make(chan error, 1)
	go func() { done <- cmd.Wait() }()
	select {
	case err := <-done:
		release()
		require.Failf(t, "child process bypassed the held watchlist lock", "output: %s; error: %v", output.String(), err)
	case <-time.After(150 * time.Millisecond):
	}
	release()
	select {
	case err := <-done:
		require.NoError(t, err, output.String())
	case <-time.After(5 * time.Second):
		_ = cmd.Process.Kill()
		require.Fail(t, "child process did not acquire the released watchlist lock")
	}
}

func TestCleanHTMLSummary(t *testing.T) {
	cases := []struct{ input, want string }{
		{"", ""},
		{"plain text", "plain text"},
		{"<p>A story about <b>survival</b> &amp; hope.</p>", "A story about survival & hope."},
		{"Line 1<br />Line 2", "Line 1\nLine 2"},
		{`Quote: &quot;Hello&quot; &amp; &#39;World&#39;`, `Quote: "Hello" & 'World'`},
		{"<P class=\"synopsis\">One &mdash; don&rsquo;t skip&hellip;<br />\n  Two &eacute;</P>", "One — don’t skip…\n\nTwo é"},
	}
	for _, test := range cases {
		require.Equal(t, test.want, core.CleanHTMLSummary(test.input))
	}
}

func TestStorageRoundTrip(t *testing.T) {
	useTestStorage(t, t.TempDir())

	now := time.Date(2026, 4, 1, 12, 0, 0, 0, time.UTC)
	watched := time.Date(2026, 4, 15, 20, 30, 0, 0, time.UTC)
	checked := time.Date(2026, 4, 20, 10, 0, 0, 0, time.UTC)
	item := core.MediaItem{
		ID:              "tt9876543",
		Title:           "Masterpiece Series",
		Type:            core.MediaTypeTV,
		AddedAt:         now,
		TvmazeID:        ptr(uint64(45678)),
		Progress:        ptr(uint32(2)),
		TotalUnits:      ptr(uint32(3)),
		NextReleaseDate: ptr("2026-11-15"),
		NextReleaseUnit: ptr(uint32(4)),
		LastAirDate:     ptr("2025-10-10"),
		Status:          ptr(string(core.MediaStatusRunning)),
		LastCheckedAt:   &checked,
		Notes:           ptr("Essential viewing"),
		IsBacklog:       ptr(true),
		CompletedAt:     &watched,
		Tags:            &[]string{"FAVORITE", "PRESTIGE"},
		Genres:          &[]string{"Drama", "Mystery"},
		Synopsis:        ptr("A captivating tale of power and intrigue."),
	}
	storage.SaveItem(item)

	loaded := storage.LoadItems()
	require.Len(t, loaded, 1)
	require.NotNil(t, loaded[0].UpdatedAt, "storing an item records when its data changed")
	loaded[0].UpdatedAt = nil
	require.Equal(t, item, loaded[0])

	item.Title = "Updated"
	storage.SaveItem(item)
	require.Len(t, storage.LoadItems(), 1)
	require.Equal(t, "Updated", storage.LoadItems()[0].Title)

	require.True(t, storage.DeleteItem(item.ID))
	require.Empty(t, storage.LoadItems())
	require.Len(t, storage.LoadTrash(), 1)

	restored, err := storage.RestoreItem(item.ID)
	require.NoError(t, err)
	require.NotNil(t, restored)
	require.Equal(t, item.Title, restored.Title)
	require.Equal(t, item.Notes, restored.Notes)
	require.Equal(t, item.Synopsis, restored.Synopsis)
	require.Equal(t, item.Tags, restored.Tags)
	require.Equal(t, item.CompletedAt, restored.CompletedAt)
	require.Len(t, storage.LoadItems(), 1)
	require.Empty(t, storage.LoadTrash())

	missing, err := storage.RestoreItem("tt2000012")
	require.NoError(t, err)
	require.Nil(t, missing, "restoring a missing item must return nil")
	require.Nil(t, storage.GetItem(""))
	require.Nil(t, storage.GetItem("   "))
}

// lastWatchlistEvent is the journal's newest event, which a just-finished
// mutation must have appended.
func lastWatchlistEvent(t *testing.T) core.Event {
	t.Helper()
	events, err := core.CurrentEventStore().Load(context.Background())
	require.NoError(t, err)
	require.NotEmpty(t, events)
	return events[len(events)-1]
}

func TestItemUpdatedAtTracksActualDataChanges(t *testing.T) {
	useTestStorage(t, t.TempDir())

	storage.SaveItem(core.MediaItem{ID: "tt7100001", Title: "Change Tracking"})
	createdEvent := lastWatchlistEvent(t)
	created := storage.GetItem("tt7100001")
	require.NotNil(t, created)
	require.NotNil(t, created.UpdatedAt, "creating an item must record when its data changed")
	createdAt := *created.UpdatedAt
	require.Equal(t, createdEvent.Timestamp.UTC(), createdAt.UTC())

	require.NoError(t, storage.UpdateNotes("tt7100001", core.UpdateNotesPayload{Notes: "personal note"}))
	afterNotes := storage.GetItem("tt7100001")
	require.NotNil(t, afterNotes.UpdatedAt)
	require.True(t, afterNotes.UpdatedAt.After(createdAt),
		"a notes edit must advance the change time")
	// The new stamp is the notes event's own time, so it cannot be a value the
	// load happened to produce.
	notesEvent := lastWatchlistEvent(t)
	require.NotEqual(t, createdEvent.ID, notesEvent.ID, "the edit must be journaled, not applied in memory")
	require.Equal(t, core.EventItemUpsert, notesEvent.Type)
	require.Equal(t, notesEvent.Timestamp.UTC(), afterNotes.UpdatedAt.UTC())

	// Saving an unchanged item must neither append an event nor move the
	// timestamp: only real data changes count.
	storage.SaveItem(*afterNotes)
	unchanged := storage.GetItem("tt7100001")
	require.NotNil(t, unchanged.UpdatedAt)
	require.Equal(t, afterNotes.UpdatedAt, unchanged.UpdatedAt)

	// The change time is replayed from the journal, not set at load time.
	if store, ok := core.CurrentEventStore().(*storage.JSONLStore); ok {
		store.InvalidateCache()
	}
	reloaded := storage.GetItem("tt7100001")
	require.NotNil(t, reloaded.UpdatedAt)
	require.Equal(t, afterNotes.UpdatedAt, reloaded.UpdatedAt)
}

func TestStorageIDCaseInsensitive(t *testing.T) {
	useTestStorage(t, t.TempDir())
	storage.SaveItem(core.MediaItem{ID: "TT7000006", Title: "Example Series B"})

	got := storage.GetItem("tt7000006")
	require.NotNil(t, got)
	require.Equal(t, "tt7000006", got.ID)

	require.NoError(t, storage.UpdateNotes("TT7000006", core.UpdateNotesPayload{Notes: "Case test notes"}))
	require.Equal(t, "Case test notes", *storage.GetItem("tt7000006").Notes)

	require.True(t, storage.DeleteItem("TT7000006"))
	require.Empty(t, storage.LoadItems())
	require.Len(t, storage.LoadTrash(), 1)

	restored, err := storage.RestoreItem("tt7000006")
	require.NoError(t, err)
	require.NotNil(t, restored)
	require.Equal(t, "tt7000006", restored.ID)
}

func TestStorageIgnored(t *testing.T) {
	useTestStorage(t, t.TempDir())

	require.Empty(t, storage.LoadIgnored())
	require.False(t, storage.IsIgnored("tt26545992"))

	storage.AddIgnored("TT26545992")
	storage.AddIgnored("tt26545992")
	require.True(t, storage.IsIgnored("tt26545992"))
	require.Equal(t, []string{"tt26545992"}, storage.LoadIgnored(), "adding twice must be idempotent")

	storage.RemoveIgnored("TT26545992")
	require.False(t, storage.IsIgnored("tt26545992"))
	require.Empty(t, storage.LoadIgnored())
}

func TestRecordItemChecked(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	resetCheckCache := func() {
		core.CheckCacheMu.Lock()
		core.CheckCache = make(map[string]time.Time)
		core.CheckCacheMu.Unlock()
	}

	first := time.Date(2026, 1, 1, 10, 0, 0, 0, time.UTC)
	second := time.Date(2026, 2, 1, 12, 0, 0, 0, time.UTC)
	newer := time.Date(2026, 3, 1, 12, 0, 0, 0, time.UTC)
	core.RecordItemChecked("tt2000010", first)
	resetCheckCache()
	core.RecordItemChecked("tt2000011", second)

	got, ok := core.GetItemLastChecked("tt2000010")
	require.True(t, ok, "earlier entries must survive a new check record")
	require.True(t, first.Equal(got))
	got, ok = core.GetItemLastChecked("tt2000011")
	require.True(t, ok)
	require.True(t, second.Equal(got))

	// A newer timestamp written by another process must win over the stale value.
	data, err := json.Marshal(map[string]string{"tt2000010": newer.Format(time.RFC3339)})
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(core.GetChecksCachePath(), data, 0o644))
	resetCheckCache()
	core.RecordItemChecked("tt2000012", newer)
	got, ok = core.GetItemLastChecked("tt2000010")
	require.True(t, ok)
	require.True(t, newer.Equal(got))

	resetCheckCache()
	got, ok = core.GetItemLastChecked("tt2000010")
	require.True(t, ok)
	require.True(t, newer.Equal(got))
}

// Reads match a check stamp case-insensitively, so writes and clears have to as
// well: a legacy entry keyed "TT..." otherwise survives a clear (the throttle
// then refuses to look the show up again) and doubles up when it is re-recorded.
func TestProviderCheckCacheKeysAreCaseInsensitive(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)

	path := core.GetChecksCachePath()
	first := time.Date(2026, 1, 1, 10, 0, 0, 0, time.UTC)
	newer := time.Date(2026, 3, 1, 12, 0, 0, 0, time.UTC)
	seeded, err := json.Marshal(map[string]string{"TT2000010": first.Format(time.RFC3339)})
	require.NoError(t, err)
	require.NoError(t, os.MkdirAll(filepath.Dir(path), 0o755))
	require.NoError(t, os.WriteFile(path, seeded, 0o644))

	core.RecordItemChecked("tt2000010", newer)
	data, err := os.ReadFile(path)
	require.NoError(t, err)
	var stored map[string]string
	require.NoError(t, json.Unmarshal(data, &stored))
	require.Len(t, stored, 1, "re-recording must replace the differently spelled entry")
	require.Equal(t, newer.Format(time.RFC3339), stored["tt2000010"])

	got, ok := core.GetItemLastChecked("TT2000010")
	require.True(t, ok)
	require.True(t, newer.Equal(got))

	core.ClearProviderCheck(path, "tt2000010")
	_, ok = core.GetItemLastChecked("tt2000010")
	require.False(t, ok, "a cleared check stamp must not survive a differently cased key")
}

func TestLoadProviderCheckTimesHandlesLegacyAndInvalidEntries(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	path := core.GetChecksCachePath()
	legacy := time.Date(2026, 1, 1, 10, 0, 0, 0, time.UTC)
	canonical := time.Date(2026, 2, 1, 10, 0, 0, 0, time.UTC)
	data, err := json.Marshal(map[string]string{
		"TT2000090": legacy.Format(time.RFC3339),
		"tt2000090": canonical.Format(time.RFC3339),
		"tt2000091": "not-a-timestamp",
	})
	require.NoError(t, err)
	require.NoError(t, os.MkdirAll(filepath.Dir(path), 0o755))
	require.NoError(t, os.WriteFile(path, data, 0o644))

	stamps := core.LoadProviderCheckTimes(path, []string{"TT2000090", "tt2000091", "tt2000092"})
	require.Equal(t, core.ProviderCheckStamp{CheckedAt: canonical, Ok: true}, stamps["tt2000090"],
		"canonical IDs must win over legacy case variants")
	require.False(t, stamps["tt2000091"].Ok, "malformed timestamps behave like missing checks")
	require.False(t, stamps["tt2000092"].Ok, "unseen IDs behave like missing checks")
}

func TestUnmarkWatchedStorage(t *testing.T) {
	useTestStorage(t, t.TempDir())
	now := time.Now().UTC()

	storage.SaveItem(core.MediaItem{ID: "tt1000038", Title: "TV Series", Progress: ptr(uint32(2)), CompletedAt: &now})
	require.NoError(t, storage.ClearProgress("tt1000038"))
	loaded := storage.GetItem("tt1000038")
	require.Nil(t, loaded.CompletedAt)
	require.Nil(t, loaded.Progress)

	storage.SaveItem(core.MediaItem{ID: "tt1000039", Title: "Movie", Type: core.MediaTypeMovie, CompletedAt: &now})
	require.NoError(t, storage.ClearProgress("tt1000039"))
	require.Nil(t, storage.GetItem("tt1000039").CompletedAt)
}

func TestStorageConcurrentMutations(t *testing.T) {
	useTestStorage(t, t.TempDir())

	const count = 20
	ids := make([]string, count)
	for i := range count {
		ids[i] = fmt.Sprintf("tt%07d", 2000000+i)
		storage.SaveItem(core.MediaItem{ID: ids[i], Title: fmt.Sprintf("MediaItem %d", i), AddedAt: time.Now().UTC()})
	}

	var wg sync.WaitGroup
	for _, id := range ids {
		wg.Add(5)
		go func() {
			defer wg.Done()
			_ = storage.UpdateNotes(id, core.UpdateNotesPayload{Notes: "Concurrent note"})
		}()
		go func() {
			defer wg.Done()
			_ = storage.UpdateTags(id, core.UpdateTagsPayload{Tags: []string{"CONCURRENT"}})
		}()
		go func() { defer wg.Done(); _ = storage.SetBacklog(id, core.UpdateBacklogPayload{Backlog: ptr(true)}) }()
		go func() {
			defer wg.Done()
			_ = storage.SetProgress(id, core.SetProgressPayload{Progress: ptr(uint32(2))})
		}()
		go func() { defer wg.Done(); _ = storage.GetItem(id); _ = storage.LoadItems() }()
	}
	wg.Wait()

	items := storage.LoadItems()
	require.Len(t, items, count)
	for _, item := range items {
		require.Equal(t, "Concurrent note", *item.Notes)
		require.Equal(t, []string{"CONCURRENT"}, *item.Tags)
		require.Equal(t, uint32(2), *item.Progress)
	}

	for _, id := range ids {
		wg.Add(1)
		go func() { defer wg.Done(); storage.DeleteItem(id) }()
	}
	wg.Wait()
	require.Empty(t, storage.LoadItems())
	trashIDs := make(map[string]bool, count)
	for _, item := range storage.LoadTrash() {
		trashIDs[item.ID] = true
	}
	require.Len(t, trashIDs, count)
	for _, id := range ids {
		require.True(t, trashIDs[id], "item %s must be present in trash", id)
	}
}

func TestAddOrUpdateItem(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)

	t.Run("preserves fields omitted by the update", func(t *testing.T) {
		addedAt := time.Date(2026, 1, 1, 12, 0, 0, 0, time.UTC)
		storage.SaveItem(core.MediaItem{
			ID: "tt1000046", Title: "Original Title", AddedAt: addedAt, TvmazeID: ptr(uint64(12345)),
			Status: ptr(string(core.MediaStatusRunning)), Notes: ptr("Important note"), Tags: &[]string{"MUST_WATCH"},
			Type: core.MediaTypeMovie, IsBacklog: ptr(true), Progress: ptr(uint32(1)),
		})
		require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
			Type: core.MediaTypeTV, ID: "tt1000046", Title: "Updated Title Only",
		}))

		updated := storage.GetItem("tt1000046")
		require.Equal(t, "Updated Title Only", updated.Title)
		require.Equal(t, addedAt, updated.AddedAt, "AddedAt must not be overwritten")
		require.Equal(t, "Important note", *updated.Notes)
		require.Equal(t, []string{"MUST_WATCH"}, *updated.Tags)
		require.Equal(t, core.MediaTypeMovie, updated.Type)
		require.True(t, *updated.IsBacklog)
		require.Equal(t, uint64(12345), *updated.TvmazeID)
	})

	t.Run("restores a trashed item with its metadata", func(t *testing.T) {
		storage.SaveItem(core.MediaItem{
			ID: "tt1000053", Title: "Original Title", TvmazeID: ptr(uint64(4321)),
			Notes: ptr("Keep these notes"), Tags: &[]string{"TAG_OLD"},
			Progress: ptr(uint32(2)), TotalUnits: ptr(uint32(4)),
		})
		require.True(t, storage.DeleteItem("tt1000053"))

		require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
			Type: core.MediaTypeTV, ID: "tt1000053", Title: "Re-added Title",
		}))
		require.Empty(t, storage.LoadTrash())

		restored := storage.GetItem("tt1000053")
		require.Equal(t, "Re-added Title", restored.Title)
		require.Equal(t, "Keep these notes", *restored.Notes)
		require.Equal(t, []string{"TAG_OLD"}, *restored.Tags)
		require.Equal(t, uint64(4321), *restored.TvmazeID)
		require.Equal(t, uint32(2), *restored.Progress)
		require.Equal(t, uint32(4), *restored.TotalUnits)
	})

	// mymedia's add dialog sends completed=false with the position the user
	// picked, so re-adding a finished title used to leave the old mark next to
	// season one: IsCompleted trusts CompletedAt, so the row read as complete.
	t.Run("clears a completion the create contradicts", func(t *testing.T) {
		watched := time.Date(2026, 5, 1, 0, 0, 0, 0, time.UTC)
		storage.SaveItem(core.MediaItem{
			ID: "tt1000055", Title: "Finished Show", Type: core.MediaTypeTV,
			Progress: ptr(uint32(2)), TotalUnits: ptr(uint32(2)), CompletedAt: &watched,
		})
		require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
			Type: core.MediaTypeTV, ID: "tt1000055", Title: "Finished Show",
			Progress: ptr(uint32(1)), Completed: ptr(false),
		}))
		updated := storage.GetItem("tt1000055")
		require.Equal(t, uint32(1), *updated.Progress)
		require.Nil(t, updated.CompletedAt, "progress below the total cannot keep a completion mark")
		require.False(t, updated.IsCompleted())

		// The same payload re-adds a trashed title through the restore branch.
		storage.SaveItem(core.MediaItem{
			ID: "tt1000056", Title: "Trashed Finished Show", Type: core.MediaTypeTV,
			Progress: ptr(uint32(3)), TotalUnits: ptr(uint32(3)), CompletedAt: &watched,
		})
		require.True(t, storage.DeleteItem("tt1000056"))
		require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
			Type: core.MediaTypeTV, ID: "tt1000056", Title: "Trashed Finished Show",
			Progress: ptr(uint32(1)), Completed: ptr(false),
		}))
		restored := storage.GetItem("tt1000056")
		require.Equal(t, uint32(1), *restored.Progress)
		require.Nil(t, restored.CompletedAt, "a re-added title must not come back completed at season one")

		// An explicit completed mark still wins over the position it brings.
		require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
			Type: core.MediaTypeTV, ID: "tt1000055", Title: "Finished Show",
			Progress: ptr(uint32(2)), Completed: ptr(true),
		}))
		require.NotNil(t, storage.GetItem("tt1000055").CompletedAt)
	})

	t.Run("clears whitespace notes", func(t *testing.T) {
		storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
			Type: core.MediaTypeTV, ID: "tt1000054", Title: "MediaItem", Notes: ptr("Initial"),
		})
		require.Equal(t, "Initial", *storage.GetItem("tt1000054").Notes)
		require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
			Type: core.MediaTypeTV, ID: "tt1000054", Notes: ptr("   "),
		}))
		require.Nil(t, storage.GetItem("tt1000054").Notes)
	})
}

// Marking a TV show watched at creation seeds an implicit season, falling back
// to season one offline and to the latest fetched season when TVMaze answers.
func TestAddOrUpdateCompletedShowSeedsImplicitProgress(t *testing.T) {
	const showBody = `{
		"id": 8813,
		"status": "Ended",
		"genres": ["Drama"],
		"_embedded": {"seasons": [
			{"number": 1, "premiereDate": "2020-01-01", "endDate": "2020-03-01"},
			{"number": 2, "premiereDate": "2022-01-01", "endDate": "2022-03-01"},
			{"number": 3, "premiereDate": "2024-01-01", "endDate": "2024-03-01"}
		]}
	}`

	for _, tc := range []struct {
		name         string
		id           string
		withMetadata bool
		progress     *uint32
		wantProgress uint32
		wantTotal    *uint32
	}{
		{"offline falls back to season one", "tt2000001", false, nil, 1, nil},
		{"promotes to latest fetched season", "tt2000002", true, nil, 3, ptr(uint32(3))},
		{"keeps explicit season", "tt2000003", true, ptr(uint32(2)), 2, ptr(uint32(3))},
	} {
		t.Run(tc.name, func(t *testing.T) {
			useTestStorage(t, t.TempDir())
			stubHTTPClient(t, func(req *http.Request) *http.Response {
				if !tc.withMetadata {
					return jsonResponse(http.StatusNotFound, `{}`)
				}
				if strings.Contains(req.URL.Path, "lookup") {
					return jsonResponse(http.StatusOK, `{"id": 8813}`)
				}
				if strings.Contains(req.URL.Path, "shows/8813") {
					return jsonResponse(http.StatusOK, showBody)
				}
				return jsonResponse(http.StatusNotFound, `{}`)
			})

			watched := true
			require.True(t, storage.AddOrUpdateItem(context.Background(), core.CreateItemPayload{
				Type: core.MediaTypeTV, ID: tc.id, Title: tc.name,
				Progress: tc.progress, Completed: &watched,
			}))

			show := storage.GetItem(tc.id)
			require.NotNil(t, show)
			require.NotNil(t, show.CompletedAt)
			require.NotNil(t, show.Progress)
			require.Equal(t, tc.wantProgress, *show.Progress)
			require.Equal(t, tc.wantTotal, show.TotalUnits)

			core.CurrentEventStore().(*storage.JSONLStore).InvalidateCache()
			reloaded := storage.GetItem(tc.id)
			require.NotNil(t, reloaded.Progress)
			require.Equal(t, tc.wantProgress, *reloaded.Progress, "progress must survive a journal reload")
		})
	}
}

func TestUpdateItemTVMazeMetadata(t *testing.T) {
	useTestStorage(t, t.TempDir())
	storage.SaveItem(core.MediaItem{ID: "tt1000047", Title: "Prestige", TotalUnits: ptr(uint32(4)), Tags: &[]string{"USER_TAG"}})

	// A lower season count from TVMaze must not downgrade the stored value.
	require.True(t, storage.UpdateItemTVMazeMetadata(core.MediaItem{ID: "tt1000047"},
		core.MediaItem{ID: "tt1000047", TotalUnits: ptr(uint32(2))}))
	require.Equal(t, uint32(4), *storage.GetItem("tt1000047").TotalUnits)

	require.True(t, storage.UpdateItemTVMazeMetadata(
		core.MediaItem{ID: "tt1000047"},
		core.MediaItem{
			ID: "tt1000047", TvmazeID: ptr(uint64(9999)), Status: ptr(string(core.MediaStatusEnded)),
			Genres: &[]string{"Drama"}, Tags: &[]string{"DRAMA"},
			TotalUnits: ptr(uint32(5)), LastAirDate: ptr("2026-03-01"),
		},
	))
	synced := storage.GetItem("tt1000047")
	require.Equal(t, uint64(9999), *synced.TvmazeID)
	require.Equal(t, string(core.MediaStatusEnded), *synced.Status)
	require.Equal(t, []string{"USER_TAG", "DRAMA"}, *synced.Tags, "user tags must merge with genre tags on read")
	require.Equal(t, uint32(5), *synced.TotalUnits)
	require.Equal(t, "2026-03-01", *synced.LastAirDate)

	require.False(t, storage.UpdateItemTVMazeMetadata(core.MediaItem{ID: "tt1000049"}, core.MediaItem{ID: "tt1000049"}))
}

func TestFullyIgnoreItem(t *testing.T) {
	useTestStorage(t, t.TempDir())
	storage.SaveItem(core.MediaItem{ID: "tt1000050", Title: "Active MediaItem"})
	storage.SaveItem(core.MediaItem{ID: "tt1000051", Title: "Trash MediaItem"})
	require.True(t, storage.DeleteItem("tt1000051"))

	require.True(t, storage.FullyIgnoreItem("tt1000050"))
	require.True(t, storage.FullyIgnoreItem("tt1000051"))
	require.True(t, storage.FullyIgnoreItem("tt1000052"), "a missing item must still be tombstoned")
	require.False(t, storage.FullyIgnoreItem(""))

	require.Empty(t, storage.LoadItems())
	require.Empty(t, storage.LoadTrash())
	require.ElementsMatch(t, []string{"tt1000050", "tt1000051", "tt1000052"}, storage.LoadIgnored())
}

// peerDeletedItem saves an item, deletes it in a peer journal, and leaves this
// process still holding the pre-delete state: a Git sync imports peer events
// before the daemon refreshes, which is why mutations refresh first.
func peerDeletedItem(t *testing.T) {
	t.Helper()
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	storage.SaveItem(core.MediaItem{ID: "tt9400001", Title: "Stale Read"})
	require.NotNil(t, storage.GetItem("tt9400001"))

	peer, err := storage.NewJSONLStore(baseDir, "peer-node")
	require.NoError(t, err)
	_, err = peer.Append(context.Background(), core.Event{Type: core.EventItemDeleted, ItemID: "tt9400001"})
	require.NoError(t, err)
	require.NotNil(t, storage.GetItem("tt9400001"), "this process still holds the pre-delete state")
}

func TestItemMutationsSeeAPeerDeleteTheirCacheMissed(t *testing.T) {
	t.Run("tags", func(t *testing.T) {
		peerDeletedItem(t)
		err := storage.UpdateTags("tt9400001", core.UpdateTagsPayload{Tags: []string{"kept"}})
		require.ErrorIs(t, err, storage.ErrItemNotFound)
	})

	t.Run("ignore", func(t *testing.T) {
		peerDeletedItem(t)
		// The id itself is real, so the ignore list still records it; only the
		// item write must not happen.
		require.True(t, storage.AddIgnored("tt9400001"))
		storage.RefreshEventStoreFromDisk()
		require.Nil(t, storage.GetItem("tt9400001"), "ignoring must not write a deleted item back")
		require.True(t, storage.IsIgnored("tt9400001"))
	})
}

func TestRemoveIgnoredClearsShowIsIgnoredField(t *testing.T) {
	useTestStorage(t, t.TempDir())
	storage.SaveItem(core.MediaItem{ID: "tt1000055", Title: "Ignore Test"})
	storage.AddIgnored("tt1000055")
	require.True(t, *storage.GetItem("tt1000055").IsIgnored)

	storage.RemoveIgnored("tt1000055")
	item := storage.GetItem("tt1000055")
	require.False(t, item.IsIgnored != nil && *item.IsIgnored)
	require.False(t, storage.IsIgnored("tt1000055"))
}

func TestLoadItemsMetadataOmitsHeavyFields(t *testing.T) {
	useTestStorage(t, t.TempDir())
	storage.SaveItem(core.MediaItem{
		ID: "tt1000057", Title: "Heavy Metadata Test", AddedAt: time.Now().UTC(),
		Progress: ptr(uint32(1)),
		Status:   ptr(string(core.MediaStatusRunning)), Notes: ptr("Some personal user notes"),
		Tags: &[]string{"ACTION", "DRAMA"}, Genres: &[]string{"Action", "Drama"},
		Synopsis: ptr("<p>Extremely long HTML synopsis.</p>"),
	})
	storage.SaveItem(core.MediaItem{ID: "tt1000058", Title: "Deleted Metadata Test"})
	require.True(t, storage.DeleteItem("tt1000058"))

	full := storage.LoadItems()
	require.Len(t, full, 1)
	require.NotNil(t, full[0].Notes)
	require.NotNil(t, full[0].Synopsis)
	require.NotEmpty(t, *full[0].Tags)
	*full[0].Notes = "caller-edited note"
	(*full[0].Tags)[0] = "CALLER-EDITED"
	stored := storage.GetItem("tt1000057")
	require.Equal(t, "Some personal user notes", *stored.Notes)
	require.Equal(t, "ACTION", (*stored.Tags)[0])

	meta := storage.LoadItemsMetadata()
	require.Len(t, meta, 1)
	require.Equal(t, "tt1000057", meta[0].ID)
	require.Equal(t, "Heavy Metadata Test", meta[0].Title)
	require.Equal(t, "Running", *meta[0].Status)
	require.Nil(t, meta[0].Notes)
	require.Nil(t, meta[0].Synopsis)
	require.Nil(t, meta[0].Tags)
	require.Nil(t, meta[0].Genres)
	*meta[0].Progress = 2
	require.Equal(t, uint32(1), *storage.GetItem("tt1000057").Progress,
		"metadata snapshots remain safe to mutate after the store releases its read view")
}

// A permanent delete promises a completely new entry. The machine-local fields
// are not part of the journal, so nothing else drops them, and a re-add of the
// id would inherit the erased title's collection and poster choice.
func TestPurgeForgetsMachineLocalFields(t *testing.T) {
	store := setupEventStoreTest(t)
	baseDir := store.RootDir
	storage.SaveItem(core.MediaItem{ID: "tt_purge_local", Type: core.MediaTypeMovie, Title: "Erased Locally"})
	_, err := storage.PatchItemWithOperationID("tt_purge_local", core.PatchItemPayload{
		Collection:   ptr("Shelf"),
		PosterStatus: ptr("auto"),
	}, "op-purge-local")
	require.NoError(t, err)
	patched := storage.LoadLocalState(baseDir).Overlaid(*storage.GetItem("tt_purge_local"))
	require.NotNil(t, patched.Collection)
	require.Equal(t, "Shelf", *patched.Collection)

	require.True(t, storage.FullyIgnoreItem("tt_purge_local"))
	require.True(t, storage.RemoveIgnored("tt_purge_local"))
	require.NotContains(t, storage.LoadLocalState(baseDir).Items, "tt_purge_local")

	require.True(t, storage.AddOrUpdateItem(t.Context(), core.CreateItemPayload{
		ID: "tt_purge_local", Type: core.MediaTypeMovie, Title: "Erased Locally",
	}))
	store.InvalidateCache()
	readded := storage.LoadLocalState(baseDir).Overlaid(*storage.GetItem("tt_purge_local"))
	require.Len(t, storage.LoadItems(), 1)
	require.Nil(t, readded.Collection)
	require.Nil(t, readded.PosterStatus)
}

func TestComputeJSONDeltaIgnoresFalseToNilFlagDifferences(t *testing.T) {
	current := core.MediaItem{
		ID:        "tt1000099",
		Title:     "Flag Test",
		IsBacklog: ptr(false),
		IsIgnored: ptr(false),
	}
	updated := core.MediaItem{
		ID:    "tt1000099",
		Title: "Flag Test",
	}

	delta, err := storage.ComputeJSONDelta(current, updated)
	require.NoError(t, err)
	require.Empty(t, delta, "falsy flags vs omitted flags must not produce a diff")
}
