package watcher

import (
	"context"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/internal/testutil"
	"github.com/stretchr/testify/require"
)

// argsCaptureCommander records the argument list of every rclone invocation and
// reports a successful bisync. It is the mock boundary for the real rclone CLI,
// so tests assert on the command contract (flags passed to rclone) rather than
// on watcher internals.
type argsCaptureCommander struct {
	mu      sync.Mutex
	bisyncs [][]string
}

func (c *argsCaptureCommander) RunRclone(_ context.Context, _ string, args []string, _ ExecutionOptions) (string, int, error) {
	if isSubcommand(args, rcloneCmdLsjson) {
		// Marker check must succeed for bisync to start.
		return fileStatJSON, 0, nil
	}
	if isSubcommand(args, rcloneCmdBisync) {
		c.mu.Lock()
		c.bisyncs = append(c.bisyncs, append([]string(nil), args...))
		c.mu.Unlock()
	}
	return "", 0, nil
}

func (c *argsCaptureCommander) bisyncArgs() [][]string {
	c.mu.Lock()
	defer c.mu.Unlock()
	return append([][]string(nil), c.bisyncs...)
}

// releaseObserverLocker records the cancellation state at ReleaseLock so tests
// can prove the heartbeat loop is stopped before the lock is handed back.
type releaseObserverLocker struct {
	acquired chan context.Context
	released chan error
}

func (l *releaseObserverLocker) AcquireLock(ctx context.Context, _ string, _ context.CancelFunc) error {
	l.acquired <- ctx
	return nil
}

func (l *releaseObserverLocker) ReleaseLock(_ string) {
	ctx := <-l.acquired
	l.released <- ctx.Err()
}

func isolateXDGDirs(t *testing.T) {
	t.Helper()
	root := t.TempDir()
	t.Setenv("XDG_CACHE_HOME", filepath.Join(root, "cache"))
	t.Setenv("XDG_DATA_HOME", filepath.Join(root, "data"))
	t.Setenv("XDG_CONFIG_HOME", filepath.Join(root, "config"))
}

func TestWatcherSuccessNeverDeadlocksWhenTriggerQueueIsFull(t *testing.T) {
	isolateXDGDirs(t)
	tmp := t.TempDir()
	statusDir := filepath.Join(tmp, "status")
	marker := config.DefaultMarkerFileName
	cfg := makeCfgWithRemote(t, tmp, statusDir, &marker)
	testutil.MustWriteFile(t, filepath.Join(tmp, marker), []byte(""))

	w, _ := New(cfg, make(chan struct{}, 10))

	// Saturate the trigger queue, exactly like a burst of fsnotify events plus
	// scheduled about/lsjson commands would. The success handler runs on the
	// event loop that owns the queue, so a blocking enqueue here would wedge
	// the watcher permanently.
	for len(w.TriggerCh) < cap(w.TriggerCh) {
		w.TriggerCh <- QueuedCommand{CmdType: CmdAbout, LocalPath: tmp}
	}

	done := make(chan struct{})
	go func() {
		defer close(done)
		syncDoneCh := make(chan syncDone, 1)
		aboutDoneCh := make(chan aboutDone, 1)
		lsjsonDoneCh := make(chan lsjsonDone, 1)
		w.handleSyncSuccess(tmp, syncSourceWatcher, false, syncDoneCh, aboutDoneCh, lsjsonDoneCh)
		_ = w.GetAllStatuses()
	}()

	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("success handling blocked on a full trigger queue; the watcher event loop would deadlock")
	}

	history := w.GetSyncHistory(tmp)
	require.NotEmpty(t, history, "a full trigger queue must not abort the success bookkeeping")
	require.Equal(t, SyncSuccess, history[0].Result)
}

