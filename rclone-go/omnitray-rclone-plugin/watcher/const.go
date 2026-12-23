// Watcher constants, hostname and ignored directory rules.

package watcher

import (
	"os"
	"path/filepath"
	"regexp"
	"sync"
	"time"
)

const (
	MaxAuthReinvocations    = 10
	AuthRetryBaseDelaySecs  = 60
	MarkerCheckMaxRetries   = 10
	MaxOutputBuffer         = 32 * 1024
	MaxWatchDepth           = 20
	GracefulShutdownTimeout = 300 * time.Second
	StartupBisyncStagger    = 5 * time.Second
	MarkerCheckRetryDelay   = 10 * time.Second

	// RemoteChangeDebounceQuiet is the quiet period used to coalesce a burst of
	// cloud change events into one bisync.
	RemoteChangeDebounceQuiet = 10 * time.Second
	// RemoteChangeDebounceMaxWait bounds how long a continuous cloud change
	// burst can defer a bisync.
	RemoteChangeDebounceMaxWait = 45 * time.Second
	ChangeNotifyInitialBackoff  = 5 * time.Second
	ChangeNotifyMaxBackoff      = 5 * time.Minute
	// ChangeNotifyRateLimitBackoff is the minimum wait after HTTP 429.
	ChangeNotifyRateLimitBackoff = 5 * time.Minute
	// ChangeNotifyStableRun resets the restart backoff once a listener has run
	// this long without dying.
	ChangeNotifyStableRun = time.Minute

	syncSourceWatcher = "WATCHER"
	syncSourceRemote  = "REMOTE"

	rcloneCmdBisync       = "bisync"
	rcloneCmdCopy         = "copy"
	rcloneCmdLsjson       = "lsjson"
	rcloneCmdAbout        = "about"
	rcloneCmdTest         = "test"
	rcloneCmdChangeNotify = "changenotify"

	rcloneFlagConfig             = "--config"
	rcloneFlagCreateEmptySrcDirs = "--create-empty-src-dirs"
	rcloneFlagCompare            = "--compare"
	rcloneFlagResilient          = "--resilient"
	rcloneFlagRecover            = "--recover"
	rcloneFlagVerbose            = "-v"
	rcloneFlagDriveSkipGdocs     = "--drive-skip-gdocs"
	rcloneFlagFixCase            = "--fix-case"
	rcloneFlagModifyWindow       = "--modify-window"
	rcloneFlagMaxDelete          = "--max-delete"
	rcloneFlagMaxLock            = "--max-lock"
	rcloneFlagResync             = "--resync"
	rcloneFlagResyncMode         = "--resync-mode"
	rcloneFlagForce              = "--force"
	rcloneFlagBackupDir1         = "--backup-dir1"
	rcloneFlagBackupDir2         = "--backup-dir2"
	rcloneFlagNoTraverse         = "--no-traverse"
	rcloneFlagFilesFrom          = "--files-from"
	rcloneFlagRecursive          = "--recursive"
	rcloneFlagFastList           = "--fast-list"
	rcloneFlagBufferSize         = "--buffer-size"
	rcloneFlagCheckers           = "--checkers"
	rcloneFlagMultiThreadStreams = "--multi-thread-streams"
	rcloneFlagTransfers          = "--transfers"
	rcloneFlagUseMmap            = "--use-mmap"
	rcloneFlagExclude            = "--exclude"
	rcloneFlagExcludeFrom        = "--exclude-from"
	rcloneFlagExcludeIfPresent   = "--exclude-if-present"
)

// RemoteListingTimeout bounds the single recursive listing that answers every
// pending path of one history capture.
const RemoteListingTimeout = 5 * time.Minute

var ignoredDirs = map[string]bool{
	".git": true, "node_modules": true, ".venv": true, "venv": true,
	"__pycache__": true, ".cache": true, ".tox": true, ".mypy_cache": true,
	".pytest_cache": true, ".next": true, ".nuxt": true, "dist": true, "vendor": true,
}

var (
	lockFileRE            = regexp.MustCompile(`prior lock file found: (\S+)`)
	ansiEscapeRE          = regexp.MustCompile(`\x1B\[[0-9;]*[a-zA-Z]`)
	rcloneConfigSectionRE = regexp.MustCompile(`(?m)^\[([^\]]+)\]$`)
	// deletionRE matches rclone deletion notices incl. the optional date/time
	// and level prefix, e.g. "2026/09/28 21:22:06 INFO  : path/file.txt: Deleted".
	// The prefix must be consumed explicitly or the non-greedy path group would
	// capture the timestamp and level as part of the path.
	deletionRE = regexp.MustCompile(`(?m)^(?:(?:\d{4}/\d{2}/\d{2}[ T])?\d{2}:\d{2}:\d{2}(?:\.\d+)?[ \t]+)?(?:DEBUG|INFO|NOTICE|WARNING|ERROR)[ \t]*:[ \t]*(.+?):[ \t]+Deleted[ \t]*\r?$`)
	// rcloneLogPrefixRE strips rclone's date/time+level log prefix; used to
	// repair deletion history written by older versions as whole log lines.
	rcloneLogPrefixRE = regexp.MustCompile(`^(?:(?:\d{4}/\d{2}/\d{2}[ T])?\d{2}:\d{2}:\d{2}(?:\.\d+)?[ \t]+)?(?:DEBUG|INFO|NOTICE|WARNING|ERROR)[ \t]*:[ \t]+`)
	duplicateRE       = regexp.MustCompile(`(?m)NOTICE:\s+(.*?):\s+Duplicate object found in source`)
	// changeNotifyLineRE matches the per-change lines printed by
	// `rclone test changenotify`, e.g. `NOTICE: "dir/file.txt": object`,
	// after rclone's optional date/level prefix.
	changeNotifyLineRE = regexp.MustCompile(`NOTICE[ \t]*:[ \t]*("(?:[^"\\]|\\.)*")[ \t]*:`)
	// changeNotifyAuthErrorRE matches OAuth failures that no restart can fix.
	changeNotifyAuthErrorRE = regexp.MustCompile(`(?i)invalid_grant|token (?:has )?expired|failed to refresh token|oauth2: cannot fetch token|401 (?:Unauthorized|unauthorized)`)
	// changeNotifyRateLimitRE matches backend throttling; back off harder.
	changeNotifyRateLimitRE = regexp.MustCompile(`(?i)429|too many requests|rate ?limit`)
	// changeNotifyUnsupportedRE matches backends without ChangeNotify support;
	// restarting those forever would just spam the log and the API.
	changeNotifyUnsupportedRE = regexp.MustCompile(`(?i)poll-interval is not supported by this remote`)
	hashWarningRE             = regexp.MustCompile(`WARNING: hash unexpectedly blank despite Fs support`)

	hostnameCache     string
	hostnameCacheOnce sync.Once
)

func getHostname() string {
	hostnameCacheOnce.Do(func() {
		h, _ := os.Hostname()
		hostnameCache = h
	})
	return hostnameCache
}

func isIgnoredDirName(path string) bool {
	return ignoredDirs[filepath.Base(path)]
}
