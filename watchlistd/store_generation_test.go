package watchlist

import (
	"context"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"fmt"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

func upsertShowEvent(t *testing.T, id, title string) core.Event {
	t.Helper()
	payload, err := json.Marshal(core.MediaItem{
		ID:      id,
		Title:   title,
		AddedAt: time.Date(2026, 12, 1, 0, 0, 0, 0, time.UTC),
	})
	require.NoError(t, err)
	return core.Event{
		Type: core.EventItemUpsert, ItemID: id,
		Payload: core.EventPayloadData{
			core.ItemUpsertItemKey:    payload,
			core.ItemUpsertPartialKey: jsontext.Value("false"),
		},
	}
}

// The cache is only trusted while the files behind it are unchanged, so a peer's
// append is replayed before the local event is applied.
func TestAppendReplaysWhenAnotherNodeWroteSinceTheCacheWasBuilt(t *testing.T) {
	ctx := context.Background()
	root := t.TempDir()
	local, err := storage.NewJSONLStore(root, "node-local")
	require.NoError(t, err)
	peer, err := storage.NewJSONLStore(root, "node-peer")
	require.NoError(t, err)

	// Warm both caches, then let only the peer write.
	_, err = local.LoadState(ctx)
	require.NoError(t, err)
	_, err = peer.LoadState(ctx)
	require.NoError(t, err)
	_, err = peer.Append(ctx, upsertShowEvent(t, "tt1111111", "Peer Show"))
	require.NoError(t, err)

	_, err = local.Append(ctx, upsertShowEvent(t, "tt2222222", "Local Show"))
	require.NoError(t, err)

	state, err := local.LoadState(ctx)
	require.NoError(t, err)
	require.Len(t, state.Items, 2)
	require.Equal(t, "Peer Show", state.Items["tt1111111"].Title)
	require.Equal(t, "Local Show", state.Items["tt2222222"].Title)
}

// Mutations refresh the cache before writing. That must not replay the journals
// unless the disk actually changed, but it must still see a peer's events.
func TestRefreshCacheKeepsTheCacheWhenNothingChangedOnDisk(t *testing.T) {
	ctx := context.Background()
	root := t.TempDir()
	store, err := storage.NewJSONLStore(root, "node-local")
	require.NoError(t, err)
	for i := 0; i < 200; i++ {
		_, err = store.Append(ctx, upsertShowEvent(t, fmt.Sprintf("tt%07d", i), fmt.Sprintf("Show %d", i)))
		require.NoError(t, err)
	}

	allocs := testing.AllocsPerRun(10, store.RefreshCache)
	require.Less(t, allocs, 100.0,
		"an unchanged refresh allocated %.0f times; the journals are being replayed", allocs)

	peer, err := storage.NewJSONLStore(root, "node-peer")
	require.NoError(t, err)
	_, err = peer.Append(ctx, upsertShowEvent(t, "tt2000000", "Peer Show"))
	require.NoError(t, err)

	store.RefreshCache()
	state, err := store.LoadState(ctx)
	require.NoError(t, err)
	require.Equal(t, "Peer Show", state.Items["tt2000000"].Title)
}

// Rebuilding the state cloned every item, so the cost of one append tracked the
// size of the library. Applying to the cached state keeps it flat.
func TestAppendDoesNotRebuildTheWholeLibrary(t *testing.T) {
	ctx := context.Background()
	store, err := storage.NewJSONLStore(t.TempDir(), "node-a")
	require.NoError(t, err)
	for i := 0; i < 300; i++ {
		_, err = store.Append(ctx, upsertShowEvent(t, fmt.Sprintf("tt%07d", i), fmt.Sprintf("Show %d", i)))
		require.NoError(t, err)
	}
	_, err = store.LoadState(ctx)
	require.NoError(t, err)

	event := upsertShowEvent(t, "tt3000000", "Extra")
	allocs := testing.AllocsPerRun(10, func() {
		if _, err := store.Append(ctx, event); err != nil {
			t.Fatal(err)
		}
	})
	require.Less(t, allocs, 400.0,
		"one append over a 300 item library allocated %.0f times; the cached state is being rebuilt", allocs)

	state, err := store.LoadState(ctx)
	require.NoError(t, err)
	require.Len(t, state.Items, 301)
	require.Equal(t, "Extra", state.Items["tt3000000"].Title)
}
