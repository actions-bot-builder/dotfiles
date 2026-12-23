// Shared watcher command, status and history types.

package watcher

import (
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/types"
)

// SyncHistoryEntry records the outcome of one bisync run.
type SyncHistoryEntry struct {
	// Timestamp is when the sync completed.
	Timestamp time.Time
	Result    SyncResult
	// Source identifies what triggered the sync (e.g. "periodic", "watcher").
	Source string
}

// RemoteStatus holds the computed display state for a single remote.
type RemoteStatus struct {
	PathName          string     `json:"path_name"`
	DisplayText       string     `json:"display_text"`
	IconName          string     `json:"icon_name"`
	IsCriticalError   bool       `json:"is_critical_error"`
	IsWarning         bool       `json:"is_warning"`
	IsSyncing         bool       `json:"is_syncing"`
	IsPaused          bool       `json:"is_paused"`
	HasLockError      bool       `json:"has_lock_error"`
	NeedsResync       bool       `json:"needs_resync"`
	MaxDeleteReached  bool       `json:"max_delete_reached"`
	FreeSpace         int64      `json:"free_space"`
	TotalSpace        int64      `json:"total_space"`
	UsedSpace         int64      `json:"used_space"`
	LastSync          *time.Time `json:"last_sync,omitempty"`
	IsStorageAlert    bool       `json:"is_storage_alert"`
	IsOverdue         bool       `json:"is_overdue"`
	ConsecutiveErrors uint32     `json:"consecutive_errors"`
	Duplicates        []string   `json:"duplicates,omitempty"`
	HasHashWarning    bool       `json:"has_hash_warning"`
	IsMarkerError     bool       `json:"is_marker_error"`
}

type CommandType int

const (
	CmdBisync CommandType = iota
	// CmdAbout queries remote storage quota information.
	CmdAbout
	// CmdLsjson lists recent remote files via rclone lsjson.
	CmdLsjson
)

type QueuedCommand struct {
	CmdType CommandType
	// LocalPath is the local sync root this command targets.
	LocalPath string
	// RemotePath is filled from config when empty.
	RemotePath string
	// Force skips the minimum delay check.
	Force  bool
	Resync bool
	// BypassMaxDelete approves this run's deletions with rclone --force.
	BypassMaxDelete bool
	FromWatcher     bool
	// FromPeer indicates the command came from a LAN peer notification.
	FromPeer bool
	// FromRemoteNotify indicates the command came from a cloud change listener.
	FromRemoteNotify bool
}

func ForRemote(cmdType CommandType, remote *config.RcloneRemoteConfig) QueuedCommand {
	return QueuedCommand{
		CmdType: cmdType, LocalPath: remote.LocalPath, RemotePath: remote.RemotePath,
	}
}

type syncDone struct {
	localPath, rootRemote string
	exitCode              int
	output                string
	crashed, fromWatcher  bool
	fromPeer              bool
	fromRemoteNotify      bool
	markerMissing         bool
	historyFailed         bool
	// skipped marks a command that never started because the remote is paused.
	skipped bool
	// canceled marks a run stopped by user/force-stop or LAN lock loss, not a
	// sync failure.
	canceled bool
}

type aboutResponse struct {
	Free  *int64 `json:"free"`
	Total *int64 `json:"total"`
	Used  *int64 `json:"used"`
}

type aboutDone struct {
	localPath, rootRemote string
	data                  *aboutResponse
}

type lsjsonDone struct {
	localPath, rootRemote string
	files                 []types.FileChange
	// ok reports rclone succeeded, even if no files matched the snapshot window.
	ok bool
}

type snapshotBuilt struct {
	localPath       string
	buildSeq        uint64
	inFlightPending map[string]uint64
	tempPath        string
	err             error
}

// NotificationCallback sends desktop notifications; urgency uses freedesktop
// levels (0=low, 1=normal, 2=critical).
type NotificationCallback func(title, msg string, urgency uint8)
