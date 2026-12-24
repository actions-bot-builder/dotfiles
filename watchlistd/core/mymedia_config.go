// Reads the subset of mymedia's config.json the daemon uses.

package core

import (
	"encoding/json/v2"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"strings"
)

const MymediaConfigFilename = "config.json"

// Nonsecret on-disk keys mirror the subset of mymedia/src/core/config.h
// consumed by the daemon. API keys are intentionally omitted.
type MymediaConfig struct {
	BooksDirectory          string   `json:"books_directory"`
	OMDbAPIURL              string   `json:"omdb_api_url"`
	JackettURL              string   `json:"jackett_url"`
	RutorURL                string   `json:"rutor_url"`
	UntrackedIgnoredFolders []string `json:"untracked_ignored_folders"`
	IgnoredAniListShows     []string `json:"ignored_anilist_shows"`
	WatchOrderTrackAnime    []string `json:"watch_order_track_anime"`
	WatchOrderTrackManga    []string `json:"watch_order_track_manga"`
}

func readMymediaConfig(baseDir string) (MymediaConfig, error) {
	if strings.TrimSpace(baseDir) == "" {
		baseDir = GetBaseDir()
	}
	data, err := os.ReadFile(filepath.Join(baseDir, MymediaConfigFilename))
	if err != nil {
		return MymediaConfig{}, err
	}
	var cfg MymediaConfig
	if err := json.Unmarshal(data, &cfg); err != nil {
		return MymediaConfig{}, fmt.Errorf("decode %s: %w", MymediaConfigFilename, err)
	}
	return cfg, nil
}

// readMymediaConfigIfPresent reports whether mymedia wrote a config this build
// can read. A machine without mymedia has no file, which is not a failure, and
// every caller that only wants the settings can use the zero value instead.
func ReadMymediaConfigIfPresent(baseDir string) (MymediaConfig, bool) {
	cfg, err := readMymediaConfig(baseDir)
	if err == nil {
		return cfg, true
	}
	if !errors.Is(err, os.ErrNotExist) {
		slog.Warn("Watchlist: could not read mymedia config", "error", err)
	}
	return MymediaConfig{}, false
}
