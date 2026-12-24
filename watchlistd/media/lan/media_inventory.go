// Remote peer inventories: what each host says it has, and revision folding.

package lan

import (
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json/v2"
	"io/fs"
	"maps"
	"os"
	"path/filepath"
	"slices"
	"strings"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

type remoteInventory struct {
	info  fs.FileInfo
	Hosts map[string][]string
	key   string
}

var remoteInventoryCache struct {
	core.WatchlistMutex
	dir   string
	value remoteInventory
}

// Exports are atomically renamed into availability/, so its mtime changes
// whenever a snapshot is added, replaced or removed.
func RemoteAvailability(baseDir string) remoteInventory {
	dir := GetAvailabilityDir(baseDir)
	remoteInventoryCache.Lock()
	defer remoteInventoryCache.Unlock()
	info, err := os.Stat(dir)
	if err != nil {
		remoteInventoryCache.value = remoteInventory{}
		return remoteInventory{}
	}
	cached := remoteInventoryCache.value
	if remoteInventoryCache.dir == dir && cached.info != nil && os.SameFile(info, cached.info) &&
		info.ModTime().Equal(cached.info.ModTime()) {
		return cached
	}

	entries, err := os.ReadDir(dir)
	if err != nil {
		return remoteInventory{}
	}
	localHost, _ := os.Hostname()
	byItem := make(map[string]map[string]string)
	for _, entry := range entries {
		if entry.IsDir() || !strings.HasSuffix(entry.Name(), ".json") {
			continue
		}
		data, err := os.ReadFile(filepath.Join(dir, entry.Name()))
		if err != nil {
			continue
		}
		var snapshot LocalAvailabilitySnapshot
		if json.Unmarshal(data, &snapshot) != nil {
			continue
		}
		host := strings.TrimSpace(snapshot.Hostname)
		if host == "" || strings.EqualFold(host, localHost) {
			continue
		}
		for _, show := range snapshot.Shows {
			id := core.CleanID(show.ID)
			if id != "" {
				if byItem[id] == nil {
					byItem[id] = make(map[string]string)
				}
				key := strings.ToLower(host)
				if _, exists := byItem[id][key]; !exists {
					byItem[id][key] = host
				}
			}
		}
	}
	inventory := remoteInventory{info: info, Hosts: make(map[string][]string, len(byItem))}
	for id, hosts := range byItem {
		for _, host := range slices.Sorted(maps.Keys(hosts)) {
			inventory.Hosts[id] = append(inventory.Hosts[id], hosts[host])
		}
	}
	if len(inventory.Hosts) > 0 {
		data, _ := json.Marshal(inventory.Hosts, json.Deterministic(true))
		hash := sha256.Sum256(data)
		inventory.key = hex.EncodeToString(hash[:])
	}
	remoteInventoryCache.dir = dir
	remoteInventoryCache.value = inventory
	return inventory
}

func (inventory remoteInventory) Revision(state string) string {
	if inventory.key == "" || state == "" {
		return state
	}
	return state + "." + inventory.key
}

// canonicalMediaPath compares only absolute paths. A path from another
// machine may not exist here; keep its clean spelling for comparison.
func canonicalMediaPath(path string) string {
	path = core.ExpandHome(strings.TrimSpace(path))
	if !filepath.IsAbs(path) {
		return ""
	}
	if resolved, err := filepath.EvalSymlinks(path); err == nil {
		return resolved
	}
	return filepath.Clean(path)
}

func UntrackedMedia(ctx context.Context, baseDir string) ([]watchlistapi.UntrackedMediaEntry, error) {
	cfg, _ := core.ReadMymediaConfigIfPresent(baseDir)
	coveredPaths, titles := trackedMediaClaims(baseDir, cfg)
	matches := func(name core.PreparedName) bool {
		return slices.ContainsFunc(titles, name.Matches)
	}

	result := make([]watchlistapi.UntrackedMediaEntry, 0)
	seen := make(map[string]struct{})
	for _, markedRoot := range loadMarkedFolders(baseDir) {
		root := canonicalMediaPath(markedRoot)
		if root == "" {
			continue
		}
		entries, err := os.ReadDir(root)
		if err != nil {
			continue
		}
		for _, entry := range entries {
			if err := ctx.Err(); err != nil {
				return nil, err
			}
			name := entry.Name()
			if strings.HasPrefix(name, ".") {
				continue
			}
			path := canonicalMediaPath(filepath.Join(root, name))
			// Do not let a symlink advertise paths outside the marked roots.
			if !PathWithin(root, path) || path == root {
				continue
			}
			if _, ok := seen[path]; ok {
				continue
			}
			seen[path] = struct{}{}
			untracked, err := pathIsUntrackedMedia(ctx, root, path, name, coveredPaths, matches)
			if err != nil {
				return nil, err
			}
			if untracked == nil {
				continue
			}
			result = append(result, *untracked)
		}
	}
	return result, nil
}

// trackedMediaClaims is what the library already accounts for: the paths it
// points at, and the titles that must not be listed as untracked a second time.
func trackedMediaClaims(baseDir string, cfg core.MymediaConfig) (map[string]struct{}, []core.PreparedTitle) {
	coveredPaths := make(map[string]struct{})
	cover := func(path string) {
		if path = canonicalMediaPath(path); path != "" {
			coveredPaths[path] = struct{}{}
		}
	}
	for _, path := range cfg.UntrackedIgnoredFolders {
		cover(path)
	}

	paths := LocalPathsFor(baseDir)
	var titles []core.PreparedTitle
	for _, item := range storage.LoadItemsMetadata() {
		cover(paths[core.CleanID(item.ID)])
		if item.LastWatchedPath != nil {
			cover(*item.LastWatchedPath)
		}
		if core.IsReadingType(item.Type) {
			// A book claims its folder by path only: a folder of the same name
			// may be an unrelated anime.
			continue
		}
		titles = append(titles, core.PrepareTitle(item.Title))
	}
	return coveredPaths, titles
}

// pathIsUntrackedMedia returns the entry for a path nothing tracks, and nil for
// one that is covered, not media, or a title the library already knows. A folder
// counts when no tracked title matches its own name or anything inside it.
func pathIsUntrackedMedia(ctx context.Context, root, path, name string,
	coveredPaths map[string]struct{}, matches func(core.PreparedName) bool) (*watchlistapi.UntrackedMediaEntry, error) {
	if coveredBy(path, coveredPaths) {
		return nil, nil
	}
	info, err := os.Stat(path)
	if err != nil {
		return nil, nil
	}
	if info.IsDir() {
		dir, err := core.IndexMediaDir(ctx, path, 0)
		if err != nil {
			return nil, err
		}
		if matches(core.PrepareName(name)) || dirMatchesTrackedTitle(dir, matches) {
			return nil, nil
		}
	} else if !info.Mode().IsRegular() || !core.IsMediaFileName(name) ||
		strings.HasSuffix(strings.ToLower(name), core.IncompleteDownloadSuffix) ||
		matches(core.PrepareName(strings.TrimSuffix(name, filepath.Ext(name)))) {
		return nil, nil
	}
	return &watchlistapi.UntrackedMediaEntry{
		Path:   path,
		Name:   name,
		Root:   root,
		IsFile: !info.IsDir(),
	}, nil
}

// A folder is tracked when a title matches its name, any file inside it, or any
// folder below it.
func dirMatchesTrackedTitle(dir core.IndexedMediaDir, matches func(core.PreparedName) bool) bool {
	if matches(dir.NamePrepared) || slices.ContainsFunc(dir.MediaNames, matches) {
		return true
	}
	return slices.ContainsFunc(dir.Subdirs, func(sub core.IndexedMediaDir) bool {
		return dirMatchesTrackedTitle(sub, matches)
	})
}

func coveredBy(path string, coveredPaths map[string]struct{}) bool {
	for candidate := range coveredPaths {
		if PathWithin(path, candidate) {
			return true
		}
	}
	return false
}
