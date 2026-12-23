// Reads and writes plugin caches and sync timestamps.

package watcher

import (
	"log/slog"
	"os"
	"path/filepath"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/types"
)

func writeSyncTimestamp(localPath string, t time.Time) {
	dir := config.PluginCacheDir()
	if err := os.MkdirAll(dir, 0o750); err != nil {
		slog.Warn("Failed to create sync timestamp directory", "path", dir, "error", err)
		return
	}
	path := filepath.Join(dir, config.GetPathID(localPath)+".synced")
	if err := os.WriteFile(path, []byte(t.Format(time.RFC3339)+"\n"), 0o600); err != nil {
		slog.Warn("Failed to write sync timestamp", "path", path, "error", err)
	}
}

func pluginCachePath(localPath, subdir string) string {
	cacheDir := config.PluginCacheDir(subdir)
	if err := os.MkdirAll(cacheDir, 0o750); err != nil {
		slog.Warn("Failed to create plugin cache directory", "path", cacheDir, "error", err)
	}
	return filepath.Join(cacheDir, config.GetPathID(localPath)+".json")
}

func writeCacheFile(path string, data any) {
	if err := omnitray.WriteJSONFile(path, data, 0o644); err != nil {
		slog.Warn("Failed to write cache file", "path", path, "error", err)
	}
}

func readCacheFile(path string, v any) bool {
	if err := omnitray.ReadJSONFile(path, v); err != nil {
		if !os.IsNotExist(err) {
			slog.Warn("Failed to decode cache file", "path", path, "error", err)
		}
		return false
	}
	return true
}

func writeLsjsonCache(localPath string, files []types.FileChange) {
	writeCacheFile(pluginCachePath(localPath, rcloneCmdLsjson), files)
}

func readLsjsonCache(localPath string) []types.FileChange {
	var files []types.FileChange
	if readCacheFile(pluginCachePath(localPath, rcloneCmdLsjson), &files) {
		for i := range files {
			files[i].Path = sanitizeDeletionPath(files[i].Path)
		}
		return files
	}
	return nil
}

func lsjsonCachePath(localPath string) string {
	return pluginCachePath(localPath, rcloneCmdLsjson)
}

func cacheFileModTime(path string) time.Time {
	info, err := os.Stat(path)
	if err != nil {
		return time.Time{}
	}
	return info.ModTime().UTC()
}

func writeAboutCache(localPath string, entry *aboutCacheEntry) {
	writeCacheFile(pluginCachePath(localPath, rcloneCmdAbout), entry)
}

func readAboutCache(localPath string) *aboutCacheEntry {
	var entry aboutCacheEntry
	if readCacheFile(pluginCachePath(localPath, rcloneCmdAbout), &entry) {
		return &entry
	}
	return nil
}
