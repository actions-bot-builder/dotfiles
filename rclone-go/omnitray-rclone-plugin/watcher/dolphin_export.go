// Exports watcher state for Dolphin places and badges.

package watcher

import (
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
)

func (w *Watcher) exportDolphinRoots() error {
	w.dolphinRootsMu.Lock()
	defer w.dolphinRootsMu.Unlock()

	w.mu.RLock()
	conflicts := make(map[string][]string)
	for localPath, rs := range w.state.remotes {
		if len(rs.DuplicateFiles) > 0 {
			conflicts[localPath] = cloneStrings(rs.DuplicateFiles)
		}
	}
	w.mu.RUnlock()

	roots := config.BuildDolphinRootsWithState(w.Cfg, conflicts, nil)
	for i := range roots.Roots {
		root := &roots.Roots[i]
		state := w.ReadDiskState(config.GetPathID(root.Path))
		root.PlacesBadge = placesBadge(state)
	}
	return config.WriteDolphinRoots(roots)
}

// The badge stays coarser than the menu status: marker and delete-limit
// failures become error badges here, while the menu gives each its own branch
// and reserves the generic "Failed" state for LastError/auth failures.
func placesBadge(state RemoteDiskState) config.PlacesBadge {
	if state.IsDisabled {
		return config.PlacesBadgePaused
	}
	if state.State == DiskStateSyncing || state.State == DiskStateWaiting {
		return config.PlacesBadgeHold
	}
	if state.LastError != nil || state.IsAuthError || state.IsMarkerError || state.MaxDeleteExceeded {
		return config.PlacesBadgeError
	}
	if state.ErrorCount > 0 {
		return config.PlacesBadgeHold
	}
	return config.PlacesBadgeTracked
}
