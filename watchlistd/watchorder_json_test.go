package watchlist

import (
	"encoding/json/jsontext"
	"encoding/json/v2"
	"os"
	"path/filepath"
	"testing"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
)

func TestWatchOrderSavePreservesOpaqueFieldsByEntryID(t *testing.T) {
	baseDir := t.TempDir()
	path := filepath.Join(baseDir, watchorder.WatchOrdersFilename)
	raw := []byte(`{"future_root":{"array":[null,{"n":9007199254740993}]},"orders":{"tt1234567":{"anilist_id":"101","watchlist_id":"tt1234567","title":"Show","future_record":{"value":null},"items":[{"id":"101","section":"main","anchor_id":"0","new":false,"future_entry":{"source":"first"}},{"id":"102","section":"main","anchor_id":"0","new":false,"future_entry":[null,true]}]}}}`)
	require.NoError(t, os.WriteFile(path, raw, 0o644))

	orders, err := watchorder.LoadWatchOrders(baseDir)
	require.NoError(t, err)
	require.NoError(t, watchorder.ReplaceWatchOrders(baseDir, orders))
	unchanged, err := os.ReadFile(path)
	require.NoError(t, err)
	require.Equal(t, raw, unchanged, "an unchanged typed projection must not reformat opaque data")

	record := orders["tt1234567"]
	record.Title = "Renamed"
	record.Items[0], record.Items[1] = record.Items[1], record.Items[0]
	record.Items[0].Seen = true
	require.NoError(t, app.SaveWatchOrderRecordMerging(baseDir, "tt1234567", record, nil))

	stored, err := os.ReadFile(path)
	require.NoError(t, err)
	root := rawObjectForWatchOrderTest(t, stored)
	require.Equal(t, `{"array":[null,{"n":9007199254740993}]}`,
		compactWatchOrderJSONValue(t, root["future_root"]))
	storedOrders := rawObjectForWatchOrderTest(t, []byte(root["orders"]))
	storedRecord := rawObjectForWatchOrderTest(t, []byte(storedOrders["tt1234567"]))
	require.Equal(t, `{"value":null}`, compactWatchOrderJSONValue(t, storedRecord["future_record"]))
	require.Equal(t, `"Renamed"`, string(storedRecord["title"]))

	var entries []jsontext.Value
	require.NoError(t, json.Unmarshal(storedRecord["items"], &entries))
	require.Len(t, entries, 2)
	first := rawObjectForWatchOrderTest(t, []byte(entries[0]))
	second := rawObjectForWatchOrderTest(t, []byte(entries[1]))
	var firstEntry, secondEntry watchorder.WatchOrderStoredEntry
	require.NoError(t, json.Unmarshal(entries[0], &firstEntry))
	require.NoError(t, json.Unmarshal(entries[1], &secondEntry))
	require.Equal(t, uint64(102), uint64(firstEntry.ID))
	require.True(t, firstEntry.Seen)
	require.Equal(t, `[null,true]`, compactWatchOrderJSONValue(t, first["future_entry"]))
	require.Equal(t, uint64(101), uint64(secondEntry.ID))
	require.Equal(t, `{"source":"first"}`,
		compactWatchOrderJSONValue(t, second["future_entry"]))
}

func rawObjectForWatchOrderTest(t *testing.T, raw []byte) map[string]jsontext.Value {
	t.Helper()
	var object map[string]jsontext.Value
	require.NoError(t, json.Unmarshal(raw, &object))
	require.NotNil(t, object)
	return object
}

func compactWatchOrderJSONValue(t *testing.T, value jsontext.Value) string {
	t.Helper()
	compact := value.Clone()
	require.NoError(t, compact.Compact())
	return string(compact)
}
