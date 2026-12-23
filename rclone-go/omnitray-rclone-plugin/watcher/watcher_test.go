package watcher

import (
	"context"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"testing/synctest"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/internal/testutil"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/types"
	"github.com/fsnotify/fsnotify"
	"github.com/stretchr/testify/require"
)

// commanderFunc replaces the rclone CLI in tests without a bespoke struct per
// fake invocation.
type commanderFunc func(ctx context.Context, exe string, args []string) (string, int, error)

func (f commanderFunc) RunRclone(ctx context.Context, exe string, args []string, _ ExecutionOptions) (string, int, error) {
	return f(ctx, exe, args)
}

func isSubcommand(args []string, name string) bool { return len(args) > 2 && args[2] == name }

// newMarkerWatcher builds a watcher for one remote in a fresh temp dir.
func newMarkerWatcher(t *testing.T, marker *string) (*Watcher, chan QueuedCommand, *config.AppConfig, string) {
	t.Helper()
	localPath := t.TempDir()
	cfg := makeCfgWithRemote(t, localPath, filepath.Join(t.TempDir(), "status"), marker)
	w, triggerCh := New(cfg, make(chan struct{}, 16))
	return w, triggerCh, cfg, localPath
}

const fileStatJSON = `{"IsDir":false,"Size":0}`

func markerCommander() commanderFunc {
	return commanderFunc(func(context.Context, string, []string) (string, int, error) { return fileStatJSON, 0, nil })
}

func TestWatcherSyncSuccessCallback(t *testing.T) {
	cases := []struct {
		name     string
		fromPeer bool
		called   bool
	}{
		{"watcher sync notifies", false, true},
		{"peer sync is suppressed", true, false},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			marker := ".omnitray-bisync-aabbccdd11223344"
			w, _, _, localPath := newMarkerWatcher(t, &marker)
			testutil.MustWriteFile(t, filepath.Join(localPath, marker), []byte(""))

			var called bool
			var gotLocal, gotRemote string
			w.SetOnSyncSuccess(func(localPath, remotePath string) {
				called = true
				gotLocal, gotRemote = localPath, remotePath
			})
			w.handleSyncSuccess(localPath, syncSourceWatcher, test.fromPeer, make(chan syncDone, 1),
				make(chan aboutDone, 1), make(chan lsjsonDone, 1))

			require.Equal(t, test.called, called)
			if test.called {
				require.Equal(t, localPath, gotLocal)
				require.Equal(t, "test:sync/", gotRemote)
			}
		})
	}
}

func TestTriggerCommands(t *testing.T) {
	cases := []struct {
		name            string
		trigger         func(*Watcher, string)
		wantForce       bool
		wantResync      bool
		wantFromPeer    bool
		wantFromWatcher bool
	}{
		{"peer sync", func(w *Watcher, path string) { w.TriggerPeerSync(path) }, true, false, true, false},
		{"initial resync", func(w *Watcher, path string) { w.TriggerInitialResync(path) }, true, true, false, false},
		{"manual sync", func(w *Watcher, path string) { w.TriggerSync(path) }, false, false, false, false},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			w, triggerCh, _, localPath := newMarkerWatcher(t, nil)
			go test.trigger(w, localPath)

			cmd := testutil.ReceiveEventually(t, triggerCh, time.Second)
			require.Equal(t, localPath, cmd.LocalPath)
			require.Equal(t, CmdBisync, cmd.CmdType)
			require.Equal(t, test.wantForce, cmd.Force)
			require.Equal(t, test.wantResync, cmd.Resync)
			require.Equal(t, test.wantFromPeer, cmd.FromPeer)
			require.Equal(t, test.wantFromWatcher, cmd.FromWatcher)
		})
	}
}

func TestStartSyncMarkerChecks(t *testing.T) {
	marker := ".omnitray-bisync-aabbccdd11223344"

	t.Run("network error is not a missing marker", func(t *testing.T) {
		w, _, _, localPath := newMarkerWatcher(t, &marker)
		testutil.MustWriteFile(t, filepath.Join(localPath, marker), []byte(""))
		w.SetCommander(commanderFunc(func(context.Context, string, []string) (string, int, error) {
			return "dial tcp: connection failed", 5, fmt.Errorf("exit status 5")
		}))

		syncDoneCh := make(chan syncDone, 1)
		go w.startSync(localPath, false, false, false, syncDoneCh)
		result := testutil.ReceiveEventually(t, syncDoneCh, 2*time.Second)
		require.False(t, result.markerMissing)
		require.Equal(t, 5, result.exitCode)
	})

	t.Run("permission error is not a missing marker", func(t *testing.T) {
		w, _, _, localPath := newMarkerWatcher(t, &marker)
		testutil.MustWriteFile(t, filepath.Join(localPath, marker), []byte(""))
		w.SetCommander(commanderFunc(func(context.Context, string, []string) (string, int, error) {
			return "ERROR : Failed to lsjson: permission denied", 3, nil
		}))

		syncDoneCh := make(chan syncDone, 1)
		go w.startSync(localPath, false, false, false, syncDoneCh)
		result := testutil.ReceiveEventually(t, syncDoneCh, 2*time.Second)
		require.False(t, result.markerMissing, "a permission failure must not be reported as a missing marker")
		require.Equal(t, 3, result.exitCode)
	})

	t.Run("fatal backend error is not a missing marker", func(t *testing.T) {
		w, _, _, localPath := newMarkerWatcher(t, &marker)
		testutil.MustWriteFile(t, filepath.Join(localPath, marker), []byte(""))
		w.SetCommander(commanderFunc(func(context.Context, string, []string) (string, int, error) {
			return "Fatal error: invalid remote configuration", 7, nil
		}))

		syncDoneCh := make(chan syncDone, 1)
		go w.startSync(localPath, false, false, false, syncDoneCh)
		result := testutil.ReceiveEventually(t, syncDoneCh, 2*time.Second)
		require.False(t, result.markerMissing, "a fatal remote failure must not be reported as a missing marker")
		require.Equal(t, 7, result.exitCode)
	})

	t.Run("bare not-found exit code is a missing marker", func(t *testing.T) {
		w, _, _, localPath := newMarkerWatcher(t, &marker)
		testutil.MustWriteFile(t, filepath.Join(localPath, marker), []byte(""))
		w.SetCommander(commanderFunc(func(context.Context, string, []string) (string, int, error) {
			return "", 3, nil
		}))

		syncDoneCh := make(chan syncDone, 1)
		go w.startSync(localPath, false, false, false, syncDoneCh)
		result := testutil.ReceiveEventually(t, syncDoneCh, 2*time.Second)
		require.True(t, result.markerMissing)
	})

	t.Run("timeouts are retried", func(t *testing.T) {
		w, _, _, localPath := newMarkerWatcher(t, &marker)
		testutil.MustWriteFile(t, filepath.Join(localPath, marker), []byte(""))
		w.markerRetryDelay = time.Millisecond
		attempts := 0
		w.SetCommander(commanderFunc(func(_ context.Context, _ string, args []string) (string, int, error) {
			if isSubcommand(args, rcloneCmdLsjson) {
				attempts++
				if attempts <= 2 {
					return "", -1, context.DeadlineExceeded
				}
			}
			return fileStatJSON, 0, nil
		}))

		syncDoneCh := make(chan syncDone, 1)
		go w.startSync(localPath, false, false, false, syncDoneCh)
		result := testutil.ReceiveEventually(t, syncDoneCh, 2*time.Second)
		require.Equal(t, 3, attempts)
		require.False(t, result.markerMissing)
		require.Zero(t, result.exitCode)
	})

	t.Run("exhausted retries are a remote failure", func(t *testing.T) {
		w, _, _, localPath := newMarkerWatcher(t, &marker)
		testutil.MustWriteFile(t, filepath.Join(localPath, marker), []byte(""))
		w.markerRetryDelay = time.Millisecond
		attempts, timeouts := 0, 0
		w.SetCommander(commanderFunc(func(_ context.Context, _ string, args []string) (string, int, error) {
			if isSubcommand(args, rcloneCmdLsjson) {
				attempts++
				if attempts <= MarkerCheckMaxRetries+1 {
					timeouts++
					return "", -1, context.DeadlineExceeded
				}
			}
			return fileStatJSON, 0, nil
		}))

		syncDoneCh := make(chan syncDone, 1)
		go w.startSync(localPath, false, false, false, syncDoneCh)
		result := testutil.ReceiveEventually(t, syncDoneCh, 2*time.Second)
		require.Equal(t, MarkerCheckMaxRetries+1, timeouts)
		require.False(t, result.markerMissing)
		require.Equal(t, SyncNetworkError, ClassifySyncResult(result.exitCode, result.output))
	})

	t.Run("uses configured executable", func(t *testing.T) {
		w, _, _, localPath := newMarkerWatcher(t, &marker)
		testutil.MustWriteFile(t, filepath.Join(localPath, marker), []byte(""))
		w.rcloneExecutable = "custom-rclone"
		executables := make(chan string, 4)
		w.SetCommander(commanderFunc(func(_ context.Context, exe string, _ []string) (string, int, error) {
			executables <- exe
			return fileStatJSON, 0, nil
		}))

		syncDoneCh := make(chan syncDone, 1)
		go w.startSync(localPath, false, false, false, syncDoneCh)
		require.Equal(t, "custom-rclone", testutil.ReceiveEventually(t, executables, time.Second))
		_ = testutil.ReceiveEventually(t, syncDoneCh, 2*time.Second)
	})

	t.Run("unconfigured marker aborts", func(t *testing.T) {
		w, _, _, localPath := newMarkerWatcher(t, nil)
		syncDoneCh := make(chan syncDone, 1)
		go w.startSync(localPath, false, false, false, syncDoneCh)
		result := testutil.ReceiveEventually(t, syncDoneCh, 2*time.Second)
		require.True(t, result.markerMissing)
		require.Equal(t, -1, result.exitCode)
		require.False(t, result.crashed)
		require.Contains(t, result.output, "Marker file")
	})

	t.Run("missing local marker aborts", func(t *testing.T) {
		w, _, _, localPath := newMarkerWatcher(t, &marker)
		syncDoneCh := make(chan syncDone, 1)
		go w.startSync(localPath, false, false, false, syncDoneCh)
		result := testutil.ReceiveEventually(t, syncDoneCh, 2*time.Second)
		require.True(t, result.markerMissing)
		require.Equal(t, -1, result.exitCode)
		require.False(t, result.crashed)
		require.Contains(t, result.output, marker)
	})

	t.Run("local directory cannot serve as marker", func(t *testing.T) {
		w, _, _, localPath := newMarkerWatcher(t, &marker)
		testutil.MustMkdirAll(t, filepath.Join(localPath, marker))
		calls := 0
		w.SetCommander(commanderFunc(func(context.Context, string, []string) (string, int, error) {
			calls++
			return fileStatJSON, 0, nil
		}))
		done := make(chan syncDone, 1)
		w.startSync(localPath, false, false, false, done)
		require.True(t, testutil.ReceiveEventually(t, done, time.Second).markerMissing)
		require.Zero(t, calls)
	})

	for _, tc := range []struct {
		name, stat string
		missing    bool
	}{
		{"missing bucket object", `{"Path":"","Size":-1,"IsDir":true}`, true},
		{"directory named like the marker", `{"Path":".marker","IsDir":true}`, true},
		{"missing type", `{"Path":".marker"}`, false},
		{"null type", `{"IsDir":null}`, false},
		{"malformed response", `{"IsDir":false`, false},
	} {
		t.Run(tc.name, func(t *testing.T) {
			w, _, _, localPath := newMarkerWatcher(t, &marker)
			testutil.MustWriteFile(t, filepath.Join(localPath, marker), nil)
			bisyncs := 0
			w.SetCommander(commanderFunc(func(_ context.Context, _ string, args []string) (string, int, error) {
				if isSubcommand(args, rcloneCmdBisync) {
					bisyncs++
				}
				return tc.stat, 0, nil
			}))
			done := make(chan syncDone, 1)
			w.startSync(localPath, false, false, false, done)
			result := testutil.ReceiveEventually(t, done, time.Second)
			require.Equal(t, tc.missing, result.markerMissing)
			require.Equal(t, -1, result.exitCode)
			require.Zero(t, bisyncs)
		})
	}

	t.Run("missing remote marker skips bisync", func(t *testing.T) {
		w, _, _, localPath := newMarkerWatcher(t, &marker)
		testutil.MustWriteFile(t, filepath.Join(localPath, marker), []byte(""))
		bisyncs := 0
		w.SetCommander(commanderFunc(func(_ context.Context, _ string, args []string) (string, int, error) {
			if isSubcommand(args, rcloneCmdLsjson) {
				return "null", 3, fmt.Errorf("remote marker not found")
			}
			if isSubcommand(args, rcloneCmdBisync) {
				bisyncs++
			}
			return "", 0, nil
		}))

		syncDoneCh := make(chan syncDone, 1)
		w.startSync(localPath, false, false, false, syncDoneCh)
		result := testutil.ReceiveEventually(t, syncDoneCh, 2*time.Second)
		require.True(t, result.markerMissing)
		require.False(t, result.crashed)
		require.Zero(t, bisyncs)
	})
}

