// Storage directory resolution and the per-machine provider check-cache paths.

package core

import (
	"fmt"
	"os"
	"path/filepath"
	"time"
)

// Directory names shared by every storage layout under the config and cache
// roots; a mistyped literal would split one store into two.
const (
	MymediaDirName   = "mymedia"
	MytoolboxDirName = "mytoolbox"
)

const SnapshotFilename = "snapshot.json"

var ConfiguredStore WatchlistStore

func SetEventStore(store WatchlistStore) {
	StorageMu.Lock()
	ConfiguredStore = store
	StorageMu.Unlock()
}

func CurrentEventStore() WatchlistStore {
	StorageMu.RLock()
	defer StorageMu.RUnlock()
	return ConfiguredStore
}

func GetBaseDir() string {
	StorageMu.RLock()
	if CustomStorage != nil && CustomStorage.BaseDir != "" {
		defer StorageMu.RUnlock()
		return CustomStorage.BaseDir
	}
	StorageMu.RUnlock()

	configDir, err := os.UserConfigDir()
	if err != nil {
		configDir = filepath.Join(os.Getenv("HOME"), ".config")
	}
	return filepath.Join(configDir, MymediaDirName)
}

func GetProviderCheckCachePath(name string) string {
	StorageMu.RLock()
	if CustomStorage != nil && CustomStorage.BaseDir != "" {
		defer StorageMu.RUnlock()
		return filepath.Join(CustomStorage.BaseDir, name)
	}
	StorageMu.RUnlock()

	cacheDir, err := os.UserCacheDir()
	if err != nil {
		cacheDir = filepath.Join(os.TempDir(), fmt.Sprintf("mytoolbox-%d", os.Getuid()))
	}
	return filepath.Join(cacheDir, MytoolboxDirName, name)
}

func GetChecksCachePath() string {
	return GetProviderCheckCachePath("tvmaze_checked.json")
}

// getAnimeEpisodesChecksCachePath throttles the AniList episode check per machine.
func getAnimeEpisodesChecksCachePath() string {
	return GetProviderCheckCachePath("anime_episodes_checked.json")
}

// getAnimeMissingChecksCachePath throttles titles AniList could not match, which
// have no watch order record to carry a check stamp.
func getAnimeMissingChecksCachePath() string {
	return GetProviderCheckCachePath("anime_missing_checked.json")
}

// getAnimeWatchOrderChecksCachePath throttles per-show watch-order lookups made
// from the UI. A title without a usable record has no check stamp of its own, so
// without this every card open would spend another rate-limited search.
func GetAnimeWatchOrderChecksCachePath() string {
	return GetProviderCheckCachePath("anime_watch_order_checked.json")
}

// Keep export-attempt stamps per machine so no-op exports do not modify synced snapshots.
func getWatchHistoryExportStampPath() string {
	return GetProviderCheckCachePath("watch_history_exported.json")
}

func getAvailabilityExportStampPath() string {
	return GetProviderCheckCachePath("availability_exported.json")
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
