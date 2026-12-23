// Tracks paths pending during a sync cycle.

package watcher

import (
	"maps"
	"path/filepath"
	"slices"
	"strings"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/history"
	"github.com/samber/lo"
)

func clonePendingVersions(paths map[string]uint64) map[string]uint64 {
	if len(paths) == 0 {
		return nil
	}
	return maps.Clone(paths)
}

func sortedPendingPaths(paths map[string]uint64) []string {
	if len(paths) == 0 {
		return nil
	}
	return slices.Sorted(maps.Keys(paths))
}

func relativePendingPaths(rootPath, changedPath string) []string {
	root := filepath.Clean(rootPath)
	path := filepath.Clean(changedPath)
	rel, err := filepath.Rel(root, path)
	if err != nil {
		return nil
	}
	rel = filepath.Clean(rel)
	if rel == "." || rel == ".." || strings.HasPrefix(rel, ".."+string(filepath.Separator)) {
		return nil
	}
	rel = filepath.ToSlash(rel)

	// Return only the directly changed path; Dolphin plugin infers ancestor directories.
	return []string{rel}
}

func (w *Watcher) nextPendingVersionLocked() uint64 {
	w.state.nextPendingVersion++
	return w.state.nextPendingVersion
}

func (w *Watcher) restorePendingPathsLocked(localPath string, paths []string) {
	if len(paths) == 0 {
		return
	}
	rs := w.state.getRemoteState(localPath)
	if rs.PendingPaths == nil {
		rs.PendingPaths = make(map[string]uint64, len(paths))
	}
	for _, path := range lo.Without(paths, "") {
		if w.isHistoryPendingPath(localPath, path) {
			continue
		}
		rs.PendingPaths[path] = w.nextPendingVersionLocked()
	}
	if len(rs.PendingPaths) == 0 {
		rs.PendingPaths = nil
	}
}

func (w *Watcher) markPendingPathsLocked(localPath string, paths []string) bool {
	if len(paths) == 0 {
		return false
	}
	rs := w.state.getRemoteState(localPath)
	if rs.PendingPaths == nil {
		rs.PendingPaths = make(map[string]uint64, len(paths))
	}
	version := w.nextPendingVersionLocked()
	changed := false
	for _, path := range lo.Without(paths, "") {
		if w.isHistoryPendingPath(localPath, path) {
			continue
		}
		if _, exists := rs.PendingPaths[path]; !exists {
			changed = true
		}
		rs.PendingPaths[path] = version
	}
	return changed
}

func (w *Watcher) beginPendingSyncLocked(localPath string) {
	rs := w.state.getRemoteState(localPath)
	for path := range rs.PendingPaths {
		if w.isHistoryPendingPath(localPath, path) {
			delete(rs.PendingPaths, path)
		}
	}
	if len(rs.PendingPaths) == 0 {
		rs.PendingPaths = nil
	}
	rs.InFlightPendingPaths = clonePendingVersions(rs.PendingPaths)
	rs.InFlightRemoteHistoryPaths = clonePendingVersions(rs.RemoteHistoryPaths)
}

func (w *Watcher) acknowledgePendingVersionsLocked(localPath string, acknowledged map[string]uint64) {
	rs := w.state.getRemoteState(localPath)
	for path, version := range acknowledged {
		if currentVersion, ok := rs.PendingPaths[path]; ok && currentVersion == version {
			delete(rs.PendingPaths, path)
		}
	}
	if len(rs.PendingPaths) == 0 {
		rs.PendingPaths = nil
	}
}

func (w *Watcher) clearInFlightPendingPathsLocked(localPath string) {
	rs := w.state.getRemoteState(localPath)
	rs.InFlightPendingPaths = nil
	rs.InFlightRemoteHistoryPaths = nil
}

func (w *Watcher) markRemoteHistoryPathLocked(localPath, relativePath string) {
	remote := configForPath(w.Cfg, localPath)
	if remote == nil || !remote.FileHistory.Enabled {
		return
	}
	store := history.NewStore(remote.LocalPath, remote.FileHistory.Directory)
	if store.ValidateRelativePath(relativePath) != nil {
		return
	}
	rs := w.state.getRemoteState(localPath)
	if rs.RemoteHistoryPaths == nil {
		rs.RemoteHistoryPaths = make(map[string]uint64)
	}
	rs.RemoteHistoryPaths[relativePath] = w.nextPendingVersionLocked()
}

func (w *Watcher) acknowledgeRemoteHistoryPathsLocked(localPath string, acknowledged map[string]uint64) {
	rs := w.state.getRemoteState(localPath)
	for path, version := range acknowledged {
		if current, ok := rs.RemoteHistoryPaths[path]; ok && current == version {
			delete(rs.RemoteHistoryPaths, path)
		}
	}
	if len(rs.RemoteHistoryPaths) == 0 {
		rs.RemoteHistoryPaths = nil
	}
}

func (w *Watcher) isHistoryPendingPath(localPath, relativePath string) bool {
	remote := configForPath(w.Cfg, localPath)
	return remote != nil && remote.FileHistory.Enabled && history.NewStore(remote.LocalPath, remote.FileHistory.Directory).IsInternalRelativePath(relativePath)
}