func TestDetermineSyncResult(t *testing.T) {
	cases := []struct {
		output string
		want   SyncResult
	}{
		{"error invalid_grant", SyncAuthError},
		{"Error: expired_access_token", SyncAuthError},
		{"Couldn't fetch token: Bad Request", SyncAuthError},
		{"Couldn't fetch token: dial tcp 1.2.3.4:443: i/o timeout", SyncNetworkError},
		{"Couldn't fetch token: connection reset by peer", SyncNetworkError},
		{"Couldn't fetch token: no such host", SyncNetworkError},
		{"Connection failed", SyncNetworkError},
		{"timeout", SyncNetworkError},
		{"dial tcp 1.2.3.4:443: timeout", SyncNetworkError},
		{"temporary failure in name resolution", SyncNetworkError},
		{"ERROR: prior lock file found: /foo/bar.lock", SyncLockError},
		{"ERROR cannot find prior Path1 or Path2 listings, aborting", SyncResyncNeeded},
		{"Some other random error message", SyncUnknownError},
	}
	for _, test := range cases {
		require.Equal(t, test.want, DetermineSyncResult(test.output), test.output)
	}
}

func TestClassifySyncResult(t *testing.T) {
	cases := []struct {
		code   int
		output string
		want   SyncResult
	}{
		{0, "", SyncSuccess},
		{9, "", SyncSuccess},
		{5, "", SyncNetworkError},
		{8, "", SyncLimitsExceeded},
		{10, "", SyncLimitsExceeded},
		{2, "", SyncFatalError},
		{3, "", SyncFatalError},
		{4, "", SyncFatalError},
		{6, "", SyncFatalError},
		{7, "", SyncFatalError},
		{1, "error: invalid_grant", SyncAuthError},
		{1, "ERROR : Safety abort: too many deletes (>50%, 4 of 6) on Path1", SyncMaxDeleteReached},
		{7, "Failed to bisync: --max-delete threshold reached", SyncMaxDeleteReached},
		{7, "Failed to bisync: --max-delete-size threshold reached", SyncMaxDeleteReached},
	}
	for _, test := range cases {
		require.Equal(t, test.want, ClassifySyncResult(test.code, test.output), "exit %d: %s", test.code, test.output)
	}
}

func TestSyncResultRoundtrip(t *testing.T) {
	for _, value := range []SyncResult{
		SyncSuccess, SyncAuthError, SyncLockError, SyncResyncNeeded, SyncMaxDeleteReached,
		SyncNetworkError, SyncProcessCrash, SyncMarkerError, SyncFatalError,
		SyncLimitsExceeded, SyncUnknownError,
	} {
		require.Equal(t, value, ParseSyncResult(value.String()))
	}
}

func TestRcloneOutputParsing(t *testing.T) {
	t.Run("deletions", func(t *testing.T) {
		matches := deletionRE.FindAllStringSubmatch(strings.Join([]string{
			"2026/09/28 21:22:06 INFO  : file1.txt: Deleted",
			"21:22:06 INFO  : subdir/file2.txt: Deleted",
			"INFO  : filename with spaces.txt: Deleted",
			"INFO  : weird characters !@#$%^&()_+-=.txt: Deleted",
			"INFO  : unicode 🚀.txt: Deleted",
		}, "\n"), -1)
		require.Len(t, matches, 5)
		require.Equal(t, "file1.txt", matches[0][1])
		require.Equal(t, "subdir/file2.txt", matches[1][1])
		require.Equal(t, "unicode 🚀.txt", matches[4][1])
	})

	t.Run("duplicates", func(t *testing.T) {
		dups := ParseDuplicates(strings.Join([]string{
			"NOTICE: file1.txt: Duplicate object found in source",
			"NOTICE: subdir/file2.txt: Duplicate object found in source",
			"NOTICE: file1.txt: Duplicate object found in source",
			"NOTICE: file with spaces.txt: Duplicate object found in source",
			"NOTICE: weird chars !@#$%^&().txt: Duplicate object found in source",
		}, "\n"))
		require.ElementsMatch(t, []string{
			"file with spaces.txt", "file1.txt", "subdir/file2.txt", "weird chars !@#$%^&().txt",
		}, dups)
	})

	t.Run("hash warning", func(t *testing.T) {
		require.True(t, hashWarningRE.MatchString("WARNING: hash unexpectedly blank despite Fs support\nother"))
		require.False(t, hashWarningRE.MatchString("no warning here"))
	})

	t.Run("lock file path", func(t *testing.T) {
		matches := lockFileRE.FindStringSubmatch("ERROR: prior lock file found: \x1B[31m/tmp/bisync/lockfile.lck\x1B[0m")
		require.Len(t, matches, 2)
		require.Equal(t, "/tmp/bisync/lockfile.lck", ansiEscapeRE.ReplaceAllString(matches[1], ""))
	})

	t.Run("config sections", func(t *testing.T) {
		matches := rcloneConfigSectionRE.FindAllStringSubmatch("[example-remote]\ntype = mega\n[drive]\ntype = drive\n", -1)
		require.Len(t, matches, 2)
		require.Equal(t, "example-remote", matches[0][1])
		require.Equal(t, "drive", matches[1][1])
	})
}

