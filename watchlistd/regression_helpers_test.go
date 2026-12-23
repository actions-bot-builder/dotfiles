package watchlist

import (
	"context"
	"encoding/json/jsontext"
	"fmt"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

var regressionTimestamp = time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)

func upsertPayload(t *testing.T, item MediaItem) eventPayloadData {
	t.Helper()
	return eventPayloadData{itemUpsertItemKey: mustJSON(t, item), itemUpsertPartialKey: jsontext.Value("false")}
}

func partialNotePayload(note string) eventPayloadData {
	return eventPayloadData{
		itemUpsertItemKey:    jsontext.Value(fmt.Sprintf(`{"notes":%q}`, note)),
		itemUpsertPartialKey: jsontext.Value("true"),
	}
}

func writeRawJournal(t *testing.T, root, nodeID, contents string) {
	t.Helper()
	path := filepath.Join(root, "events", nodeID+".jsonl")
	require.NoError(t, os.MkdirAll(filepath.Dir(path), 0o755))
	require.NoError(t, os.WriteFile(path, []byte(contents), 0o644))
}

func mustStore(t *testing.T, root, nodeID string) *JSONLStore {
	t.Helper()
	store, err := NewJSONLStore(root, nodeID)
	require.NoError(t, err)
	return store
}

func loadState(t *testing.T, store *JSONLStore) WatchlistState {
	t.Helper()
	state, err := store.LoadState(context.Background())
	require.NoError(t, err)
	return state
}
