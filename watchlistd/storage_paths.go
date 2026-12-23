// Storage directory resolution and the per-machine provider check-cache paths.

package watchlist

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"time"
)

// Directory names shared by every storage layout under the config and cache
// roots; a mistyped literal would split one store into two.
const (
	mymediaDirName   = "mymedia"
	mytoolboxDirName = "mytoolbox"
)

const snapshotFilename = "snapshot.json"

func SetStorageConfig(cfg *StorageConfig) {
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
		snapshotPath := filepath.Join(cfg.BaseDir, snapshotFilename)
		if _, err := os.Stat(snapshotPath); errors.Is(err, os.ErrNotExist) {
			if err := writeSnapshot(cfg.BaseDir, newSnapshot()); err != nil {
				panic(err)
			}
		} else if err != nil {
			panic(err)
		}
		cfg.Store = store
	}
	storageMu.Lock()
	defer storageMu.Unlock()
	customStorage = cfg
	if cfg == nil {
		configuredStore = nil
	} else {
		configuredStore = cfg.Store
	}

	checkCacheMu.Lock()
	checkCache = make(map[string]time.Time)
	checkCacheMu.Unlock()
}

var configuredStore WatchlistStore

func SetEventStore(store WatchlistStore) {
	storageMu.Lock()
	configuredStore = store
	storageMu.Unlock()
}

func currentEventStore() WatchlistStore {
	storageMu.RLock()
	defer storageMu.RUnlock()
	return configuredStore
}

func getBaseDir() string {
	storageMu.RLock()
	if customStorage != nil && customStorage.BaseDir != "" {
		defer storageMu.RUnlock()
		return customStorage.BaseDir
	}
	storageMu.RUnlock()

	configDir, err := os.UserConfigDir()
	if err != nil {
		configDir = filepath.Join(os.Getenv("HOME"), ".config")
	}
	return filepath.Join(configDir, mymediaDirName)
}

func getProviderCheckCachePath(name string) string {
	storageMu.RLock()
	if customStorage != nil && customStorage.BaseDir != "" {
		defer storageMu.RUnlock()
		return filepath.Join(customStorage.BaseDir, name)
	}
	storageMu.RUnlock()

	cacheDir, err := os.UserCacheDir()
	if err != nil {
		cacheDir = filepath.Join(os.TempDir(), fmt.Sprintf("mytoolbox-%d", os.Getuid()))
	}
	return filepath.Join(cacheDir, mytoolboxDirName, name)
}

func getChecksCachePath() string {
	return getProviderCheckCachePath("tvmaze_checked.json")
}

// getAnimeEpisodesChecksCachePath throttles the AniList episode check per machine.
func getAnimeEpisodesChecksCachePath() string {
	return getProviderCheckCachePath("anime_episodes_checked.json")
}

// getAnimeMissingChecksCachePath throttles titles AniList could not match, which
// have no watch order record to carry a check stamp.
func getAnimeMissingChecksCachePath() string {
	return getProviderCheckCachePath("anime_missing_checked.json")
}

// getAnimeWatchOrderChecksCachePath throttles per-show watch-order lookups made
// from the UI. A title without a usable record has no check stamp of its own, so
// without this every card open would spend another rate-limited search.
func getAnimeWatchOrderChecksCachePath() string {
	return getProviderCheckCachePath("anime_watch_order_checked.json")
}

// Keep export-attempt stamps per machine so no-op exports do not modify synced snapshots.
func getWatchHistoryExportStampPath() string {
	return getProviderCheckCachePath("watch_history_exported.json")
}

func getAvailabilityExportStampPath() string {
	return getProviderCheckCachePath("availability_exported.json")
}

// GetWatchHistoryExported is when this host last scanned the mpv log for a
// history export, whether or not the snapshot needed rewriting.
func GetWatchHistoryExported(hostname string) (time.Time, bool) {
	return getProviderCheckTime(getWatchHistoryExportStampPath(), hostname)
}

func RecordWatchHistoryExported(hostname string, t time.Time) {
	recordProviderCheck(getWatchHistoryExportStampPath(), hostname, t)
}

func GetAvailabilityExported(hostname string) (time.Time, bool) {
	return getProviderCheckTime(getAvailabilityExportStampPath(), hostname)
}

func RecordAvailabilityExported(hostname string, t time.Time) {
	recordProviderCheck(getAvailabilityExportStampPath(), hostname, t)
}
