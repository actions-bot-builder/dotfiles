package watcher

import (
	"context"
	"encoding/json"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
)

func TestExportDolphinRootsUsesWatcherState(t *testing.T) {
	t.Setenv("XDG_CACHE_HOME", t.TempDir())

	localPath := "/tmp/sync-a"
	cfg := &config.AppConfig{
		StatusDir:  t.TempDir(),
		ConfigPath: "/shared/config.yaml",
		RcloneWatcher: config.RcloneWatcherConfig{
			Remotes: []config.RcloneRemoteConfig{{LocalPath: localPath, RemotePath: "remote:a", ConfigIndex: 4}},
		},
	}

	w, _ := New(cfg, make(chan struct{}, 1))

	w.mu.Lock()
	rs := w.state.getRemoteState(localPath)
	rs.DuplicateFiles = []string{"conflict.txt"}
	w.restorePendingPathsLocked(localPath, []string{"docs", "docs/file.txt"})
	w.mu.Unlock()

	if err := w.exportDolphinRoots(); err != nil {
		t.Fatalf("export dolphin roots: %v", err)
	}

	data, err := os.ReadFile(filepath.Join(config.XDGCacheDir(), "omnitray-rclone-plugin", "dolphin_roots.json"))
	if err != nil {
		t.Fatalf("read exported file: %v", err)
	}

	var roots config.DolphinRoots
	if err := json.Unmarshal(data, &roots); err != nil {
		t.Fatalf("decode exported file: %v", err)
	}
	if len(roots.Roots) != 1 {
		t.Fatalf("expected 1 root, got %d", len(roots.Roots))
	}
	if roots.ConfigPath != cfg.ConfigPath || roots.Roots[0].ConfigIndex != 4 {
		t.Fatalf("export lost config identity: config=%q index=%d", roots.ConfigPath, roots.Roots[0].ConfigIndex)
	}
	root := roots.Roots[0]
	if len(root.Pending) != 0 {
		t.Fatalf("expected stable roots export to omit pending paths, got %v", root.Pending)
	}
	if len(root.Conflicts) != 1 || root.Conflicts[0] != "conflict.txt" {
		t.Fatalf("unexpected conflicts: %v", root.Conflicts)
	}
	if got, want := root.SnapshotPath, config.DolphinSnapshotPath(localPath); got != want {
		t.Fatalf("expected snapshot path %q, got %q", want, got)
	}
	if got, want := roots.PendingStatePath, config.DolphinPendingStatePath(cfg.StatusDir); got != want {
		t.Fatalf("expected pending-state path %q, got %q", want, got)
	}
	if root.PlacesBadge != config.PlacesBadgeTracked {
		t.Fatalf("expected a tracked Places badge, got %q", root.PlacesBadge)
	}
}

func TestSetPausedUpdatesOnlyTheRemoteBadge(t *testing.T) {
	t.Setenv("XDG_CACHE_HOME", t.TempDir())
	localPath := t.TempDir()
	otherPath := t.TempDir()
	cfg := &config.AppConfig{
		StatusDir: t.TempDir(),
		RcloneWatcher: config.RcloneWatcherConfig{
			Remotes: []config.RcloneRemoteConfig{
				{LocalPath: localPath, RemotePath: "remote:paused"},
				{LocalPath: otherPath, RemotePath: "remote:active"},
			},
		},
	}
	w, _ := New(cfg, make(chan struct{}, 1))
	assertBadges := func(want config.PlacesBadge) {
		t.Helper()
		data, err := os.ReadFile(config.DolphinRootsPath())
		if err != nil {
			t.Fatal(err)
		}
		var roots config.DolphinRoots
		if err := json.Unmarshal(data, &roots); err != nil {
			t.Fatal(err)
		}
		badges := make(map[string]config.PlacesBadge, len(roots.Roots))
		for _, root := range roots.Roots {
			badges[root.Path] = root.PlacesBadge
		}
		if len(badges) != 2 || badges[localPath] != want || badges[otherPath] != config.PlacesBadgeTracked {
			t.Fatalf("expected changed root %q and other root tracked, got %v", want, badges)
		}
	}

	w.SetPaused(localPath, true)
	assertBadges(config.PlacesBadgePaused)
	w.SetPaused(localPath, false)
	assertBadges(config.PlacesBadgeTracked)
}

