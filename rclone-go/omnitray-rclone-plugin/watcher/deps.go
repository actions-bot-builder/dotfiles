// Interfaces the watcher depends on and their options.

package watcher

import (
	"context"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/types"
)

// Commander executes rclone subprocesses and returns their output.
type Commander interface {
	RunRclone(ctx context.Context, exe string, args []string, opts ExecutionOptions) (string, int, error)
}

type ExecutionOptions struct {
	// MaxOutputBuffer caps retained bytes of combined stdout/stderr.
	MaxOutputBuffer int
	// StdoutOnlyOnSuccess keeps diagnostics out of machine-readable results.
	StdoutOnlyOnSuccess bool
	// OnStart is called with the process PID right after spawn.
	OnStart func(pid int)
	// LogFilePath, if set, receives subprocess stdout/stderr streamed live.
	LogFilePath string
	// OnOutputLine gets each complete line as produced on stdout. Called from
	// the output writer, so it must handle concurrent stdout/stderr callbacks.
	OnOutputLine func(line string)
	// OnErrorLine gets each complete line as produced on stderr. rclone sends
	// its log output (including change notifications) to stderr, so streaming
	// commands that read logs need this instead of OnOutputLine.
	OnErrorLine func(line string)
}

// Notifier sends desktop notifications on sync events.
type Notifier interface {
	Notify(title, msg string, urgency uint8)
}

type HistoryProvider interface {
	GetHistory(localPath string) []SyncHistoryEntry
	LogResult(localPath string, result SyncResult, source, details string)
}

// LsjsonCache persists lsjson/about results across restarts to avoid redundant network calls.
type LsjsonCache interface {
	LoadLsjson(localPath string) []types.FileChange
	SaveLsjson(localPath string, files []types.FileChange)
	LoadAbout(localPath string) *aboutCacheEntry
	SaveAbout(localPath string, entry *aboutCacheEntry)
}

// SyncLocker coordinates distributed locks for remotes.
type SyncLocker interface {
	// cancelSync cancels this acquisition's context if ownership is lost.
	AcquireLock(ctx context.Context, remotePath string, cancelSync context.CancelFunc) error
	ReleaseLock(remotePath string)
}
