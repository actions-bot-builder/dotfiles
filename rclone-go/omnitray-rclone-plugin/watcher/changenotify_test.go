package watcher

import (
	"context"
	"os"
	"path/filepath"
	"sync"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/history"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/internal/testutil"
	"github.com/stretchr/testify/require"
)

type spawnerFunc func(ctx context.Context, remote *config.RcloneRemoteConfig, interval time.Duration, onLine func(string)) (string, int, error)

func (f spawnerFunc) Run(ctx context.Context, remote *config.RcloneRemoteConfig, interval time.Duration, onLine func(string)) (string, int, error) {
	return f(ctx, remote, interval, onLine)
}

// commanderWithOptsFunc keeps access to ExecutionOptions, which commanderFunc
// (shared by the other watcher tests) drops.
type commanderWithOptsFunc func(ctx context.Context, exe string, args []string, opts ExecutionOptions) (string, int, error)

func (f commanderWithOptsFunc) RunRclone(ctx context.Context, exe string, args []string, opts ExecutionOptions) (string, int, error) {
	return f(ctx, exe, args, opts)
}

func TestParseChangeNotifyLine(t *testing.T) {
	cases := []struct {
		name string
		line string
		want string
		ok   bool
	}{
		{
			name: "object with log prefix",
			line: `2026/11/05 12:00:00 NOTICE: "dir/file.txt": object`,
			want: "dir/file.txt",
			ok:   true,
		},
		{
			name: "directory",
			line: `2026/11/05 12:00:00 NOTICE: "photos/2026": directory`,
			want: "photos/2026",
			ok:   true,
		},
		{
			name: "root directory",
			line: `NOTICE: "": directory`,
			ok:   false,
		},
		{
			name: "escaped quote in name",
			line: `NOTICE: "odd \"name\".txt": object`,
			want: `odd "name".txt`,
			ok:   true,
		},
		{
			name: "startup notice is not a change",
			line: `2026/11/05 12:00:00 NOTICE: Waiting for changes, polling every 30s`,
			ok:   false,
		},
		{
			name: "error line is not a change",
			line: `2026/11/05 12:00:00 ERROR : "dir/file.txt": failed to read`,
			ok:   false,
		},
	}

	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			got, ok := parseChangeNotifyLine(test.line)
			require.Equal(t, test.ok, ok)
			require.Equal(t, test.want, got)
		})
	}
}

func TestDefaultChangeNotifySpawnerStreamsStderr(t *testing.T) {
	isolateXDGDirs(t)
	localPath := t.TempDir()
	cfg := makeCfgWithRemote(t, localPath, filepath.Join(t.TempDir(), "status"), nil)
	cfg.RcloneWatcher.Remotes[0].RemotePath = "dropbox:sync/"
	w, _ := New(cfg, make(chan struct{}, 10))

	var gotArgs []string
	w.SetCommander(commanderWithOptsFunc(func(_ context.Context, _ string, args []string, opts ExecutionOptions) (string, int, error) {
		gotArgs = args
		require.NotNil(t, opts.OnErrorLine, "changenotify logs to stderr, so stderr must be streamed")
		opts.OnErrorLine(`2026/11/05 12:00:00 NOTICE: "notes.txt": object`)
		return "", 5, nil
	}))

	var lines []string
	output, exitCode, err := (&defaultChangeNotifySpawner{w: w}).Run(
		context.Background(), &cfg.RcloneWatcher.Remotes[0], 45*time.Second,
		func(line string) { lines = append(lines, line) },
	)
	require.NoError(t, err)
	require.Equal(t, 5, exitCode)
	require.Empty(t, output)
	require.Len(t, lines, 1)

	// Every remote reads its own config file: a shared rclone.conf lets
	// concurrent token refreshes race and truncate it.
	require.Equal(t, []string{rcloneFlagConfig, config.GetRcloneConfigPath(localPath), rcloneCmdTest, rcloneCmdChangeNotify, "dropbox:sync/", "--poll-interval", "45s"}, gotArgs)
	require.Equal(t, config.GetPathID(localPath)+".conf", filepath.Base(gotArgs[1]))
	require.Equal(t, filepath.Join(os.Getenv("XDG_CONFIG_HOME"), "rclone", "configs"), filepath.Dir(gotArgs[1]))
}

