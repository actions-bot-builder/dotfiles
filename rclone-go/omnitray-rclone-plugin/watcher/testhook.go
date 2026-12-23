// Test hooks for injecting watcher failures and waits.

package watcher

import (
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
)

// SetMenuStatus seeds tray menu state (tests only).
func (w *Watcher) SetMenuStatus(localPath string, st RemoteStatus) {
	w.mu.Lock()
	defer w.mu.Unlock()
	w.state.remoteStatuses[localPath] = st
	rs := w.state.getRemoteState(localPath)
	rs.HasHashWarning = st.HasHashWarning
	rs.IsMarkerError = st.IsMarkerError
	rs.IsPaused = st.IsPaused
	w.publishSnapshotLocked()
}

// SetCommander replaces the rclone executor (tests only).
func (w *Watcher) SetCommander(c Commander) { w.commander = c }

// TestSetStatusDir points status file I/O at dir (tests only).
func (w *Watcher) TestSetStatusDir(dir string) {
	w.Cfg.StatusDir = dir
}

// SetLastOKSync seeds the last-success time (overdue tests).
func (w *Watcher) SetLastOKSync(localPath string, t time.Time) {
	w.withRemoteState(localPath, func(rs *RemoteState) { rs.LastOKSyncTime = t })
}

// TestSimulateSyncSuccess runs the real post-success pipeline (tests only).
func (w *Watcher) TestSimulateSyncSuccess(localPath string) {
	syncCh := make(chan syncDone, 1)
	aboutCh := make(chan aboutDone, 1)
	lsjsonCh := make(chan lsjsonDone, 1)
	buildSeq, inFlight := w.handleSyncSuccess(localPath, "test", false, syncCh, aboutCh, lsjsonCh)
	w.startSnapshotBuild(localPath, buildSeq, inFlight)
	w.onSnapshotBuilt(<-w.snapshotDoneCh)
	w.mu.Lock()
	w.recalculateAllStatuses()
	w.publishSnapshotLocked()
	w.mu.Unlock()
}

func (w *Watcher) TestSetConsecutiveErrors(localPath string, n uint32) {
	w.withRemoteState(localPath, func(rs *RemoteState) { rs.ConsecutiveErrors = n })
	w.emitStatusUpdate()
}

// TestReloadFromStatusDir mimics startup status-file loading for one remote.
func (w *Watcher) TestReloadFromStatusDir(localPath, statusDir string) {
	w.TestSetStatusDir(statusDir)
	pathID := config.GetPathID(localPath)
	w.mu.Lock()
	rs := w.state.getRemoteState(localPath)
	st := w.ReadDiskState(pathID)
	rs.applyDiskState(st)
	w.recalculateAllStatuses()
	w.publishSnapshotLocked()
	w.mu.Unlock()
}

// TestSetOverdueStatus builds overdue display state (icon tests).
func (w *Watcher) TestSetOverdueStatus(localPath string, lastOK time.Time) {
	st := RemoteStatus{
		PathName: config.GetDisplayName(localPath), DisplayText: config.GetDisplayName(localPath) + ": OK",
		LastSync: &lastOK, IsOverdue: true,
	}
	w.SetMenuStatus(localPath, st)
	w.SetLastOKSync(localPath, lastOK)
}