func TestSanitizeDeletionPath(t *testing.T) {
	cases := map[string]string{
		"2026/09/28 21:22:06 INFO  : test/afesfse.json":       "test/afesfse.json",
		"21:22:06 INFO  : subdir/file2.txt":                   "subdir/file2.txt",
		"INFO  : filename with spaces.txt":                    "filename with spaces.txt",
		"\x1b[32m2026/09/28 21:22:06 INFO  :\x1b[0m file.txt": "file.txt",
		"plain/path.txt": "plain/path.txt",
		"":               "",
	}
	for input, want := range cases {
		require.Equal(t, want, sanitizeDeletionPath(input), "input %q", input)
	}
}

func TestReadRecordedDeletionsSanitizesLegacyEntries(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())

	localPath := "/tmp/test-legacy-deletions"
	pathID := config.GetPathID(localPath)
	historyDir := config.HistoryDir()
	testutil.MustMkdirAll(t, historyDir)
	testutil.MustWriteFile(t, filepath.Join(historyDir, pathID+".deleted"), []byte(
		"2026-09-28T19:22:07Z|2026/09/28 21:22:06 INFO  : test/afesfse.json\n"+
			"2026-09-28T19:22:08Z|clean.txt\n"))

	files := readRecordedDeletions(localPath)
	require.Len(t, files, 2)
	require.Equal(t, "clean.txt", files[0].Path, "entries are returned newest first")
	require.Equal(t, "test/afesfse.json", files[1].Path)
	require.Equal(t, types.StatusDeleted, files[1].Status)
}

func TestParseAndStoreDeletionsStripsLogPrefix(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())

	localPath := "/tmp/test-deletion-log"
	parseAndStoreDeletions(localPath, strings.Join([]string{
		"2026/09/28 21:22:06 INFO  : test/afesfse.json: Deleted",
		"2026/09/28 21:22:07 INFO  : clean.txt: Deleted",
	}, "\n"))

	pathID := config.GetPathID(localPath)
	delFile := filepath.Join(config.HistoryDir(), pathID+".deleted")
	raw, err := os.ReadFile(delFile)
	require.NoError(t, err)

	lines := strings.Split(strings.TrimSpace(string(raw)), "\n")
	require.Len(t, lines, 2)
	require.Equal(t, "test/afesfse.json", strings.SplitN(lines[0], "|", 2)[1])
	require.Equal(t, "clean.txt", strings.SplitN(lines[1], "|", 2)[1])
}

func TestMaxDeleteFailureHasPersistentExplicitStatus(t *testing.T) {
	w, _, cfg, localPath := newMarkerWatcher(t, nil)
	w.handleSyncFailure(localPath, "NOTICE: Failed to bisync: too many deletes", 1, syncSourceWatcher)

	remote := configForPath(cfg, localPath)
	status := getRemoteStatus(cfg, remote, w.state.getRemoteState(localPath), w.ReadDiskState(config.GetPathID(localPath)))
	require.True(t, status.MaxDeleteReached)
	require.True(t, status.IsCriticalError)
	require.Contains(t, status.DisplayText, "DELETE LIMIT REACHED")
}

func TestGetResyncCommandIncludesBackupDirs(t *testing.T) {
	tmp := t.TempDir()
	cfg := config.DefaultAppConfig()
	cfg.RcloneWatcher.Remotes = []config.RcloneRemoteConfig{{
		LocalPath:       tmp,
		RemotePath:      "example-remote:sync",
		LocalBackupDir:  "/tmp/backup1",
		RemoteBackupDir: "example-remote:backup2",
	}}
	w, _ := New(&cfg, make(chan struct{}, 1))
	cmd := w.GetResyncCommand(tmp)

	require.Contains(t, cmd, rcloneFlagBackupDir1)
	require.Contains(t, cmd, "/tmp/backup1")
	require.Contains(t, cmd, rcloneFlagBackupDir2)
	require.Contains(t, cmd, "example-remote:backup2")
}

func TestLockFailurePreservesLockFileAndRecordsStatus(t *testing.T) {
	marker := ".omnitray-bisync-aabbccdd11223344"
	w, triggerCh, cfg, localPath := newMarkerWatcher(t, &marker)
	cfg.RcloneWatcher.LockErrorThreshold = 1
	lockPath := filepath.Join(t.TempDir(), "active.lck")
	testutil.MustWriteFile(t, lockPath, []byte("active lock"))

	w.handleSyncFailure(localPath, "ERROR: prior lock file found: "+lockPath, 7, syncSourceWatcher)

	testutil.NeverReceive(t, triggerCh, 250*time.Millisecond)
	require.FileExists(t, lockPath, "lock file must NOT be deleted automatically on failure threshold")
	st := w.ReadDiskState(config.GetPathID(localPath))
	require.Equal(t, lockPath, st.LockPath)
}

func TestApplyFixLock(t *testing.T) {
	t.Run("refuses while bisync is active", func(t *testing.T) {
		w, triggerCh, _, localPath := newMarkerWatcher(t, nil)
		lockPath := filepath.Join(t.TempDir(), "active.lck")
		testutil.MustWriteFile(t, lockPath, []byte("active"))
		w.mutateDiskState(localPath, func(st *RemoteDiskState) {
			st.LockPath = lockPath
			st.PID = os.Getpid()
		})

		w.applyFixLock(localPath)
		testutil.NeverReceive(t, triggerCh, 250*time.Millisecond)
		require.FileExists(t, lockPath)
	})

	t.Run("removes stale lock and queues recovery", func(t *testing.T) {
		w, triggerCh, _, localPath := newMarkerWatcher(t, nil)
		w.mu.Lock()
		w.state.running = true
		w.publishSnapshotLocked()
		w.mu.Unlock()

		lockPath := filepath.Join(t.TempDir(), "stale.lck")
		testutil.MustWriteFile(t, lockPath, []byte("stale"))
		w.mutateDiskState(localPath, func(st *RemoteDiskState) { st.LockPath = lockPath })

		w.applyFixLock(localPath)

		cmd := testutil.ReceiveEventually(t, triggerCh, time.Second)
		require.Equal(t, CmdBisync, cmd.CmdType)
		require.True(t, cmd.Force)
		require.False(t, cmd.Resync, "fix lock recovery must be non-destructive")
		require.NoFileExists(t, lockPath)
	})
}

func TestCancelSyncByRemote(t *testing.T) {
	w, _, _, localPath := newMarkerWatcher(t, nil)
	cancelled := false
	w.mu.Lock()
	w.state.syncCancels[localPath] = func() { cancelled = true }
	w.publishSnapshotLocked()
	w.mu.Unlock()

	w.CancelSyncByRemote("test:sync/")
	require.True(t, cancelled)

	cancelled = false
	w.CancelSyncByRemote("test:sync")
	require.True(t, cancelled, "matching must ignore a trailing slash")
}

func TestFilterExcludeArgs(t *testing.T) {
	cases := []struct {
		input, expected []string
	}{
		{[]string{"--exclude", "*.tmp", "--compare", "size,modtime", "--exclude", "*.bak"}, []string{"--exclude", "*.tmp", "--exclude", "*.bak"}},
		{[]string{"--exclude-from", "/path/exclude-file.txt", "--verbose"}, []string{"--exclude-from", "/path/exclude-file.txt"}},
		{[]string{"--exclude=*.tmp", "--exclude-from=/tmp/excludes"}, []string{"--exclude=*.tmp", "--exclude-from=/tmp/excludes"}},
		{[]string{"--verbose", "--retries", "3"}, nil},
	}
	for _, test := range cases {
		require.Equal(t, test.expected, filterExcludeArgs(test.input))
	}
}

func TestShellJoin(t *testing.T) {
	cases := []struct {
		input    []string
		expected string
	}{
		{[]string{"rclone", "bisync", "/path"}, "rclone bisync /path"},
		{[]string{"cmd", "arg with space"}, "cmd 'arg with space'"},
		{[]string{"cmd", `it's`}, `cmd 'it'\''s'`},
		{[]string{"cmd", "arg*glob"}, "cmd 'arg*glob'"},
		{[]string{"cmd", "echo; rm -rf /"}, "cmd 'echo; rm -rf /'"},
		{[]string{"cmd", "$HOME"}, "cmd '$HOME'"},
		{[]string{"cmd", ""}, "cmd ''"},
		{nil, ""},
	}
	for _, test := range cases {
		require.Equal(t, test.expected, shellJoin(test.input))
	}
}