func TestChangeNotifyWorkerRestartsAndEmitsEvents(t *testing.T) {
	remote := &config.RcloneRemoteConfig{LocalPath: t.TempDir(), RemotePath: "dropbox:sync/"}
	var mu sync.Mutex
	var calls int
	events := make(chan string, 4)
	paths := make(chan string, 4)

	cw := &changeNotifyWorker{
		localPath: remote.LocalPath,
		remote:    remote,
		interval:  30 * time.Second,
		spawner: spawnerFunc(func(ctx context.Context, _ *config.RcloneRemoteConfig, _ time.Duration, onLine func(string)) (string, int, error) {
			mu.Lock()
			calls++
			call := calls
			mu.Unlock()
			if call == 1 {
				onLine(`NOTICE: "changed.txt": object`)
				return "network down", 1, nil
			}
			<-ctx.Done()
			return "", -1, ctx.Err()
		}),
		onEvent: func(localPath, relativePath string) {
			paths <- relativePath
			events <- localPath
		},
		onAuthError:      func(string) { t.Error("unexpected auth error") },
		initialBackoff:   5 * time.Millisecond,
		maxBackoff:       10 * time.Millisecond,
		rateLimitBackoff: 10 * time.Millisecond,
		stableRun:        time.Hour,
	}

	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() {
		defer close(done)
		cw.run(ctx)
	}()

	testutil.ReceiveEventually(t, events, time.Second)
	require.Equal(t, "changed.txt", testutil.ReceiveEventually(t, paths, time.Second))
	require.Eventually(t, func() bool {
		mu.Lock()
		defer mu.Unlock()
		return calls >= 2
	}, time.Second, 5*time.Millisecond, "the listener must be restarted after it exits")

	cancel()
	select {
	case <-done:
	case <-time.After(time.Second):
		t.Fatal("worker did not stop after context cancellation")
	}
}

func TestChangeNotifyWorkerStopsOnAuthError(t *testing.T) {
	remote := &config.RcloneRemoteConfig{LocalPath: t.TempDir(), RemotePath: "onedrive:"}
	var calls int
	authErrors := make(chan string, 1)

	cw := &changeNotifyWorker{
		localPath: remote.LocalPath,
		remote:    remote,
		interval:  30 * time.Second,
		spawner: spawnerFunc(func(context.Context, *config.RcloneRemoteConfig, time.Duration, func(string)) (string, int, error) {
			calls++
			return "Fatal error: oauth2: cannot fetch token: invalid_grant", 1, nil
		}),
		onEvent:          func(string, string) {},
		onAuthError:      func(localPath string) { authErrors <- localPath },
		initialBackoff:   time.Millisecond,
		maxBackoff:       time.Millisecond,
		rateLimitBackoff: time.Millisecond,
		stableRun:        time.Hour,
	}
	cw.run(context.Background())

	require.Equal(t, 1, calls, "auth failures must not be retried")
	require.Equal(t, remote.LocalPath, testutil.ReceiveEventually(t, authErrors, time.Second))
}

func TestChangeNotifyWorkerStopsWhenBackendUnsupported(t *testing.T) {
	remote := &config.RcloneRemoteConfig{LocalPath: t.TempDir(), RemotePath: "jotta:sync/"}
	var calls int

	cw := &changeNotifyWorker{
		localPath: remote.LocalPath,
		remote:    remote,
		interval:  30 * time.Second,
		spawner: spawnerFunc(func(context.Context, *config.RcloneRemoteConfig, time.Duration, func(string)) (string, int, error) {
			calls++
			return "Error: poll-interval is not supported by this remote", 1, nil
		}),
		onEvent:          func(string, string) {},
		onAuthError:      func(string) { t.Error("unsupported backends are not auth errors") },
		initialBackoff:   time.Millisecond,
		maxBackoff:       time.Millisecond,
		rateLimitBackoff: time.Millisecond,
		stableRun:        time.Hour,
	}
	cw.run(context.Background())

	require.Equal(t, 1, calls, "an unsupported backend must not be retried")
}

