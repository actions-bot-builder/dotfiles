package watchlist

import (
	"context"
	"os"
	"path/filepath"
	"slices"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

const syntheticJournalFixture = "synthetic.jsonl"

func loadSyntheticJournal(t *testing.T) (WatchlistState, []Event) {
	t.Helper()
	root := t.TempDir()
	require.NoError(t, os.MkdirAll(filepath.Join(root, "events"), 0o755))
	data, err := os.ReadFile(filepath.Join("testdata", "journal", syntheticJournalFixture))
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(filepath.Join(root, "events", "test-host.jsonl"), data, 0o644))
	store, err := NewJSONLStore(root, "test-host")
	require.NoError(t, err)
	state, err := store.LoadState(context.Background())
	require.NoError(t, err)
	events, err := store.Load(context.Background())
	require.NoError(t, err)
	return state, events
}

func TestSyntheticJournalReplayRebuildsItems(t *testing.T) {
	state, _ := loadSyntheticJournal(t)

	completedAt := time.Date(2020, 6, 4, 0, 0, 0, 0, time.UTC)
	cases := []struct {
		id          string
		title       string
		mediaType   MediaType
		creator     string
		progress    *uint32
		totalUnits  *uint32
		unitName    string
		status      string
		completedAt *time.Time
		tags        []string
		notes       string
	}{
		{
			id: "test:series-a", title: "Example Series", mediaType: MediaTypeTV,
			progress: new(uint32(3)), totalUnits: new(uint32(3)), unitName: "Season",
			status: string(mediaStatusEnded), completedAt: &completedAt,
			tags: []string{"DRAMA", "THRILLER"},
		},
		{
			id: "test:series-b", title: "Example Series Two", mediaType: MediaTypeTV,
			unitName: "Season", tags: []string{}, notes: "Example note",
		},
		{
			id: "test:book-a", title: "Example Book", mediaType: MediaTypeBook,
			creator: "Example Author", totalUnits: new(uint32(240)), unitName: "Page",
			tags: []string{},
		},
	}

	for _, tc := range cases {
		t.Run(tc.id, func(t *testing.T) {
			item, ok := state.Items[tc.id]
			require.True(t, ok, "item must be rebuilt from the journal")
			require.Equal(t, tc.title, item.Title)
			require.Equal(t, tc.mediaType, item.Type)
			require.Equal(t, tc.creator, derefString(item.Creator))
			require.Equal(t, tc.progress, item.Progress)
			require.Equal(t, tc.totalUnits, item.TotalUnits)
			require.Equal(t, tc.unitName, derefString(item.UnitName))
			require.Equal(t, tc.status, derefString(item.Status))
			require.Equal(t, tc.notes, derefString(item.Notes))
			require.Equal(t, tc.tags, derefTags(item.Tags), "tags must preserve explicit clears")
			if tc.completedAt == nil {
				require.Nil(t, item.CompletedAt)
			} else {
				require.True(t, tc.completedAt.Equal(*item.CompletedAt))
			}
			require.Nil(t, item.IsDeleted)
			require.Nil(t, item.LastWatchedAt, "playback lives in history files, not journal events")
			require.Nil(t, item.LastWatchedPath)
		})
	}

	require.NotContains(t, state.Trash, "test:series-a")
	require.Empty(t, state.Trash)
	require.Empty(t, state.Ignored)
	require.NotContains(t, state.Items, "test:purged")
	require.NotContains(t, state.Items, "test:orphan")
	require.Equal(t, []string{"test:series-b", "test:orphan", "test:series-a"}, state.CustomOrder,
		"the newest CUSTOM_ORDER_SET wins")
}

func TestSyntheticJournalReplayIsIdempotentAndOrderIndependent(t *testing.T) {
	state, events := loadSyntheticJournal(t)

	shuffled := slices.Clone(events)
	slices.Reverse(shuffled)
	shuffled = append(shuffled, append(slices.Clone(events), events...)...)

	replayed, skipped := replayEventsAllowingSkips(shuffled)
	require.Equal(t, uint64(3), skipped, "orphan partial upserts remain refused")
	require.Equal(t, state.Items, replayed.Items)
	require.Equal(t, state.Trash, replayed.Trash)
	require.Equal(t, state.Ignored, replayed.Ignored)
	require.Equal(t, state.CustomOrder, replayed.CustomOrder)
}

func TestSyntheticJournalReplayRefusesUnappliableEvents(t *testing.T) {
	_, events := loadSyntheticJournal(t)

	state := emptyWatchlistState()
	skipped, refused := replayEventsIntoStateDetailed(&state, events)

	var refusedSequences []uint64
	for _, event := range events {
		if _, ok := refused[event.ID]; ok {
			refusedSequences = append(refusedSequences, event.Sequence)
		}
	}
	require.Equal(t, []uint64{15, 16, 17}, refusedSequences)
	require.Equal(t, uint64(len(refusedSequences)), skipped)
	require.NotContains(t, state.Items, "test:orphan")
}

func TestJournalReplayKeepsLaterFullUpsertOfTrashedItemTrashed(t *testing.T) {
	_, events := loadSyntheticJournal(t)
	state := emptyWatchlistState()
	replayEventsIntoState(&state, events)
	item, ok := state.Items["test:series-a"]
	require.True(t, ok)
	require.Nil(t, item.IsDeleted)
	require.Equal(t, uint32(3), *item.Progress)
}

func TestAnimeSweepSkipsRecentlyCheckedRecords(t *testing.T) {
	root := t.TempDir()
	require.NoError(t, os.MkdirAll(filepath.Join(root, "events"), 0o755))
	journal, err := os.ReadFile(filepath.Join("testdata", "journal", syntheticJournalFixture))
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(filepath.Join(root, "events", "test-host.jsonl"), journal, 0o644))
	orders, err := os.ReadFile(filepath.Join("testdata", "journal", watchOrderFixture))
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(filepath.Join(root, watchOrdersFilename), orders, 0o644))

	store, err := NewJSONLStore(root, "test-host")
	require.NoError(t, err)
	useTestStorageWithStore(t, root, store)
	t.Cleanup(func() { SetStorageConfig(nil) })

	loaded, err := LoadWatchOrders(root)
	require.NoError(t, err)
	now := time.Now().UTC()
	for key, record := range loaded {
		record.LastCheckedAt = &now
		loaded[key] = record
	}
	require.NoError(t, ReplaceWatchOrders(root, loaded))

	requests := 0
	stubDefaultAniListEndpoint(t, func(string, uint64, string) (int, string) {
		requests++
		return 0, `{"data":{"Media":{"id":101,"status":"FINISHED","episodes":12,"title":{"romaji":"Example Series"},"relations":{"edges":[]}}}}`
	})

	updated, failures := CheckAllAnimeWatchOrdersReportErrors(context.Background(), root, false)
	require.Zero(t, updated)
	require.Empty(t, failures)
	require.Zero(t, requests, "a title checked today must not be asked about again")

	_, _ = CheckAllAnimeWatchOrdersReportErrors(context.Background(), root, true)
	require.Positive(t, requests, "a forced check still refreshes the graph")
}

func derefString(v *string) string {
	if v == nil {
		return ""
	}
	return *v
}

func derefTags(v *[]string) []string {
	if v == nil {
		return nil
	}
	return *v
}
