package dotfiles

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/types"
	"github.com/stretchr/testify/require"
)

func TestOutputClassification(t *testing.T) {
	networkErrors := []string{
		"Could not resolve host github.com",
		"fatal: Could not read from remote repository",
		"Connection timed out",
	}
	for _, output := range networkErrors {
		require.True(t, isNetworkError(output), output)
	}
	require.False(t, isNetworkError("everything ok"))

	lockOutput := "fatal: Unable to create '/tmp/repo/.git/index.lock': File exists.\nAnother git process seems to be running"
	require.True(t, gitProbeShowsIndexLock(lockOutput))
	require.False(t, gitProbeShowsIndexLock("everything ok"))

	require.True(t, bisectInProgressOutput("git bisect start\n# bad: [abc123] bad commit", nil))
	require.False(t, bisectInProgressOutput("error: We are not bisecting.\n", fmt.Errorf("exit status 1")))

	for input, want := range map[string]string{
		"first\nsecond\nthird": "first",
		"only line":            "only line",
		"  spaces  \nnext":     "spaces",
	} {
		require.Equal(t, want, firstLineOf(input))
	}

	// The first line of a rejected push is "To github.com:...", and an unrelated
	// "error:" line can precede the reason.
	rejected := "To example.invalid:owner/private-sync.git\n\nerror: unrelated note\n" +
		" ! [rejected]        main -> main (fetch first)\nerror: failed to push some refs"
	summary := gitErrorSummary(rejected)
	require.Contains(t, summary, "[rejected]")
	require.True(t, isRejectedPush(summary), "the summary must stay recognisable as a rejection")
	require.Contains(t, gitErrorSummary("fatal: Could not read from remote repository"), "fatal:")
}

func TestWatcherPausedState(t *testing.T) {
	repoPath := t.TempDir()
	statePath := filepath.Join(t.TempDir(), pauseStateFilename)
	w := newWatcher(repoPath, statePath)
	require.False(t, w.IsPaused())

	w.SetPaused(true)
	require.True(t, w.IsPaused())
	require.Equal(t, dotfilesStatusPaused, w.CurrentStatus())
	require.FileExists(t, statePath)

	// Reconstructing the watcher simulates an application restart.
	restarted := newWatcher(repoPath, statePath)
	require.True(t, restarted.IsPaused())
	require.Equal(t, dotfilesStatusPaused, restarted.CurrentStatus())

	restarted.ForceSync()
	require.Empty(t, restarted.syncRequests)
	restarted.performSync(context.Background())
	require.Nil(t, restarted.LastSyncTime())
	require.Equal(t, dotfilesStatusPaused, restarted.CurrentStatus())

	restarted.SetPaused(false)
	require.False(t, restarted.IsPaused())
	require.Equal(t, dotfilesStatusWatching, restarted.CurrentStatus())
	require.Len(t, restarted.debounceEvents, 1)

	resumed := newWatcher(repoPath, statePath)
	require.False(t, resumed.IsPaused())
	require.Equal(t, dotfilesStatusInitializing, resumed.CurrentStatus())
}

func TestWatcherStartsAndStopsWhilePersistentlyPaused(t *testing.T) {
	repoPath := newGitRepo(t)
	statePath := filepath.Join(t.TempDir(), pauseStateFilename)
	require.NoError(t, savePauseState(statePath, true))

	w := newWatcher(repoPath, statePath)
	require.True(t, w.IsPaused())

	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() {
		defer close(done)
		w.Run(ctx)
	}()
	t.Cleanup(func() {
		cancel()
		select {
		case <-done:
		case <-time.After(5 * time.Second):
			t.Error("paused watcher did not stop")
		}
	})

	select {
	case <-w.StatusCh:
	case <-time.After(5 * time.Second):
		t.Fatal("paused watcher did not publish startup status")
	}

	require.True(t, w.IsPaused())
	require.Equal(t, dotfilesStatusPaused, w.CurrentStatus())
	require.Empty(t, w.LatestFiles())
	require.Empty(t, w.syncRequests)
	require.Nil(t, w.LastSyncTime())

	cancel()
	select {
	case <-done:
	case <-time.After(5 * time.Second):
		t.Fatal("paused watcher did not stop")
	}

	paused, err := loadPauseState(statePath)
	require.NoError(t, err)
	require.True(t, paused)
}

func TestCheckGitLocksRemediatesStaleIndexLockAfterRepeatedFailure(t *testing.T) {
	tmpDir := newGitRepo(t)
	lockPath := filepath.Join(tmpDir, gitDirName, gitIndexLockName)
	writeIndexLock(t, lockPath, 2*staleIndexLockAge)

	w := NewWatcher(tmpDir)
	w.gitProcessCheck = func() bool { return false }
	require.Error(t, w.checkGitLocks(context.Background()), "first check must defer remediation")
	require.NoError(t, w.checkGitLocks(context.Background()), "stale lock must be removed on the second check")
	require.NoFileExists(t, lockPath)
	require.Zero(t, w.indexLockErrorCount)
}

func TestHasActiveGitProcessIgnoresFuserStderrWithoutStdout(t *testing.T) {
	fuserDir := t.TempDir()
	fuserPath := filepath.Join(fuserDir, "fuser")
	script := "#!/bin/sh\necho 'fuser: warning from mount lookup' >&2\nexit 1\n"
	if err := os.WriteFile(fuserPath, []byte(script), 0o755); err != nil {
		t.Fatal(err)
	}
	t.Setenv("PATH", fuserDir+string(os.PathListSeparator)+os.Getenv("PATH"))

	if hasActiveGitProcess(t.Context(), t.TempDir()) {
		t.Fatal("stderr from fuser should not indicate a process holds the lock")
	}
}

func TestCheckGitLocksPreservesRecentOrActiveIndexLock(t *testing.T) {
	tests := []struct {
		name          string
		lockAge       time.Duration
		activeGitProc bool
	}{
		{name: "recent", lockAge: time.Second},
		{name: "active git process", lockAge: 2 * staleIndexLockAge, activeGitProc: true},
	}

	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			tmpDir := newGitRepo(t)
			lockPath := filepath.Join(tmpDir, gitDirName, gitIndexLockName)
			writeIndexLock(t, lockPath, test.lockAge)

			w := NewWatcher(tmpDir)
			w.gitProcessCheck = func() bool { return test.activeGitProc }
			for range 2 {
				require.Error(t, w.checkGitLocks(context.Background()), "expected index-lock failure")
			}
			require.FileExists(t, lockPath)
		})
	}
}

