package watcher

import (
	"context"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/history"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/internal/testenv"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/internal/testutil"
	"github.com/stretchr/testify/require"
)

// fakeRcloneScript implements the subset of the rclone CLI the watcher uses
// (bisync, lsjson --stat, lsjson, about, touch). Bisync is modelled as a real
// two-way copy between two directories so the test asserts on observable file
// propagation instead of watcher internals. Only the external service (the
// cloud remote behind the rclone binary) is faked.
const fakeRcloneScript = `#!/bin/bash
set -u
remote_root="${FAKE_RCLONE_REMOTE_DIR:?missing FAKE_RCLONE_REMOTE_DIR}"
echo "$(date +%s.%N) $*" >> "${FAKE_RCLONE_CALLS:?missing FAKE_RCLONE_CALLS}"

map_remote() {
  local p="$1"
  # rclone remote paths look like "<remote>:<path>"; strip the remote name.
  echo "$remote_root/${p#*:}"
}

# $1=--config $2=config path $3=subcommand
cmd="${3:-}"
case "$cmd" in
  lsjson)
    if [ "${4:-}" = "--stat" ]; then
      target="$(map_remote "${5:-}")"
      if [ -f "$target" ]; then
        echo "test backend stat diagnostic" >&2
        size="$(stat -c '%s' "$target")"
        mtime="$(date -u -r "$target" --iso-8601=ns)"
        echo '{"IsDir":false,"Path":"'"$(basename "$target")"'","Size":'"$size"',"ModTime":"'"$mtime"'"}'
        exit 0
      fi
      echo 'null'
      exit 3
    fi
    # A recursive listing streams one entry per line, files and directories
    # alike, which is how the watcher resolves several pending paths at once.
    target="$(map_remote "${4:-}")"
    ( cd "$target" && find . -mindepth 1 -printf '%y\t%P\n' ) | while IFS=$'\t' read -r kind rel; do
      if [ "$kind" = "d" ]; then
        printf '{"Path":"%s","IsDir":true,"Size":0,"ModTime":null}\n' "$rel"
      else
        size="$(stat -c '%s' "$target/$rel")"
        mtime="$(date -u -r "$target/$rel" --iso-8601=ns)"
        printf '{"Path":"%s","IsDir":false,"Size":%s,"ModTime":"%s"}\n' "$rel" "$size" "$mtime"
      fi
    done
    exit 0
    ;;
  about)
    echo '{"free": 900000000, "total": 1000000000, "used": 100000000}'
    exit 0
    ;;
  touch)
    target="$(map_remote "${4:-}")"
    mkdir -p "$(dirname "$target")"
    : > "$target"
    exit 0
    ;;
  copyto)
    source="$(map_remote "${4:-}")"
    destination="${5:-}"
    mkdir -p "$(dirname "$destination")"
    cp -f "$source" "$destination"
    exit 0
    ;;
  copy)
    # A batched download: every listed path in one process, dest structure kept.
    source_dir="$(map_remote "${4:-}")"
    destination_dir="${5:-}"
    if [ "${6:-}" != "--files-from" ] || [ ! -f "${7:-}" ]; then
      echo "fake rclone: copy is only implemented with --files-from" >&2
      exit 1
    fi
    while IFS= read -r relative; do
      if [ -z "$relative" ]; then
        continue
      fi
      if [ ! -f "$source_dir/$relative" ]; then
        echo "fake rclone: not found: $relative" >&2
        exit 3
      fi
      mkdir -p "$destination_dir/$(dirname "$relative")"
      cp -f "$source_dir/$relative" "$destination_dir/$relative"
    done < "${7:-}"
    exit 0
    ;;
  bisync)
    local_dir="${4:-}"
    remote_path="$(map_remote "${5:-}")"
    mkdir -p "$remote_path"
    # Mirror rclone bisync semantics closely enough for the watcher: newest
    # copy wins in both directions, with the configured root .history excluded.
    copy_tree() {
      source_dir="$1"
      destination_dir="$2"
      mkdir -p "$destination_dir"
      shopt -s dotglob nullglob
      for entry in "$source_dir"/*; do
        [ "$(basename "$entry")" = ".history" ] && continue
        cp -au "$entry" "$destination_dir"/ 2>/dev/null || true
      done
    }
    copy_tree "$local_dir" "$remote_path"
    copy_tree "$remote_path" "$local_dir"
    echo "INFO  : bisync completed"
    exit 0
    ;;
  *)
    echo "fake rclone: unsupported command: $*" >&2
    exit 1
    ;;
esac
`