func TestQueueCommandNeverBlocksWhenWatcherQueueIsFull(t *testing.T) {
	w, _ := New(&config.AppConfig{RcloneWatcher: config.RcloneWatcherConfig{Enabled: true}}, make(chan struct{}, 1))
	for len(w.TriggerCh) < cap(w.TriggerCh) {
		w.TriggerCh <- QueuedCommand{CmdType: CmdAbout, LocalPath: "/tmp/full"}
	}

	queued := make(chan bool, 1)
	go func() {
		queued <- w.QueueCommand(QueuedCommand{CmdType: CmdBisync, LocalPath: "/tmp/full", Force: true})
	}()

	select {
	case accepted := <-queued:
		require.False(t, accepted, "a command that cannot be queued must be reported as such")
	case <-time.After(time.Second):
		t.Fatal("QueueCommand blocked on a full queue; tray actions would freeze")
	}

	// The legacy helpers must be non-blocking for the same reason.
	for name, trigger := range map[string]func(){
		"TriggerSync":          func() { w.TriggerSync("/tmp/full") },
		"TriggerPeerSync":      func() { w.TriggerPeerSync("/tmp/full") },
		"TriggerInitialResync": func() { w.TriggerInitialResync("/tmp/full") },
	} {
		returned := make(chan struct{})
		go func(fn func()) {
			fn()
			close(returned)
		}(trigger)
		select {
		case <-returned:
		case <-time.After(time.Second):
			t.Fatalf("%s blocked on a full queue", name)
		}
	}
}

func TestSetPausedDoesNotHangWhenEventLoopIsGone(t *testing.T) {
	originalTimeout := controlApplyTimeout
	controlApplyTimeout = 100 * time.Millisecond
	t.Cleanup(func() { controlApplyTimeout = originalTimeout })

	tmp := t.TempDir()
	statusDir := filepath.Join(tmp, "status")
	cfg := makeCfgWithRemote(t, tmp, statusDir, nil)
	w, _ := New(cfg, make(chan struct{}, 1))

	// Pretend the watcher is running, but never start the event loop: this is
	// what a caller sees while the loop is shutting down.
	w.mu.Lock()
	w.state.running = true
	w.publishSnapshotLocked()
	w.mu.Unlock()
	for len(w.controlCh) < cap(w.controlCh) {
		w.controlCh <- watcherControl{}
	}

	returned := make(chan struct{})
	go func() {
		w.SetPaused(tmp, true)
		close(returned)
	}()

	select {
	case <-returned:
	case <-time.After(2 * time.Second):
		t.Fatal("SetPaused hung waiting for an event loop that is not consuming control messages")
	}

	// The fallback path still persists the pause marker so the state is not
	// silently lost.
	require.Eventually(t, func() bool {
		return w.ReadDiskState(config.GetPathID(tmp)).IsDisabled
	}, time.Second, 20*time.Millisecond)
}

func TestQueuedForcedCommandKeepsResyncIntent(t *testing.T) {
	isolateXDGDirs(t)
	tmp := t.TempDir()
	statusDir := filepath.Join(tmp, "status")
	marker := config.DefaultMarkerFileName
	cfg := makeCfgWithRemote(t, tmp, statusDir, &marker)
	testutil.MustWriteFile(t, filepath.Join(tmp, marker), []byte(""))

	w, _ := New(cfg, make(chan struct{}, 10))
	commander := &argsCaptureCommander{}
	w.SetCommander(commander)

	syncDoneCh := make(chan syncDone, 10)
	aboutDoneCh := make(chan aboutDone, 10)
	lsjsonDoneCh := make(chan lsjsonDone, 10)

	// Another command is already running for the same root remote, so both
	// requests below are queued instead of starting immediately.
	rootRemote := config.GetRootRemote("test:sync/")
	w.mu.Lock()
	w.state.activeCommands[rootRemote] = CmdBisync
	w.mu.Unlock()

	w.enqueueCommand(QueuedCommand{
		CmdType: CmdBisync, LocalPath: tmp, RemotePath: "test:sync/", Force: true,
	}, syncDoneCh, aboutDoneCh, lsjsonDoneCh)
	w.enqueueCommand(QueuedCommand{
		CmdType: CmdBisync, LocalPath: tmp, RemotePath: "test:sync/", Force: true, Resync: true,
	}, syncDoneCh, aboutDoneCh, lsjsonDoneCh)

	// The queued commands must have been merged rather than the second one
	// being dropped, which would report a resync that never happened.
	w.processNextCommand(rootRemote, syncDoneCh, aboutDoneCh, lsjsonDoneCh)

	require.Eventually(t, func() bool {
		return len(commander.bisyncArgs()) == 1
	}, 2*time.Second, 20*time.Millisecond, "expected exactly one merged bisync to start")

	args := strings.Join(commander.bisyncArgs()[0], " ")
	require.Contains(t, args, rcloneFlagResync, "the queued resync request must survive deduplication")
	require.Contains(t, args, rcloneFlagResyncMode+" newer")
}

