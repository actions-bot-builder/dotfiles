// The WatchlistStore contract and the state views the JSONL store exposes.

package watchlist

import (
	"context"
)

type WatchlistStore interface {
	Append(context.Context, Event) (Event, error)
	Load(context.Context) ([]Event, error)
	LoadState(context.Context) (WatchlistState, error)
	LoadStateAndRevision(context.Context) (WatchlistState, string, error)
	Revision(context.Context) (string, error)
	ViewState(context.Context, func(WatchlistState, string)) error
	LoadItem(context.Context, string) (*MediaItem, bool, error)
	LoadTrashItem(context.Context, string) (*MediaItem, bool, error)
	IsIgnored(context.Context, string) (bool, error)
	SaveDerivedMetadata(context.Context, MediaItem) error
	DeleteDerivedMetadata(context.Context, string) error
	HasDerivedMetadata(context.Context, string) (bool, error)
	TagOverrides(context.Context, string) ([]string, error)
	TagOverridesAfter(context.Context, string, *[]string, *[]string) ([]string, error)
	SetTagOverrides(context.Context, string, []string) error
	SkippedEventCount() uint64
	// Unexported: reserve journal space before an intent is written ahead.
	validatePendingEventSize(Event) error
	Compact(context.Context, bool, int) (bool, error)
}

func (store *JSONLStore) LoadItem(ctx context.Context, id string) (*MediaItem, bool, error) {
	return store.loadClonedItem(ctx, id, false)
}

func (store *JSONLStore) LoadTrashItem(ctx context.Context, id string) (*MediaItem, bool, error) {
	return store.loadClonedItem(ctx, id, true)
}

// loadClonedItem reads one item under the store lock: trash selects the
// trashed map, everything else the active one. The clone keeps callers from
// mutating the cached value.
func (store *JSONLStore) loadClonedItem(ctx context.Context, id string, trash bool) (*MediaItem, bool, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	if err := store.ensureStateLocked(ctx); err != nil {
		return nil, false, err
	}
	items := store.cachedState.Items
	if trash {
		items = store.cachedState.Trash
	}
	item, ok := items[cleanID(id)]
	if !ok {
		return nil, false, nil
	}
	cloned := cloneMediaItem(item)
	return &cloned, true, nil
}

func (store *JSONLStore) IsIgnored(ctx context.Context, id string) (bool, error) {
	store.mu.Lock()
	defer store.mu.Unlock()
	if err := store.ensureStateLocked(ctx); err != nil {
		return false, err
	}
	_, ignored := store.cachedState.Ignored[cleanID(id)]
	return ignored, nil
}

type JSONLStore struct {
	rootDir string
	nodeID  string
	health  *backgroundHealth
	// Changes together with cachedState under mu.
	cachedRevision string
	// cachedGeneration fingerprints the files the cached state was built from.
	// An empty value means the next writer must replay before trusting it.
	cachedGeneration    string
	maxLamport          uint64
	lastSequence        uint64
	skippedEvents       uint64
	journalCorruptLines uint64
	// Pointer fields are never modified in place (changes swap in a fresh value),
	// so read views may share them safely.
	cachedState *WatchlistState
	mu          watchlistRWMutex
}

// Runs read under the store lock without cloning state. The callback must be
// quick and must not retain or mutate shared pointers from the view.
func (store *JSONLStore) ViewState(ctx context.Context, read func(WatchlistState, string)) error {
	store.mu.RLock()
	if store.cachedState != nil {
		defer store.mu.RUnlock()
		read(*store.cachedState, store.cachedRevision)
		return nil
	}
	store.mu.RUnlock()

	store.mu.Lock()
	defer store.mu.Unlock()
	if err := store.ensureStateLocked(ctx); err != nil {
		return err
	}
	read(*store.cachedState, store.cachedRevision)
	return nil
}

func (store *JSONLStore) ensureStateLocked(ctx context.Context) error {
	if store.cachedState != nil {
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
	if store.cachedState != nil {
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
