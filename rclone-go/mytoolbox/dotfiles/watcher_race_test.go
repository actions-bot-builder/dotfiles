package dotfiles

import (
	"context"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/filelock"
	"github.com/stretchr/testify/require"
)

// syncFixture is a bare origin plus two clones, which is the smallest shape
// that can reproduce two machines pushing to the same branch.
type syncFixture struct {
	repoPath string
	peerPath string
	git      func(dir string, args ...string) string
}

func newSyncFixture(t *testing.T, files map[string]string) *syncFixture {
	t.Helper()
	root := t.TempDir()
	run := func(dir string, args ...string) string {
		t.Helper()
		cmd := exec.CommandContext(t.Context(), "git", args...)
		cmd.Dir = dir
		output, err := cmd.CombinedOutput()
		if err != nil {
			t.Fatalf("git %s in %s: %v\n%s", strings.Join(args, " "), dir, err, output)
		}
		return strings.TrimSpace(string(output))
	}

	remotePath := filepath.Join(root, "remote.git")
	run(root, "init", "--bare", "--initial-branch=main", remotePath)

	seedPath := filepath.Join(root, "seed")
	require.NoError(t, os.Mkdir(seedPath, 0o755))
	run(seedPath, "init", "--initial-branch=main")
	run(seedPath, "config", "user.name", "Test User")
	run(seedPath, "config", "user.email", "test@example.com")
	for _, name := range sortedKeys(files) {
		fullPath := filepath.Join(seedPath, filepath.FromSlash(name))
		require.NoError(t, os.MkdirAll(filepath.Dir(fullPath), 0o755))
		require.NoError(t, os.WriteFile(fullPath, []byte(files[name]), 0o644))
	}
	run(seedPath, "add", "-A")
	run(seedPath, "commit", "-m", "initial")
	run(seedPath, "remote", "add", "origin", remotePath)
	run(seedPath, "push", "-u", "origin", "main")

	repoPath := filepath.Join(root, "local")
	peerPath := filepath.Join(root, "peer")
	run(root, "clone", "-b", "main", remotePath, repoPath)
	run(root, "clone", "-b", "main", remotePath, peerPath)
	for _, repo := range []string{repoPath, peerPath} {
		run(repo, "config", "user.name", "Test User")
		run(repo, "config", "user.email", "test@example.com")
	}
	return &syncFixture{repoPath: repoPath, peerPath: peerPath, git: run}
}

func (f *syncFixture) write(t *testing.T, repo, name, content string) {
	t.Helper()
	fullPath := filepath.Join(repo, filepath.FromSlash(name))
	require.NoError(t, os.MkdirAll(filepath.Dir(fullPath), 0o755))
	require.NoError(t, os.WriteFile(fullPath, []byte(content), 0o644))
}

func sortedKeys(files map[string]string) []string {
	names := make([]string, 0, len(files))
	for name := range files {
		names = append(names, name)
	}
	slices.Sort(names)
	return names
}

