// The WatchlistStore contract and the state views the JSONL store exposes.

package storage

import (
	"context"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

func (store *JSONLStore) LoadItem(ctx context.Context, id string) (*core.MediaItem, bool, error) {
	return store.loadClonedItem(ctx, id, false)
}

func (store *JSONLStore) LoadTrashItem(ctx context.Context, id string) (*core.MediaItem, bool, error) {
	return store.loadClonedItem(ctx, id, true)
}

// loadClonedItem reads one item under the store lock: trash selects the
// trashed map, everything else the active one. The clone keeps callers from
// mutating the cached value.
func (store *JSONLStore) loadClonedItem(ctx context.Context, id string, trash bool) (*core.MediaItem, bool, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	if err := store.ensureStateLocked(ctx); err != nil {
		return nil, false, err
	}
	items := store.CachedState.Items
	if trash {
		items = store.CachedState.Trash
	}
	item, ok := items[core.CleanID(id)]
	if !ok {
		return nil, false, nil
	}
	cloned := core.CloneMediaItem(item)
	return &cloned, true, nil
}

func (store *JSONLStore) IsIgnored(ctx context.Context, id string) (bool, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	if err := store.ensureStateLocked(ctx); err != nil {
		return false, err
	}
	_, ignored := store.CachedState.Ignored[core.CleanID(id)]
	return ignored, nil
}

type JSONLStore struct {
	RootDir string
	NodeID  string
	health  *core.BackgroundHealth
	// Changes together with cachedState under mu.
	cachedRevision string
	// cachedGeneration fingerprints the files the cached state was built from.
	// An empty value means the next writer must replay before trusting it.
	cachedGeneration    string
	maxLamport          uint64
	lastSequence        uint64
	skippedEvents       uint64
	JournalCorruptLines uint64
	// Pointer fields are never modified in place (changes swap in a fresh value),
	// so read views may share them safely.
	CachedState *core.WatchlistState
	mu          core.WatchlistRWMutex
}

// Runs read under the store lock without cloning state. The callback must be
// quick and must not retain or mutate shared pointers from the view.
func (store *JSONLStore) ViewState(ctx context.Context, read func(core.WatchlistState, string)) error {
	store.mu.RLock()
	if store.CachedState != nil {
		defer store.mu.RUnlock()
		read(*store.CachedState, store.cachedRevision)
		return nil
	}
	store.mu.RUnlock()

	store.mu.Lock()
	defer store.mu.Unlock()
	if err := store.ensureStateLocked(ctx); err != nil {
		return err
	}
	read(*store.CachedState, store.cachedRevision)
	return nil
}

func (store *JSONLStore) ensureStateLocked(ctx context.Context) error {
	if store.CachedState != nil {
		return nil
	}
	_, err := store.loadStateLocked(ctx)
	return err
}

// refreshStateLocked replays the journals when the files behind the cached
// state changed since it was built, and does nothing when they did not. Writers
// call it under the journal lock so a peer's events are seen before their own
// event is applied, without paying for a replay that cannot have changed the
// state.
func (store *JSONLStore) refreshStateLocked(ctx context.Context) error {
	if store.CachedState != nil {
		generation, err := store.diskGeneration()
		if err != nil {
			return err
		}
		if generation == store.cachedGeneration {
			return nil
		}
		store.invalidateLocked()
	}
	_, err := store.loadStateLocked(ctx)
	return err
}
