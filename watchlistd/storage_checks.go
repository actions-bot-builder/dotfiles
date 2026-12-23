// Per-machine provider check timestamps: the throttle behind refresh intervals.

package watchlist

import (
	"encoding/json/v2"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

func readChecksCache(path string) (map[string]string, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		if os.IsNotExist(err) {
			return make(map[string]string), nil
		}
		return nil, err
	}
	var diskMap map[string]string
	if err := json.Unmarshal(data, &diskMap); err != nil || diskMap == nil {
		if err == nil {
			err = fmt.Errorf("cache JSON must be an object")
		}
		return nil, err
	}
	return diskMap, nil
}

// checksCacheKey matches legacy or hand-edited ID keys case-insensitively;
// writes use cleaned IDs.
func checksCacheKey(diskMap map[string]string, cid string) (string, bool) {
	if _, ok := diskMap[cid]; ok {
		return cid, true
	}
	match := ""
	for key := range diskMap {
		if cleanID(key) != cid {
			continue
		}
		if match == "" || key < match {
			match = key
		}
	}
	return match, match != ""
}

func getProviderCheckTime(path, id string) (time.Time, bool) {
	return withStorageLock2(func() (time.Time, bool) {
		cid := cleanID(id)
		cacheKey := path + "\x00" + cid
		diskMap, err := readChecksCache(path)
		if err != nil {
			return time.Time{}, false
		}

		checkCacheMu.Lock()
		defer checkCacheMu.Unlock()
		if key, ok := checksCacheKey(diskMap, cid); ok {
			parsed, err := time.Parse(time.RFC3339, diskMap[key])
			if err != nil {
				delete(checkCache, cacheKey)
				return time.Time{}, false
			}
			checkCache[cacheKey] = parsed
			return parsed, true
		}
		delete(checkCache, cacheKey)
		return time.Time{}, false
	})
}

func recordProviderCheck(path, id string, t time.Time) {
	doWithStorageLock(func() {
		cid := cleanID(id)

		checkCacheMu.Lock()
		defer checkCacheMu.Unlock()

		diskMap, err := readChecksCache(path)
		if err != nil {
			slog.Error("Failed to read provider check cache; preserving existing file", "path", path, "error", err)
			return
		}
		// Replace a differently spelled entry instead of adding a second stamp
		// for the same id.
		if key, ok := checksCacheKey(diskMap, cid); ok && key != cid {
			delete(diskMap, key)
		}
		diskMap[cid] = t.UTC().Format(time.RFC3339)

		if err := os.MkdirAll(filepath.Dir(path), 0o750); err != nil {
			slog.Error("Failed to create provider cache directory", "path", path, "error", err)
			return
		}
		data, err := marshalIndent(diskMap, json.Deterministic(true))
		if err != nil {
			slog.Error("Failed to encode provider check cache", "path", path, "error", err)
			return
		}
		if err := omnitray.WriteFileAtomic(path, data, 0644); err != nil {
			slog.Error("Failed to save provider check cache", "path", path, "error", err)
			return
		}
		checkCache[path+"\x00"+cid] = t
	})
}

func GetItemLastChecked(id string) (time.Time, bool) {
	return getProviderCheckTime(getChecksCachePath(), id)
}

type providerCheckStamp struct {
	checkedAt time.Time
	ok        bool
}

// loadProviderCheckTimes reads a per-machine provider cache once for a scan.
// The snapshot is intentionally per-operation: other processes may update the
// file between scans, and the next scan must observe those updates.
func loadProviderCheckTimes(path string, ids []string) map[string]providerCheckStamp {
	return withStorageLock(func() map[string]providerCheckStamp {
		result := make(map[string]providerCheckStamp, len(ids))
		diskMap, err := readChecksCache(path)
		if err != nil {
			for _, id := range ids {
				result[cleanID(id)] = providerCheckStamp{}
			}
			return result
		}

		keysByID := make(map[string]string, len(diskMap))
		for key := range diskMap {
			id := cleanID(key)
			previous, exists := keysByID[id]
			if !exists || (key == id && previous != id) ||
				((key == id) == (previous == id) && key < previous) {
				keysByID[id] = key
			}
		}
		for _, id := range ids {
			id = cleanID(id)
			stamp := providerCheckStamp{}
			if key, ok := keysByID[id]; ok {
				stamp.checkedAt, err = time.Parse(time.RFC3339, diskMap[key])
				stamp.ok = err == nil
			}
			result[id] = stamp
		}
		return result
	})
}

func RecordItemChecked(id string, t time.Time) {
	recordProviderCheck(getChecksCachePath(), id, t)
}

// GetAnimeEpisodesChecked is when this machine last looked for new episodes of
// an anime's ongoing season.
func GetAnimeEpisodesChecked(id string) (time.Time, bool) {
	return getProviderCheckTime(getAnimeEpisodesChecksCachePath(), id)
}

func RecordAnimeEpisodesChecked(id string, t time.Time) {
	recordProviderCheck(getAnimeEpisodesChecksCachePath(), id, t)
}

func GetAnimeMissingChecked(id string) (time.Time, bool) {
	return getProviderCheckTime(getAnimeMissingChecksCachePath(), id)
}

func RecordAnimeMissingChecked(id string, t time.Time) {
	recordProviderCheck(getAnimeMissingChecksCachePath(), id, t)
}

func ClearAnimeMissingChecked(id string) {
	clearProviderCheck(getAnimeMissingChecksCachePath(), id)
}

// GetAnimeWatchOrderChecked is when this machine last asked AniList for a
// show's watch order graph from the per-show endpoint.
func GetAnimeWatchOrderChecked(id string) (time.Time, bool) {
	return getProviderCheckTime(getAnimeWatchOrderChecksCachePath(), id)
}

func RecordAnimeWatchOrderChecked(id string, t time.Time) {
	recordProviderCheck(getAnimeWatchOrderChecksCachePath(), id, t)
}

func clearProviderCheck(path, id string) {
	cid := cleanID(id)
	doWithStorageLock(func() {
		checkCacheMu.Lock()
		defer checkCacheMu.Unlock()
		diskMap, err := readChecksCache(path)
		if err != nil {
			return
		}
		removed := false
		for key := range diskMap {
			if cleanID(key) == cid {
				delete(diskMap, key)
				removed = true
			}
		}
		if !removed {
			return
		}
		delete(checkCache, path+"\x00"+cid)
		data, err := marshalIndent(diskMap, json.Deterministic(true))
		if err != nil {
			return
		}
		if err := omnitray.WriteFileAtomic(path, data, 0644); err != nil {
			slog.Error("Failed to save provider check cache", "path", path, "error", err)
		}
	})
}