func installFakeRclone(t *testing.T) {
	t.Helper()
	binDir := testenv.ExecutableTempDir(t)
	scriptPath := filepath.Join(binDir, "rclone")
	testutil.MustWriteFile(t, scriptPath, []byte(fakeRcloneScript))
	require.NoError(t, os.Chmod(scriptPath, 0o755))
	t.Setenv("PATH", binDir+string(os.PathListSeparator)+os.Getenv("PATH"))
	t.Setenv("FAKE_RCLONE_REMOTE_DIR", filepath.Join(t.TempDir(), "remote"))
	callsPath := filepath.Join(t.TempDir(), "calls.log")
	t.Setenv("FAKE_RCLONE_CALLS", callsPath)
	t.Cleanup(func() {
		data, err := os.ReadFile(callsPath)
		if err == nil {
			t.Logf("fake rclone calls:\n%s", data)
		}
	})
}

func TestWatcherEndToEndPropagatesBothDirections(t *testing.T) {
	isolateXDGDirs(t)
	installFakeRclone(t)

	localDir := t.TempDir()
	statusDir := filepath.Join(t.TempDir(), "status")
	marker := config.DefaultMarkerFileName
	cfg := makeCfgWithRemote(t, localDir, statusDir, &marker)
	cfg.RcloneWatcher.PeriodicSyncInterval = time.Hour
	cfg.RcloneWatcher.DebounceInterval = 200 * time.Millisecond
	cfg.LogDir = t.TempDir()

	// The fake rclone maps "<remote>:sync/" onto $FAKE_RCLONE_REMOTE_DIR/sync.
	remoteDir := filepath.Join(os.Getenv("FAKE_RCLONE_REMOTE_DIR"), "sync")
	testutil.MustMkdirAll(t, remoteDir)
	testutil.MustWriteFile(t, filepath.Join(localDir, marker), []byte(""))
	testutil.MustWriteFile(t, filepath.Join(remoteDir, marker), []byte(""))

	w, triggerCh := New(cfg, make(chan struct{}, 10))
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	runDone := make(chan struct{})
	go func() {
		defer close(runDone)
		w.Run(ctx, triggerCh)
	}()

	require.Eventually(t, func() bool { return w.IsRunning() }, 5*time.Second, 20*time.Millisecond,
		"watcher event loop must start")

	// A local change must reach the remote.
	testutil.MustWriteFile(t, filepath.Join(localDir, "from-local.txt"), []byte("local payload"))
	w.QueueCommand(QueuedCommand{
		CmdType: CmdBisync, LocalPath: localDir, RemotePath: "test:sync/", Force: true,
	})
	require.Eventually(t, func() bool {
		data, err := os.ReadFile(filepath.Join(remoteDir, "from-local.txt"))
		return err == nil && string(data) == "local payload"
	}, 20*time.Second, 100*time.Millisecond, "local file was not propagated to the remote")

	// A remote change must reach the local tree, and must not be treated as a
	// local-only deletion.
	testutil.MustWriteFile(t, filepath.Join(remoteDir, "from-remote.txt"), []byte("remote payload"))
	w.QueueCommand(QueuedCommand{
		CmdType: CmdBisync, LocalPath: localDir, RemotePath: "test:sync/", Force: true,
	})
	require.Eventually(t, func() bool {
		data, err := os.ReadFile(filepath.Join(localDir, "from-remote.txt"))
		return err == nil && string(data) == "remote payload"
	}, 20*time.Second, 100*time.Millisecond, "remote file was not propagated to the local tree")

	// The marker files must still be present on both sides: a buggy sync must
	// never delete the bisync marker, which would block every future sync.
	require.FileExists(t, filepath.Join(localDir, marker))
	require.FileExists(t, filepath.Join(remoteDir, marker))

	// Successful syncs are recorded, which is what the tray reports.
	require.Eventually(t, func() bool {
		for _, entry := range w.GetSyncHistory(localDir) {
			if entry.Result == SyncSuccess {
				return true
			}
		}
		return false
	}, 5*time.Second, 50*time.Millisecond, "successful bisync must be recorded in the sync history")

	cancel()
	select {
	case <-runDone:
	case <-time.After(10 * time.Second):
		t.Fatal("watcher did not shut down after context cancellation")
	}
}