func TestCrashedSyncIsRecordedAsFailure(t *testing.T) {
	isolateXDGDirs(t)
	tmp := t.TempDir()
	statusDir := filepath.Join(tmp, "status")
	cfg := makeCfgWithRemote(t, tmp, statusDir, nil)
	cfg.RcloneWatcher.LockErrorThreshold = 1

	w, _ := New(cfg, make(chan struct{}, 10))
	syncDoneCh := make(chan syncDone, 1)
	aboutDoneCh := make(chan aboutDone, 1)
	lsjsonDoneCh := make(chan lsjsonDone, 1)
	w.onSyncFinished(syncDone{
		localPath: tmp, rootRemote: config.GetRootRemote("test:sync/"),
		exitCode: -1, output: "signal: killed", crashed: true,
	}, syncDoneCh, aboutDoneCh, lsjsonDoneCh)

	history := w.GetSyncHistory(tmp)
	require.NotEmpty(t, history)
	require.Equal(t, SyncProcessCrash, history[0].Result, "a killed bisync must be visible in sync history")

	w.mu.RLock()
	rs := w.state.getRemoteState(tmp)
	errors := rs.ConsecutiveErrors
	started := rs.SyncStartTime
	w.mu.RUnlock()
	require.Equal(t, uint32(1), errors, "a crash must count towards the failure threshold")
	require.True(t, started.IsZero(), "the remote must no longer look like it is syncing")

	status := w.GetAllStatuses()[tmp]
	require.True(t, status.IsCriticalError, "the crash must be surfaced to the tray")
	require.False(t, status.IsSyncing)
	require.Contains(t, status.DisplayText, "FAILED")
	st := w.ReadDiskState(config.GetPathID(tmp))
	require.NotNil(t, st.LastError)
	require.Contains(t, st.ErrorLog, "signal: killed")
}

func TestPausedSyncSkipDoesNotCountAsCrash(t *testing.T) {
	isolateXDGDirs(t)
	tmp := t.TempDir()
	statusDir := filepath.Join(tmp, "status")
	cfg := makeCfgWithRemote(t, tmp, statusDir, nil)

	w, _ := New(cfg, make(chan struct{}, 10))
	syncDoneCh := make(chan syncDone, 1)
	aboutDoneCh := make(chan aboutDone, 1)
	lsjsonDoneCh := make(chan lsjsonDone, 1)
	w.onSyncFinished(syncDone{
		localPath: tmp, rootRemote: config.GetRootRemote("test:sync/"),
		exitCode: -1, output: "Skipped (disabled)", skipped: true,
	}, syncDoneCh, aboutDoneCh, lsjsonDoneCh)

	require.Empty(t, w.GetSyncHistory(tmp), "a paused remote must not accumulate crash history")
	w.mu.RLock()
	errors := w.state.getRemoteState(tmp).ConsecutiveErrors
	w.mu.RUnlock()
	require.Zero(t, errors)
}

func TestStartSyncClassifiesKilledAndCanceledRuns(t *testing.T) {
	marker := ".omnitray-bisync-aabbccdd11223344"
	cases := []struct {
		name         string
		exitCode     int
		err          error
		wantCrashed  bool
		wantCanceled bool
	}{
		{"signal killed", -1, nil, true, false},
		{"start failure", -1, os.ErrPermission, true, false},
		{"user canceled", -1, context.Canceled, false, true},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			w, _, _, localPath := newMarkerWatcher(t, &marker)
			testutil.MustWriteFile(t, filepath.Join(localPath, marker), []byte(""))
			w.SetCommander(commanderFunc(func(_ context.Context, _ string, args []string) (string, int, error) {
				if isSubcommand(args, rcloneCmdLsjson) {
					return fileStatJSON, 0, nil
				}
				return "fake bisync output", test.exitCode, test.err
			}))

			syncDoneCh := make(chan syncDone, 1)
			go w.startSync(localPath, false, false, false, syncDoneCh)
			result := testutil.ReceiveEventually(t, syncDoneCh, 2*time.Second)
			require.Equal(t, test.wantCrashed, result.crashed)
			require.Equal(t, test.wantCanceled, result.canceled)
		})
	}
}

