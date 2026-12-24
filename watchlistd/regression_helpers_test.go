package watchlist

import (
	"context"
	"encoding/json/jsontext"
	"fmt"
	"os"
	"path/filepath"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

var regressionTimestamp = time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)

func upsertPayload(t *testing.T, item core.MediaItem) core.EventPayloadData {
	t.Helper()
	return core.EventPayloadData{core.ItemUpsertItemKey: mustJSON(t, item), core.ItemUpsertPartialKey: jsontext.Value("false")}
}

func partialNotePayload(note string) core.EventPayloadData {
	return core.EventPayloadData{
		core.ItemUpsertItemKey:    jsontext.Value(fmt.Sprintf(`{"notes":%q}`, note)),
		core.ItemUpsertPartialKey: jsontext.Value("true"),
	}
}

func writeRawJournal(t *testing.T, root, nodeID, contents string) {
	t.Helper()
	path := filepath.Join(root, "events", nodeID+".jsonl")
	require.NoError(t, os.MkdirAll(filepath.Dir(path), 0o755))
	require.NoError(t, os.WriteFile(path, []byte(contents), 0o644))
}

func mustStore(t *testing.T, root, nodeID string) *storage.JSONLStore {
	t.Helper()
	store, err := storage.NewJSONLStore(root, nodeID)
	require.NoError(t, err)
	return store
}

func loadState(t *testing.T, store *storage.JSONLStore) core.WatchlistState {
	t.Helper()
	state, err := store.LoadState(context.Background())
	require.NoError(t, err)
	return state
}