func TestHistoryCapturesBoxVersionBeforeBisyncAndKeepsHistoryLocal(t *testing.T) {
	isolateXDGDirs(t)
	installFakeRclone(t)

	localDir := t.TempDir()
	statusDir := filepath.Join(t.TempDir(), "status")
	marker := config.DefaultMarkerFileName
	cfg := makeCfgWithRemote(t, localDir, statusDir, &marker)
	cfg.RcloneWatcher.Remotes[0].FileHistory = config.FileHistoryConfig{Enabled: true, Retention: 7 * 24 * time.Hour}
	remoteDir := filepath.Join(os.Getenv("FAKE_RCLONE_REMOTE_DIR"), "sync")
	require.NoError(t, os.MkdirAll(remoteDir, 0o755))

	localMarker := filepath.Join(localDir, marker)
	remoteMarker := filepath.Join(remoteDir, marker)
	require.NoError(t, os.WriteFile(localMarker, nil, 0o644))
	require.NoError(t, os.WriteFile(remoteMarker, nil, 0o644))

	relative := filepath.Join("Artist", "Album", "song.mp3")
	livePath := filepath.Join(localDir, relative)
	remoteFile := filepath.Join(remoteDir, relative)
	require.NoError(t, os.MkdirAll(filepath.Dir(livePath), 0o755))
	require.NoError(t, os.MkdirAll(filepath.Dir(remoteFile), 0o755))
	require.NoError(t, os.WriteFile(livePath, []byte("new local contents"), 0o644))
	require.NoError(t, os.WriteFile(remoteFile, []byte("previous Box contents"), 0o644))
	now := time.Now()
	require.NoError(t, os.Chtimes(livePath, now, now))
	require.NoError(t, os.Chtimes(remoteFile, now.Add(-time.Minute), now.Add(-time.Minute)))

	w, _ := New(cfg, make(chan struct{}, 10))
	w.mu.Lock()
	w.state.getRemoteState(localDir).PendingPaths = map[string]uint64{filepath.ToSlash(relative): 1}
	w.mu.Unlock()
	syncDoneCh := make(chan syncDone, 1)
	w.startSyncWithOptions(localDir, true, false, false, false, false, false, syncDoneCh)
	var result syncDone
	select {
	case result = <-syncDoneCh:
	case <-time.After(10 * time.Second):
		t.Fatal("sync did not finish")
	}
	require.Equal(t, 0, result.exitCode, result.output)

	versions, err := history.ListVersions(localDir, filepath.ToSlash(relative))
	require.NoError(t, err)
	require.Len(t, versions, 2, "both sides of a locally pending replacement remain recoverable")
	gotContents := map[string]bool{}
	for _, version := range versions {
		data, err := os.ReadFile(version.Path)
		require.NoError(t, err)
		gotContents[string(data)] = true
	}
	require.True(t, gotContents["previous Box contents"])
	require.True(t, gotContents["new local contents"])

	updated, err := os.ReadFile(remoteFile)
	require.NoError(t, err)
	require.Equal(t, []byte("new local contents"), updated)
	live, err := os.ReadFile(livePath)
	require.NoError(t, err)
	require.Equal(t, []byte("new local contents"), live, "the newest local file must survive the sync untouched")
	_, err = os.Lstat(filepath.Join(remoteDir, history.DirectoryName))
	require.ErrorIs(t, err, os.ErrNotExist, "history is local and must not enter the Box sync tree")

	calls, err := os.ReadFile(os.Getenv("FAKE_RCLONE_CALLS"))
	require.NoError(t, err)
	copyIndex := strings.Index(string(calls), " copyto ")
	bisyncIndex := strings.Index(string(calls), " bisync ")
	require.NotEqual(t, -1, copyIndex)
	require.NotEqual(t, -1, bisyncIndex)
	require.Less(t, copyIndex, bisyncIndex, "remote contents must be archived before bisync can replace them")
}