func TestIsRemoteEnabled(t *testing.T) {
	hostname, _ := os.Hostname()
	cases := []struct {
		name      string
		hostnames []string
		want      bool
	}{
		{"no hostnames", nil, true},
		{"matching hostname", []string{hostname}, true},
		{"other hostname", []string{"nonexistent-hostname-12345"}, false},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			remote := config.RcloneRemoteConfig{LocalPath: "/tmp/test", RemotePath: "example-remote:sync", Hostnames: test.hostnames}
			require.Equal(t, test.want, IsRemoteEnabled(&remote))
		})
	}
}

func TestNormalizeWatcherExcludePrefix(t *testing.T) {
	cases := []struct{ root, pattern, expected string }{
		{"/home/user/sync", "subdir/**", "/home/user/sync/subdir"},
		{"/home/user/sync", "./subdir/**", "/home/user/sync/subdir"},
		{"/home/user/sync", "subdir/*", "/home/user/sync/subdir"},
		{"/home/user/sync", "subdir", "/home/user/sync/subdir"},
		{"/home/user/sync/", "subdir", "/home/user/sync/subdir"},
		{"/home/user/sync", "", "/home/user/sync"},
		{"/home/user/sync", "*", "/home/user/sync"},
		{"/home/user/sync", "**", "/home/user/sync"},
	}
	for _, test := range cases {
		require.Equal(t, test.expected, NormalizeWatcherExcludePrefix(test.root, test.pattern))
	}
}

func TestPathIsExcluded(t *testing.T) {
	cases := []struct {
		path     string
		patterns []string
		excluded bool
	}{
		{"/home/user/sync/node_modules/foo", []string{"/home/user/sync/node_modules"}, true},
		{"/home/user/sync/other/file.txt", []string{"/home/user/sync/node_modules"}, false},
		{"/home/user/sync/node_modules", []string{"/home/user/sync/node_modules"}, true},
		{"/home/user/sync/anything", nil, false},
		{"/home/user/sync/file.txt", []string{"/home/user/sync/*.txt"}, true},
		{"/home/user/sync/subdir/file.txt", []string{"/home/user/sync/*"}, true},
		{"/home/user/sync/subdir/file.txt", []string{"/home/user/sync/subdir/*.txt"}, true},
		{"/home/user/sync/file.txt", []string{"/home/user/sync/?.txt"}, false},
		{"/home/user/sync/a.txt", []string{"/home/user/sync/?.txt"}, true},
		{"/home/user/sync/subdir/file.txt", []string{"/home/user/sync/**"}, true},
	}
	for _, test := range cases {
		require.Equal(t, test.excluded, PathIsExcluded(test.path, test.patterns), "%s vs %v", test.path, test.patterns)
	}
}

func TestAddRecursiveWatchesRespectsIgnoredDirs(t *testing.T) {
	require.True(t, isIgnoredDirName(filepath.Join("/tmp", ".git")))
	require.True(t, isIgnoredDirName(filepath.Join("/tmp", "node_modules")))
	require.False(t, isIgnoredDirName(filepath.Join("/tmp", "subdir1")))
}

func TestAddRecursiveWatches(t *testing.T) {
	t.Run("follows directory symlinks", func(t *testing.T) {
		tmp := t.TempDir()
		realDir := filepath.Join(tmp, "real_target")
		testutil.MustMkdirAll(t, realDir)
		root := filepath.Join(tmp, "watched_root")
		testutil.MustMkdirAll(t, root)
		symlinkPath := filepath.Join(root, "symlinked_folder")
		if err := os.Symlink(realDir, symlinkPath); err != nil {
			t.Skip("symlinks not supported:", err)
		}
		fw := newTestFSWatcher(t)
		require.Zero(t, addRecursiveWatches(t.Context(), fw, root, root, nil, 5))
		require.Contains(t, fw.WatchList(), symlinkPath)
	})

	cases := []struct {
		name     string
		startDir string
		baseline string
		depth    int
		excluded string
		wantSkip string
	}{
		{"max depth", "", "", 2, "", "/c"},
		{"baseline root", "a/b", "", 2, "", "/c"},
		{"excluded prefix", "", "", 2, "Playlists", "/Playlists"},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			tmp := t.TempDir()
			testutil.MustMkdirAll(t, filepath.Join(tmp, "a", "b", "c"))
			testutil.MustMkdirAll(t, filepath.Join(tmp, "Playlists"))
			testutil.MustMkdirAll(t, filepath.Join(tmp, "Artist"))
			startDir, baseline := tmp, tmp
			if test.startDir != "" {
				startDir = filepath.Join(tmp, filepath.FromSlash(test.startDir))
			}
			if test.baseline != "" {
				baseline = filepath.Join(tmp, filepath.FromSlash(test.baseline))
			}
			var excluded []string
			if test.excluded != "" {
				excluded = []string{filepath.Join(tmp, test.excluded)}
			}

			fw := newTestFSWatcher(t)
			require.Zero(t, addRecursiveWatches(t.Context(), fw, startDir, baseline, excluded, test.depth))
			for _, watched := range fw.WatchList() {
				require.NotEqual(t, test.wantSkip, filepath.Base(watched), "must not watch %s", watched)
				if test.excluded != "" {
					require.False(t, strings.HasPrefix(watched, filepath.Join(tmp, "Playlists")),
						"excluded directory must not be watched: %s", watched)
				}
			}
		})
	}
}

func newTestFSWatcher(t *testing.T) *fsnotify.Watcher {
	t.Helper()
	fw, err := fsnotify.NewWatcher()
	if err != nil {
		t.Skip("cannot create fsnotify watcher:", err)
	}
	t.Cleanup(func() { fw.Close() })
	return fw
}

func TestOnFileChangedForRemotes(t *testing.T) {
	cases := []struct {
		name     string
		exclude  bool
		change   func(root string) string
		recorded bool
	}{
		{"matching path", false, func(root string) string { return filepath.Join(root, "file.txt") }, true},
		{"non-matching path", false, func(string) string { return "/other/path/file.txt" }, false},
		{"excluded prefix", true, func(root string) string { return filepath.Join(root, "excluded", "file.txt") }, false},
		{"prefix must end on a path boundary", false, func(root string) string { return root + "2/file.mp3" }, false},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			root := t.TempDir()
			remote := config.RcloneRemoteConfig{LocalPath: root, RemotePath: "example-remote:sync"}
			if test.exclude {
				remote.WatcherExcludePrefixes = []string{filepath.Join(root, "excluded")}
			}
			w, _ := New(&config.AppConfig{RcloneWatcher: config.RcloneWatcherConfig{
				Remotes: []config.RcloneRemoteConfig{remote},
			}}, make(chan struct{}, 16))
			w.mu.Lock()
			w.state.resolvedPaths[root] = root
			if test.name == "matching path" {
				w.state.syncCancels[root] = func() {}
			}
			w.mu.Unlock()

			w.onFileChangedForRemotes(test.change(root), w.Cfg.RcloneWatcher.Remotes)

			w.mu.RLock()
			recorded := w.state.changedPaths[root]
			w.mu.RUnlock()
			require.Equal(t, test.recorded, recorded)
		})
	}

	t.Run("dedupes repeated events", func(t *testing.T) {
		root := t.TempDir()
		w, _ := New(&config.AppConfig{RcloneWatcher: config.RcloneWatcherConfig{
			Remotes: []config.RcloneRemoteConfig{{LocalPath: root, RemotePath: "example-remote:sync"}},
		}}, make(chan struct{}, 16))
		w.mu.Lock()
		w.state.resolvedPaths[root] = root
		w.mu.Unlock()
		for i := range 10 {
			w.onFileChangedForRemotes(filepath.Join(root, fmt.Sprintf("file%d.txt", i)), w.Cfg.RcloneWatcher.Remotes)
		}
		require.Len(t, w.state.changedPaths, 1)
	})
}

func TestStartFileWatchingEmitsCreatedFileEvents(t *testing.T) {
	w, _, _, localPath := newMarkerWatcher(t, nil)
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	fileChangeCh := make(chan string, 16)
	fsWatcher := w.startFileWatching(ctx, fileChangeCh)
	require.NotNil(t, fsWatcher)
	defer fsWatcher.Close()

	filePath := filepath.Join(localPath, "created.txt")
	require.NoError(t, os.WriteFile(filePath, []byte("content"), 0o644))
	deadline := time.After(2 * time.Second)
	for {
		select {
		case changedPath := <-fileChangeCh:
			if changedPath == filePath {
				return
			}
		case <-deadline:
			t.Fatalf("filesystem watcher did not emit an event for %q", filePath)
		}
	}
}