func TestPlacesBadgeKeepsPreviousIconDuringTransientStates(t *testing.T) {
	now := time.Now()
	for _, tc := range []struct {
		name  string
		state RemoteDiskState
		want  config.PlacesBadge
	}{
		{"tracked", RemoteDiskState{LastSuccess: &now}, config.PlacesBadgeTracked},
		{"paused during sync", RemoteDiskState{IsDisabled: true, State: DiskStateSyncing, LastError: &now}, config.PlacesBadgePaused},
		{"syncing after failure", RemoteDiskState{State: DiskStateSyncing, LastError: &now}, config.PlacesBadgeHold},
		{"queued", RemoteDiskState{State: DiskStateWaiting}, config.PlacesBadgeHold},
		{"retrying", RemoteDiskState{ErrorCount: 1}, config.PlacesBadgeHold},
		{"failed", RemoteDiskState{LastError: &now}, config.PlacesBadgeError},
		{"reconnect needed", RemoteDiskState{IsAuthError: true}, config.PlacesBadgeError},
		{"missing marker", RemoteDiskState{IsMarkerError: true}, config.PlacesBadgeError},
		{"delete limit", RemoteDiskState{MaxDeleteExceeded: true}, config.PlacesBadgeError},
	} {
		t.Run(tc.name, func(t *testing.T) {
			if got := placesBadge(tc.state); got != tc.want {
				t.Fatalf("expected %q, got %q", tc.want, got)
			}
		})
	}
}

func TestExportDolphinPendingStateUsesWatcherState(t *testing.T) {
	localPath := "/tmp/sync-a"
	statusDir := t.TempDir()
	cfg := &config.AppConfig{
		StatusDir: statusDir,
		RcloneWatcher: config.RcloneWatcherConfig{
			Remotes: []config.RcloneRemoteConfig{{LocalPath: localPath, RemotePath: "remote:a"}},
		},
	}

	w, _ := New(cfg, make(chan struct{}, 1))
	w.mu.Lock()
	w.restorePendingPathsLocked(localPath, []string{"docs", "docs/file.txt"})
	w.mu.Unlock()

	if err := w.exportDolphinPendingState(); err != nil {
		t.Fatalf("export dolphin pending state: %v", err)
	}

	pending := loadDolphinPendingState(config.DolphinPendingStatePath(statusDir))
	if got, want := len(pending[localPath]), 2; got != want {
		t.Fatalf("expected %d pending paths, got %d (%v)", want, got, pending[localPath])
	}
	if pending[localPath][0] != "docs" || pending[localPath][1] != "docs/file.txt" {
		t.Fatalf("unexpected pending paths: %v", pending[localPath])
	}
}

func TestRunRestoresPendingStateAfterRestart(t *testing.T) {
	t.Setenv("XDG_CACHE_HOME", t.TempDir())
	localPath := t.TempDir()
	statusDir := filepath.Join(t.TempDir(), "status")
	cfg := makeCfgWithRemote(t, localPath, statusDir, nil)
	cfg.RcloneWatcher.Enabled = true
	pendingPath := config.DolphinPendingStatePath(statusDir)
	if err := os.MkdirAll(filepath.Dir(pendingPath), 0o755); err != nil {
		t.Fatalf("create pending-state directory: %v", err)
	}
	if err := os.WriteFile(pendingPath, []byte(`{"roots":[{"path":"`+localPath+`","pending":["docs/file.txt"]}]}`), 0o644); err != nil {
		t.Fatalf("write persisted pending state: %v", err)
	}

	w, triggerCh := New(cfg, make(chan struct{}, 1))
	ctx, cancel := context.WithCancel(context.Background())
	cancel()
	w.Run(ctx, triggerCh)

	pending := loadDolphinPendingState(pendingPath)
	if got := pending[localPath]; len(got) != 1 || got[0] != "docs/file.txt" {
		t.Fatalf("startup did not preserve persisted pending path: got %v", got)
	}
	w.mu.RLock()
	_, restored := w.state.getRemoteState(localPath).PendingPaths["docs/file.txt"]
	w.mu.RUnlock()
	if !restored {
		t.Fatal("startup did not restore pending path into watcher state")
	}
}

