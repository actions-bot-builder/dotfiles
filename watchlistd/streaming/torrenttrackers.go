// Public tracker list cache merged into every added torrent.

package streaming

import (
	"context"
	"fmt"
	"io"
	"log/slog"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

const (
	// Public tracker list merged into new torrents so peer discovery works even
	// when a magnet has no active trackers.
	defaultTrackerListURL = "https://raw.githubusercontent.com/ngosang/trackerslist/master/trackers_best_ip.txt"
	TrackerListTTL        = 24 * time.Hour
	trackerListLimit      = 1 << 20
	trackerListFetchLimit = 15 * time.Second
	// Enough to cover a stale cached list without dropping useful entries.
	maxTrackers = 256
)

// fallbackTrackers is used before the first successful download and whenever
// the list cannot be fetched. They are the most stable entries of the same
// public list.
var FallbackTrackers = []string{
	"udp://tracker.opentrackr.org:1337/announce",
	"udp://open.stealth.si:80/announce",
	"udp://tracker.torrent.eu.org:451/announce",
	"udp://exodus.desync.com:6969/announce",
	"udp://tracker.openbittorrent.com:6969/announce",
	"udp://open.demonii.com:1337/announce",
}

type TrackerListConfig struct {
	URL       string
	CachePath string
	Client    *http.Client
	Logger    *slog.Logger
	Disabled  bool
	Now       func() time.Time
}

// trackerList holds the announce URLs merged into new torrents. The list is
// loaded from a cached copy immediately and refreshed in the background, so
// starting a stream never waits on GitHub.
type TrackerList struct {
	Cfg TrackerListConfig

	Mu       core.WatchlistMutex
	Trackers []string
	Fetched  time.Time
}

func NewTrackerList(cfg TrackerListConfig) *TrackerList {
	if cfg.URL == "" {
		cfg.URL = strings.TrimSpace(os.Getenv("WATCHLISTD_TRACKERS_URL"))
	}
	if cfg.URL == "" {
		cfg.URL = defaultTrackerListURL
	}
	if cfg.CachePath == "" {
		cfg.CachePath = defaultTrackerListCachePath()
	}
	if cfg.Client == nil {
		cfg.Client = &http.Client{Timeout: trackerListFetchLimit}
	}
	if cfg.Logger == nil {
		cfg.Logger = slog.Default()
	}
	if cfg.Now == nil {
		cfg.Now = time.Now
	}
	list := &TrackerList{Cfg: cfg, Trackers: append([]string(nil), FallbackTrackers...)}
	if !cfg.Disabled {
		list.loadCache()
	}
	return list
}

func defaultTrackerListCachePath() string {
	cacheDir, err := os.UserCacheDir()
	if err != nil || cacheDir == "" {
		cacheDir = filepath.Join(os.Getenv("HOME"), ".cache")
	}
	return filepath.Join(cacheDir, core.MymediaDirName, "trackers_best_ip.txt")
}

// loadCache uses a cached download when it is newer than the TTL. A stale
// cache is still applied immediately; start() replaces it afterwards.
func (t *TrackerList) loadCache() {
	info, err := os.Stat(t.Cfg.CachePath)
	if err != nil {
		return
	}
	data, err := os.ReadFile(t.Cfg.CachePath)
	if err != nil {
		return
	}
	trackers := ParseTrackerLines(data)
	if len(trackers) == 0 {
		return
	}
	t.Mu.Lock()
	t.Trackers = trackers
	t.Fetched = info.ModTime()
	t.Mu.Unlock()
}

func (t *TrackerList) Stale(now time.Time) bool {
	t.Mu.Lock()
	defer t.Mu.Unlock()
	return now.Sub(t.Fetched) >= TrackerListTTL
}

// start refreshes the list in the background when the cache has expired.
func (t *TrackerList) start(ctx context.Context) {
	if t.Cfg.Disabled || t.Cfg.URL == "" {
		return
	}
	if !t.Stale(t.Cfg.Now()) {
		return
	}
	go func() {
		if err := t.Refresh(ctx); err != nil {
			t.Cfg.Logger.Debug("torrent trackers: refresh failed", "error", err)
		}
	}()
}

func (t *TrackerList) Refresh(ctx context.Context) error {
	request, err := http.NewRequestWithContext(ctx, http.MethodGet, t.Cfg.URL, nil)
	if err != nil {
		return fmt.Errorf("build tracker list request: %w", err)
	}
	request.Header.Set("User-Agent", "watchlistd")
	response, err := t.Cfg.Client.Do(request)
	if err != nil {
		return fmt.Errorf("fetch tracker list: %w", err)
	}
	defer func() { _ = response.Body.Close() }()
	if response.StatusCode != http.StatusOK {
		return fmt.Errorf("fetch tracker list: HTTP %d", response.StatusCode)
	}
	data, err := io.ReadAll(io.LimitReader(response.Body, trackerListLimit))
	if err != nil {
		return fmt.Errorf("read tracker list: %w", err)
	}
	trackers := ParseTrackerLines(data)
	if len(trackers) == 0 {
		return fmt.Errorf("the tracker list at %s is empty", t.Cfg.URL)
	}

	t.Mu.Lock()
	t.Trackers = trackers
	t.Fetched = t.Cfg.Now()
	t.Mu.Unlock()

	if err := os.MkdirAll(filepath.Dir(t.Cfg.CachePath), 0o750); err != nil {
		t.Cfg.Logger.Debug("torrent trackers: cannot create cache directory", "error", err)
		return nil
	}
	if err := omnitray.WriteFileAtomic(t.Cfg.CachePath, []byte(strings.Join(trackers, "\n")+"\n"), 0o644); err != nil {
		t.Cfg.Logger.Debug("torrent trackers: cannot cache the list", "error", err)
	}
	return nil
}

func (t *TrackerList) All() []string {
	t.Mu.Lock()
	defer t.Mu.Unlock()
	return append([]string(nil), t.Trackers...)
}

// merge keeps the torrent's own trackers first and appends the shared list,
// dropping duplicates case-insensitively. An empty tier is dropped because
// anacrolix/torrent treats tiers as failover groups.
func (t *TrackerList) Merge(tiers [][]string) [][]string {
	seen := make(map[string]bool)
	merged := make([][]string, 0, len(tiers)+1)
	appendTier := func(tier []string) {
		kept := make([]string, 0, len(tier))
		for _, tracker := range tier {
			key := normalizeTrackerURL(tracker)
			if key == "" || seen[key] {
				continue
			}
			seen[key] = true
			kept = append(kept, strings.TrimSpace(tracker))
		}
		if len(kept) > 0 {
			merged = append(merged, kept)
		}
	}
	for _, tier := range tiers {
		appendTier(tier)
	}
	for _, tracker := range t.All() {
		appendTier([]string{tracker})
	}
	return merged
}

func normalizeTrackerURL(tracker string) string {
	tracker = strings.ToLower(strings.TrimSpace(tracker))
	for _, scheme := range []string{"udp://", "http://", "https://", "ws://", "wss://"} {
		if strings.HasPrefix(tracker, scheme) {
			return tracker
		}
	}
	return ""
}

func ParseTrackerLines(data []byte) []string {
	var trackers []string
	seen := make(map[string]bool)
	for _, line := range strings.Split(string(data), "\n") {
		line = strings.TrimSpace(line)
		if line == "" || strings.HasPrefix(line, "#") {
			continue
		}
		key := normalizeTrackerURL(line)
		if key == "" || seen[key] {
			continue
		}
		seen[key] = true
		trackers = append(trackers, strings.TrimSpace(line))
		if len(trackers) >= maxTrackers {
			break
		}
	}
	return trackers
}
