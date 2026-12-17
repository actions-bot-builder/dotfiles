package watcher

import (
	"encoding/base64"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
)

func TestFileChangeRecordsOnlyDirectPath(t *testing.T) {
	t.Setenv("XDG_CACHE_HOME", t.TempDir())
	localPath := t.TempDir()
	statusDir := filepath.Join(t.TempDir(), "status")
	cfg := makeCfgWithRemote(t, localPath, statusDir, nil)

	w, _ := New(cfg, make(chan struct{}, 1))
	w.mu.Lock()
	w.state.resolvedPaths[localPath] = localPath
	w.mu.Unlock()

	changePath := filepath.Join(localPath, "docs", "notes", "file.txt")
	w.onFileChangedForRemotes(changePath, w.Cfg.RcloneWatcher.Remotes)

	w.mu.RLock()
	rs := w.state.getRemoteState(localPath)
	_, hasFile := rs.PendingPaths["docs/notes/file.txt"]
	_, hasParent := rs.PendingPaths["docs/notes"]
	_, hasRootChild := rs.PendingPaths["docs"]
	recorded := w.state.changedPaths[localPath]
	w.mu.RUnlock()

	if !recorded {
		t.Fatal("expected remote-level change to be recorded")
	}
	// Only the directly changed path is stored.  Parent directories are NOT
	// added as separate entries: the C++ matchesPending function infers that a
	// directory is pending whenever a descendant appears in pendingPaths.
	// Storing parents here would incorrectly mark every sibling file inside
	// those directories as pending.
	if !hasFile {
		t.Fatalf("expected direct file path to be recorded, got %v", sortedPendingPaths(rs.PendingPaths))
	}
	if hasParent || hasRootChild {
		t.Fatalf("expected no ancestor paths in pendingPaths, got %v", sortedPendingPaths(rs.PendingPaths))
	}

	pending := loadDolphinPendingState(config.DolphinPendingStatePath(statusDir))
	if got, want := len(pending[localPath]), 1; got != want {
		t.Fatalf("expected %d pending path, got %d (%v)", want, got, pending[localPath])
	}
}

func TestSuccessfulSyncAcknowledgesPersistedPendingPaths(t *testing.T) {
	t.Setenv("XDG_CACHE_HOME", t.TempDir())
	localPath := t.TempDir()
	statusDir := filepath.Join(t.TempDir(), "status")
	cfg := makeCfgWithRemote(t, localPath, statusDir, nil)
	w, _ := New(cfg, make(chan struct{}, 1))
	if err := os.WriteFile(filepath.Join(localPath, "synced.txt"), []byte("uploaded"), 0o644); err != nil {
		t.Fatalf("write synced file: %v", err)
	}

	w.mu.Lock()
	w.restorePendingPathsLocked(localPath, []string{"docs", "docs/file.txt"})
	w.beginPendingSyncLocked(localPath)
	w.mu.Unlock()

	w.TestSimulateSyncSuccess(localPath)

	pendingPath := config.DolphinPendingStatePath(statusDir)
	if _, err := os.Stat(pendingPath); !os.IsNotExist(err) {
		t.Fatalf("successful sync left pending state on disk: stat error = %v", err)
	}
	snapshot, err := os.ReadFile(config.DolphinSnapshotPath(localPath))
	if err != nil {
		t.Fatalf("read successful snapshot: %v", err)
	}
	paths := decodeSnapshotPaths(t, snapshot)
	if _, ok := paths["synced.txt"]; !ok {
		t.Fatalf("successful snapshot omitted synced file; paths = %v", paths)
	}
}

func TestSuccessfulSyncKeepsChangesMadeDuringSyncPersisted(t *testing.T) {
	t.Setenv("XDG_CACHE_HOME", t.TempDir())
	localPath := t.TempDir()
	statusDir := filepath.Join(t.TempDir(), "status")
	cfg := makeCfgWithRemote(t, localPath, statusDir, nil)
	w, _ := New(cfg, make(chan struct{}, 1))

	w.mu.Lock()
	w.restorePendingPathsLocked(localPath, []string{"docs/file.txt"})
	w.beginPendingSyncLocked(localPath)
	w.markPendingPathsLocked(localPath, []string{"docs/file.txt", "docs/second.txt", "docs"})
	w.mu.Unlock()

	w.TestSimulateSyncSuccess(localPath)

	pendingState := loadDolphinPendingState(config.DolphinPendingStatePath(statusDir))
	pending := pendingState[localPath]

	if got, want := len(pending), 3; got != want {
		t.Fatalf("expected %d pending paths to remain after during-sync updates, got %d (%v)", want, got, pending)
	}
}