// TestPerformSyncRearmsDebounceAfterEditDuringSync covers an edit that lands
// while doSync is in flight. Run reads fsnotify events concurrently with the
// sync worker, and it ignores them while w.syncing is set, so the edit is only
// picked up by the post-sync re-check instead of the ten-minute periodic tick.
func TestPerformSyncRearmsDebounceAfterEditDuringSync(t *testing.T) {
	fixture := newSyncFixture(t, map[string]string{"notes.txt": "shared\n"})
	fixture.write(t, fixture.repoPath, "notes.txt", "queued edit\n")

	// The pre-receive hook is server-side, so the watcher cannot skip it and the
	// push stays open while the test edits another file.
	started := filepath.Join(t.TempDir(), "push-started")
	remotePath := fixture.git(fixture.repoPath, "remote", "get-url", "origin")
	hookPath := filepath.Join(remotePath, "hooks", "pre-receive")
	require.NoError(t, os.MkdirAll(filepath.Dir(hookPath), 0o755))
	hook := fmt.Sprintf("#!/bin/sh\n: >%q\nsleep 0.5\n", started)
	require.NoError(t, os.WriteFile(hookPath, []byte(hook), 0o755))

	w := NewWatcher(fixture.repoPath)
	select {
	case <-w.debounceEvents:
		t.Fatal("the fixture started with a pending debounce signal")
	default:
	}

	done := make(chan struct{})
	go func() {
		defer close(done)
		w.performSync(context.Background())
	}()

	require.Eventually(t, func() bool {
		_, err := os.Stat(started)
		return err == nil
	}, 10*time.Second, 10*time.Millisecond, "the fixture never reached the push")

	fixture.write(t, fixture.repoPath, "late.txt", "written during the push\n")

	select {
	case <-done:
	case <-time.After(10 * time.Second):
		t.Fatal("performSync did not finish")
	}

	select {
	case <-w.debounceEvents:
	case <-time.After(2 * time.Second):
		t.Fatal("an edit made during the sync must re-arm the debounce")
	}
	require.Equal(t, dotfilesStatusDirty, w.CurrentStatus())
}

// TestDoSyncRecoversFromConcurrentPush covers the race the second machine wins:
// it pushes after our fetch and before our push, so the push is rejected. The
// sync must fetch again, rebase and push instead of retrying the same rejection
// (which cannot succeed) and raising a desktop notification.
func TestSyncRequiredReportsSuccessAndFailure(t *testing.T) {
	fixture := newSyncFixture(t, map[string]string{"notes.txt": "shared\n"})
	fixture.write(t, fixture.repoPath, "notes.txt", "local edit\n")

	w := NewWatcher(fixture.repoPath)
	require.NoError(t, w.SyncRequired(context.Background()))
	require.Empty(t, strings.TrimSpace(fixture.git(fixture.repoPath, "status", "--porcelain=v2")))
	require.Empty(t, strings.TrimSpace(fixture.git(fixture.repoPath, "log", "@{u}..HEAD", "--oneline")))

	fixture.write(t, fixture.repoPath, "notes.txt", "<<<<<<< HEAD\nlocal\n=======\nupstream\n>>>>>>> origin/main\n")
	err := w.SyncRequired(context.Background())
	require.Error(t, err)
	require.Contains(t, err.Error(), "merge conflict")
}

func TestDoSyncRecoversFromConcurrentPush(t *testing.T) {
	fixture := newSyncFixture(t, map[string]string{"notes.txt": "shared\n"})
	fixture.write(t, fixture.repoPath, "notes.txt", "local edit\n")

	// The post-commit hook is the only point in doSync that runs after the fetch
	// and before the push, which is exactly the window the other machine needs.
	hookPath := filepath.Join(fixture.repoPath, gitDirName, "hooks", "post-commit")
	markerPath := filepath.Join(t.TempDir(), "peer-pushed")
	hook := fmt.Sprintf(`#!/bin/sh
[ -e %q ] && exit 0
: >%q
cd %q || exit 0
echo peer >peer.txt
git add peer.txt && git commit -q -m "peer push" && git push -q origin main
`, markerPath, markerPath, fixture.peerPath)
	require.NoError(t, os.WriteFile(hookPath, []byte(hook), 0o755))

	w := NewWatcher(fixture.repoPath)
	var syncErr error
	w.SetOnSyncError(func(err error) { syncErr = err })

	require.NoError(t, w.doSync(context.Background()), "a rejected push must be resolved by refetching")
	require.NoError(t, syncErr, "a push race must not surface as a sync error")
	require.FileExists(t, markerPath, "the fixture never produced the concurrent push")

	require.Empty(t, strings.TrimSpace(fixture.git(fixture.repoPath, "status", "--porcelain=v2")))
	require.Empty(t, strings.TrimSpace(fixture.git(fixture.repoPath, "log", "@{u}..HEAD", "--oneline")))
	both := fixture.git(fixture.repoPath, "log", "origin/main", "--oneline")
	require.Contains(t, both, "peer push")
	require.Contains(t, both, "Auto-sync from")
}

