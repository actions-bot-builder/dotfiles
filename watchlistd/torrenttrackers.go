// Public tracker list cache merged into every added torrent.

package watchlist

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
)

const (
	// Public tracker list merged into new torrents so peer discovery works even
	// when a magnet has no active trackers.
	defaultTrackerListURL = "https://raw.githubusercontent.com/ngosang/trackerslist/master/trackers_best_ip.txt"
	trackerListTTL        = 24 * time.Hour
	trackerListLimit      = 1 << 20
	trackerListFetchLimit = 15 * time.Second
	// Enough to cover a stale cached list without dropping useful entries.
	maxTrackers = 256
)

// fallbackTrackers is used before the first successful download and whenever
// the list cannot be fetched. They are the most stable entries of the same
// public list.
var fallbackTrackers = []string{
	"udp://tracker.opentrackr.org:1337/announce",
	"udp://open.stealth.si:80/announce",
	"udp://tracker.torrent.eu.org:451/announce",
	"udp://exodus.desync.com:6969/announce",
	"udp://tracker.openbittorrent.com:6969/announce",
	"udp://open.demonii.com:1337/announce",
}

type trackerListConfig struct {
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
type trackerList struct {
	cfg trackerListConfig

	mu       watchlistMutex
	trackers []string
	fetched  time.Time
}

func newTrackerList(cfg trackerListConfig) *trackerList {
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
	list := &trackerList{cfg: cfg, trackers: append([]string(nil), fallbackTrackers...)}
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
	return filepath.Join(cacheDir, mymediaDirName, "trackers_best_ip.txt")
}

// loadCache uses a cached download when it is newer than the TTL. A stale
// cache is still applied immediately; start() replaces it afterwards.
func (t *trackerList) loadCache() {
	info, err := os.Stat(t.cfg.CachePath)
	if err != nil {
		return
	}
	data, err := os.ReadFile(t.cfg.CachePath)
	if err != nil {
		return
	}
	trackers := parseTrackerLines(data)
	if len(trackers) == 0 {
		return
	}
	t.mu.Lock()
	t.trackers = trackers
	t.fetched = info.ModTime()
	t.mu.Unlock()
}

func (t *trackerList) stale(now time.Time) bool {
	t.mu.Lock()
	defer t.mu.Unlock()
	return now.Sub(t.fetched) >= trackerListTTL
}

// start refreshes the list in the background when the cache has expired.
func (t *trackerList) start(ctx context.Context) {
	if t.cfg.Disabled || t.cfg.URL == "" {
		return
	}
	if !t.stale(t.cfg.Now()) {
		return
	}
	go func() {
		if err := t.refresh(ctx); err != nil {
			t.cfg.Logger.Debug("torrent trackers: refresh failed", "error", err)
		}
	}()
}

func (t *trackerList) refresh(ctx context.Context) error {
	request, err := http.NewRequestWithContext(ctx, http.MethodGet, t.cfg.URL, nil)
	if err != nil {
		return fmt.Errorf("build tracker list request: %w", err)
	}
	request.Header.Set("User-Agent", "watchlistd")
	response, err := t.cfg.Client.Do(request)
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
	trackers := parseTrackerLines(data)
	if len(trackers) == 0 {
		return fmt.Errorf("the tracker list at %s is empty", t.cfg.URL)
	}

	t.mu.Lock()
	t.trackers = trackers
	t.fetched = t.cfg.Now()
	t.mu.Unlock()

	if err := os.MkdirAll(filepath.Dir(t.cfg.CachePath), 0o750); err != nil {
		t.cfg.Logger.Debug("torrent trackers: cannot create cache directory", "error", err)
		return nil
	}
	if err := omnitray.WriteFileAtomic(t.cfg.CachePath, []byte(strings.Join(trackers, "\n")+"\n"), 0o644); err != nil {
		t.cfg.Logger.Debug("torrent trackers: cannot cache the list", "error", err)
	}
	return nil
}

func (t *trackerList) all() []string {
	t.mu.Lock()
	defer t.mu.Unlock()
	return append([]string(nil), t.trackers...)
}

// merge keeps the torrent's own trackers first and appends the shared list,
// dropping duplicates case-insensitively. An empty tier is dropped because
// anacrolix/torrent treats tiers as failover groups.
func (t *trackerList) merge(tiers [][]string) [][]string {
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
	for _, tracker := range t.all() {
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

func parseTrackerLines(data []byte) []string {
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