func TestRunPreservesCorruptPendingStateForRecovery(t *testing.T) {
	t.Setenv("XDG_CACHE_HOME", t.TempDir())
	localPath := t.TempDir()
	statusDir := filepath.Join(t.TempDir(), "status")
	cfg := makeCfgWithRemote(t, localPath, statusDir, nil)
	cfg.RcloneWatcher.Enabled = true
	pendingPath := config.DolphinPendingStatePath(statusDir)
	if err := os.MkdirAll(filepath.Dir(pendingPath), 0o755); err != nil {
		t.Fatalf("create pending-state directory: %v", err)
	}
	const corruptData = `{"roots":[{"path":`
	if err := os.WriteFile(pendingPath, []byte(corruptData), 0o644); err != nil {
		t.Fatalf("write corrupt pending state: %v", err)
	}
	existingBackupPath := pendingPath + ".corrupt"
	const existingBackupData = "older corrupt state"
	if err := os.WriteFile(existingBackupPath, []byte(existingBackupData), 0o600); err != nil {
		t.Fatalf("write existing corrupt-state backup: %v", err)
	}

	w, triggerCh := New(cfg, make(chan struct{}, 1))
	ctx, cancel := context.WithCancel(context.Background())
	cancel()
	w.Run(ctx, triggerCh)

	backups, err := filepath.Glob(pendingPath + ".corrupt*")
	if err != nil {
		t.Fatalf("find corrupt-state backup: %v", err)
	}
	if len(backups) != 2 {
		t.Fatalf("expected current and existing corrupt-state backups, got %v", backups)
	}
	got, err := os.ReadFile(existingBackupPath)
	if err != nil {
		t.Fatalf("read existing corrupt-state backup: %v", err)
	}
	if string(got) != existingBackupData {
		t.Fatalf("existing backup was overwritten: got %q, want %q", got, existingBackupData)
	}
	newBackup, err := os.ReadFile(pendingPath + ".corrupt.1")
	if err != nil {
		t.Fatalf("read new corrupt-state backup: %v", err)
	}
	if string(newBackup) != corruptData {
		t.Fatalf("corrupt-state backup changed contents: got %q, want %q", newBackup, corruptData)
	}
}

func TestExportPreservesCorruptPendingStateBeforeWritingCurrentState(t *testing.T) {
	localPath := t.TempDir()
	statusDir := filepath.Join(t.TempDir(), "status")
	cfg := makeCfgWithRemote(t, localPath, statusDir, nil)
	w, _ := New(cfg, make(chan struct{}, 1))
	pendingPath := config.DolphinPendingStatePath(statusDir)
	const corruptData = `{"roots":[`
	if err := os.WriteFile(pendingPath, []byte(corruptData), 0o644); err != nil {
		t.Fatalf("write corrupt pending state: %v", err)
	}

	w.mu.Lock()
	w.restorePendingPathsLocked(localPath, []string{"docs/file.txt"})
	w.mu.Unlock()
	if err := w.exportDolphinPendingState(); err != nil {
		t.Fatalf("export pending state: %v", err)
	}

	if got := loadDolphinPendingState(pendingPath)[localPath]; len(got) != 1 || got[0] != "docs/file.txt" {
		t.Fatalf("current pending state was not written: got %v", got)
	}
	backup, err := os.ReadFile(pendingPath + ".corrupt")
	if err != nil {
		t.Fatalf("read preserved corrupt-state backup: %v", err)
	}
	if string(backup) != corruptData {
		t.Fatalf("corrupt-state backup changed contents: got %q, want %q", backup, corruptData)
	}
}