func TestEmitStatusUpdate(t *testing.T) {
	statusUpdateCh := make(chan struct{}, 100)
	w, _ := New(&config.AppConfig{}, statusUpdateCh)

	var wg sync.WaitGroup
	for range 20 {
		wg.Add(1)
		go func() {
			defer wg.Done()
			w.emitStatusUpdate()
		}()
	}
	wg.Wait()
	require.NotEmpty(t, len(statusUpdateCh), "concurrent updates must not panic and must notify")
}

func TestActiveBisyncCount(t *testing.T) {
	w, _ := New(&config.AppConfig{}, make(chan struct{}, 1))
	require.Zero(t, w.ActiveBisyncCount())

	w.mu.Lock()
	w.state.syncCancels["/tmp/a"] = func() {}
	w.state.syncCancels["/tmp/b"] = func() {}
	w.publishSnapshotLocked()
	w.mu.Unlock()
	require.Equal(t, 2, w.ActiveBisyncCount())
}

func TestSortFilesByModTime(t *testing.T) {
	now := time.Now().UTC()
	files := []types.FileChange{
		{Path: "old.txt", ModifiedTime: ptr(now.Add(-3 * time.Hour))},
		{Path: "new.txt", ModifiedTime: ptr(now.Add(-1 * time.Hour))},
		{Path: "mid.txt", ModifiedTime: ptr(now.Add(-2 * time.Hour))},
		{Path: "z-no-time.txt"},
		{Path: "a-no-time.txt"},
	}
	sortFilesByModTime(files)
	require.Equal(t, []string{"new.txt", "mid.txt", "old.txt", "a-no-time.txt", "z-no-time.txt"},
		[]string{files[0].Path, files[1].Path, files[2].Path, files[3].Path, files[4].Path})

	// Equal timestamps must also break deterministically, not by input order.
	tied := []types.FileChange{
		{Path: "b.txt", ModifiedTime: ptr(now)},
		{Path: "a.txt", ModifiedTime: ptr(now)},
	}
	sortFilesByModTime(tied)
	require.Equal(t, []string{"a.txt", "b.txt"}, []string{tied[0].Path, tied[1].Path})
}

func TestDecodeLatestLsjsonFiles(t *testing.T) {
	t.Run("keeps the newest limit", func(t *testing.T) {
		base := time.Date(2026, 7, 20, 12, 0, 0, 0, time.UTC)
		var b strings.Builder
		b.WriteString("[")
		for i := range 50 {
			if i > 0 {
				b.WriteString(",")
			}
			fmt.Fprintf(&b, `{"Path":"file-%02d.txt","ModTime":"%s"}`, i, base.Add(time.Duration(i)*time.Minute).Format(time.RFC3339))
		}
		b.WriteString("]")

		files := decodeLatestLsjsonFiles(b.String(), 30)
		require.Len(t, files, 30)
		require.Equal(t, "file-49.txt", files[0].Path)
		require.Equal(t, "file-20.txt", files[29].Path)
	})

	t.Run("sorts nil times last", func(t *testing.T) {
		files := decodeLatestLsjsonFiles(`[
			{"Path":"no-time.txt"},
			{"Path":"has-time.txt","ModTime":"2026-07-20T12:00:00Z"}
		]`, 30)
		require.Equal(t, []string{"has-time.txt", "no-time.txt"}, []string{files[0].Path, files[1].Path})
	})
}

func TestFetchLsjsonInfoUsesRemotePathWithoutNameTransformations(t *testing.T) {
	localPath := t.TempDir()
	remote := makeRemoteCfg(localPath)
	w, _, _, _ := newMarkerWatcher(t, nil)
	argsCh := make(chan []string, 1)
	w.commander = commanderFunc(func(_ context.Context, _ string, args []string) (string, int, error) {
		argsCh <- append([]string(nil), args...)
		return `[{"Path":".machine-specific/host-a/.config/rclone/configs/~_Dropbox_sync.conf","ModTime":"2026-08-28T12:00:00Z"}]`, 0, nil
	})
	done := make(chan lsjsonDone, 1)

	w.fetchLsjsonInfo(remote, done)

	args := testutil.ReceiveEventually(t, argsCh, time.Second)
	require.Equal(t, remote.RemotePath, args[3])
	result := testutil.ReceiveEventually(t, done, time.Second)
	require.Len(t, result.files, 1)
	require.Equal(t, ".machine-specific/host-a/.config/rclone/configs/~_Dropbox_sync.conf", result.files[0].Path)
}

func TestFailedLsjsonPreservesCachedLatestFiles(t *testing.T) {
	isolateXDGDirs(t)
	localPath := t.TempDir()
	remote := makeRemoteCfg(localPath)
	w, _, _, _ := newMarkerWatcher(t, nil)
	w.Cfg.RcloneWatcher.Remotes = []config.RcloneRemoteConfig{*remote}

	cached := []types.FileChange{{Path: "keep-me.txt", Status: types.StatusModified}}
	w.withRemoteState(localPath, func(rs *RemoteState) { rs.LatestFiles = cached })
	w.mu.Lock()
	w.publishSnapshotLocked()
	w.mu.Unlock()

	w.commander = commanderFunc(func(context.Context, string, []string) (string, int, error) {
		return "2026/11/16 12:00:00 ERROR : directory not found", 3, nil
	})
	done := make(chan lsjsonDone, 1)
	w.fetchLsjsonInfo(remote, done)
	result := testutil.ReceiveEventually(t, done, time.Second)
	require.False(t, result.ok)
	require.Nil(t, result.files)

	w.onLsjsonFinished(result, make(chan syncDone, 1), make(chan aboutDone, 1), make(chan lsjsonDone, 1))
	got := w.GetLatestFiles(localPath)
	require.Len(t, got, 1)
	require.Equal(t, "keep-me.txt", got[0].Path)
}

func TestLoadLsjsonCacheFromDiskPublishesLatestFiles(t *testing.T) {
	isolateXDGDirs(t)
	localPath := t.TempDir()
	remote := makeRemoteCfg(localPath)
	w, _, _, _ := newMarkerWatcher(t, nil)
	w.Cfg.RcloneWatcher.Remotes = []config.RcloneRemoteConfig{*remote}

	cached := []types.FileChange{{Path: "cached.txt", Status: types.StatusModified}}
	w.lsjsonCache.SaveLsjson(localPath, cached)
	require.Empty(t, w.GetLatestFiles(localPath))

	w.loadLsjsonCacheFromDisk()

	// The widget reads the published snapshot, so restoring the cache must
	// rebuild it rather than only updating the internal remote state.
	got := w.GetLatestFiles(localPath)
	require.Len(t, got, 1)
	require.Equal(t, "cached.txt", got[0].Path)
}

func TestMarkerFileInLsfOutput(t *testing.T) {
	output := ".omnitray-bisync-1234567890abcdef\nother-file.txt\n"
	require.True(t, MarkerFileInLsfOutput(output, ".omnitray-bisync-1234567890abcdef"))
	require.False(t, MarkerFileInLsfOutput(output, ".omnitray-bisync-0000000000000000"))
}

func TestGetMarkerFile(t *testing.T) {
	configured := ".omnitray-bisync-configname00000000"
	cases := []struct {
		name    string
		marker  *string
		path    string
		want    string
		wantNil bool
	}{
		{"falls back to generated hash", nil, "self", "", false},
		{"returns configured name", &configured, "self", configured, false},
		{"unknown path", nil, "/tmp/nonexistent-path-xyz", "", true},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			w, _, _, localPath := newMarkerWatcher(t, test.marker)
			path := localPath
			if test.path != "self" {
				path = test.path
			}
			got := w.GetMarkerFile(path)
			if test.wantNil {
				require.Nil(t, got)
				return
			}
			require.NotNil(t, got, "a configured remote must never sync without a marker")
			want := test.want
			if want == "" {
				want = config.MarkerFileName(localPath)
			}
			require.Equal(t, want, *got)
		})
	}
}

func TestValidateRcloneConfig(t *testing.T) {
	tmp := t.TempDir()
	configFile := filepath.Join(tmp, "test.conf")
	mega, drive := "example-remote", "drive"
	valid := "[example-remote]\ntype = mega\n"

	cases := []struct {
		name    string
		content string
		remote  *string
		want    bool
	}{
		{"matching section", valid, &mega, true},
		{"non-matching section", valid, &drive, false},
		{"nil expected remote", valid, nil, true},
		{"empty config", "", nil, false},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			testutil.MustWriteFile(t, configFile, []byte(test.content))
			require.Equal(t, test.want, validateRcloneConfig(configFile, test.remote))
		})
	}
	require.False(t, validateRcloneConfig(filepath.Join(tmp, "nonexistent.conf"), nil))
}