func TestChangeNotifyWorkerBacksOffOnRateLimit(t *testing.T) {
	remote := &config.RcloneRemoteConfig{LocalPath: t.TempDir(), RemotePath: "example-remote:media/"}
	var mu sync.Mutex
	var callTimes []time.Time

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	cw := &changeNotifyWorker{
		localPath: remote.LocalPath,
		remote:    remote,
		interval:  30 * time.Second,
		spawner: spawnerFunc(func(ctx context.Context, _ *config.RcloneRemoteConfig, _ time.Duration, _ func(string)) (string, int, error) {
			mu.Lock()
			callTimes = append(callTimes, time.Now())
			call := len(callTimes)
			mu.Unlock()
			if call >= 2 {
				<-ctx.Done()
				return "", -1, ctx.Err()
			}
			return "ERROR : HTTP error 429: Too Many Requests", 1, nil
		}),
		onEvent:          func(string, string) {},
		onAuthError:      func(string) {},
		initialBackoff:   time.Millisecond,
		maxBackoff:       time.Millisecond,
		rateLimitBackoff: 120 * time.Millisecond,
		stableRun:        time.Hour,
	}

	done := make(chan struct{})
	go func() {
		defer close(done)
		cw.run(ctx)
	}()

	require.Eventually(t, func() bool {
		mu.Lock()
		defer mu.Unlock()
		return len(callTimes) >= 2
	}, 2*time.Second, 5*time.Millisecond)

	mu.Lock()
	gap := callTimes[1].Sub(callTimes[0])
	mu.Unlock()
	require.GreaterOrEqual(t, gap, 100*time.Millisecond, "HTTP 429 must back off harder than the normal restart delay")

	cancel()
	select {
	case <-done:
	case <-time.After(time.Second):
		t.Fatal("worker did not stop after context cancellation")
	}
}

func TestChangeNotifyWorkerReturnsOnCanceledContext(t *testing.T) {
	cw := &changeNotifyWorker{
		remote: &config.RcloneRemoteConfig{LocalPath: t.TempDir(), RemotePath: "box:"},
		spawner: spawnerFunc(func(context.Context, *config.RcloneRemoteConfig, time.Duration, func(string)) (string, int, error) {
			t.Fatal("spawner must not run with a canceled context")
			return "", 0, nil
		}),
		onEvent: func(string, string) {}, onAuthError: func(string) {},
		initialBackoff: time.Millisecond, maxBackoff: time.Millisecond,
		rateLimitBackoff: time.Millisecond, stableRun: time.Hour,
	}
	ctx, cancel := context.WithCancel(context.Background())
	cancel()
	cw.run(ctx)
}

func TestRemoteChangeDebounce(t *testing.T) {
	isolateXDGDirs(t)
	localPath := t.TempDir()
	cfg := makeCfgWithRemote(t, localPath, filepath.Join(t.TempDir(), "status"), nil)
	w, triggerCh := New(cfg, make(chan struct{}, 10))

	t.Run("paused remotes ignore cloud changes", func(t *testing.T) {
		w.withRemoteState(localPath, func(rs *RemoteState) {
			rs.IsPaused = true
		})
		require.False(t, w.onRemoteChangeDetected(localPath))
		w.withRemoteState(localPath, func(rs *RemoteState) { rs.IsPaused = false })
	})

	t.Run("first change arms the debounce once", func(t *testing.T) {
		require.True(t, w.onRemoteChangeDetected(localPath))
		require.False(t, w.onRemoteChangeDetected(localPath))

		w.onRemoteDebounceTimeout()
		cmd := testutil.ReceiveEventually(t, triggerCh, time.Second)
		require.Equal(t, CmdBisync, cmd.CmdType)
		require.Equal(t, localPath, cmd.LocalPath)
		require.Equal(t, "test:sync/", cmd.RemotePath)
		require.True(t, cmd.FromRemoteNotify)

		// The map was drained, so a second firing enqueues nothing.
		w.onRemoteDebounceTimeout()
		select {
		case extra := <-triggerCh:
			t.Fatalf("unexpected command after drain: %+v", extra)
		case <-time.After(50 * time.Millisecond):
		}
	})
}

