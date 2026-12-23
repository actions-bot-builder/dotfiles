// Persists and compares remote disk state snapshots.

package watcher

import (
	"path/filepath"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
)

// DiskSyncState represents the persisted execution state of a remote.
type DiskSyncState string

const (
	DiskStateIdle    DiskSyncState = "idle"
	DiskStateSyncing DiskSyncState = "syncing"
	DiskStateWaiting DiskSyncState = "waiting"
)

type RemoteDiskState struct {
	State             DiskSyncState `json:"state"`
	PID               int           `json:"pid,omitempty"`
	LastSuccess       *time.Time    `json:"last_success,omitempty"`
	LastError         *time.Time    `json:"last_error,omitempty"`
	ErrorCount        uint32        `json:"error_count,omitempty"`
	ErrorLog          string        `json:"error_log,omitempty"`
	LockPath          string        `json:"lock_path,omitempty"`
	MaxDeleteExceeded bool          `json:"max_delete_exceeded,omitempty"`
	IsDisabled        bool          `json:"is_disabled,omitempty"`
	IsAuthError       bool          `json:"is_auth_error,omitempty"`
	IsMarkerError     bool          `json:"is_marker_error,omitempty"`
	SyncStartTime     *time.Time    `json:"sync_start_time,omitempty"`
}

func (w *Watcher) ReadDiskState(pathID string) RemoteDiskState {
	if w.Cfg.StatusDir == "" {
		return RemoteDiskState{}
	}
	var st RemoteDiskState
	_ = omnitray.ReadJSONFile(filepath.Join(w.Cfg.StatusDir, pathID+".json"), &st)
	return st
}

func (w *Watcher) writeDiskState(pathID string, st RemoteDiskState) {
	if w.Cfg.StatusDir == "" {
		return
	}
	_ = omnitray.WriteJSONFile(filepath.Join(w.Cfg.StatusDir, pathID+".json"), st, 0o644)
}

// applyDiskState copies a persisted disk state onto the live remote state. A
// persisted failure proves at least one attempt even when no count was written.
func (rs *RemoteState) applyDiskState(st RemoteDiskState) {
	if st.LastSuccess != nil {
		rs.LastOKSyncTime = *st.LastSuccess
	}
	if st.LastError != nil {
		rs.LastAttemptTime = *st.LastError
		rs.ConsecutiveErrors = max(st.ErrorCount, 1)
	}
	rs.IsMarkerError = st.IsMarkerError
}

func (w *Watcher) mutateDiskState(localPath string, mutate func(*RemoteDiskState)) {
	w.diskStateMu.Lock()
	defer w.diskStateMu.Unlock()

	pathID := config.GetPathID(localPath)
	st := w.ReadDiskState(pathID)
	mutate(&st)
	w.writeDiskState(pathID, st)
}