// TestDoSyncRefusesConflictMarkers checks the guard that keeps a half-resolved
// file from being committed and pushed to the other machine.
func TestDoSyncRefusesConflictMarkers(t *testing.T) {
	fixture := newSyncFixture(t, map[string]string{"notes.txt": "base\n"})
	conflicted := "<<<<<<< HEAD\nlocal\n=======\nupstream\n>>>>>>> origin/main\n"
	fixture.write(t, fixture.repoPath, "notes.txt", conflicted)
	headBefore := fixture.git(fixture.repoPath, "rev-parse", "HEAD")

	err := NewWatcher(fixture.repoPath).doSync(context.Background())

	require.Error(t, err)
	require.Contains(t, err.Error(), "conflict markers in notes.txt")
	require.Equal(t, headBefore, fixture.git(fixture.repoPath, "rev-parse", "HEAD"),
		"content with conflict markers must not be committed")
}

// TestDoSyncResolvesEveryCommitOfAWatchlistRebase covers a rebase that replays
// more than one conflicting local commit: resolving only the first one aborted
// the whole rebase.
func TestDoSyncResolvesEveryCommitOfAWatchlistRebase(t *testing.T) {
	journal := watchlistEventsPrefix + "node-a.jsonl"
	fixture := newSyncFixture(t, map[string]string{journal: "base-event\n"})

	fixture.write(t, fixture.peerPath, journal, "base-event\nupstream-event\n")
	fixture.git(fixture.peerPath, "add", "-A")
	fixture.git(fixture.peerPath, "commit", "-m", "upstream event")
	fixture.git(fixture.peerPath, "push")

	for _, event := range []string{"local-event-1\n", "local-event-2\n"} {
		fixture.write(t, fixture.repoPath, journal, fixture.readJournal(t, event))
		fixture.git(fixture.repoPath, "add", "-A")
		fixture.git(fixture.repoPath, "commit", "-m", "local "+strings.TrimSpace(event))
	}

	require.NoError(t, NewWatcher(fixture.repoPath).doSync(context.Background()))

	resolved, err := os.ReadFile(filepath.Join(fixture.repoPath, filepath.FromSlash(journal)))
	require.NoError(t, err)
	require.NotContains(t, string(resolved), "<<<<<<<")
	for _, want := range []string{"base-event", "upstream-event", "local-event-1", "local-event-2"} {
		require.Contains(t, string(resolved), want)
	}
}

// readJournal appends one event to the committed journal and returns the full
// content, keeping each local commit a real journal edit.
func (f *syncFixture) readJournal(t *testing.T, event string) string {
	t.Helper()
	journal := watchlistEventsPrefix + "node-a.jsonl"
	existing, err := os.ReadFile(filepath.Join(f.repoPath, filepath.FromSlash(journal)))
	require.NoError(t, err)
	return string(existing) + event
}