func TestNonMarkerFailureClearsStaleMarkerState(t *testing.T) {
	isolateXDGDirs(t)
	tmp := t.TempDir()
	statusDir := filepath.Join(tmp, "status")
	cfg := makeCfgWithRemote(t, tmp, statusDir, nil)
	cfg.RcloneWatcher.LockErrorThreshold = 1

	w, _ := New(cfg, make(chan struct{}, 10))
	onDone := func(result syncDone) {
		w.onSyncFinished(result, make(chan syncDone, 1), make(chan aboutDone, 1), make(chan lsjsonDone, 1))
	}

	onDone(syncDone{
		localPath: tmp, rootRemote: config.GetRootRemote("test:sync/"),
		exitCode: -1, output: "Marker file test:sync/.omnitray-bisync is required to exist",
		markerMissing: true,
	})
	require.True(t, w.GetAllStatuses()[tmp].IsMarkerError)

	onDone(syncDone{
		localPath: tmp, rootRemote: config.GetRootRemote("test:sync/"),
		exitCode: 5, output: "dial tcp: connection failed",
	})
	status := w.GetAllStatuses()[tmp]
	require.False(t, status.IsMarkerError,
		"a later network failure must not keep advertising the previous missing-marker error")
	require.True(t, status.IsCriticalError)
}

func TestWatcherStopsLanHeartbeatBeforeReleasingLock(t *testing.T) {
	marker := ".omnitray-bisync-aabbccdd11223344"
	w, _, _, localPath := newMarkerWatcher(t, &marker)
	testutil.MustWriteFile(t, filepath.Join(localPath, marker), []byte(""))
	w.SetCommander(commanderFunc(func(_ context.Context, _ string, args []string) (string, int, error) {
		if isSubcommand(args, rcloneCmdLsjson) {
			return fileStatJSON, 0, nil
		}
		return "", 0, nil
	}))
	locker := &releaseObserverLocker{
		acquired: make(chan context.Context, 1),
		released: make(chan error, 1),
	}
	w.SetSyncLocker(locker)

	syncDoneCh := make(chan syncDone, 1)
	go w.startSync(localPath, false, false, false, syncDoneCh)
	_ = testutil.ReceiveEventually(t, syncDoneCh, 2*time.Second)

	select {
	case err := <-locker.released:
		require.ErrorIs(t, err, context.Canceled,
			"the heartbeat context must be canceled before releasing the LAN lock")
	case <-time.After(2 * time.Second):
		t.Fatal("LAN lock was never released")
	}
}

func TestFatalMarkerCheckIsRecordedAsRemoteFailure(t *testing.T) {
	isolateXDGDirs(t)
	marker := ".omnitray-bisync-aabbccdd11223344"
	w, _, cfg, localPath := newMarkerWatcher(t, &marker)
	cfg.RcloneWatcher.LockErrorThreshold = 1
	testutil.MustWriteFile(t, filepath.Join(localPath, marker), []byte(""))

	bisyncs := 0
	w.SetCommander(commanderFunc(func(_ context.Context, _ string, args []string) (string, int, error) {
		if isSubcommand(args, rcloneCmdLsjson) {
			return "ERROR : Failed to lsjson: permission denied", 3, nil
		}
		if isSubcommand(args, rcloneCmdBisync) {
			bisyncs++
		}
		return "", 0, nil
	}))

	syncDoneCh := make(chan syncDone, 1)
	go w.startSync(localPath, false, false, false, syncDoneCh)
	result := testutil.ReceiveEventually(t, syncDoneCh, 2*time.Second)
	require.False(t, result.markerMissing, "permission failures must stay remote failures")
	require.Zero(t, bisyncs, "bisync must not start when the marker cannot be verified")

	w.onSyncFinished(result, make(chan syncDone, 1), make(chan aboutDone, 1), make(chan lsjsonDone, 1))

	history := w.GetSyncHistory(localPath)
	require.NotEmpty(t, history)
	require.Equal(t, SyncFatalError, history[0].Result,
		"the real failure class must be preserved instead of being logged as a marker error")

	status := w.GetAllStatuses()[localPath]
	require.False(t, status.IsMarkerError)
	require.True(t, status.IsCriticalError)
	require.Positive(t, status.ConsecutiveErrors)
}