func TestWriteSyncTimestamp(t *testing.T) {
	t.Setenv("XDG_CACHE_HOME", t.TempDir())
	now := time.Now().UTC()
	writeSyncTimestamp("/tmp/test-remote", now)

	raw, err := os.ReadFile(config.PluginCacheDir(config.GetPathID("/tmp/test-remote") + ".synced"))
	require.NoError(t, err)
	parsed, err := time.Parse(time.RFC3339, strings.TrimSpace(string(raw)))
	require.NoError(t, err)
	require.WithinDuration(t, now, parsed, time.Second)
}

func TestLogSyncResult(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())
	localPath := "/tmp/test-log-roundtrip"
	logSyncResult(localPath, SyncSuccess, syncSourceWatcher, "details here")
	logSyncResult(localPath, SyncAuthError, "", "auth failed")

	history := GetSyncHistoryUncached(localPath)
	require.Len(t, history, 2)
	require.Equal(t, SyncAuthError, history[0].Result, "most recent first")
	require.Equal(t, SyncSuccess, history[1].Result)

	// Old-format entries without a source column must still parse.
	pathID := config.GetPathID("/tmp/test-backwards")
	historyDir := config.HistoryDir()
	testutil.MustMkdirAll(t, historyDir)
	testutil.MustWriteFile(t, filepath.Join(historyDir, pathID+".log"),
		[]byte("2024-01-01T12:00:00Z,SUCCESS\n2024-01-01T12:05:00Z,AUTH_ERROR\n"))
	require.Len(t, GetSyncHistoryUncached("/tmp/test-backwards"), 2)
}

func TestGetRemoteStatus(t *testing.T) {
	cfg := makeConfig(500, 5*time.Minute)
	const mib = 1024 * 1024
	zero, twoHundred := uint64(0), uint64(200)

	cases := []struct {
		name   string
		mutate func(*config.RcloneRemoteConfig, *RemoteState)
		check  func(*testing.T, RemoteStatus)
	}{
		{"free space below threshold alerts", func(_ *config.RcloneRemoteConfig, rs *RemoteState) {
			rs.AboutInfo = &aboutCacheEntry{Free: 499 * mib, Total: 50 * 1024 * mib}
		}, func(t *testing.T, s RemoteStatus) { require.True(t, s.IsStorageAlert) }},
		{"free space above threshold is quiet", func(_ *config.RcloneRemoteConfig, rs *RemoteState) {
			rs.AboutInfo = &aboutCacheEntry{Free: 501 * mib}
		}, func(t *testing.T, s RemoteStatus) { require.False(t, s.IsStorageAlert) }},
		{"missing about info is quiet", func(*config.RcloneRemoteConfig, *RemoteState) {},
			func(t *testing.T, s RemoteStatus) { require.False(t, s.IsStorageAlert) }},
		{"per-remote opt-out disables alert", func(remote *config.RcloneRemoteConfig, rs *RemoteState) {
			remote.Overrides.StorageAlertFreeMB = &zero
			rs.AboutInfo = &aboutCacheEntry{Free: 10 * mib}
		}, func(t *testing.T, s RemoteStatus) { require.False(t, s.IsStorageAlert) }},
		{"per-remote custom threshold", func(remote *config.RcloneRemoteConfig, rs *RemoteState) {
			remote.Overrides.StorageAlertFreeMB = &twoHundred
			rs.AboutInfo = &aboutCacheEntry{Free: 150 * mib}
		}, func(t *testing.T, s RemoteStatus) { require.True(t, s.IsStorageAlert) }},
		{"storage alert is set while paused", func(_ *config.RcloneRemoteConfig, rs *RemoteState) {
			rs.AboutInfo = &aboutCacheEntry{Free: 200 * mib}
			rs.IsPaused = true
		}, func(t *testing.T, s RemoteStatus) {
			require.True(t, s.IsPaused)
			require.True(t, s.IsStorageAlert)
		}},
		{"old successful sync is overdue", func(_ *config.RcloneRemoteConfig, rs *RemoteState) {
			rs.LastOKSyncTime = time.Now().Add(-601 * time.Second)
		}, func(t *testing.T, s RemoteStatus) { require.True(t, s.IsOverdue) }},
		{"recent successful sync is not overdue", func(_ *config.RcloneRemoteConfig, rs *RemoteState) {
			rs.LastOKSyncTime = time.Now().Add(-59 * time.Second)
		}, func(t *testing.T, s RemoteStatus) { require.False(t, s.IsOverdue) }},
		{"never synced is not overdue", func(*config.RcloneRemoteConfig, *RemoteState) {},
			func(t *testing.T, s RemoteStatus) { require.False(t, s.IsOverdue) }},
		{"syncing is not overdue", func(_ *config.RcloneRemoteConfig, rs *RemoteState) {
			rs.LastOKSyncTime = time.Now().Add(-9999 * time.Second)
			rs.SyncStartTime = time.Now().Add(-10 * time.Second)
		}, func(t *testing.T, s RemoteStatus) {
			require.True(t, s.IsSyncing)
			require.False(t, s.IsOverdue)
		}},
		{"duplicates are copied", func(_ *config.RcloneRemoteConfig, rs *RemoteState) {
			rs.DuplicateFiles = []string{"dup1.txt", "dup2.txt"}
		}, func(t *testing.T, s RemoteStatus) { require.Len(t, s.Duplicates, 2) }},
		{"hash warning is copied", func(_ *config.RcloneRemoteConfig, rs *RemoteState) {
			rs.HasHashWarning = true
		}, func(t *testing.T, s RemoteStatus) { require.True(t, s.HasHashWarning) }},
		{"marker error is copied", func(_ *config.RcloneRemoteConfig, rs *RemoteState) {
			rs.IsMarkerError = true
		}, func(t *testing.T, s RemoteStatus) { require.True(t, s.IsMarkerError) }},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			remote := makeRemoteCfg(filepath.Join("/tmp", "rs-"+strings.ReplaceAll(test.name, " ", "-")))
			state := makeWatcherState()
			rs := state.getRemoteState(remote.LocalPath)
			test.mutate(remote, rs)
			test.check(t, getRemoteStatus(cfg, remote, rs, RemoteDiskState{}))
		})
	}
}

func TestOnAboutFinishedPreservesOldData(t *testing.T) {
	w, _ := New(&config.AppConfig{}, make(chan struct{}, 16))
	localPath := "/tmp/test-about-cache"
	channels := func() (chan syncDone, chan aboutDone, chan lsjsonDone) {
		return make(chan syncDone, 1), make(chan aboutDone, 1), make(chan lsjsonDone, 1)
	}

	syncDoneCh, aboutDoneCh, lsjsonDoneCh := channels()
	w.onAboutFinished(aboutDone{localPath: localPath, rootRemote: "test-remote", data: &aboutResponse{
		Free: ptr(int64(1000)), Total: ptr(int64(5000)), Used: ptr(int64(4000)),
	}}, syncDoneCh, aboutDoneCh, lsjsonDoneCh)
	first := w.state.getRemoteState(localPath).AboutInfo
	require.Equal(t, int64(1000), first.Free)
	require.Equal(t, int64(4000), first.Used)

	w.onAboutFinished(aboutDone{localPath: localPath, rootRemote: "test-remote", data: &aboutResponse{
		Free: ptr(int64(-1)), Total: ptr(int64(5000)), Used: ptr(int64(-1)),
	}}, syncDoneCh, aboutDoneCh, lsjsonDoneCh)
	second := w.state.getRemoteState(localPath).AboutInfo
	require.Equal(t, int64(1000), second.Free, "missing values must preserve the previous entry")
	require.Equal(t, int64(4000), second.Used)
}

func TestHasLiveBisync(t *testing.T) {
	require.True(t, processIsAlive(os.Getpid()))
	require.False(t, processIsAlive(0))
	require.False(t, processIsAlive(-1))

	livePID := os.Getpid()
	cases := []struct {
		name       string
		pid        int
		wantLive   bool
		wantRemove bool
	}{
		{"no pid file", 0, false, false},
		{"stale pid", 999999999, false, true},
		{"live process", livePID, true, false},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			statusDir := t.TempDir()
			localPath := "/tmp/" + strings.ReplaceAll(test.name, " ", "-")
			pidFile := filepath.Join(statusDir, config.GetPathID(localPath)+".json")
			if test.pid != 0 {
				st := RemoteDiskState{PID: test.pid}
				data, _ := json.Marshal(st)
				testutil.MustWriteFile(t, pidFile, data)
			}
			require.Equal(t, test.wantLive, hasLiveBisync(statusDir, localPath))
			if test.wantRemove {
				st := RemoteDiskState{}
				data, _ := os.ReadFile(pidFile)
				_ = json.Unmarshal(data, &st)
				require.Equal(t, 0, st.PID)
			}
		})
	}
}

