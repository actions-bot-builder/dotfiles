// Resolves each item's local media path from the host's config.

package watchlist

import (
	"context"
	"crypto/sha256"
	"encoding/hex"
	"fmt"
	"log/slog"
	"maps"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync"
	"time"
)

// localPathCacheTTL limits repeated scans of marked folders when mymedia polls
// /api/items after revision changes.
const localPathCacheTTL = 5 * time.Minute

const (
	localPathScanTimeout = 30 * time.Second
	localPathScanWait    = 2 * time.Second
)

type localPathIndexEntry struct {
	loadedAt time.Time
	marker   string
	paths    map[string]string
}

type localPathScan struct {
	marker string
	ready  chan struct{}
	paths  map[string]string
}

var (
	localPathCacheMu    watchlistMutex
	localPathCache      = map[string]localPathIndexEntry{}
	localPathScans      = map[string]*localPathScan{}
	localPathGeneration uint64
	localPathScanWG     sync.WaitGroup
)

// localPathsFor returns the local media path of every item that has one on this
// host, keyed by lowercase item id. The result is shared, so callers must not
// modify it.
func localPathsFor(baseDir string) map[string]string {
	if strings.TrimSpace(baseDir) == "" {
		baseDir = getBaseDir()
	}
	marker := localPathConfigMarker(baseDir)
	localPathCacheMu.Lock()
	if entry, ok := localPathCache[baseDir]; ok && entry.marker == marker &&
		time.Since(entry.loadedAt) < localPathCacheTTL {
		localPathCacheMu.Unlock()
		return entry.paths
	}
	if scan := localPathScans[baseDir]; scan != nil {
		paths := cachedLocalPaths(localPathCache[baseDir], marker)
		localPathCacheMu.Unlock()
		if paths != nil {
			return paths
		}
		if scan.marker != marker {
			return nil
		}
		return waitForLocalPathScan(scan)
	}
	scan := &localPathScan{marker: marker, ready: make(chan struct{})}
	localPathScans[baseDir] = scan
	generation := localPathGeneration
	paths := cachedLocalPaths(localPathCache[baseDir], marker)
	localPathScanWG.Add(1)
	localPathCacheMu.Unlock()

	ctx, cancel := context.WithTimeout(context.Background(), localPathScanTimeout)
	go refreshLocalPaths(ctx, cancel, baseDir, scan, generation)
	if paths != nil {
		return paths
	}
	return waitForLocalPathScan(scan)
}

func cachedLocalPaths(entry localPathIndexEntry, marker string) map[string]string {
	if entry.marker == marker {
		return entry.paths
	}
	return nil
}

func waitForLocalPathScan(scan *localPathScan) map[string]string {
	timer := time.NewTimer(localPathScanWait)
	defer timer.Stop()
	select {
	case <-scan.ready:
		return scan.paths
	case <-timer.C:
		return nil
	}
}

func refreshLocalPaths(ctx context.Context, cancel context.CancelFunc, baseDir string,
	scan *localPathScan, generation uint64,
) {
	defer localPathScanWG.Done()
	defer cancel()
	shows, err := collectLocalAvailability(ctx, baseDir)
	paths := make(map[string]string, len(shows))
	if err == nil {
		for _, show := range shows {
			if path := strings.TrimSpace(show.LocalPath); path != "" {
				paths[strings.ToLower(show.ID)] = path
			}
		}
	}
	currentMarker := ""
	if err == nil {
		// os.Stat has no context-aware variant. This checks only fixed config
		// metadata paths; the potentially slow media walk above uses ctx.
		currentMarker = localPathConfigMarker(baseDir) //nolint:contextcheck // os.Stat cannot accept ctx; the slow media walk above is bounded by ctx.
	}
	localPathCacheMu.Lock()
	if err != nil {
		slog.Warn("Watchlist: failed to resolve local media paths", "error", err)
	} else if generation == localPathGeneration && currentMarker == scan.marker {
		localPathCache[baseDir] = localPathIndexEntry{loadedAt: time.Now(), marker: scan.marker, paths: paths}
	}
	scan.paths = cachedLocalPaths(localPathCache[baseDir], scan.marker)
	if localPathScans[baseDir] == scan {
		delete(localPathScans, baseDir)
	}
	close(scan.ready)
	localPathCacheMu.Unlock()
}

func waitForLocalPathScans() {
	localPathScanWG.Wait()
}

// localPathConfigMarker changes when the marked folders or the books directory
// configuration changes, so re-scanning does not wait for the TTL after the user
// marks a new folder.
func localPathConfigMarker(baseDir string) string {
	marker := ""
	for _, name := range []string{markedFoldersFilename, mymediaConfigFilename} {
		path := filepath.Join(baseDir, name)
		info, err := os.Stat(path)
		if err != nil {
			marker += name + ":missing;"
			continue
		}
		marker += fmt.Sprintf("%s:%d:%d;", name, info.Size(), info.ModTime().UnixNano())
	}
	// An add, delete or rename changes which local file an item matches, and the
	// signature picks that up immediately instead of waiting for the TTL. The
	// whole revision cannot be used here: it changes on every playback progress
	// tick, which turned each of those into a full rescan of every marked folder.
	marker += "state:" + localPathStateSignature() + ";"
	return marker
}

// localPathStateSignature hashes only the item fields availability matching
// reads: identity, the title that matches a path, the type that picks the
// matcher, and the creator a book path is matched with.
func localPathStateSignature() string {
	hash := sha256.New()
	var buf []byte
	_ = viewEventState(func(state WatchlistState, _ string) {
		for _, id := range slices.Sorted(maps.Keys(state.Items)) {
			item := state.Items[id]
			buf = appendString(buf[:0], item.ID)
			buf = appendString(buf, item.Title)
			buf = appendString(buf, string(item.Type))
			buf = appendOptionalString(buf, item.Creator)
			_, _ = hash.Write(buf)
		}
	})
	return hex.EncodeToString(hash.Sum(nil))
}

func enrichLocalPaths(items []MediaItem) {
	if len(items) == 0 {
		return
	}
	paths := localPathsFor(getBaseDir())
	if len(paths) == 0 {
		return
	}
	for i := range items {
		items[i].LocalPath = paths[strings.ToLower(items[i].ID)]
	}
}

// invalidateLocalPathCache forgets the inventory, so the next listing rescans
// the disk. Tests that mark folders mid-run call it; the revision marker in
// localPathConfigMarker already invalidates the cache in production.
func invalidateLocalPathCache() {
	localPathCacheMu.Lock()
	localPathGeneration++
	localPathCache = map[string]localPathIndexEntry{}
	localPathCacheMu.Unlock()
}

func pruneExpiredLocalPathCache() {
	localPathCacheMu.Lock()
	for baseDir, entry := range localPathCache {
		if time.Since(entry.loadedAt) >= localPathCacheTTL {
			delete(localPathCache, baseDir)
		}
	}
	localPathCacheMu.Unlock()
}