func TestShutdownWaitsForFlushedPendingChanges(t *testing.T) {
	isolateXDGDirs(t)
	tmp := t.TempDir()
	statusDir := filepath.Join(tmp, "status")
	marker := config.DefaultMarkerFileName
	cfg := makeCfgWithRemote(t, tmp, statusDir, &marker)
	cfg.RcloneWatcher.PeriodicSyncInterval = time.Hour
	// Keep startup commands out of the way; the shutdown flush is the only
	// bisync this test wants to observe.
	cfg.RcloneWatcher.Remotes[0].Hostnames = []string{"some-other-host"}
	testutil.MustWriteFile(t, filepath.Join(tmp, marker), []byte(""))

	w, _ := New(cfg, make(chan struct{}, 10))
	bisyncStarted := make(chan struct{}, 1)
	release := make(chan struct{})
	w.SetCommander(commanderFunc(func(ctx context.Context, _ string, args []string) (string, int, error) {
		if isSubcommand(args, rcloneCmdLsjson) {
			return fileStatJSON, 0, nil
		}
		if !isSubcommand(args, rcloneCmdBisync) {
			return "", 0, nil
		}
		select {
		case bisyncStarted <- struct{}{}:
		default:
		}
		select {
		case <-release:
			return "", 1, nil
		case <-ctx.Done():
			return "", -1, ctx.Err()
		}
	}))

	// Pretend a file event arrived just before shutdown.
	w.mu.Lock()
	w.state.changedPaths[tmp] = true
	w.mu.Unlock()

	ctx, cancel := context.WithCancel(context.Background())
	runDone := make(chan struct{})
	go func() {
		defer close(runDone)
		w.Run(ctx, nil)
	}()

	require.Eventually(t, w.IsRunning, 5*time.Second, 20*time.Millisecond)
	cancel()

	select {
	case <-bisyncStarted:
	case <-runDone:
		t.Fatal("watcher exited before flushing the pending change")
	case <-time.After(3 * time.Second):
		t.Fatal("shutdown flush never started a bisync")
	}

	// The sync is still blocked, so Run must not have returned yet.
	select {
	case <-runDone:
		t.Fatal("watcher returned while the shutdown flush was still running; pending changes can be lost")
	case <-time.After(200 * time.Millisecond):
	}

	close(release)
	select {
	case <-runDone:
	case <-time.After(5 * time.Second):
		t.Fatal("watcher did not finish after the flushed sync completed")
	}

	history := w.GetSyncHistory(tmp)
	require.NotEmpty(t, history, "the flushed sync result must be processed before shutdown completes")
}

func TestShutdownDoesNotBlockOnManyPausedFlushes(t *testing.T) {
	isolateXDGDirs(t)
	root := t.TempDir()
	cfg := config.DefaultAppConfig()
	cfg.StatusDir = filepath.Join(root, "status")
	testutil.MustMkdirAll(t, cfg.StatusDir)
	cfg.RcloneWatcher.PeriodicSyncInterval = time.Hour

	const remoteCount = 32 // far more than the original 16-entry result buffer
	var paths []string
	w, _ := New(&cfg, make(chan struct{}, 10))
	for i := 0; i < remoteCount; i++ {
		path := filepath.Join(root, fmt.Sprintf("remote-%02d", i))
		testutil.MustMkdirAll(t, path)
		paths = append(paths, path)
		cfg.RcloneWatcher.Remotes = append(cfg.RcloneWatcher.Remotes, config.RcloneRemoteConfig{
			LocalPath:  path,
			RemotePath: fmt.Sprintf("test:sync-%02d/", i),
			// Keep startup scheduling out of the way; the shutdown flush is
			// the only thing this test wants to exercise.
			Hostnames: []string{"some-other-host"},
		})
	}

	w.mu.Lock()
	for _, path := range paths {
		w.state.changedPaths[path] = true
		w.state.getRemoteState(path).IsPaused = true
	}
	w.mu.Unlock()

	ctx, cancel := context.WithCancel(context.Background())
	runDone := make(chan struct{})
	go func() {
		defer close(runDone)
		w.Run(ctx, nil)
	}()

	require.Eventually(t, w.IsRunning, 5*time.Second, 20*time.Millisecond)
	cancel()

	select {
	case <-runDone:
	case <-time.After(5 * time.Second):
		t.Fatal("shutdown deadlocked while flushing more paused remotes than the syncDone buffer can hold")
	}
}