// Several replaced files must keep both sides recoverable while sharing one
// `rclone copy` process instead of one `copyto` login per file.
func TestBatchedHistoryCapturePreservesSeveralReplacedFiles(t *testing.T) {
	isolateXDGDirs(t)
	installFakeRclone(t)

	localDir := t.TempDir()
	marker := config.DefaultMarkerFileName
	cfg := makeCfgWithRemote(t, localDir, filepath.Join(t.TempDir(), "status"), &marker)
	cfg.RcloneWatcher.Remotes[0].FileHistory = config.FileHistoryConfig{Enabled: true, Retention: 7 * 24 * time.Hour}
	remoteDir := filepath.Join(os.Getenv("FAKE_RCLONE_REMOTE_DIR"), "sync")
	require.NoError(t, os.MkdirAll(remoteDir, 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(localDir, marker), nil, 0o644))
	require.NoError(t, os.WriteFile(filepath.Join(remoteDir, marker), nil, 0o644))

	relatives := []string{"Artist/Album/one.mp3", "Artist/Album/two.mp3", "Artist/Album/three.mp3"}
	now := time.Now()
	pending := make(map[string]uint64, len(relatives))
	for index, relative := range relatives {
		livePath := filepath.Join(localDir, filepath.FromSlash(relative))
		remoteFile := filepath.Join(remoteDir, filepath.FromSlash(relative))
		require.NoError(t, os.MkdirAll(filepath.Dir(livePath), 0o755))
		require.NoError(t, os.MkdirAll(filepath.Dir(remoteFile), 0o755))
		require.NoError(t, os.WriteFile(livePath, []byte("new local "+relative), 0o644))
		require.NoError(t, os.WriteFile(remoteFile, []byte("previous Box "+relative), 0o644))
		require.NoError(t, os.Chtimes(livePath, now, now))
		require.NoError(t, os.Chtimes(remoteFile, now.Add(-time.Minute), now.Add(-time.Minute)))
		pending[relative] = uint64(index + 1)
	}

	w, _ := New(cfg, make(chan struct{}, 10))
	w.mu.Lock()
	w.state.getRemoteState(localDir).PendingPaths = pending
	w.mu.Unlock()
	syncDoneCh := make(chan syncDone, 1)
	w.startSyncWithOptions(localDir, true, false, false, false, false, false, syncDoneCh)
	var result syncDone
	select {
	case result = <-syncDoneCh:
	case <-time.After(10 * time.Second):
		t.Fatal("sync did not finish")
	}
	require.Equal(t, 0, result.exitCode, result.output)

	for _, relative := range relatives {
		versions, err := history.ListVersions(localDir, relative)
		require.NoError(t, err)
		require.Len(t, versions, 2, relative)
		contents := make(map[string]bool, len(versions))
		for _, version := range versions {
			data, err := os.ReadFile(version.Path)
			require.NoError(t, err)
			contents[string(data)] = true
		}
		require.True(t, contents["new local "+relative], relative)
		require.True(t, contents["previous Box "+relative], relative)

		live, err := os.ReadFile(filepath.Join(localDir, filepath.FromSlash(relative)))
		require.NoError(t, err)
		require.Equal(t, "new local "+relative, string(live), "the newest local file must survive the sync untouched")
		remote, err := os.ReadFile(filepath.Join(remoteDir, filepath.FromSlash(relative)))
		require.NoError(t, err)
		require.Equal(t, "new local "+relative, string(remote), "the newest version must win on Box too")
	}

	calls, err := os.ReadFile(os.Getenv("FAKE_RCLONE_CALLS"))
	require.NoError(t, err)
	require.NotContains(t, string(calls), " copyto ", "a batched download must not log in once per file")
	require.Equal(t, 1, strings.Count(string(calls), " copy "), "one copy process downloads every replaced Box file")
	require.NotContains(t, string(calls), " copy  --config ", "the copy shares the bisync config")
}