func TestSyncSuccessWritesSnapshotAndSkipsPathsStillPending(t *testing.T) {
	t.Setenv("XDG_CACHE_HOME", t.TempDir())
	localPath := t.TempDir()
	statusDir := filepath.Join(t.TempDir(), "status")
	cfg := makeCfgWithRemote(t, localPath, statusDir, nil)
	w, _ := New(cfg, make(chan struct{}, 1))

	docsDir := filepath.Join(localPath, "docs")
	if err := os.MkdirAll(docsDir, 0o755); err != nil {
		t.Fatalf("mkdir docs dir: %v", err)
	}
	if err := os.WriteFile(filepath.Join(docsDir, "file.txt"), []byte("before"), 0o644); err != nil {
		t.Fatalf("write initial file: %v", err)
	}
	if err := os.WriteFile(filepath.Join(docsDir, "keep.txt"), []byte("unchanged"), 0o644); err != nil {
		t.Fatalf("write unaffected file: %v", err)
	}

	w.mu.Lock()
	w.restorePendingPathsLocked(localPath, []string{"docs/file.txt"})
	w.beginPendingSyncLocked(localPath)
	w.mu.Unlock()

	if err := os.WriteFile(filepath.Join(docsDir, "file.txt"), []byte("after"), 0o644); err != nil {
		t.Fatalf("rewrite file during sync: %v", err)
	}
	if err := os.WriteFile(filepath.Join(docsDir, "second.txt"), []byte("new"), 0o644); err != nil {
		t.Fatalf("write second file during sync: %v", err)
	}

	w.mu.Lock()
	w.markPendingPathsLocked(localPath, []string{"docs/file.txt", "docs/second.txt", "docs"})
	w.mu.Unlock()

	w.TestSimulateSyncSuccess(localPath)

	data, err := os.ReadFile(config.DolphinSnapshotPath(localPath))
	if err != nil {
		t.Fatalf("read snapshot file: %v", err)
	}
	paths := decodeSnapshotPaths(t, data)
	if _, ok := paths["docs/keep.txt"]; !ok {
		t.Fatalf("snapshot omitted unaffected file; paths = %v", paths)
	}
	for _, pendingPath := range []string{"docs/file.txt", "docs/second.txt", "docs"} {
		if _, ok := paths[pendingPath]; ok {
			t.Errorf("snapshot included path that is still pending: %q", pendingPath)
		}
	}

	pending := loadDolphinPendingState(config.DolphinPendingStatePath(statusDir))
	if got, want := len(pending[localPath]), 3; got != want {
		t.Fatalf("expected %d pending paths after snapshot build, got %d (%v)", want, got, pending[localPath])
	}
}

func TestFailedSnapshotBuildPreservesSnapshotAndPendingPaths(t *testing.T) {
	t.Setenv("XDG_CACHE_HOME", t.TempDir())
	localPath := t.TempDir()
	statusDir := filepath.Join(t.TempDir(), "status")
	cfg := makeCfgWithRemote(t, localPath, statusDir, nil)
	w, _ := New(cfg, make(chan struct{}, 1))

	snapshotPath := config.DolphinSnapshotPath(localPath)
	if err := os.MkdirAll(filepath.Dir(snapshotPath), 0o755); err != nil {
		t.Fatalf("create snapshot directory: %v", err)
	}
	const previousSnapshot = "last-known-good snapshot\n"
	if err := os.WriteFile(snapshotPath, []byte(previousSnapshot), 0o644); err != nil {
		t.Fatalf("write previous snapshot: %v", err)
	}

	w.mu.Lock()
	w.restorePendingPathsLocked(localPath, []string{"docs/file.txt"})
	pending := clonePendingVersions(w.state.getRemoteState(localPath).PendingPaths)
	w.state.getRemoteState(localPath).SnapshotBuildSeq = 1
	w.mu.Unlock()

	w.onSnapshotBuilt(snapshotBuilt{
		localPath:       localPath,
		buildSeq:        1,
		inFlightPending: pending,
		err:             errors.New("simulated directory walk failure"),
	})

	gotSnapshot, err := os.ReadFile(snapshotPath)
	if err != nil {
		t.Fatalf("read preserved snapshot: %v", err)
	}
	if got := string(gotSnapshot); got != previousSnapshot {
		t.Fatalf("failed build replaced the previous snapshot: got %q, want %q", got, previousSnapshot)
	}

	w.mu.RLock()
	gotPending := sortedPendingPaths(w.state.getRemoteState(localPath).PendingPaths)
	w.mu.RUnlock()
	if len(gotPending) != 1 || gotPending[0] != "docs/file.txt" {
		t.Fatalf("failed build acknowledged pending paths: got %v", gotPending)
	}
}