func TestFailedSyncDoesNotTruncateStreamedLog(t *testing.T) {
	isolateXDGDirs(t)
	tmp := t.TempDir()
	statusDir := filepath.Join(tmp, "status")
	logDir := filepath.Join(tmp, "logs")
	cfg := makeCfgWithRemote(t, tmp, statusDir, nil)
	cfg.LogDir = logDir
	testutil.MustMkdirAll(t, logDir)

	w, _ := New(cfg, make(chan struct{}, 10))
	logFile := config.RcloneLogPath(logDir, tmp)
	fullLog := strings.Repeat("transferring a long file list\n", 5000)
	testutil.MustWriteFile(t, logFile, []byte(fullLog))

	syncDoneCh := make(chan syncDone, 1)
	aboutDoneCh := make(chan aboutDone, 1)
	lsjsonDoneCh := make(chan lsjsonDone, 1)
	w.onSyncFinished(syncDone{
		localPath: tmp, rootRemote: config.GetRootRemote("test:sync/"),
		exitCode: 1, output: "ERROR: only the tail buffer survived",
	}, syncDoneCh, aboutDoneCh, lsjsonDoneCh)

	info, err := os.Stat(logFile)
	require.NoError(t, err)
	require.Equal(t, int64(len(fullLog)), info.Size(),
		"the full streamed rclone log must not be overwritten by the 32 KiB tail buffer")
}

func TestKnownGoodConfigBackupAndRestoreIsLossless(t *testing.T) {
	home := t.TempDir()
	t.Setenv("HOME", home)

	configDir := filepath.Join(home, "rclone")
	testutil.MustMkdirAll(t, configDir)
	configPath := filepath.Join(configDir, "sync.conf")
	original := "[test]\ntype = local\n# important credentials\n"
	testutil.MustWriteFile(t, configPath, []byte(original))

	backupKnownGoodConfig(configPath)
	backupPath := filepath.Join(GetRcloneConfigBackupDir(), "sync.conf.known-good")
	require.FileExists(t, backupPath)

	// A later, still valid backup must replace the previous one without ever
	// leaving the backup path missing.
	updated := "[test]\ntype = local\n# rotated credentials\n"
	testutil.MustWriteFile(t, configPath, []byte(updated))
	backupKnownGoodConfig(configPath)
	backupData, err := os.ReadFile(backupPath)
	require.NoError(t, err)
	require.Equal(t, updated, string(backupData))

	// A corrupt live config is replaced by the backup atomically.
	testutil.MustWriteFile(t, configPath, []byte("corrupt"))
	remote := "test"
	restoreLastGoodConfig(configPath, &remote)
	restored, err := os.ReadFile(configPath)
	require.NoError(t, err)
	require.Equal(t, updated, string(restored))

	entries, err := os.ReadDir(configDir)
	require.NoError(t, err)
	for _, entry := range entries {
		require.NotContains(t, entry.Name(), ".restoring",
			"restore must not leave temporary config files behind")
	}
}

func TestRestoreDoesNotTouchConfigWhenNoValidBackupExists(t *testing.T) {
	home := t.TempDir()
	t.Setenv("HOME", home)

	configDir := filepath.Join(home, "rclone")
	testutil.MustMkdirAll(t, configDir)
	configPath := filepath.Join(configDir, "sync.conf")
	current := "[test]\ntype = local\n"
	testutil.MustWriteFile(t, configPath, []byte(current))

	remote := "test"
	restoreLastGoodConfig(configPath, &remote)

	data, err := os.ReadFile(configPath)
	require.NoError(t, err)
	require.Equal(t, current, string(data), "without a usable backup the live config must be left untouched")
}

func TestQueuedCommandWithStaleRemotePathStillSyncs(t *testing.T) {
	isolateXDGDirs(t)
	tmp := t.TempDir()
	statusDir := filepath.Join(tmp, "status")
	marker := config.DefaultMarkerFileName
	cfg := makeCfgWithRemote(t, tmp, statusDir, &marker)
	testutil.MustWriteFile(t, filepath.Join(tmp, marker), []byte(""))

	w, _ := New(cfg, make(chan struct{}, 10))
	commander := &argsCaptureCommander{}
	w.SetCommander(commander)

	syncDoneCh := make(chan syncDone, 10)
	aboutDoneCh := make(chan aboutDone, 10)
	lsjsonDoneCh := make(chan lsjsonDone, 10)

	// A stale remote spelling must not park the command under a queue key that
	// no completion handler ever drains (which would stop syncing silently).
	w.enqueueCommand(QueuedCommand{
		CmdType: CmdBisync, LocalPath: tmp, RemotePath: "stale-name:somewhere/", Force: true,
	}, syncDoneCh, aboutDoneCh, lsjsonDoneCh)

	require.Eventually(t, func() bool {
		return len(commander.bisyncArgs()) == 1
	}, 2*time.Second, 20*time.Millisecond, "a command with a stale remote path must still run")

	joined := strings.Join(commander.bisyncArgs()[0], " ")
	require.Contains(t, joined, "test:sync/", "the configured remote path must be used")
	require.NotContains(t, joined, "stale-name:")
}

