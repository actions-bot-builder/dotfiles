// Per-machine provider check timestamps: the throttle behind refresh intervals.

package core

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
		if CleanID(key) != cid {
			continue
		}
		if match == "" || key < match {
			match = key
		}
	}
	return match, match != ""
}

func getProviderCheckTime(path, id string) (time.Time, bool) {
	return WithStorageLock2(func() (time.Time, bool) {
		cid := CleanID(id)
		cacheKey := path + "\x00" + cid
		diskMap, err := readChecksCache(path)
		if err != nil {
			return time.Time{}, false
		}

		CheckCacheMu.Lock()
		defer CheckCacheMu.Unlock()
		if key, ok := checksCacheKey(diskMap, cid); ok {
			parsed, err := time.Parse(time.RFC3339, diskMap[key])
			if err != nil {
				delete(CheckCache, cacheKey)
				return time.Time{}, false
			}
			CheckCache[cacheKey] = parsed
			return parsed, true
		}
		delete(CheckCache, cacheKey)
		return time.Time{}, false
	})
}

func recordProviderCheck(path, id string, t time.Time) {
	DoWithStorageLock(func() {
		cid := CleanID(id)

		CheckCacheMu.Lock()
		defer CheckCacheMu.Unlock()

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
		data, err := MarshalIndent(diskMap, json.Deterministic(true))
		if err != nil {
			slog.Error("Failed to encode provider check cache", "path", path, "error", err)
			return
		}
		if err := omnitray.WriteFileAtomic(path, data, 0644); err != nil {
			slog.Error("Failed to save provider check cache", "path", path, "error", err)
			return
		}
		CheckCache[path+"\x00"+cid] = t
	})
}

func GetItemLastChecked(id string) (time.Time, bool) {
	return getProviderCheckTime(GetChecksCachePath(), id)
}

type ProviderCheckStamp struct {
	CheckedAt time.Time
	Ok        bool
}

// loadProviderCheckTimes reads a per-machine provider cache once for a scan.
// The snapshot is intentionally per-operation: other processes may update the
// file between scans, and the next scan must observe those updates.
func LoadProviderCheckTimes(path string, ids []string) map[string]ProviderCheckStamp {
	return WithStorageLock(func() map[string]ProviderCheckStamp {
		result := make(map[string]ProviderCheckStamp, len(ids))
		diskMap, err := readChecksCache(path)
		if err != nil {
			for _, id := range ids {
				result[CleanID(id)] = ProviderCheckStamp{}
			}
			return result
		}

		keysByID := make(map[string]string, len(diskMap))
		for key := range diskMap {
			id := CleanID(key)
			previous, exists := keysByID[id]
			if !exists || (key == id && previous != id) ||
				((key == id) == (previous == id) && key < previous) {
				keysByID[id] = key
			}
		}
		for _, id := range ids {
			id = CleanID(id)
			stamp := ProviderCheckStamp{}
			if key, ok := keysByID[id]; ok {
				stamp.CheckedAt, err = time.Parse(time.RFC3339, diskMap[key])
				stamp.Ok = err == nil
			}
			result[id] = stamp
		}
		return result
	})
}

func RecordItemChecked(id string, t time.Time) {
	recordProviderCheck(GetChecksCachePath(), id, t)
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
	ClearProviderCheck(getAnimeMissingChecksCachePath(), id)
}

// GetAnimeWatchOrderChecked is when this machine last asked AniList for a
// show's watch order graph from the per-show endpoint.
func GetAnimeWatchOrderChecked(id string) (time.Time, bool) {
	return getProviderCheckTime(GetAnimeWatchOrderChecksCachePath(), id)
}

func RecordAnimeWatchOrderChecked(id string, t time.Time) {
	recordProviderCheck(GetAnimeWatchOrderChecksCachePath(), id, t)
}

func ClearProviderCheck(path, id string) {
	cid := CleanID(id)
	DoWithStorageLock(func() {
		CheckCacheMu.Lock()
		defer CheckCacheMu.Unlock()
		diskMap, err := readChecksCache(path)
		if err != nil {
			return
		}
		removed := false
		for key := range diskMap {
			if CleanID(key) == cid {
				delete(diskMap, key)
				removed = true
			}
		}
		if !removed {
			return
		}
		delete(CheckCache, path+"\x00"+cid)
		data, err := MarshalIndent(diskMap, json.Deterministic(true))
		if err != nil {
			return
		}
		if err := omnitray.WriteFileAtomic(path, data, 0644); err != nil {
			slog.Error("Failed to save provider check cache", "path", path, "error", err)
		}
	})
}