func TestFailedSyncKeepsOriginalAndDuringSyncPendingPaths(t *testing.T) {
	t.Setenv("XDG_CACHE_HOME", t.TempDir())
	localPath := t.TempDir()
	statusDir := filepath.Join(t.TempDir(), "status")
	cfg := makeCfgWithRemote(t, localPath, statusDir, nil)
	w, _ := New(cfg, make(chan struct{}, 1))

	w.mu.Lock()
	w.restorePendingPathsLocked(localPath, []string{"docs/file.txt"})
	w.beginPendingSyncLocked(localPath)
	w.markPendingPathsLocked(localPath, []string{"docs/file.txt", "docs/new-file.txt"})
	w.mu.Unlock()
	if err := w.exportDolphinPendingState(); err != nil {
		t.Fatalf("persist pending paths before failed sync: %v", err)
	}

	syncDoneCh := make(chan syncDone, 1)
	aboutDoneCh := make(chan aboutDone, 1)
	lsjsonDoneCh := make(chan lsjsonDone, 1)
	w.onSyncFinished(syncDone{
		localPath:  localPath,
		rootRemote: "test:",
		exitCode:   1,
		output:     "simulated sync failure",
	}, syncDoneCh, aboutDoneCh, lsjsonDoneCh)

	gotPending := loadDolphinPendingState(config.DolphinPendingStatePath(statusDir))[localPath]

	if len(gotPending) != 2 || gotPending[0] != "docs/file.txt" || gotPending[1] != "docs/new-file.txt" {
		t.Fatalf("failed sync lost pending paths: got %v", gotPending)
	}
}

func TestStaleSnapshotBuildCannotReplaceSnapshotOrAcknowledgePendingPaths(t *testing.T) {
	t.Setenv("XDG_CACHE_HOME", t.TempDir())
	localPath := t.TempDir()
	statusDir := filepath.Join(t.TempDir(), "status")
	cfg := makeCfgWithRemote(t, localPath, statusDir, nil)
	w, _ := New(cfg, make(chan struct{}, 1))

	snapshotPath := config.DolphinSnapshotPath(localPath)
	if err := os.MkdirAll(filepath.Dir(snapshotPath), 0o755); err != nil {
		t.Fatalf("create snapshot directory: %v", err)
	}
	const previousSnapshot = "last-known-good snapshot\n"
	if err := os.WriteFile(snapshotPath, []byte(previousSnapshot), 0o644); err != nil {
		t.Fatalf("write previous snapshot: %v", err)
	}

	w.mu.Lock()
	w.restorePendingPathsLocked(localPath, []string{"docs/file.txt"})
	staleInFlight := clonePendingVersions(w.state.getRemoteState(localPath).PendingPaths)
	w.markPendingPathsLocked(localPath, []string{"docs/file.txt"})
	w.state.getRemoteState(localPath).SnapshotBuildSeq = 2
	w.mu.Unlock()

	staleTemp, err := os.CreateTemp(filepath.Dir(snapshotPath), ".stale-snapshot-*.tmp")
	if err != nil {
		t.Fatalf("create stale snapshot: %v", err)
	}
	staleTempPath := staleTemp.Name()
	if _, err := staleTemp.WriteString("stale snapshot\n"); err != nil {
		_ = staleTemp.Close()
		t.Fatalf("write stale snapshot: %v", err)
	}
	if err := staleTemp.Close(); err != nil {
		t.Fatalf("close stale snapshot: %v", err)
	}

	w.onSnapshotBuilt(snapshotBuilt{
		localPath:       localPath,
		buildSeq:        1,
		inFlightPending: staleInFlight,
		tempPath:        staleTempPath,
	})

	gotSnapshot, err := os.ReadFile(snapshotPath)
	if err != nil {
		t.Fatalf("read preserved snapshot: %v", err)
	}
	if got := string(gotSnapshot); got != previousSnapshot {
		t.Fatalf("stale build replaced the previous snapshot: got %q, want %q", got, previousSnapshot)
	}
	if _, err := os.Stat(staleTempPath); !os.IsNotExist(err) {
		t.Fatalf("stale snapshot temp file was not removed: stat error = %v", err)
	}

	w.mu.RLock()
	gotPending := sortedPendingPaths(w.state.getRemoteState(localPath).PendingPaths)
	w.mu.RUnlock()
	if len(gotPending) != 1 || gotPending[0] != "docs/file.txt" {
		t.Fatalf("stale build acknowledged current pending paths: got %v", gotPending)
	}
}