// The other machine may upload the newest version while this machine keeps an
// older, untouched copy. Bisync replaces the local file, so history has to keep
// the displaced local version: neither machine's work may disappear.
func TestRemoteNewerFileKeepsDisplacedLocalVersion(t *testing.T) {
	isolateXDGDirs(t)
	installFakeRclone(t)

	localDir := t.TempDir()
	marker := config.DefaultMarkerFileName
	cfg := makeCfgWithRemote(t, localDir, filepath.Join(t.TempDir(), "status"), &marker)
	cfg.RcloneWatcher.Remotes[0].FileHistory = config.FileHistoryConfig{Enabled: true, Retention: 7 * 24 * time.Hour}
	remoteDir := filepath.Join(os.Getenv("FAKE_RCLONE_REMOTE_DIR"), "sync")
	require.NoError(t, os.MkdirAll(remoteDir, 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(localDir, marker), nil, 0o644))
	require.NoError(t, os.WriteFile(filepath.Join(remoteDir, marker), nil, 0o644))

	relative := "Artist/Album/song.mp3"
	livePath := filepath.Join(localDir, filepath.FromSlash(relative))
	remoteFile := filepath.Join(remoteDir, filepath.FromSlash(relative))
	require.NoError(t, os.MkdirAll(filepath.Dir(livePath), 0o755))
	require.NoError(t, os.MkdirAll(filepath.Dir(remoteFile), 0o755))
	require.NoError(t, os.WriteFile(livePath, []byte("yesterday version on this machine"), 0o644))
	require.NoError(t, os.WriteFile(remoteFile, []byte("newest version from the other machine"), 0o644))
	now := time.Now()
	require.NoError(t, os.Chtimes(livePath, now.Add(-24*time.Hour), now.Add(-24*time.Hour)))
	require.NoError(t, os.Chtimes(remoteFile, now, now))

	// The other machine uploaded while this one was watching, so the cloud
	// change listener has already recorded the changed path.
	require.NoError(t, history.NewStore(localDir, "").MarkPendingRemoteChange(relative))
	w, _ := New(cfg, make(chan struct{}, 10))
	w.mu.Lock()
	w.state.getRemoteState(localDir).InFlightRemoteHistoryPaths = map[string]uint64{relative: 1}
	w.mu.Unlock()
	done := make(chan syncDone, 1)
	w.startSyncWithOptions(localDir, true, false, false, false, false, false, done)
	select {
	case result := <-done:
		require.Equal(t, 0, result.exitCode, result.output)
	case <-time.After(10 * time.Second):
		t.Fatal("sync did not finish")
	}

	versions, err := history.ListVersions(localDir, relative)
	require.NoError(t, err)
	require.NotEmpty(t, versions)
	contents := make(map[string]bool, len(versions))
	for _, version := range versions {
		data, err := os.ReadFile(version.Path)
		require.NoError(t, err)
		contents[string(data)] = true
	}
	require.True(t, contents["yesterday version on this machine"], "the local version bisync displaces must survive in history")

	live, err := os.ReadFile(livePath)
	require.NoError(t, err)
	require.Equal(t, []byte("newest version from the other machine"), live, "the newest version must win locally")
	remote, err := os.ReadFile(remoteFile)
	require.NoError(t, err)
	require.Equal(t, []byte("newest version from the other machine"), remote, "the newest version must stay on Box")
}

func TestRecoveredFileIsProtectedWhenTrayWasStopped(t *testing.T) {
	isolateXDGDirs(t)
	installFakeRclone(t)

	localDir := t.TempDir()
	marker := config.DefaultMarkerFileName
	cfg := makeCfgWithRemote(t, localDir, filepath.Join(t.TempDir(), "status"), &marker)
	cfg.RcloneWatcher.Remotes[0].FileHistory = config.FileHistoryConfig{Enabled: true, Retention: 7 * 24 * time.Hour}
	remoteDir := filepath.Join(os.Getenv("FAKE_RCLONE_REMOTE_DIR"), "sync")
	require.NoError(t, os.MkdirAll(remoteDir, 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(localDir, marker), nil, 0o644))
	require.NoError(t, os.WriteFile(filepath.Join(remoteDir, marker), nil, 0o644))

	relative := "Artist/Album/song.mp3"
	livePath := filepath.Join(localDir, filepath.FromSlash(relative))
	remoteFile := filepath.Join(remoteDir, filepath.FromSlash(relative))
	require.NoError(t, os.MkdirAll(filepath.Dir(livePath), 0o755))
	require.NoError(t, os.MkdirAll(filepath.Dir(remoteFile), 0o755))
	require.NoError(t, os.WriteFile(livePath, []byte("recovered local version"), 0o644))
	require.NoError(t, os.WriteFile(remoteFile, []byte("current Box version"), 0o644))
	now := time.Now()
	require.NoError(t, os.Chtimes(livePath, now.Add(time.Minute), now.Add(time.Minute)))
	require.NoError(t, os.Chtimes(remoteFile, now.Add(-time.Minute), now.Add(-time.Minute)))

	// The CLI records this marker while restoring even if fsnotify is not running.
	require.NoError(t, history.MarkPendingSync(localDir, relative))
	w, _ := New(cfg, make(chan struct{}, 10))
	done := make(chan syncDone, 1)
	w.startSyncWithOptions(localDir, true, false, false, false, false, false, done)
	select {
	case result := <-done:
		require.Equal(t, 0, result.exitCode, result.output)
	case <-time.After(10 * time.Second):
		t.Fatal("sync did not finish")
	}

	versions, err := history.ListVersions(localDir, relative)
	require.NoError(t, err)
	contents := make(map[string]bool, len(versions))
	for _, version := range versions {
		data, err := os.ReadFile(version.Path)
		require.NoError(t, err)
		contents[string(data)] = true
	}
	require.True(t, contents["current Box version"], "the remote file must be saved before the deferred sync overwrites it")
	remoteContents, err := os.ReadFile(remoteFile)
	require.NoError(t, err)
	require.Equal(t, []byte("recovered local version"), remoteContents)
	require.Empty(t, mustPendingSyncPaths(t, localDir), "successful sync clears the durable recovery marker")
}

