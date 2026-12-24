package watchlist

import (
	"context"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"testing"
	"time"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	history "github.com/actions-bot-builder/dotfiles/watchlistd/media/history"
	lan "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

func FuzzDecodeEventAndApply(f *testing.F) {
	f.Add([]byte("{\"id\":\"seed\",\"lamport\":1,\"sequence\":1,\"timestamp\":\"2026-01-01T00:00:00Z\",\"node_id\":\"node-a\",\"type\":\"IGNORED_ADD\",\"item_id\":\"tt1234567\",\"payload\":{}}"))
	f.Add([]byte("{\"id\":\"seed-upsert\",\"lamport\":1,\"sequence\":1,\"timestamp\":\"2026-01-01T00:00:00Z\",\"node_id\":\"node-a\",\"type\":\"ITEM_UPSERT\",\"item_id\":\"tt1234567\",\"payload\":{\"item\":{\"id\":\"tt1234567\",\"title\":\"Seed\",\"type\":\"movie\"},\"partial\":false}}"))
	f.Fuzz(func(t *testing.T, data []byte) {
		if len(data) > 1<<20 {
			t.Skip()
		}
		event, err := core.DecodeEvent(data)
		if err != nil || core.ValidateEvent(event) != nil {
			return
		}
		first, firstErr := core.ReplayEvents([]core.Event{event})
		second, secondErr := core.ReplayEvents([]core.Event{event})
		if errorText(firstErr) != errorText(secondErr) {
			t.Fatalf("replay error changed between runs: %v / %v", firstErr, secondErr)
		}
		if !reflect.DeepEqual(first, second) {
			t.Fatal("replay state changed between identical runs")
		}
	})
}

func FuzzParseMpvHistoryLine(f *testing.F) {
	f.Add("[2026-12-01 20:15:00.000] /media/Show/episode.mkv")
	f.Add("mpv: \"Title\" | http://127.0.0.1:8080/torrents/abababababababababababababababababababab/stream/2/episode.mkv")
	f.Add("magnet:?xt=urn:btih:abababababababababababababababababababab&dn=release")
	f.Fuzz(func(t *testing.T, line string) {
		if len(line) > 1<<20 {
			t.Skip()
		}
		first, firstOK := history.ParseMpvHistoryLine(line)
		second, secondOK := history.ParseMpvHistoryLine(line)
		if firstOK != secondOK || first != second {
			t.Fatalf("history parse is not deterministic for %q", line)
		}
		firstRef, firstRefOK := history.ParseTorrentStreamURL(line)
		secondRef, secondRefOK := history.ParseTorrentStreamURL(line)
		if firstRefOK != secondRefOK || firstRef != secondRef {
			t.Fatalf("torrent URL parse is not deterministic for %q", line)
		}
	})
}

func FuzzSafeJoinAndPathWithin(f *testing.F) {
	f.Add("movie.mkv")
	f.Add("../outside")
	f.Add("..\\outside\\movie.mkv")
	f.Add("/absolute/path")
	base := filepath.Clean(filepath.Join(os.TempDir(), "watchlist-fuzz-root"))
	f.Fuzz(func(t *testing.T, fragment string) {
		if len(fragment) > 1<<20 {
			t.Skip()
		}
		joined, ok := lan.SafeJoin(base, fragment)
		if ok && !lan.PathWithin(base, joined) {
			t.Fatalf("safeJoin escaped base: %q -> %q", fragment, joined)
		}
		if lan.PathWithin(base, fragment) {
			rel, err := filepath.Rel(base, fragment)
			if err != nil || rel == ".." || strings.HasPrefix(rel, ".."+string(filepath.Separator)) {
				t.Fatalf("pathWithin accepted an escaping path: %q", fragment)
			}
		}
	})
}

func FuzzApplyWatchOrderPatch(f *testing.F) {
	f.Add([]byte("{\"field\":\"seen\",\"entry_id\":42,\"value\":\"true\"}"))
	f.Add([]byte("{\"field\":\"section\",\"entry_id\":42,\"value\":\"main\",\"order\":[999]}"))
	f.Add([]byte("{\"field\":\"season\",\"entry_id\":42,\"value\":\"not-a-season\"}"))
	baseDir := f.TempDir()
	store, err := storage.NewJSONLStore(baseDir, "node-fuzz")
	require.NoError(f, err)
	storage.SetStorageConfig(&core.StorageConfig{BaseDir: baseDir, Store: store})
	core.SetEventStore(store)
	f.Cleanup(func() {
		storage.SetStorageConfig(nil)
		core.SetEventStore(nil)
	})
	const id = "ttfuzz"
	baseline := watchorder.WatchOrderRecord{
		WatchlistID: id,
		Title:       "Fuzz",
		Items: []watchorder.WatchOrderStoredEntry{
			{ID: 42, TitleEnglish: "Fuzz", Section: watchorder.WatchOrderSectionMain},
			{ID: 43, TitleEnglish: "Fuzz OVA", Section: watchorder.WatchOrderSectionSideStory},
		},
	}
	server := &app.WatchlistServer{}
	f.Fuzz(func(t *testing.T, data []byte) {
		if len(data) > 1<<16 {
			t.Skip()
		}
		var input watchlistapi.PatchWatchOrderJSONRequestBody
		if err := json.Unmarshal(data, &input); err != nil {
			return
		}
		input.WatchlistId = id
		require.NoError(t, app.SaveWatchOrderRecord(baseDir, baseline))
		before, err := os.ReadFile(watchorder.WatchOrdersFilePath(baseDir))
		require.NoError(t, err)
		response, callErr := server.PatchWatchOrder(context.Background(), watchlistapi.PatchWatchOrderRequestObject{Body: &input})
		require.NoError(t, callErr)
		if _, ok := response.(watchlistapi.PatchWatchOrder200JSONResponse); ok {
			return
		}
		after, err := os.ReadFile(watchorder.WatchOrdersFilePath(baseDir))
		require.NoError(t, err)
		require.Equal(t, before, after, "a rejected patch must leave the persisted watch order untouched")
	})
}

func FuzzMergeItemPayload(f *testing.F) {
	f.Add([]byte("{\"title\":\"Updated\"}"))
	f.Add([]byte("{\"id\":\"tt9999999\",\"total_units\":0}"))
	f.Add([]byte("{\"synopsis\":null}"))
	existing := core.MediaItem{ID: "tt1234567", Title: "Original", Type: core.MediaTypeTV, AddedAt: time.Date(2026, 12, 1, 0, 0, 0, 0, time.UTC)}
	f.Fuzz(func(t *testing.T, data []byte) {
		if len(data) > 1<<20 {
			t.Skip()
		}
		merged, err := core.MergeItemPayload(existing, jsontext.Value(data), existing.ID)
		if err != nil {
			return
		}
		if merged.ID != existing.ID {
			t.Fatalf("patch changed item id from %q to %q", existing.ID, merged.ID)
		}
		encoded, err := json.Marshal(merged)
		require.NoError(t, err)
		var roundTrip core.MediaItem
		require.NoError(t, json.Unmarshal(encoded, &roundTrip))
		require.True(t, reflect.DeepEqual(merged, roundTrip), "merged item changed after JSON round trip")
	})
}

func errorText(err error) string {
	if err == nil {
		return ""
	}
	return err.Error()
}