func decodeSnapshotPaths(t *testing.T, data []byte) map[string]struct{} {
	t.Helper()
	paths := make(map[string]struct{})
	for _, line := range strings.Split(strings.TrimSpace(string(data)), "\n") {
		if line == "" {
			continue
		}
		fields := strings.Split(line, "\t")
		if len(fields) != 5 {
			t.Fatalf("malformed snapshot entry %q", line)
		}
		path, err := base64.StdEncoding.DecodeString(fields[4])
		if err != nil {
			t.Fatalf("decode snapshot path in %q: %v", line, err)
		}
		paths[string(path)] = struct{}{}
	}
	if len(paths) == 0 {
		t.Fatal("expected snapshot to contain at least one entry")
	}
	return paths
}

func TestHistoryPathsNeverEnterPendingState(t *testing.T) {
	localPath := t.TempDir()
	cfg := makeCfgWithRemote(t, localPath, filepath.Join(t.TempDir(), "status"), nil)
	cfg.RcloneWatcher.Remotes[0].FileHistory.Enabled = true
	cfg.RcloneWatcher.Remotes[0].FileHistory.Directory = filepath.Join(localPath, "HistoryStore")
	w, _ := New(cfg, make(chan struct{}, 1))

	tests := []struct {
		path string
		want bool
	}{
		{path: ".history", want: false},
		{path: ".history/Artist/song.mp3.1796385600123456789", want: false},
		{path: "HistoryStore/Artist/song.mp3.1796385600123456789", want: false},
		{path: "Artist/.history/song.mp3", want: true},
		{path: ".history-tmp-restore-123", want: false},
		{path: "Artist/.history-tmp-restore-123", want: false},
		{path: "Artist/song.mp3", want: true},
	}
	for _, test := range tests {
		t.Run(test.path, func(t *testing.T) {
			w.mu.Lock()
			w.state.getRemoteState(localPath).PendingPaths = nil
			w.restorePendingPathsLocked(localPath, []string{test.path})
			w.markPendingPathsLocked(localPath, []string{test.path})
			w.mu.Unlock()

			w.mu.RLock()
			_, found := w.state.getRemoteState(localPath).PendingPaths[test.path]
			w.mu.RUnlock()
			if found != test.want {
				t.Fatalf("pending presence = %v, want %v", found, test.want)
			}
		})
	}
}

func TestRestoreTemporaryEventsDoNotQueueSynchronization(t *testing.T) {
	localPath := t.TempDir()
	cfg := makeCfgWithRemote(t, localPath, filepath.Join(t.TempDir(), "status"), nil)
	cfg.RcloneWatcher.Remotes[0].FileHistory.Enabled = true
	w, _ := New(cfg, make(chan struct{}, 1))
	w.mu.Lock()
	w.state.resolvedPaths[localPath] = localPath
	w.mu.Unlock()

	tempPath := filepath.Join(localPath, ".history-tmp-restore-123")
	w.onFileChangedForRemotes(tempPath, w.Cfg.RcloneWatcher.Remotes)

	w.mu.RLock()
	rs := w.state.getRemoteState(localPath)
	_, pending := rs.PendingPaths[".history-tmp-restore-123"]
	queued := w.state.changedPaths[localPath]
	w.mu.RUnlock()
	if pending || queued {
		t.Fatalf("restore temporary event entered sync state: pending=%v queued=%v", pending, queued)
	}
}

func TestBeginPendingSyncDropsStaleHistoryTemporaryPaths(t *testing.T) {
	localPath := t.TempDir()
	cfg := makeCfgWithRemote(t, localPath, filepath.Join(t.TempDir(), "status"), nil)
	cfg.RcloneWatcher.Remotes[0].FileHistory.Enabled = true
	w, _ := New(cfg, make(chan struct{}, 1))

	w.mu.Lock()
	rs := w.state.getRemoteState(localPath)
	rs.PendingPaths = map[string]uint64{
		".history-tmp-restore-stale": 1,
		"song.mp3":                   2,
	}
	w.beginPendingSyncLocked(localPath)
	w.mu.Unlock()

	w.mu.RLock()
	rs = w.state.getRemoteState(localPath)
	_, stalePending := rs.PendingPaths[".history-tmp-restore-stale"]
	_, staleInFlight := rs.InFlightPendingPaths[".history-tmp-restore-stale"]
	_, livePending := rs.PendingPaths["song.mp3"]
	_, liveInFlight := rs.InFlightPendingPaths["song.mp3"]
	w.mu.RUnlock()
	if stalePending || staleInFlight {
		t.Fatal("stale restore temporary path remained pending")
	}
	if !livePending || !liveInFlight {
		t.Fatal("ordinary live file pending state was not preserved")
	}
}