func mustPendingSyncPaths(t *testing.T, root string) []string {
	t.Helper()
	paths, err := history.PendingSyncPaths(root)
	require.NoError(t, err)
	return paths
}

func TestWatcherEndToEndBlocksBisyncWhenRemoteMarkerIsMissing(t *testing.T) {
	isolateXDGDirs(t)
	installFakeRclone(t)

	localDir := t.TempDir()
	statusDir := filepath.Join(t.TempDir(), "status")
	marker := config.DefaultMarkerFileName
	cfg := makeCfgWithRemote(t, localDir, statusDir, &marker)
	cfg.RcloneWatcher.PeriodicSyncInterval = time.Hour
	cfg.RcloneWatcher.DebounceInterval = 200 * time.Millisecond
	cfg.LogDir = t.TempDir()

	// Marker exists locally but not on the remote: starting a bisync here is
	// how half-configured remotes lose data, so the watcher must refuse.
	testutil.MustWriteFile(t, filepath.Join(localDir, marker), []byte(""))
	testutil.MustWriteFile(t, filepath.Join(localDir, "must-not-sync.txt"), []byte("payload"))

	w, triggerCh := New(cfg, make(chan struct{}, 10))
	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	runDone := make(chan struct{})
	go func() {
		defer close(runDone)
		w.Run(ctx, triggerCh)
	}()

	require.Eventually(t, func() bool { return w.IsRunning() }, 5*time.Second, 20*time.Millisecond)
	w.QueueCommand(QueuedCommand{CmdType: CmdBisync, LocalPath: localDir, RemotePath: "test:sync/", Force: true})

	require.Eventually(t, func() bool {
		return w.GetAllStatuses()[localDir].IsMarkerError
	}, 10*time.Second, 50*time.Millisecond, "missing remote marker must surface as a marker error")

	_, statErr := os.Stat(filepath.Join(os.Getenv("FAKE_RCLONE_REMOTE_DIR"), "sync", "must-not-sync.txt"))
	require.True(t, os.IsNotExist(statErr), "no file may be synced before the marker exists on both sides")

	cancel()
	select {
	case <-runDone:
	case <-time.After(10 * time.Second):
		t.Fatal("watcher did not shut down after context cancellation")
	}
}

func TestFormatBuildBisyncArgsKeepsManagedFlagsSingleValued(t *testing.T) {
	cfg := &config.RcloneRemoteConfig{
		LocalPath:       "/tmp/local",
		RemotePath:      "test:sync/",
		LocalBackupDir:  "/tmp/local-backup",
		RemoteBackupDir: "remote:backup",
		ExtraArgs: []string{
			rcloneFlagTransfers, "16",
			rcloneFlagCheckers + "=32",
			rcloneFlagNoTraverse,
			rcloneFlagExclude, "*.tmp",
		},
	}
	args := buildBisyncArgs("/tmp/config.conf", []string{"--fast-list"}, cfg, 0, false, false)
	joined := strings.Join(args, " ")

	require.Contains(t, joined, rcloneFlagTransfers+" 1", "managed transfer concurrency must stay single-valued")
	require.NotContains(t, joined, rcloneFlagTransfers+" 16")
	require.NotContains(t, joined, rcloneFlagCheckers+"=32")
	require.NotContains(t, joined, rcloneFlagNoTraverse, "--no-traverse breaks bisync listings")
	require.Contains(t, joined, rcloneFlagExclude+" *.tmp", "user filters must be preserved")
	require.Equal(t, 1, strings.Count(joined, rcloneFlagMaxDelete))
	require.Contains(t, joined, rcloneFlagMaxLock+" 30m")
	require.Equal(t, "/tmp/local-backup", argValue(t, args, rcloneFlagBackupDir1))
	require.Equal(t, "remote:backup", argValue(t, args, rcloneFlagBackupDir2))
	require.Contains(t, args, rcloneFlagRecover, "normal bisync must attempt recovery")
	require.NotContains(t, args, rcloneFlagForce)
	require.NotContains(t, args, rcloneFlagResync)

	forced := buildBisyncArgs("/tmp/config.conf", nil, cfg, 0, true, true)
	require.Contains(t, forced, rcloneFlagResync)
	require.Contains(t, forced, rcloneFlagForce)
}