func newGitRepo(t *testing.T) string {
	t.Helper()
	dir := t.TempDir()
	cmd := exec.CommandContext(t.Context(), "git", "init")
	cmd.Dir = dir
	if err := cmd.Run(); err != nil {
		t.Skip("git init failed:", err)
	}
	gitIn(t, dir, "config", "user.name", "Test User")
	gitIn(t, dir, "config", "user.email", "test@example.com")
	return dir
}

func writeIndexLock(t *testing.T, path string, age time.Duration) {
	t.Helper()
	require.NoError(t, os.WriteFile(path, nil, 0o644))
	lockTime := time.Now().Add(-age)
	require.NoError(t, os.Chtimes(path, lockTime, lockTime))
}

func TestCheckGitLocksDetectsActiveRebaseMergeDir(t *testing.T) {
	tmpDir := t.TempDir()
	c := exec.CommandContext(t.Context(), "git", "init")
	c.Dir = tmpDir
	if err := c.Run(); err != nil {
		t.Skip("git init failed:", err)
	}

	gitDir := filepath.Join(tmpDir, gitDirName)
	rebaseMergeDir := filepath.Join(gitDir, gitRebaseMergeDir)
	if err := os.MkdirAll(rebaseMergeDir, 0o755); err != nil {
		t.Fatalf("failed to create fake rebase-merge dir: %v", err)
	}
	rebaseHeadPath := filepath.Join(gitDir, gitRefRebaseHead)
	if err := os.WriteFile(rebaseHeadPath, []byte("ref"), 0o644); err != nil {
		t.Fatalf("failed to create REBASE_HEAD: %v", err)
	}

	w := NewWatcher(tmpDir)
	err := w.checkGitLocks(context.Background())
	if err == nil {
		t.Fatal("expected checkGitLocks to fail when .git/rebase-merge and REBASE_HEAD exist")
	}
	if !strings.Contains(err.Error(), "rebase in progress") && !strings.Contains(err.Error(), "Rebase in progress") {
		t.Fatalf("expected error message to mention rebase in progress, got: %v", err)
	}
	if _, statErr := os.Stat(rebaseHeadPath); os.IsNotExist(statErr) {
		t.Fatal("expected REBASE_HEAD to be preserved when a real rebase is in progress")
	}
	if _, statErr := os.Stat(rebaseMergeDir); os.IsNotExist(statErr) {
		t.Fatal("expected rebase-merge directory to be preserved when a real rebase is in progress")
	}
}

func TestCheckGitLocksCleansOrphanedRebaseState(t *testing.T) {
	cases := []struct {
		name  string
		path  []string
		isDir bool
	}{
		{"orphaned rebase-merge dir", []string{gitRebaseMergeDir}, true},
		{"orphaned REBASE_HEAD", []string{gitRefRebaseHead}, false},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			tmpDir := newGitRepo(t)
			path := filepath.Join(append([]string{tmpDir, gitDirName}, test.path...)...)
			if test.isDir {
				require.NoError(t, os.MkdirAll(path, 0o755))
			} else {
				require.NoError(t, os.WriteFile(path, []byte("ref"), 0o644))
			}

			w := NewWatcher(tmpDir)
			require.NoError(t, w.checkGitLocks(context.Background()))
			require.NoFileExists(t, path)
		})
	}
}

