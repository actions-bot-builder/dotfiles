// Storage configuration and event-store setup for the standalone storage package.

package storage

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"strings"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

func SetStorageConfig(cfg *core.StorageConfig) {
	if cfg != nil {
		copy := *cfg
		if copy.StateDir == "" {
			// Test and embedded configurations are isolated by default. The daemon
			// itself leaves customStorage nil and uses the user's XDG state directory.
			copy.StateDir = copy.BaseDir
		}
		cfg = &copy
	}
	if cfg != nil && cfg.Store == nil {
		if strings.TrimSpace(cfg.BaseDir) == "" {
			panic("test storage requires a base directory")
		}
		store, err := NewJSONLStore(cfg.BaseDir, "test-node")
		if err != nil {
			panic(err)
		}
		snapshotPath := filepath.Join(cfg.BaseDir, core.SnapshotFilename)
		if _, err := os.Stat(snapshotPath); errors.Is(err, os.ErrNotExist) {
			if err := WriteSnapshot(cfg.BaseDir, newSnapshot()); err != nil {
				panic(err)
			}
		} else if err != nil {
			panic(err)
		}
		cfg.Store = store
	}
	core.StorageMu.Lock()
	defer core.StorageMu.Unlock()
	core.CustomStorage = cfg
	if cfg == nil {
		core.ConfiguredStore = nil
	} else {
		core.ConfiguredStore = cfg.Store
	}

	core.CheckCacheMu.Lock()
	core.CheckCache = make(map[string]time.Time)
	core.CheckCacheMu.Unlock()
}

func ConfigureEventStoreFromSnapshot(ctx context.Context, health *core.BackgroundHealth) error {
	core.SetEventStore(nil)
	baseDir := core.GetBaseDir()
	snapshotPath := filepath.Join(baseDir, core.SnapshotFilename)
	eventsPath := filepath.Join(baseDir, EventsDirName)
	_, snapshotErr := os.Stat(snapshotPath)
	_, eventsErr := os.Stat(eventsPath)
	if snapshotErr != nil && !os.IsNotExist(snapshotErr) {
		return fmt.Errorf("inspect event-store snapshot: %w", snapshotErr)
	}
	if eventsErr != nil && !os.IsNotExist(eventsErr) {
		return fmt.Errorf("inspect event-store journals: %w", eventsErr)
	}
	if os.IsNotExist(snapshotErr) && os.IsNotExist(eventsErr) {
		return fmt.Errorf("watchlist event store is missing in %q: neither events/ nor %s exists", baseDir, core.SnapshotFilename)
	}
	hostname, err := os.Hostname()
	if err != nil {
		return fmt.Errorf("resolve local hostname: %w", err)
	}
	store, err := NewJSONLStore(core.GetBaseDir(), hostname)
	if err != nil {
		return err
	}
	store.health = health
	// Journals are the source of truth: validating readability before exposing
	// the store makes an unreadable one fail startup instead of serving empty.
	if _, err := store.LoadState(ctx); err != nil {
		return fmt.Errorf("load watchlist event store: %w", err)
	}
	core.SetEventStore(store)
	if _, err := core.WithStorageLockErr(func() (struct{}, error) {
		return struct{}{}, RecoverPendingPatchLocked()
	}); err != nil {
		return fmt.Errorf("recover pending watchlist patch: %w", err)
	}
	// Lets an older client stop before it rewrites these files.
	if err := core.RecordContractRevision(); err != nil {
		slog.Warn("Watchlist: could not publish the data contract revision", "error", err)
	}
	return nil
}