func TestBuildBisyncArgsHistoryExclusionIsOptInAndRootAnchored(t *testing.T) {
	tests := []struct {
		name            string
		enabled         bool
		directory       string
		wantFilterPaths []string
	}{
		{name: "disabled keeps existing filters", enabled: false},
		{name: "enabled excludes the root history tree", enabled: true, wantFilterPaths: []string{"/.history/**"}},
		{name: "custom in-root history is excluded", enabled: true, directory: "inside", wantFilterPaths: []string{"/.history/**", "/HistoryStore/**"}},
		{name: "custom external history needs no sync exclusion", enabled: true, directory: "outside", wantFilterPaths: []string{"/.history/**"}},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			localPath := t.TempDir()
			directory := test.directory
			switch directory {
			case "inside":
				directory = filepath.Join(localPath, "HistoryStore")
			case "outside":
				directory = filepath.Join(t.TempDir(), "HistoryStore")
			}
			remote := &config.RcloneRemoteConfig{
				LocalPath:   localPath,
				RemotePath:  "example-remote:media/",
				ExtraArgs:   []string{"--exclude", "*.tmp"},
				FileHistory: config.FileHistoryConfig{Enabled: test.enabled, Directory: directory},
			}
			args := buildBisyncArgs("/tmp/rclone.conf", nil, remote, 0, false, false)
			for _, pattern := range test.wantFilterPaths {
				require.Contains(t, args, pattern)
				require.Less(t, slices.Index(args, pattern), slices.Index(args, "*.tmp"), "history exclusion must be applied before user excludes")
			}
			if !test.enabled {
				require.NotContains(t, args, "/.history/**")
			}
		})
	}
}

func TestSnapshotHistoryExclusionIsOptIn(t *testing.T) {
	tests := []struct {
		name       string
		enabled    bool
		directory  string
		archiveDir string
		wantHidden bool
	}{
		{name: "history disabled preserves existing snapshot behavior", archiveDir: ".history", wantHidden: false},
		{name: "history enabled omits default archive subtree", enabled: true, archiveDir: ".history", wantHidden: true},
		{name: "history enabled omits custom archive subtree", enabled: true, directory: "HistoryStore", archiveDir: "HistoryStore", wantHidden: true},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			localPath := t.TempDir()
			statusDir := filepath.Join(t.TempDir(), "status")
			archive := filepath.Join(localPath, test.archiveDir, "Artist", "song.mp3.1796385600123456789")
			require.NoError(t, os.MkdirAll(filepath.Dir(archive), 0o755))
			require.NoError(t, os.WriteFile(archive, []byte("old version"), 0o644))
			cfg := makeCfgWithRemote(t, localPath, statusDir, nil)
			cfg.RcloneWatcher.Remotes[0].FileHistory.Enabled = test.enabled
			cfg.RcloneWatcher.Remotes[0].FileHistory.Directory = test.directory
			w, _ := New(cfg, make(chan struct{}, 1))
			tempPath, err := w.buildSnapshotTempFile(localPath, nil)
			require.NoError(t, err)
			defer os.Remove(tempPath)
			data, err := os.ReadFile(tempPath)
			require.NoError(t, err)
			paths := decodeSnapshotPaths(t, data)
			_, found := paths[filepath.ToSlash(filepath.Join(test.archiveDir, "Artist", "song.mp3.1796385600123456789"))]
			require.Equal(t, !test.wantHidden, found)
		})
	}
}