func TestCheckGitLocksRefusesDetachedHead(t *testing.T) {
	repoPath := newGitRepo(t)
	if err := os.WriteFile(filepath.Join(repoPath, "file.txt"), []byte("content\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	gitIn(t, repoPath, "config", "user.name", "Test User")
	gitIn(t, repoPath, "config", "user.email", "test@example.com")
	gitIn(t, repoPath, "add", "file.txt")
	gitIn(t, repoPath, "commit", "-m", "initial")
	gitIn(t, repoPath, "checkout", "--detach", "HEAD")

	err := NewWatcher(repoPath).checkGitLocks(context.Background())

	require.Error(t, err)
	require.Contains(t, strings.ToLower(err.Error()), "detached head")
}

// TestDoSyncWaitsForAnotherRepoWriter proves the lock poll recognises a held
// lock (filelock returns syscall.EWOULDBLOCK, not a formatted error) instead of
// aborting the sync, and that it proceeds as soon as the lock is released.
func TestDoSyncWaitsForAnotherRepoWriter(t *testing.T) {
	fixture := newSyncFixture(t, map[string]string{"notes.txt": "base\n"})
	fixture.write(t, fixture.repoPath, "notes.txt", "local edit\n")
	lockPath := filepath.Join(fixture.repoPath, gitDirName, dotfilesSyncLock)
	unlock, err := filelock.TryLockPaths(lockPath)
	require.NoError(t, err)

	done := make(chan error, 1)
	go func() { done <- NewWatcher(fixture.repoPath).doSync(context.Background()) }()

	select {
	case err := <-done:
		unlock()
		t.Fatalf("doSync ran while another writer held %s: %v", dotfilesSyncLock, err)
	case <-time.After(300 * time.Millisecond):
	}
	unlock()

	select {
	case err := <-done:
		require.NoError(t, err)
	case <-time.After(10 * time.Second):
		t.Fatal("doSync did not run after the lock was released")
	}
}

func TestDoSyncStopsWaitingWhenCanceled(t *testing.T) {
	fixture := newSyncFixture(t, map[string]string{"notes.txt": "base\n"})
	unlock, err := filelock.TryLockPaths(filepath.Join(fixture.repoPath, gitDirName, dotfilesSyncLock))
	require.NoError(t, err)
	defer unlock()

	ctx, cancel := context.WithTimeout(context.Background(), 100*time.Millisecond)
	defer cancel()
	started := time.Now()

	err = NewWatcher(fixture.repoPath).doSync(ctx)

	require.ErrorIs(t, err, context.DeadlineExceeded)
	require.Less(t, time.Since(started), 5*time.Second, "a held lock must not outlast the caller's context")
}

// TestDoSyncDoesNotReportSuccessOnMixedRebaseConflict covers a rebase whose
// first commit conflicts on the watchlist journal and whose second conflicts on
// an ordinary file: resolving the first must not be reported as a finished
// rebase while the second is still unmerged.
func TestDoSyncDoesNotReportSuccessOnMixedRebaseConflict(t *testing.T) {
	journal := watchlistEventsPrefix + "node-a.jsonl"
	fixture := newSyncFixture(t, map[string]string{journal: "base\n", "notes.txt": "base\n"})

	fixture.write(t, fixture.peerPath, journal, "base\nupstream-event\n")
	fixture.write(t, fixture.peerPath, "notes.txt", "base upstream\n")
	fixture.git(fixture.peerPath, "add", "-A")
	fixture.git(fixture.peerPath, "commit", "-m", "upstream edits")
	fixture.git(fixture.peerPath, "push")

	fixture.write(t, fixture.repoPath, journal, "base\nlocal-event\n")
	fixture.git(fixture.repoPath, "add", journal)
	fixture.git(fixture.repoPath, "commit", "-m", "local journal")
	fixture.write(t, fixture.repoPath, "notes.txt", "base local\n")
	fixture.git(fixture.repoPath, "add", "notes.txt")
	fixture.git(fixture.repoPath, "commit", "-m", "local notes")

	err := NewWatcher(fixture.repoPath).doSync(context.Background())

	require.Error(t, err)
	require.Contains(t, err.Error(), "merge conflict")
	require.NoDirExists(t, filepath.Join(fixture.repoPath, gitDirName, gitRebaseMergeDir),
		"the half-applied rebase must be aborted, not reported as resolved")
	require.NoFileExists(t, filepath.Join(fixture.repoPath, gitDirName, dotfilesRebaseMarker))
}

// TestDoSyncClearsStaleIndexLockBeforeRebaseRecovery covers the crash that left
// both a stale index.lock and a rebase directory: the lock has to go first, or
// `git rebase --abort` can never run.
func TestDoSyncClearsStaleIndexLockBeforeRebaseRecovery(t *testing.T) {
	fixture := newSyncFixture(t, map[string]string{"notes.txt": "base\n"})
	gitDir := filepath.Join(fixture.repoPath, gitDirName)
	require.NoError(t, os.MkdirAll(filepath.Join(gitDir, gitRebaseMergeDir), 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(gitDir, gitRefRebaseHead), []byte("ref"), 0o644))
	require.NoError(t, os.WriteFile(filepath.Join(gitDir, dotfilesRebaseMarker), nil, 0o600))
	indexLock := filepath.Join(gitDir, gitIndexLockName)
	writeIndexLock(t, indexLock, 2*staleIndexLockAge)

	w := NewWatcher(fixture.repoPath)
	w.gitProcessCheck = func() bool { return false }

	require.NoError(t, w.doSync(context.Background()))
	require.NoFileExists(t, indexLock, "the stale lock blocked the recovery")
	require.NoDirExists(t, filepath.Join(gitDir, gitRebaseMergeDir))
}

// TestRecoverInterruptedRebaseLeavesForeignRebaseAlone guards the other side of
// the recovery: only a rebase this watcher started may be aborted, or a manual
// rebase in the same checkout would be destroyed by the background sync.
func TestRecoverInterruptedRebaseLeavesForeignRebaseAlone(t *testing.T) {
	repoPath := newGitRepo(t)
	gitIn(t, repoPath, "config", "user.name", "Test User")
	gitIn(t, repoPath, "config", "user.email", "test@example.com")
	if err := os.WriteFile(filepath.Join(repoPath, "file.txt"), []byte("base\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	gitIn(t, repoPath, "add", "file.txt")
	gitIn(t, repoPath, "commit", "-m", "initial")

	rebaseDir := filepath.Join(repoPath, gitDirName, gitRebaseMergeDir)
	require.NoError(t, os.MkdirAll(rebaseDir, 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(repoPath, gitDirName, gitRefRebaseHead), []byte("ref"), 0o644))

	err := NewWatcher(repoPath).recoverInterruptedRebase(context.Background())

	require.Error(t, err)
	require.Contains(t, err.Error(), "not started by this watcher")
	require.DirExists(t, rebaseDir)
}

// TestCheckGitLocksKeepsRebaseStateWhilePathsAreUnmerged pins the recovery
// invariant: git's rebase metadata is only removed once nothing is unmerged,
// because deleting it detaches HEAD and lets the next auto-commit push the
// conflict markers to the other machine.
func TestCheckGitLocksKeepsRebaseStateWhilePathsAreUnmerged(t *testing.T) {
	repoPath := newGitRepo(t)
	gitIn(t, repoPath, "config", "user.name", "Test User")
	gitIn(t, repoPath, "config", "user.email", "test@example.com")
	if err := os.WriteFile(filepath.Join(repoPath, "file.txt"), []byte("base\n"), 0o644); err != nil {
		t.Fatal(err)
	}
	gitIn(t, repoPath, "add", "file.txt")
	gitIn(t, repoPath, "commit", "-m", "initial")

	// An unmerged path in the index, supplied without a working merge, is the
	// state a killed `git rebase` leaves behind.
	stages := ""
	for stage, content := range []string{"base\n", "ours\n", "theirs\n"} {
		blob := filepath.Join(t.TempDir(), fmt.Sprintf("stage-%d", stage+1))
		require.NoError(t, os.WriteFile(blob, []byte(content), 0o644))
		sha := strings.TrimSpace(gitIn(t, repoPath, "hash-object", "-w", blob))
		stages += fmt.Sprintf("100644 %s %d\tfile.txt\n", sha, stage+1)
	}
	cmd := exec.CommandContext(t.Context(), "git", "update-index", "--index-info")
	cmd.Dir = repoPath
	cmd.Stdin = strings.NewReader(stages)
	out, err := cmd.CombinedOutput()
	require.NoError(t, err, "git update-index: %s", out)

	rebaseDir := filepath.Join(repoPath, gitDirName, gitRebaseMergeDir)
	require.NoError(t, os.MkdirAll(rebaseDir, 0o755))

	err = NewWatcher(repoPath).checkGitLocks(context.Background())

	require.Error(t, err)
	require.Contains(t, err.Error(), "unmerged paths")
	require.DirExists(t, rebaseDir, "rebase metadata must survive while paths are unmerged")
}