func TestDebounceQueuesBisyncsForChangedRemotes(t *testing.T) {
	cases := []struct {
		name    string
		changed map[string]bool
		want    []string
	}{
		{"no changes queue nothing", nil, nil},
		{"one trigger per changed remote", map[string]bool{"/tmp/music": true, "/tmp/docs": true}, []string{"/tmp/music", "/tmp/docs"}},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			w, triggerCh := New(&config.AppConfig{RcloneWatcher: config.RcloneWatcherConfig{
				Remotes: []config.RcloneRemoteConfig{
					{LocalPath: "/tmp/music", RemotePath: "test:music"},
					{LocalPath: "/tmp/docs", RemotePath: "test:docs"},
				},
			}}, make(chan struct{}, 10))
			w.mu.Lock()
			for path, changed := range test.changed {
				w.state.changedPaths[path] = changed
			}
			w.mu.Unlock()

			w.onDebounceTimeout()

			received := map[string]QueuedCommand{}
			for len(triggerCh) > 0 {
				cmd := <-triggerCh
				received[cmd.LocalPath] = cmd
			}
			require.Len(t, received, len(test.want))
			for _, path := range test.want {
				cmd, ok := received[path]
				require.True(t, ok, "no trigger queued for %q", path)
				require.Equal(t, CmdBisync, cmd.CmdType)
				require.True(t, cmd.FromWatcher)
			}
		})
	}
}

func TestOnPeriodicSync(t *testing.T) {
	cases := []struct {
		name        string
		interval    time.Duration
		override    time.Duration
		lastAttempt time.Duration
		wantTrigger bool
	}{
		{name: "default interval ignores recent attempts", interval: 180 * time.Second, lastAttempt: time.Second, wantTrigger: true},
		{name: "never synced fires", interval: 180 * time.Second, wantTrigger: true},
		{name: "per-remote override waits for its interval", interval: 180 * time.Second, override: 10 * time.Minute, lastAttempt: 100 * time.Second},
		{name: "per-remote override fires once elapsed", interval: 180 * time.Second, override: 10 * time.Minute, lastAttempt: 700 * time.Second, wantTrigger: true},
		{name: "override tolerates ticker jitter", interval: time.Hour, override: time.Hour, lastAttempt: time.Hour - time.Second, wantTrigger: true},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			remote := config.RcloneRemoteConfig{LocalPath: "/tmp/periodic-test", RemotePath: "example-remote:sync"}
			if test.override != 0 {
				remote.Overrides.PeriodicSyncInterval = &test.override
			}
			w, _ := New(&config.AppConfig{RcloneWatcher: config.RcloneWatcherConfig{
				Enabled: true, PeriodicSyncInterval: test.interval,
				Remotes: []config.RcloneRemoteConfig{remote},
			}}, make(chan struct{}, 8))
			w.mu.Lock()
			w.state.resolvedPaths[remote.LocalPath] = remote.LocalPath
			if test.lastAttempt != 0 {
				w.state.getRemoteState(remote.LocalPath).LastAttemptTime = time.Now().Add(-test.lastAttempt)
			}
			w.mu.Unlock()

			w.onPeriodicSync(&remote, remote.PeriodicInterval(test.interval))
			if test.wantTrigger {
				require.Equal(t, remote.LocalPath, testutil.ReceiveEventually(t, w.TriggerCh, 2*time.Second).LocalPath)
			} else {
				testutil.NeverReceive(t, w.TriggerCh, 250*time.Millisecond)
			}
		})
	}
}

func TestPerRemotePeriodicTimers(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		ctx, cancel := context.WithCancel(context.Background())
		defer cancel()
		fast := time.Minute
		cfg := config.DefaultAppConfig()
		cfg.RcloneWatcher.PeriodicSyncInterval = 15 * time.Minute
		cfg.RcloneWatcher.Remotes = []config.RcloneRemoteConfig{
			{LocalPath: "/mount/disk/fast", RemotePath: "fast:", Overrides: config.RemoteOverrides{PeriodicSyncInterval: &fast}},
			{LocalPath: "/mount/disk/normal", RemotePath: "normal:"},
		}
		w, commands := New(&cfg, make(chan struct{}, 1))
		w.startCronEmitter(ctx, make(chan watcherCronEvent, 8))
		synctest.Wait()
		time.Sleep(fast)
		synctest.Wait()
		require.Len(t, commands, 1)
		require.Equal(t, "fast:", (<-commands).RemotePath)

		// A manual sync halfway through the next period postpones this remote
		// only until a minute after the manual attempt.
		time.Sleep(30 * time.Second)
		w.withRemoteState("/mount/disk/fast", func(rs *RemoteState) { rs.LastAttemptTime = time.Now() })
		time.Sleep(30 * time.Second)
		synctest.Wait()
		require.Empty(t, commands)
		time.Sleep(30 * time.Second)
		synctest.Wait()
		require.Len(t, commands, 1)
		require.Equal(t, "fast:", (<-commands).RemotePath)
		time.Sleep(12*time.Minute + 30*time.Second)
		synctest.Wait()
		var normal int
		for len(commands) > 0 {
			if (<-commands).RemotePath == "normal:" {
				normal++
			}
		}
		require.Equal(t, 1, normal)
	})
}

func TestEnqueueCommandConcurrency(t *testing.T) {
	marker := ".omnitray-bisync-aabbccdd11223344"
	w, _, _, localPath := newMarkerWatcher(t, &marker)
	testutil.MustWriteFile(t, filepath.Join(localPath, marker), []byte(""))

	started := make(chan struct{}, 10)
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
		case <-ctx.Done():
			return "", -1, ctx.Err()
		case <-release:
			return "", 0, nil
		}
	}))

	syncDoneCh, aboutDoneCh, lsjsonDoneCh := make(chan syncDone, 10), make(chan aboutDone, 10), make(chan lsjsonDone, 10)
	var wg sync.WaitGroup
	for range 5 {
		wg.Add(1)
		go func() {
			defer wg.Done()
			w.enqueueCommand(QueuedCommand{
				CmdType: CmdBisync, LocalPath: localPath, RemotePath: "test:sync/", Force: true,
			}, syncDoneCh, aboutDoneCh, lsjsonDoneCh)
		}()
	}
	wg.Wait()

	select {
	case <-started:
	case <-time.After(time.Second):
		t.Fatal("expected one bisync command to start")
	}
	select {
	case <-started:
		t.Fatal("expected ONLY one bisync command to start, but multiple did")
	default:
	}
	close(release)
}

func TestProcessNextCommandRateLimitingAndQueueing(t *testing.T) {
	marker := ".omnitray-bisync-aabbccdd11223344"
	w, _, _, localPath := newMarkerWatcher(t, &marker)
	testutil.MustWriteFile(t, filepath.Join(localPath, marker), []byte(""))
	w.SetCommander(markerCommander())

	syncDoneCh, aboutDoneCh, lsjsonDoneCh := make(chan syncDone, 10), make(chan aboutDone, 10), make(chan lsjsonDone, 10)
	rootRemote := "test"
	w.mu.Lock()
	w.state.activeCommands[rootRemote] = CmdBisync
	w.state.commandQueues[rootRemote] = []QueuedCommand{
		{CmdType: CmdBisync, LocalPath: localPath, RemotePath: "test:sync/"},
		{CmdType: CmdAbout, LocalPath: localPath, RemotePath: "test:sync/"},
	}
	w.state.getRemoteState(localPath).LastAttemptTime = time.Now().UTC()
	w.mu.Unlock()

	go w.processNextCommand(rootRemote, syncDoneCh, aboutDoneCh, lsjsonDoneCh)
	select {
	case <-aboutDoneCh:
	case <-time.After(2 * time.Second):
		t.Fatal("expected CmdAbout to run after the bisync was rate-limited")
	}
	w.mu.RLock()
	activeCmd, isBusy := w.state.activeCommands[rootRemote]
	queueLen := len(w.state.commandQueues[rootRemote])
	w.mu.RUnlock()
	require.False(t, isBusy && activeCmd == CmdBisync)
	require.Zero(t, queueLen)
}

func TestEnqueueCommandDropsDuplicates(t *testing.T) {
	w, _, _, localPath := newMarkerWatcher(t, nil)
	syncDoneCh, aboutDoneCh, lsjsonDoneCh := make(chan syncDone, 10), make(chan aboutDone, 10), make(chan lsjsonDone, 10)
	rootRemote := "test"
	w.mu.Lock()
	w.state.activeCommands[rootRemote] = CmdBisync
	w.state.commandQueues[rootRemote] = []QueuedCommand{
		{CmdType: CmdAbout, LocalPath: localPath, RemotePath: "test:sync/"},
	}
	w.mu.Unlock()

	w.enqueueCommand(QueuedCommand{CmdType: CmdAbout, LocalPath: localPath, RemotePath: "test:sync/"},
		syncDoneCh, aboutDoneCh, lsjsonDoneCh)

	w.mu.RLock()
	defer w.mu.RUnlock()
	require.Len(t, w.state.commandQueues[rootRemote], 1)
}