func TestRemoteChangeHistoryPathsAreValidatedTable(t *testing.T) {
	tests := []struct {
		name        string
		path        string
		wantTracked bool
	}{
		{name: "regular file", path: "Artist/Album/song.mp3", wantTracked: true},
		{name: "history is internal", path: ".history/Artist/song.mp3.1796385600123456789"},
		{name: "path traversal", path: "../outside.mp3"},
		{name: "absolute path", path: "/outside.mp3"},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			localPath := t.TempDir()
			cfg := makeCfgWithRemote(t, localPath, filepath.Join(t.TempDir(), "status"), nil)
			cfg.RcloneWatcher.Remotes[0].FileHistory.Enabled = true
			w, _ := New(cfg, make(chan struct{}, 10))
			w.mu.Lock()
			w.state.running = true
			w.publishSnapshotLocked()
			w.mu.Unlock()

			w.reportRemoteChange(localPath, test.path)
			require.Equal(t, localPath, testutil.ReceiveEventually(t, w.remoteChangeCh, time.Second))
			w.mu.RLock()
			_, tracked := w.state.getRemoteState(localPath).RemoteHistoryPaths[test.path]
			w.mu.RUnlock()
			require.Equal(t, test.wantTracked, tracked)
			pending, err := history.PendingRemoteChangePaths(localPath)
			require.NoError(t, err)
			if test.wantTracked {
				require.Equal(t, []string{test.path}, pending)
			} else {
				require.Empty(t, pending)
			}
		})
	}
}

func TestRemoteChangePersistsWhileSynchronizationLockIsHeld(t *testing.T) {
	localPath := t.TempDir()
	cfg := makeCfgWithRemote(t, localPath, filepath.Join(t.TempDir(), "status"), nil)
	cfg.RcloneWatcher.Remotes[0].FileHistory.Enabled = true
	w, _ := New(cfg, make(chan struct{}, 10))
	w.mu.Lock()
	w.state.running = true
	w.publishSnapshotLocked()
	w.mu.Unlock()

	releaseSync, err := history.Lock(context.Background(), localPath)
	require.NoError(t, err)
	done := make(chan struct{})
	go func() {
		w.reportRemoteChange(localPath, "Artist/song.mp3")
		close(done)
	}()

	select {
	case <-done:
	case <-time.After(2 * time.Second):
		releaseSync()
		<-done
		t.Fatal("Box change persistence waited behind the synchronization lock")
	}
	releaseSync()

	paths, err := history.PendingRemoteChangePaths(localPath)
	require.NoError(t, err)
	require.Equal(t, []string{"Artist/song.mp3"}, paths)
}

func TestNoChangeSyncAcceptsImmediateCloudNotification(t *testing.T) {
	isolateXDGDirs(t)
	localPath := t.TempDir()
	cfg := makeCfgWithRemote(t, localPath, filepath.Join(t.TempDir(), "status"), nil)
	w, _ := New(cfg, make(chan struct{}, 10))
	w.withRemoteState(localPath, func(rs *RemoteState) { rs.ChangeNotifyAuthError = true })

	w.onSyncFinished(
		syncDone{localPath: localPath, rootRemote: "test", exitCode: 0, output: "INFO  : No changes found"},
		make(chan syncDone, 1), make(chan aboutDone, 1), make(chan lsjsonDone, 1),
	)

	w.mu.RLock()
	rs := w.state.getRemoteState(localPath)
	w.mu.RUnlock()
	require.True(t, w.onRemoteChangeDetected(localPath))
	require.False(t, w.onRemoteChangeDetected(localPath), "coalesce subsequent notifications")
	require.False(t, rs.ChangeNotifyAuthError, "a successful sync clears a stale listener auth error")
	require.Equal(t, uint32(0), rs.ConsecutiveErrors)
}