func TestProcessNextCommandDropsUnknownRemoteWithoutWedge(t *testing.T) {
	w, _ := New(&config.AppConfig{
		RcloneWatcher: config.RcloneWatcherConfig{
			Enabled: true,
			Remotes: []config.RcloneRemoteConfig{
				{LocalPath: "/tmp/known", RemotePath: "test:sync/"},
			},
		},
	}, make(chan struct{}, 1))

	syncDoneCh := make(chan syncDone, 1)
	aboutDoneCh := make(chan aboutDone, 1)
	lsjsonDoneCh := make(chan lsjsonDone, 1)

	w.SetCommander(&argsCaptureCommander{})

	w.mu.Lock()
	w.state.commandQueues["test"] = []QueuedCommand{
		{CmdType: CmdBisync, LocalPath: "/tmp/unknown", RemotePath: "test:sync/"},
		{CmdType: CmdAbout, LocalPath: "/tmp/known", RemotePath: "test:sync/"},
	}
	w.mu.Unlock()

	done := make(chan struct{})
	go func() {
		defer close(done)
		w.processNextCommand("test", syncDoneCh, aboutDoneCh, lsjsonDoneCh)
	}()

	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("processing a queue for an unknown remote must not recurse forever")
	}
}

// syncBuffer collects log output written from the watcher and test goroutines.
type syncBuffer struct {
	mu  sync.Mutex
	buf strings.Builder
}

func (b *syncBuffer) Write(p []byte) (int, error) {
	b.mu.Lock()
	defer b.mu.Unlock()
	return b.buf.Write(p)
}

func (b *syncBuffer) String() string {
	b.mu.Lock()
	defer b.mu.Unlock()
	return b.buf.String()
}

func TestShutdownLogNamesTheRemotesItWaitsFor(t *testing.T) {
	isolateXDGDirs(t)
	tmp := t.TempDir()
	statusDir := filepath.Join(tmp, "status")
	marker := config.DefaultMarkerFileName
	cfg := makeCfgWithRemote(t, tmp, statusDir, &marker)
	cfg.RcloneWatcher.PeriodicSyncInterval = time.Hour
	testutil.MustWriteFile(t, filepath.Join(tmp, marker), []byte(""))

	var logs syncBuffer
	previousLogger := slog.Default()
	slog.SetDefault(slog.New(slog.NewTextHandler(&logs, &slog.HandlerOptions{Level: slog.LevelInfo})))
	defer slog.SetDefault(previousLogger)

	w, _ := New(cfg, make(chan struct{}, 10))
	started := make(chan struct{}, 1)
	release := make(chan struct{})
	w.SetCommander(commanderFunc(func(ctx context.Context, _ string, args []string) (string, int, error) {
		if isSubcommand(args, rcloneCmdLsjson) {
			return fileStatJSON, 0, nil
		}
		if !isSubcommand(args, rcloneCmdBisync) {
			return "", 0, nil
		}
		select {
		case started <- struct{}{}:
		default:
		}
		select {
		case <-release:
			return "", 0, nil
		case <-ctx.Done():
			return "", -1, ctx.Err()
		}
	}))

	ctx, cancel := context.WithCancel(context.Background())
	runDone := make(chan struct{})
	go func() {
		defer close(runDone)
		w.Run(ctx, w.TriggerCh)
	}()

	require.Eventually(t, w.IsRunning, 5*time.Second, 20*time.Millisecond)
	select {
	case <-started:
	case <-time.After(5 * time.Second):
		t.Fatal("startup bisync never started")
	}

	cancel()
	require.Eventually(t, func() bool {
		return strings.Contains(logs.String(), "Waiting for active bisyncs to finish")
	}, 5*time.Second, 20*time.Millisecond, "shutdown must log that it is draining")

	// A stop that waits minutes must say which remote keeps the unit stopping.
	require.Contains(t, logs.String(), "paths=[")
	require.Contains(t, logs.String(), tmp)

	close(release)
	select {
	case <-runDone:
	case <-time.After(5 * time.Second):
		t.Fatal("watcher did not exit after the drained bisync finished")
	}
}