func TestStartSyncAppliesDynamicHeuristics(t *testing.T) {
	marker := ".omnitray-bisync-aabbccdd11223344"
	cases := []struct {
		name     string
		pending  int
		resync   bool
		wantArgs map[string]string
		wantFast bool
	}{
		{"few pending files", 0, false, map[string]string{rcloneFlagTransfers: "1", rcloneFlagCheckers: "2", rcloneFlagBufferSize: "1M"}, false},
		{"moderate pending files", 51, false, map[string]string{rcloneFlagTransfers: "2", rcloneFlagCheckers: "4"}, false},
		{"many pending files", 251, false, map[string]string{
			rcloneFlagTransfers: "4", rcloneFlagCheckers: "8", rcloneFlagMultiThreadStreams: "0",
		}, true},
		{"forced resync", 0, true, nil, false},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			w, _, cfg, localPath := newMarkerWatcher(t, &marker)
			cfg.RcloneWatcher.CommonArgs = []string{rcloneFlagExclude, "*.tmp", rcloneFlagNoTraverse, rcloneFlagCheckers, "16"}
			cfg.RcloneWatcher.Remotes[0].ExtraArgs = []string{rcloneFlagNoTraverse, rcloneFlagTransfers + "=8", rcloneFlagBufferSize, "8M"}
			testutil.MustWriteFile(t, filepath.Join(localPath, marker), []byte(""))
			if test.pending > 0 {
				paths := make([]string, test.pending)
				for i := range paths {
					paths[i] = fmt.Sprintf("file%d.txt", i)
				}
				w.mu.Lock()
				w.restorePendingPathsLocked(localPath, paths)
				w.mu.Unlock()
			}

			argsCh := make(chan []string, 1)
			w.SetCommander(commanderFunc(func(_ context.Context, _ string, args []string) (string, int, error) {
				switch {
				case isSubcommand(args, rcloneCmdBisync):
					argsCh <- append([]string(nil), args...)
				case isSubcommand(args, rcloneCmdLsjson):
					return fileStatJSON, 0, nil
				}
				return "{}", 0, nil
			}))

			syncDoneCh := make(chan syncDone, 1)
			go w.startSync(localPath, false, test.resync, false, syncDoneCh)
			args := testutil.ReceiveEventually(t, argsCh, 2*time.Second)

			require.NotContains(t, args, rcloneFlagNoTraverse, "--no-traverse is incompatible with bisync")
			require.Equal(t, test.wantFast, containsArg(args, rcloneFlagFastList))
			for name, want := range test.wantArgs {
				require.Equal(t, want, argValue(t, args, name))
				require.Equal(t, 1, countArg(args, name), "%s must appear once", name)
			}
			_ = testutil.ReceiveEventually(t, syncDoneCh, 2*time.Second)
		})
	}
}

func TestRemoteDiskStateReadWrite(t *testing.T) {
	tmp := t.TempDir()
	cfg := &config.AppConfig{StatusDir: tmp}
	w, _ := New(cfg, make(chan struct{}, 1))
	localPath := "/tmp/test-remote"
	pathID := config.GetPathID(localPath)

	now := time.Now().UTC().Truncate(time.Second)
	w.mutateDiskState(localPath, func(st *RemoteDiskState) {
		st.State = DiskStateSyncing
		st.PID = 1234
		st.LastSuccess = &now
	})

	st := w.ReadDiskState(pathID)
	require.Equal(t, DiskStateSyncing, st.State)
	require.Equal(t, 1234, st.PID)
	require.NotNil(t, st.LastSuccess)
	require.Equal(t, now, *st.LastSuccess)
}

func TestCachesRoundTrip(t *testing.T) {
	t.Setenv("XDG_CACHE_HOME", t.TempDir())

	aboutPath := "/tmp/about-test"
	entry := &aboutCacheEntry{Free: 1234567, Total: 9876543, Used: 8641976}
	writeAboutCache(aboutPath, entry)
	require.Equal(t, entry, readAboutCache(aboutPath))

	now := time.Now().UTC().Truncate(time.Second)
	lsjsonPath := "/tmp/lsjson-test"
	files := []types.FileChange{
		{Path: "file1.txt", Status: types.StatusModified, ModifiedTime: &now},
		{Path: "file2.txt", Status: types.StatusDeleted},
		{Path: "2026/09/28 21:22:06 INFO  : legacy/file3.txt", Status: types.StatusDeleted},
	}
	writeLsjsonCache(lsjsonPath, files)
	read := readLsjsonCache(lsjsonPath)
	require.Len(t, read, 3)
	require.Equal(t, "file1.txt", read[0].Path)
	require.Equal(t, "legacy/file3.txt", read[2].Path, "legacy log-prefixed cache paths must be repaired")
}

func FuzzDetermineSyncResult(f *testing.F) {
	for _, seed := range []string{"error invalid_grant", "prior lock file found", "Connection failed"} {
		f.Add(seed)
	}
	f.Fuzz(func(_ *testing.T, output string) { _ = DetermineSyncResult(output) })
}

func ptr[T any](v T) *T { return &v }

func containsArg(args []string, name string) bool {
	for _, arg := range args {
		if arg == name || strings.HasPrefix(arg, name+"=") {
			return true
		}
	}
	return false
}

func argValue(t *testing.T, args []string, name string) string {
	t.Helper()
	for i, arg := range args {
		if arg == name {
			require.Less(t, i+1, len(args), "%s is missing a value", name)
			return args[i+1]
		}
		if value, ok := strings.CutPrefix(arg, name+"="); ok {
			return value
		}
	}
	t.Fatalf("%s not found in %v", name, args)
	return ""
}

func countArg(args []string, name string) int {
	count := 0
	for _, arg := range args {
		if arg == name || strings.HasPrefix(arg, name+"=") {
			count++
		}
	}
	return count
}

func makeConfig(storageAlertFreeMB uint64, periodicSyncInterval time.Duration) *config.AppConfig {
	cfg := config.DefaultAppConfig()
	cfg.RcloneWatcher.StorageAlertFreeMB = storageAlertFreeMB
	cfg.RcloneWatcher.PeriodicSyncInterval = periodicSyncInterval
	return &cfg
}

func makeRemoteCfg(localPath string) *config.RcloneRemoteConfig {
	return &config.RcloneRemoteConfig{LocalPath: localPath, RemotePath: "test-remote:test-path"}
}

func makeWatcherState() watcherState {
	return watcherState{
		commandQueues:  make(map[string][]QueuedCommand),
		activeCommands: make(map[string]CommandType),
		syncCancels:    make(map[string]context.CancelFunc),
		changedPaths:   make(map[string]bool),
		resolvedPaths:  make(map[string]string),
		remoteStatuses: make(map[string]RemoteStatus),
		remotes:        make(map[string]*RemoteState),
	}
}

func makeCfgWithRemote(t *testing.T, localPath, statusDir string, markerFile *string) *config.AppConfig {
	t.Helper()
	cfg := config.DefaultAppConfig()
	cfg.StatusDir = statusDir
	testutil.MustMkdirAll(t, statusDir)
	cfg.RcloneWatcher.Remotes = []config.RcloneRemoteConfig{{
		LocalPath:  localPath,
		RemotePath: "test:sync/",
		MarkerFile: markerFile,
	}}
	return &cfg
}

func BenchmarkDetermineSyncResultLargeTail(b *testing.B) {
	output := strings.Repeat("INFO sync still running\n", 512) + "ERROR: expired_access_token"
	b.ReportAllocs()
	b.ResetTimer()
	for index := 0; index < b.N; index++ {
		_ = DetermineSyncResult(output)
	}
}

func BenchmarkPathIsExcludedGlobCache(b *testing.B) {
	excluded := []string{"/home/user/sync/**/cache/*.tmp", "/home/user/sync/build/**"}
	path := "/home/user/sync/project/cache/file.tmp"
	b.ReportAllocs()
	b.ResetTimer()
	for index := 0; index < b.N; index++ {
		_ = PathIsExcluded(path, excluded)
	}
}

func TestMarkNewFilesLabelsOnlyFilesMissingFromThePreviousListing(t *testing.T) {
	now := time.Now().UTC()
	files := []types.FileChange{
		{Path: "known.txt", Status: types.StatusModified, ModifiedTime: &now},
		{Path: "new.txt", Status: types.StatusModified, ModifiedTime: &now},
		{Path: "gone.txt", Status: types.StatusDeleted, ModifiedTime: &now},
	}
	previous := []types.FileChange{
		{Path: "known.txt", Status: types.StatusModified},
		{Path: "gone.txt", Status: types.StatusDeleted},
	}

	markNewFiles(files, previous)

	require.Equal(t, types.StatusModified, files[0].Status)
	require.Equal(t, types.StatusAdded, files[1].Status)
	require.Equal(t, types.StatusDeleted, files[2].Status)
}

func TestMarkNewFilesLeavesTheFirstListingUnchanged(t *testing.T) {
	files := []types.FileChange{{Path: "a.txt", Status: types.StatusModified}}

	markNewFiles(files, nil)

	require.Equal(t, types.StatusModified, files[0].Status)
}