func TestDoSyncAbortsConflictedRebase(t *testing.T) {
	root := t.TempDir()
	git := func(dir string, args ...string) string {
		t.Helper()
		cmd := exec.CommandContext(t.Context(), "git", args...)
		cmd.Dir = dir
		output, err := cmd.CombinedOutput()
		if err != nil {
			t.Fatalf("git %s failed: %v\n%s", strings.Join(args, " "), err, output)
		}
		return string(output)
	}

	remotePath := filepath.Join(root, "remote.git")
	git(root, "init", "--bare", "--initial-branch=main", remotePath)
	git(remotePath, "symbolic-ref", "HEAD", "refs/heads/main")

	seedPath := filepath.Join(root, "seed")
	if err := os.Mkdir(seedPath, 0o755); err != nil {
		t.Fatal(err)
	}
	git(seedPath, "init", "--initial-branch=main")
	git(seedPath, "config", "user.name", "Test User")
	git(seedPath, "config", "user.email", "test@example.com")
	showRelPath := filepath.Join(filepath.FromSlash(watchlistBaseRelDir), "watchlist", "tt_conflict.json")
	showSeedPath := filepath.Join(seedPath, showRelPath)
	if err := os.MkdirAll(filepath.Dir(showSeedPath), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(showSeedPath, []byte("{\"imdb_id\":\"tt_conflict\",\"notes\":\"base\",\"status\":\"Running\"}\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	git(seedPath, "add", showRelPath)
	git(seedPath, "commit", "-m", "initial")
	git(seedPath, "branch", "-M", "main")
	git(seedPath, "remote", "add", "origin", remotePath)
	git(seedPath, "push", "-u", "origin", "main")

	localPath := filepath.Join(root, "local")
	upstreamPath := filepath.Join(root, "upstream")
	git(root, "clone", "-b", "main", remotePath, localPath)
	git(root, "clone", "-b", "main", remotePath, upstreamPath)
	for _, repoPath := range []string{localPath, upstreamPath} {
		git(repoPath, "config", "user.name", "Test User")
		git(repoPath, "config", "user.email", "test@example.com")
	}
	upstreamShow := "{\"imdb_id\":\"tt_conflict\",\"notes\":\"base\",\"status\":\"Ended\"}\n"
	if err := os.WriteFile(filepath.Join(upstreamPath, showRelPath), []byte(upstreamShow), 0o644); err != nil {
		t.Fatal(err)
	}
	git(upstreamPath, "add", showRelPath)
	git(upstreamPath, "commit", "-m", "upstream TVMaze status update")
	git(upstreamPath, "push")
	localShow := "{\"imdb_id\":\"tt_conflict\",\"notes\":\"local edit\",\"status\":\"Running\"}\n"
	if err := os.WriteFile(filepath.Join(localPath, showRelPath), []byte(localShow), 0o644); err != nil {
		t.Fatal(err)
	}

	w := NewWatcher(localPath)
	var syncErr error
	w.SetOnSyncError(func(err error) {
		syncErr = err
	})
	w.performSync(context.Background())
	if syncErr == nil || !strings.Contains(syncErr.Error(), "merge conflict") {
		t.Fatalf("expected the conflicting rebase to be reported, got: %v", syncErr)
	}
	localFile, err := os.ReadFile(filepath.Join(localPath, showRelPath))
	if err != nil {
		t.Fatalf("read local worktree edit after abort: %v", err)
	}
	if got := strings.TrimSpace(string(localFile)); got != strings.TrimSpace(localShow) {
		t.Fatalf("local worktree edit was not preserved after abort: %q", got)
	}
	if got := strings.TrimSpace(git(localPath, "show", "HEAD:"+filepath.ToSlash(showRelPath))); got != strings.TrimSpace(localShow) {
		t.Fatalf("local committed edit was not preserved after abort: %q", got)
	}
	if got := strings.TrimSpace(git(localPath, "show", "origin/main:"+filepath.ToSlash(showRelPath))); got != strings.TrimSpace(upstreamShow) {
		t.Fatalf("upstream machine edit was not recoverable after abort: %q", got)
	}
	for _, rebasePath := range []string{gitRebaseMergeDir, gitRebaseApplyDir, gitRefRebaseHead} {
		path := filepath.Join(localPath, gitDirName, rebasePath)
		if _, err := os.Stat(path); !os.IsNotExist(err) {
			t.Fatalf("expected %s to be removed after abort, stat error: %v", rebasePath, err)
		}
	}
	if err := w.checkGitLocks(context.Background()); err != nil {
		t.Fatalf("expected subsequent lock check to pass after abort, got: %v", err)
	}
}

func TestDoSyncResolvesWatchlistEventStoreConflicts(t *testing.T) {
	for _, test := range []struct {
		name         string
		path         string
		base         string
		upstream     string
		local        string
		want         []string
		wantArchived []string
	}{
		{
			name: "journal union", path: watchlistEventsPrefix + "node-a.jsonl",
			base: "base-event\n", upstream: "upstream-event\n", local: "local-event\n",
			want: []string{"upstream-event", "local-event"},
		},
		{
			name: "snapshot upstream", path: watchlistSnapshotRelPath,
			base: "base-snapshot\n", upstream: "upstream-snapshot\n", local: "local-snapshot\n",
			want:         []string{"upstream-snapshot"},
			wantArchived: []string{"upstream-snapshot", "local-snapshot"},
		},
		{
			name: "metadata upstream", path: watchlistMetadataRelPath,
			base: "base-metadata\n", upstream: "upstream-metadata\n", local: "local-metadata\n",
			want:         []string{"upstream-metadata"},
			wantArchived: []string{"upstream-metadata", "local-metadata"},
		},
		{
			name: "metadata key union", path: watchlistMetadataRelPath,
			base:     `{"tt1111111":{"latest_season":1}}`,
			upstream: `{"tt1111111":{"latest_season":2},"tt2222222":{"latest_season":3}}`,
			local:    `{"tt1111111":{"latest_season":1},"tt3333333":{"latest_season":4}}`,
			want:     []string{`"tt1111111"`, `"tt2222222"`, `"tt3333333"`},
			wantArchived: []string{
				`{"tt1111111":{"latest_season":2},"tt2222222":{"latest_season":3}}`,
				`{"tt1111111":{"latest_season":1},"tt3333333":{"latest_season":4}}`,
			},
		},
		{
			name: "lease upstream", path: watchlistLeasesPrefix + "node-a.json",
			base: "base-lease\n", upstream: "upstream-lease\n", local: "local-lease\n",
			want:         []string{"upstream-lease"},
			wantArchived: []string{"upstream-lease", "local-lease"},
		},
	} {
		t.Run(test.name, func(t *testing.T) {
			root := t.TempDir()
			git := func(dir string, args ...string) string {
				t.Helper()
				cmd := exec.CommandContext(t.Context(), "git", args...)
				cmd.Dir = dir
				output, err := cmd.CombinedOutput()
				if err != nil {
					t.Fatalf("git %s failed: %v\n%s", strings.Join(args, " "), err, output)
				}
				return strings.TrimSpace(string(output))
			}
			remotePath := filepath.Join(root, "remote.git")
			git(root, "init", "--bare", "--initial-branch=main", remotePath)
			seedPath := filepath.Join(root, "seed")
			if err := os.Mkdir(seedPath, 0o755); err != nil {
				t.Fatal(err)
			}
			git(seedPath, "init", "--initial-branch=main")
			git(seedPath, "config", "user.name", "Test User")
			git(seedPath, "config", "user.email", "test@example.com")
			seedFile := filepath.Join(seedPath, test.path)
			if err := os.MkdirAll(filepath.Dir(seedFile), 0o755); err != nil {
				t.Fatal(err)
			}
			if err := os.WriteFile(seedFile, []byte(test.base), 0o644); err != nil {
				t.Fatal(err)
			}
			git(seedPath, "add", test.path)
			git(seedPath, "commit", "-m", "initial")
			git(seedPath, "remote", "add", "origin", remotePath)
			git(seedPath, "push", "-u", "origin", "main")

			localPath := filepath.Join(root, "local")
			upstreamPath := filepath.Join(root, "upstream")
			git(root, "clone", "-b", "main", remotePath, localPath)
			git(root, "clone", "-b", "main", remotePath, upstreamPath)
			for _, repoPath := range []string{localPath, upstreamPath} {
				git(repoPath, "config", "user.name", "Test User")
				git(repoPath, "config", "user.email", "test@example.com")
			}
			if err := os.WriteFile(filepath.Join(upstreamPath, test.path), []byte(test.upstream), 0o644); err != nil {
				t.Fatal(err)
			}
			git(upstreamPath, "add", test.path)
			git(upstreamPath, "commit", "-m", "upstream update")
			git(upstreamPath, "push")
			if err := os.WriteFile(filepath.Join(localPath, test.path), []byte(test.local), 0o644); err != nil {
				t.Fatal(err)
			}

			if err := NewWatcher(localPath).doSync(context.Background()); err != nil {
				t.Fatalf("expected watchlist conflict recovery, got: %v", err)
			}
			resolved, err := os.ReadFile(filepath.Join(localPath, test.path))
			if err != nil {
				t.Fatal(err)
			}
			for _, want := range test.want {
				if !strings.Contains(string(resolved), want) {
					t.Fatalf("resolved file %q does not contain %q", resolved, want)
				}
			}
			if len(test.wantArchived) > 0 {
				recoveryDir := filepath.Join(localPath, filepath.FromSlash(watchlistRecoveryRelDir))
				entries, readErr := os.ReadDir(recoveryDir)
				if readErr != nil {
					t.Fatalf("read recovery directory: %v", readErr)
				}
				archived := make(map[string]bool)
				for _, entry := range entries {
					data, entryErr := os.ReadFile(filepath.Join(recoveryDir, entry.Name()))
					if entryErr != nil {
						t.Fatalf("read archived conflict stage %s: %v", entry.Name(), entryErr)
					}
					archived[strings.TrimSpace(string(data))] = true
				}
				for _, want := range test.wantArchived {
					if !archived[want] {
						t.Fatalf("conflict archive %v does not contain %q", archived, want)
					}
				}
				if git(localPath, "ls-files", watchlistRecoveryRelDir) == "" {
					t.Fatalf("conflict archive was not committed to Git")
				}
			}
		})
	}
}

// Git sync must retain both journals and archive the conflicting snapshots.
func TestDoSyncSnapshotConflictPreservesBothJournals(t *testing.T) {
	root := t.TempDir()
	git := func(dir string, args ...string) string {
		t.Helper()
		cmd := exec.CommandContext(t.Context(), "git", args...)
		cmd.Dir = dir
		output, err := cmd.CombinedOutput()
		if err != nil {
			t.Fatalf("git %s failed: %v\n%s", strings.Join(args, " "), err, output)
		}
		return strings.TrimSpace(string(output))
	}
	remotePath := filepath.Join(root, "remote.git")
	git(root, "init", "--bare", "--initial-branch=main", remotePath)
	seedPath := filepath.Join(root, "seed")
	if err := os.Mkdir(seedPath, 0o755); err != nil {
		t.Fatal(err)
	}
	git(seedPath, "init", "--initial-branch=main")
	git(seedPath, "config", "user.name", "Test User")
	git(seedPath, "config", "user.email", "test@example.com")
	seedSnapshot := filepath.Join(seedPath, filepath.FromSlash(watchlistSnapshotRelPath))
	if err := os.MkdirAll(filepath.Dir(seedSnapshot), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(seedSnapshot, []byte("{\"schema_version\":2,\"snapshot_id\":\"seed\",\"compacted_offsets\":{}}\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	git(seedPath, "add", watchlistSnapshotRelPath)
	git(seedPath, "commit", "-m", "initial")
	git(seedPath, "remote", "add", "origin", remotePath)
	git(seedPath, "push", "-u", "origin", "main")

	localPath := filepath.Join(root, "local")
	upstreamPath := filepath.Join(root, "upstream")
	git(root, "clone", "-b", "main", remotePath, localPath)
	git(root, "clone", "-b", "main", remotePath, upstreamPath)
	for _, repoPath := range []string{localPath, upstreamPath} {
		git(repoPath, "config", "user.name", "Test User")
		git(repoPath, "config", "user.email", "test@example.com")
	}

	// Exercise the shared disk format without linking the daemon into the tray's
	// module. The daemon tests cover replay of journals beyond a snapshot.
	writeNode := func(repoPath, nodeID, imdbID, title string) []byte {
		t.Helper()
		baseDir := filepath.Join(repoPath, filepath.FromSlash(watchlistBaseRelDir))
		events := filepath.Join(baseDir, "events")
		require.NoError(t, os.MkdirAll(events, 0o755))
		item := fmt.Sprintf(`{"id":%q,"type":"tv","title":%q,"added_at":"2026-01-01T00:00:00Z"}`, imdbID, title)
		journal := fmt.Appendf(nil, `{"id":%q,"node_id":%q,"sequence":1,"lamport":1,"timestamp":"2026-01-01T00:00:00Z","type":"ITEM_UPSERT","item_id":%q,"payload":{"item":%s}}`+"\n",
			nodeID+":1", nodeID, imdbID, item)
		snapshot := fmt.Appendf(nil, `{"schema_version":2,"snapshot_id":%q,"compacted_offsets":{%q:1},"items":[%s]}`+"\n",
			nodeID, nodeID, item)
		require.NoError(t, os.WriteFile(filepath.Join(events, nodeID+".jsonl"), journal, 0o644))
		require.NoError(t, os.WriteFile(filepath.Join(baseDir, "snapshot.json"), snapshot, 0o644))
		return journal
	}

	localJournal := writeNode(localPath, "node-a", "tt1111111", "From A")
	upstreamJournal := writeNode(upstreamPath, "node-b", "tt2222222", "From B")
	git(upstreamPath, "add", "-A")
	git(upstreamPath, "commit", "-m", "upstream node-b")
	git(upstreamPath, "push")

	if err := NewWatcher(localPath).doSync(context.Background()); err != nil {
		t.Fatalf("expected watchlist snapshot conflict recovery, got: %v", err)
	}

	for name, want := range map[string][]byte{"node-a.jsonl": localJournal, "node-b.jsonl": upstreamJournal} {
		path := filepath.Join(localPath, filepath.FromSlash(watchlistEventsRelDir), name)
		got, err := os.ReadFile(path)
		require.NoError(t, err)
		require.Equal(t, want, got, "journal must survive the conflict intact: %s", name)
	}

	recoveryDir := filepath.Join(localPath, filepath.FromSlash(watchlistRecoveryRelDir))
	entries, err := os.ReadDir(recoveryDir)
	if err != nil {
		t.Fatalf("read recovery directory: %v", err)
	}
	recovered := make(map[string]bool)
	for _, entry := range entries {
		data, err := os.ReadFile(filepath.Join(recoveryDir, entry.Name()))
		if err != nil {
			t.Fatal(err)
		}
		recovered[string(data)] = true
	}
	if !strings.Contains(strings.Join(keysOf(recovered), "\n"), "From A") {
		t.Fatalf("discarded local snapshot was not archived: %v", recovered)
	}
	if !strings.Contains(strings.Join(keysOf(recovered), "\n"), "From B") {
		t.Fatalf("upstream snapshot was not archived: %v", recovered)
	}
}

// TestDoSyncKeepsParseableSnapshotOverCorruptUpstream verifies parseable local snapshot wins over corrupt upstream.
func TestDoSyncKeepsParseableSnapshotOverCorruptUpstream(t *testing.T) {
	root := t.TempDir()
	git := func(dir string, args ...string) string {
		t.Helper()
		cmd := exec.CommandContext(t.Context(), "git", args...)
		cmd.Dir = dir
		output, err := cmd.CombinedOutput()
		if err != nil {
			t.Fatalf("git %s failed: %v\n%s", strings.Join(args, " "), err, output)
		}
		return strings.TrimSpace(string(output))
	}
	remotePath := filepath.Join(root, "remote.git")
	git(root, "init", "--bare", "--initial-branch=main", remotePath)
	seedPath := filepath.Join(root, "seed")
	if err := os.Mkdir(seedPath, 0o755); err != nil {
		t.Fatal(err)
	}
	git(seedPath, "init", "--initial-branch=main")
	git(seedPath, "config", "user.name", "Test User")
	git(seedPath, "config", "user.email", "test@example.com")
	seedSnapshot := filepath.Join(seedPath, filepath.FromSlash(watchlistSnapshotRelPath))
	if err := os.MkdirAll(filepath.Dir(seedSnapshot), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(seedSnapshot, []byte("{\"schema_version\":2,\"snapshot_id\":\"seed\",\"compacted_offsets\":{}}\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	git(seedPath, "add", watchlistSnapshotRelPath)
	git(seedPath, "commit", "-m", "initial")
	git(seedPath, "remote", "add", "origin", remotePath)
	git(seedPath, "push", "-u", "origin", "main")

	localPath := filepath.Join(root, "local")
	upstreamPath := filepath.Join(root, "upstream")
	git(root, "clone", "-b", "main", remotePath, localPath)
	git(root, "clone", "-b", "main", remotePath, upstreamPath)
	for _, repoPath := range []string{localPath, upstreamPath} {
		git(repoPath, "config", "user.name", "Test User")
		git(repoPath, "config", "user.email", "test@example.com")
	}

	corruptUpstream := []byte("{ this is not valid json\n")
	if err := os.WriteFile(filepath.Join(upstreamPath, filepath.FromSlash(watchlistSnapshotRelPath)), corruptUpstream, 0o644); err != nil {
		t.Fatal(err)
	}
	git(upstreamPath, "add", watchlistSnapshotRelPath)
	git(upstreamPath, "commit", "-m", "corrupt upstream snapshot")
	git(upstreamPath, "push")

	localSnapshotPath := filepath.Join(localPath, filepath.FromSlash(watchlistSnapshotRelPath))
	localSnapshot := []byte(`{"schema_version":2,"snapshot_id":"local-valid","compacted_offsets":{"node-a":1},"items":[{"id":"tt1111111","type":"tv","title":"Local survivor","added_at":"2026-01-01T00:00:00Z"}]}` + "\n")
	require.NoError(t, os.WriteFile(localSnapshotPath, localSnapshot, 0o644))

	if err := NewWatcher(localPath).doSync(context.Background()); err != nil {
		t.Fatalf("expected snapshot conflict recovery, got: %v", err)
	}

	resolved, err := os.ReadFile(localSnapshotPath)
	if err != nil {
		t.Fatal(err)
	}
	require.Equal(t, localSnapshot, resolved, "parseable local snapshot was masked by corrupt upstream")

	recoveryDir := filepath.Join(localPath, filepath.FromSlash(watchlistRecoveryRelDir))
	entries, err := os.ReadDir(recoveryDir)
	if err != nil {
		t.Fatalf("read recovery directory: %v", err)
	}
	archived := ""
	for _, entry := range entries {
		data, err := os.ReadFile(filepath.Join(recoveryDir, entry.Name()))
		if err != nil {
			t.Fatal(err)
		}
		archived += string(data)
	}
	if !strings.Contains(archived, "not valid json") {
		t.Fatalf("corrupt upstream stage was not archived: %q", archived)
	}
	if !strings.Contains(archived, "Local survivor") {
		t.Fatalf("discarded local stage was not archived: %q", archived)
	}
}

// TestArchiveConflictStagesFailsWhenRecoveryPathBlocked verifies rebase aborts if conflict archiving fails.
func TestArchiveConflictStagesFailsWhenRecoveryPathBlocked(t *testing.T) {
	repoPath := t.TempDir()
	recoveryPath := filepath.Join(repoPath, filepath.FromSlash(watchlistRecoveryRelDir))
	if err := os.MkdirAll(filepath.Dir(recoveryPath), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(recoveryPath, []byte("not a directory"), 0o644); err != nil {
		t.Fatal(err)
	}
	watcher := &Watcher{repoPath: repoPath}
	if _, err := watcher.archiveConflictStages(watchlistSnapshotRelPath, []byte("ours"), nil, []byte("theirs"), nil); err == nil {
		t.Fatal("expected archive failure when the recovery path is a regular file")
	}
}

// TestMergeJournalConflictStagesNeverLosesEvents verifies journal conflict union semantics.
func TestMergeJournalConflictStagesNeverLosesEvents(t *testing.T) {
	if _, err := mergeJournalConflictStages(nil, errors.New("missing stage 2"), nil, errors.New("missing stage 3")); err == nil {
		t.Fatal("must refuse to resolve when both stages are unreadable")
	}

	merged, err := mergeJournalConflictStages([]byte("a\nb\n"), nil, []byte("b\nc\n"), nil)
	if err != nil {
		t.Fatalf("union: %v", err)
	}
	if string(merged) != "a\nb\nc\n" {
		t.Fatalf("union must dedupe lines and keep both sides, got %q", merged)
	}

	merged, err = mergeJournalConflictStages(nil, errors.New("deleted upstream"), []byte("survived\n"), nil)
	if err != nil {
		t.Fatalf("one-sided union: %v", err)
	}
	if string(merged) != "survived\n" {
		t.Fatalf("one-sided union must keep the readable stage, got %q", merged)
	}
}

func TestSelectConflictStagePrefersParseableJSON(t *testing.T) {
	missing := errors.New("stage missing")
	for _, test := range []struct {
		name      string
		path      string
		ours      []byte
		oursErr   error
		theirs    []byte
		theirsErr error
		want      string
		wantErr   bool
	}{
		{
			name: "both parseable keeps upstream", path: watchlistSnapshotRelPath,
			ours: []byte(`{"upstream":true}`), theirs: []byte(`{"local":true}`),
			want: `{"upstream":true}`,
		},
		{
			name: "corrupt upstream yields to parseable local", path: watchlistSnapshotRelPath,
			ours: []byte("{broken"), theirs: []byte(`{"local":true}`),
			want: `{"local":true}`,
		},
		{
			name: "parseable upstream beats corrupt local", path: watchlistSnapshotRelPath,
			ours: []byte(`{"upstream":true}`), theirs: []byte("{broken"),
			want: `{"upstream":true}`,
		},
		{
			name: "missing upstream yields to parseable local", path: watchlistConfigRelPath,
			oursErr: missing, theirs: []byte(`{"storage_version":1}`),
			want: `{"storage_version":1}`,
		},
		{
			name: "only corrupt upstream is kept for archiving", path: watchlistSnapshotRelPath,
			ours: []byte("{broken"), theirsErr: missing,
			want: "{broken",
		},
		{
			name: "both unparsable keeps upstream", path: watchlistSnapshotRelPath,
			ours: []byte("{broken"), theirs: []byte("also broken"),
			want: "{broken",
		},
		{
			name: "non-JSON stage upstream wins", path: watchlistCalendarRelPath,
			ours: []byte("upstream-ics"), theirs: []byte("local-ics"),
			want: "upstream-ics",
		},
		{
			name: "no stages is an error", path: watchlistSnapshotRelPath,
			oursErr: missing, theirsErr: missing,
			wantErr: true,
		},
	} {
		t.Run(test.name, func(t *testing.T) {
			chosen, err := selectConflictStage(test.path, test.ours, test.oursErr, test.theirs, test.theirsErr)
			if test.wantErr {
				if err == nil {
					t.Fatalf("expected error, got %q", chosen)
				}
				return
			}
			if err != nil {
				t.Fatalf("unexpected error: %v", err)
			}
			if string(chosen) != test.want {
				t.Fatalf("chose %q, want %q", chosen, test.want)
			}
		})
	}
}

func TestMergeConfigConflictStagesPreservesDisjointSettings(t *testing.T) {
	base := []byte(`{"theme":"system","books_directory":"","jackett_url":"","shared":"base"}`)
	upstream := []byte(`{"theme":"dark","books_directory":"/books","jackett_url":"","shared":"upstream"}`)
	local := []byte(`{"theme":"system","books_directory":"","jackett_url":"http://localhost","shared":"local"}`)

	merged, err := mergeConfigConflictStages(base, nil, upstream, nil, local, nil)
	if err != nil {
		t.Fatal(err)
	}
	var got map[string]string
	if err := json.Unmarshal(merged, &got); err != nil {
		t.Fatal(err)
	}
	if got["books_directory"] != "/books" || got["jackett_url"] != "http://localhost" {
		t.Fatalf("disjoint settings were lost: %s", merged)
	}
	if got["shared"] != "upstream" {
		t.Fatalf("overlapping setting did not retain upstream: %s", merged)
	}
}

func TestMergeDerivedMetadataConflictStagesUnionsShows(t *testing.T) {
	upstream := []byte(`{"tt1111111":{"latest_season":2},"tt2222222":{"latest_season":3}}`)
	local := []byte(`{"tt1111111":{"latest_season":1},"tt3333333":{"latest_season":4}}`)

	merged, err := mergeDerivedMetadataConflictStages(upstream, nil, local, nil)
	if err != nil {
		t.Fatalf("merge metadata: %v", err)
	}
	var metadata map[string]struct {
		LatestSeason uint32 `json:"latest_season"`
	}
	if err := json.Unmarshal(merged, &metadata); err != nil {
		t.Fatalf("merged metadata is not valid JSON: %v\n%s", err, merged)
	}
	if len(metadata) != 3 {
		t.Fatalf("expected all three shows in the merged sidecar, got %+v", metadata)
	}
	if metadata["tt1111111"].LatestSeason != 2 {
		t.Fatalf("same-key conflict must keep the upstream entry, got %+v", metadata["tt1111111"])
	}
	if metadata["tt2222222"].LatestSeason != 3 || metadata["tt3333333"].LatestSeason != 4 {
		t.Fatalf("one-sided entries were lost: %+v", metadata)
	}

	// A missing or unreadable stage must still keep the readable side.
	merged, err = mergeDerivedMetadataConflictStages(nil, errors.New("stage missing"), local, nil)
	if err != nil {
		t.Fatalf("merge one-sided metadata: %v", err)
	}
	if !strings.Contains(string(merged), "tt3333333") {
		t.Fatalf("readable metadata stage was lost: %s", merged)
	}
	if _, err := mergeDerivedMetadataConflictStages(nil, errors.New("missing"), nil, errors.New("missing")); err == nil {
		t.Fatal("must refuse to resolve when both metadata stages are unreadable")
	}

	// Corrupt stages fall back to the generic parseable-stage selection so a
	// corrupt upstream cannot mask the only valid local metadata.
	merged, err = mergeDerivedMetadataConflictStages([]byte("{broken"), nil, local, nil)
	if err != nil {
		t.Fatalf("merge corrupt metadata: %v", err)
	}
	if string(merged) != string(local) {
		t.Fatalf("parseable local metadata must win over a corrupt upstream, got %s", merged)
	}
}

func keysOf(values map[string]bool) []string {
	keys := make([]string, 0, len(values))
	for key := range values {
		keys = append(keys, key)
	}
	return keys
}

func TestDoSyncWaitsForWatchlistWriter(t *testing.T) {
	repoPath := t.TempDir()
	git := func(args ...string) string {
		t.Helper()
		cmd := exec.CommandContext(t.Context(), "git", args...)
		cmd.Dir = repoPath
		output, err := cmd.CombinedOutput()
		if err != nil {
			t.Fatalf("git %s failed: %v\n%s", strings.Join(args, " "), err, output)
		}
		return strings.TrimSpace(string(output))
	}
	git("init", "--initial-branch=main")
	git("config", "user.name", "Test User")
	git("config", "user.email", "test@example.com")
	showRelPath := watchlistBaseRelDir + "/watchlist/tt_lock.json"
	showPath := filepath.Join(repoPath, filepath.FromSlash(showRelPath))
	if err := os.MkdirAll(filepath.Dir(showPath), 0755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(showPath, []byte("{\"title\":\"before\"}\n"), 0644); err != nil {
		t.Fatal(err)
	}
	git("add", showRelPath)
	git("commit", "-m", "initial show")

	unlockWriter, err := lockWatchlistFiles(repoPath)
	if err != nil {
		t.Fatal(err)
	}
	result := make(chan error, 1)
	go func() {
		result <- NewWatcher(repoPath).doSync(context.Background())
	}()
	select {
	case err := <-result:
		unlockWriter()
		t.Fatalf("Git sync ran while the app held the watchlist lock: %v", err)
	case <-time.After(100 * time.Millisecond):
	}

	completedWrite := []byte("{\"title\":\"completed edit\"}\n")
	if err := os.WriteFile(showPath, completedWrite, 0644); err != nil {
		unlockWriter()
		t.Fatal(err)
	}
	unlockWriter()
	if err := <-result; err == nil {
		t.Fatal("expected sync to report missing upstream after committing local edit")
	}
	if got := git("show", "HEAD:"+showRelPath); got != strings.TrimSpace(string(completedWrite)) {
		t.Fatalf("Git sync did not preserve and commit completed app write: %q", got)
	}
}

func TestDotfilesWatcherStatusPingsCoalesce(t *testing.T) {
	w := NewWatcher("/tmp/nonexistent")
	for range 50 {
		w.mu.Lock()
		w.state.currentStatus = dotfilesStatusSyncing
		w.mu.Unlock()
		w.emitStatus()
	}
	w.mu.Lock()
	w.state.currentStatus = dotfilesStatusSynced
	w.mu.Unlock()
	w.emitStatus()

	select {
	case <-w.StatusCh:
	default:
		t.Fatal("expected a pending ping in StatusCh")
	}
	require.Equal(t, dotfilesStatusSynced, w.CurrentStatus())
	select {
	case <-w.StatusCh:
		t.Fatal("StatusCh should be empty after draining the single ping")
	default:
	}
}

func TestSyncDebouncer(t *testing.T) {
	start := time.Date(2026, time.January, 1, 0, 0, 0, 0, time.UTC)
	newDebouncer := func() *omnitray.Debounce { return omnitray.NewDebounce(syncQuietPeriod, syncMaxWait) }

	t.Run("waits for the quiet period", func(t *testing.T) {
		debouncer := newDebouncer()
		debouncer.RecordChange(start)
		require.False(t, debouncer.Due(start.Add(syncQuietPeriod-time.Nanosecond)))
		require.True(t, debouncer.Due(start.Add(syncQuietPeriod)))
	})

	t.Run("has a maximum wait", func(t *testing.T) {
		debouncer := newDebouncer()
		debouncer.RecordChange(start)
		debouncer.RecordChange(start.Add(30 * time.Second))
		debouncer.RecordChange(start.Add(59 * time.Second))
		require.False(t, debouncer.Due(start.Add(syncMaxWait-time.Nanosecond)))
		require.True(t, debouncer.Due(start.Add(syncMaxWait)))
	})

	t.Run("reset starts a new quiet period", func(t *testing.T) {
		debouncer := newDebouncer()
		debouncer.RecordChange(start)
		debouncer.Reset()
		newStart := start.Add(syncMaxWait)
		debouncer.RecordChange(newStart)
		require.False(t, debouncer.Due(newStart.Add(syncQuietPeriod-time.Nanosecond)))
		require.True(t, debouncer.Due(newStart.Add(syncQuietPeriod)))
	})
}

func TestRefreshWorkingTreeStatusDetectsUnstagedChanges(t *testing.T) {
	repoPath := t.TempDir()
	git := func(args ...string) {
		t.Helper()
		cmd := exec.CommandContext(t.Context(), "git", args...)
		cmd.Dir = repoPath
		if output, err := cmd.CombinedOutput(); err != nil {
			t.Fatalf("git %s failed: %v\n%s", strings.Join(args, " "), err, output)
		}
	}

	git("init")
	git("config", "user.name", "Test User")
	git("config", "user.email", "test@example.com")
	trackedFile := filepath.Join(repoPath, "file.txt")
	if err := os.WriteFile(trackedFile, []byte("committed content\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	git("add", "file.txt")
	git("commit", "-m", "initial")
	if err := os.WriteFile(trackedFile, []byte("unstaged content\n"), 0o644); err != nil {
		t.Fatal(err)
	}

	w := NewWatcher(repoPath)
	w.mu.Lock()
	w.state.currentStatus = dotfilesStatusSynced
	w.mu.Unlock()
	w.refreshWorkingTreeStatus(context.Background())

	if got := w.CurrentStatus(); got != dotfilesStatusDirty {
		t.Fatalf("expected status %q for unstaged change, got %q", dotfilesStatusDirty, got)
	}
}

func TestPerformSyncOnSyncError(t *testing.T) {
	t.Run("notifies on a real failure", func(t *testing.T) {
		w := NewWatcher("/tmp/nonexistent-repo-test")
		var receivedErr error
		w.SetOnSyncError(func(err error) { receivedErr = err })
		w.performSync(context.Background())
		require.Error(t, receivedErr)
	})

	t.Run("stays quiet for a transient index lock", func(t *testing.T) {
		tmpDir := newGitRepo(t)
		require.NoError(t, os.WriteFile(filepath.Join(tmpDir, gitDirName, gitIndexLockName), []byte("lock"), 0o644))
		w := NewWatcher(tmpDir)
		var notifiedErr error
		w.SetOnSyncError(func(err error) { notifiedErr = err })
		w.performSync(context.Background())
		require.NoError(t, notifiedErr)
	})
}

func gitIn(t *testing.T, dir string, args ...string) string {
	t.Helper()
	cmd := exec.CommandContext(t.Context(), "git", args...)
	cmd.Dir = dir
	out, err := cmd.CombinedOutput()
	require.NoError(t, err, "git %s: %s", strings.Join(args, " "), out)
	return string(out)
}

func initGitRepoWithCommit(t *testing.T, dir string) {
	t.Helper()
	gitIn(t, dir, "init", "--initial-branch=main")
	gitIn(t, dir, "config", "user.name", "Test User")
	gitIn(t, dir, "config", "user.email", "test@example.com")
}

func TestFlushOnShutdown(t *testing.T) {
	t.Run("does not sync while persistently paused", func(t *testing.T) {
		repoPath := t.TempDir()
		initGitRepoWithCommit(t, repoPath)
		tracked := filepath.Join(repoPath, "config.txt")
		require.NoError(t, os.WriteFile(tracked, []byte("initial\n"), 0o644))
		gitIn(t, repoPath, "add", "config.txt")
		gitIn(t, repoPath, "commit", "-m", "initial commit")
		require.NoError(t, os.WriteFile(tracked, []byte("modified while paused\n"), 0o644))

		statePath := filepath.Join(t.TempDir(), pauseStateFilename)
		w := newWatcher(repoPath, statePath)
		w.SetPaused(true)
		require.True(t, w.IsPaused())

		headBefore := gitIn(t, repoPath, "rev-parse", "HEAD")
		statusBefore := gitIn(t, repoPath, "status", "--porcelain=v2")
		require.NotEmpty(t, strings.TrimSpace(statusBefore))

		restarted := newWatcher(repoPath, statePath)
		restarted.flushOnShutdown()

		require.Equal(t, headBefore, gitIn(t, repoPath, "rev-parse", "HEAD"))
		require.Equal(t, statusBefore, gitIn(t, repoPath, "status", "--porcelain=v2"))
		require.True(t, restarted.IsPaused())
	})

	t.Run("commits uncommitted changes", func(t *testing.T) {
		repoPath := t.TempDir()
		initGitRepoWithCommit(t, repoPath)
		tracked := filepath.Join(repoPath, "config.txt")
		require.NoError(t, os.WriteFile(tracked, []byte("initial\n"), 0o644))
		gitIn(t, repoPath, "add", "config.txt")
		gitIn(t, repoPath, "commit", "-m", "initial commit")
		require.NoError(t, os.WriteFile(tracked, []byte("modified before shutdown\n"), 0o644))

		NewWatcher(repoPath).flushOnShutdown()
		require.Empty(t, strings.TrimSpace(gitIn(t, repoPath, "status", "--porcelain=v2")))
	})

	t.Run("waits for an active sync", func(t *testing.T) {
		w := NewWatcher("/tmp/nonexistent")
		w.syncing.Store(true)

		waited := make(chan struct{})
		go func() {
			time.Sleep(50 * time.Millisecond)
			w.syncing.Store(false)
			close(waited)
		}()

		start := time.Now()
		w.flushOnShutdown()
		elapsed := time.Since(start)
		<-waited
		require.GreaterOrEqual(t, elapsed, 40*time.Millisecond)
	})

	t.Run("flushes after an active sync finishes", func(t *testing.T) {
		repoPath := t.TempDir()
		initGitRepoWithCommit(t, repoPath)
		tracked := filepath.Join(repoPath, "config.txt")
		require.NoError(t, os.WriteFile(tracked, []byte("initial\n"), 0o644))
		gitIn(t, repoPath, "add", "config.txt")
		gitIn(t, repoPath, "commit", "-m", "initial commit")
		require.NoError(t, os.WriteFile(tracked, []byte("changed during shutdown\n"), 0o644))

		w := NewWatcher(repoPath)
		w.syncing.Store(true)
		go func() {
			time.Sleep(50 * time.Millisecond)
			w.syncing.Store(false)
		}()

		w.flushOnShutdown()
		require.Empty(t, strings.TrimSpace(gitIn(t, repoPath, "status", "--porcelain=v2")))
	})

	t.Run("pushes unpushed commits", func(t *testing.T) {
		root := t.TempDir()
		remoteDir := filepath.Join(root, "remote.git")
		localDir := filepath.Join(root, "local")
		gitIn(t, root, "init", "--bare", "--initial-branch=main", remoteDir)
		require.NoError(t, os.MkdirAll(localDir, 0o755))
		initGitRepoWithCommit(t, localDir)

		testFile := filepath.Join(localDir, "file.txt")
		require.NoError(t, os.WriteFile(testFile, []byte("commit 1\n"), 0o644))
		gitIn(t, localDir, "add", "file.txt")
		gitIn(t, localDir, "commit", "-m", "initial")
		gitIn(t, localDir, "remote", "add", "origin", remoteDir)
		gitIn(t, localDir, "push", "-u", "origin", "main")

		require.NoError(t, os.WriteFile(testFile, []byte("commit 2\n"), 0o644))
		gitIn(t, localDir, "add", "file.txt")
		gitIn(t, localDir, "commit", "-m", "unpushed commit")

		NewWatcher(localDir).flushOnShutdown()
		require.Empty(t, strings.TrimSpace(gitIn(t, localDir, "log", "@{u}..HEAD", "--oneline")))
	})
}

func TestFetchLatestFilesKeepsFullPath(t *testing.T) {
	repoPath := t.TempDir()
	initGitRepoWithCommit(t, repoPath)

	spaced := filepath.Join(repoPath, "file with spaces.txt")
	require.NoError(t, os.WriteFile(spaced, []byte("content\n"), 0o644))
	gitIn(t, repoPath, "add", "-A")
	gitIn(t, repoPath, "commit", "-m", "add spaced file")

	w := NewWatcher(repoPath)
	require.NoError(t, w.fetchLatestFiles(context.Background()))
	files := w.LatestFiles()
	require.NotEmpty(t, files)
	require.Equal(t, "file with spaces.txt", files[0].Path)
	require.Equal(t, types.StatusAdded, files[0].Status)

	renamed := filepath.Join(repoPath, "renamed with spaces.txt")
	gitIn(t, repoPath, "mv", spaced, renamed)
	gitIn(t, repoPath, "commit", "-m", "rename spaced file")

	require.NoError(t, w.fetchLatestFiles(context.Background()))
	files = w.LatestFiles()
	require.NotEmpty(t, files)
	require.Equal(t, "renamed with spaces.txt", files[0].Path, "a rename must surface the new path")
}
