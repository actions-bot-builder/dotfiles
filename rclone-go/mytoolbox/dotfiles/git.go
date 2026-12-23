// Git command helpers and repository path handling for dotfiles sync.

package dotfiles

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strconv"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/samber/lo"
)

const gitWaitDelay = 5 * time.Second

// resolveGitDirPath handles both a normal .git directory and a linked worktree
// where .git is a file containing "gitdir: <path>".
func resolveGitDirPath(repoPath string) (string, error) {
	path := filepath.Join(repoPath, gitDirName)
	info, err := os.Stat(path)
	if err != nil {
		return "", err
	}
	if info.IsDir() {
		return path, nil
	}
	data, err := os.ReadFile(path)
	if err != nil {
		return "", err
	}
	line := strings.TrimSpace(string(data))
	if !strings.HasPrefix(line, "gitdir:") {
		return "", fmt.Errorf("unsupported .git file in %s", repoPath)
	}
	target := strings.TrimSpace(strings.TrimPrefix(line, "gitdir:"))
	if target == "" {
		return "", fmt.Errorf("empty gitdir in %s", path)
	}
	if !filepath.IsAbs(target) {
		target = filepath.Join(repoPath, target)
	}
	target = filepath.Clean(target)
	if info, err := os.Stat(target); err != nil || !info.IsDir() {
		return "", fmt.Errorf("git directory %s is unavailable", target)
	}
	return target, nil
}

func (w *Watcher) gitDirPath() string {
	if path, err := resolveGitDirPath(w.repoPath); err == nil {
		return path
	}
	return filepath.Join(w.repoPath, gitDirName)
}

func pathWithinRoot(path, root string) bool {
	relative, err := filepath.Rel(root, path)
	return err == nil && relative != ".." && !strings.HasPrefix(relative, ".."+string(filepath.Separator))
}

// newGitCommand runs git in its own process group and cancels it with SIGTERM.
// A SIGKILLed git (the default of exec.CommandContext) leaves .git/index.lock
// behind, which the next sync then has to guess its way around.
func newGitCommand(ctx context.Context, dir string, args ...string) *exec.Cmd {
	cmd := exec.CommandContext(ctx, args[0], args[1:]...)
	cmd.Dir = dir
	cmd.Env = append(os.Environ(), gitSSHEnv)
	cmd.WaitDelay = gitWaitDelay
	configureChildProcess(cmd)
	return cmd
}

func (w *Watcher) runGitCommand(ctx context.Context, cmd []string, maxRetries int) (string, error) {
	for attempt := 1; attempt <= maxRetries; attempt++ {
		if attempt > 1 {
			delay := omnitray.ExponentialBackoffDelay(w.retryBaseDelay, attempt-1)
			slog.Warn("DotfilesWatcher: Retrying git command",
				"delay", delay, "cmd", strings.Join(cmd, " "))
			if !omnitray.SleepContext(ctx, delay) {
				return "", ctx.Err()
			}
		}
		out, err := newGitCommand(ctx, w.repoPath, cmd...).CombinedOutput()
		output := string(out)
		if err != nil {
			if ctx.Err() != nil {
				return output, ctx.Err()
			}
			// A rejected push is not a network blip: retrying it without fetching
			// fails identically, so let doSync refetch and try again.
			if isNetworkError(output+err.Error()) && !isRejectedPush(output) && attempt < maxRetries {
				continue
			}
			trimmed := strings.TrimSpace(output)
			if trimmed == "" {
				trimmed = err.Error()
			}
			return output, fmt.Errorf("%s: %s", strings.Join(cmd, " "), gitErrorSummary(trimmed))
		}
		return output, nil
	}
	return "", fmt.Errorf("%s: max retries exceeded", strings.Join(cmd, " "))
}

// gitErrorSummary picks the line that explains a failure. The first line of a
// rejected `git push` is "To github.com:..."; the reason ("! [rejected] ...
// (fetch first)") is below it, so firstLineOf lost the only useful part.
func gitErrorSummary(output string) string {
	// Two passes: git can print an "error:" line above the rejection reason, and
	// a single top-down scan would then return the generic line.
	for _, line := range strings.Split(output, "\n") {
		lower := strings.ToLower(line)
		if strings.Contains(lower, "[rejected]") || strings.Contains(lower, "non-fast-forward") ||
			strings.Contains(lower, "fetch first") {
			return strings.TrimSpace(line)
		}
	}
	for _, line := range strings.Split(output, "\n") {
		lower := strings.ToLower(line)
		if strings.Contains(lower, "fatal:") || strings.Contains(lower, "error:") {
			return strings.TrimSpace(line)
		}
	}
	return firstLineOf(output)
}

func (w *Watcher) checkGitConfig(ctx context.Context) bool {
	c := exec.CommandContext(ctx, "git", "config", "user.email")
	c.Dir = w.repoPath
	out, err := c.Output()
	return err == nil && strings.TrimSpace(string(out)) != ""
}

// CheckRemoteSyncStatus checks if the local repo is up to date with the remote.
// Returns (isUpToDate, error).
func (w *Watcher) CheckRemoteSyncStatus(ctx context.Context) (bool, error) {
	// Fetch the latest remote state
	if _, err := w.runGitCommand(ctx, []string{"git", "fetch", "--prune"}, 1); err != nil {
		return false, fmt.Errorf("git fetch failed: %w", err)
	}

	// Check if local branch is behind remote
	statusOut, err := w.runGitCommand(ctx, []string{"git", "status", "--porcelain=v2", "--branch", "--ahead-behind"}, 1)
	if err != nil {
		return false, fmt.Errorf("git status failed: %w", err)
	}

	// Parse the status output to check if we're behind
	// Output format: "# branch.oid <commit> ... # branch.head <branch> # branch.ab +<ahead> -<behind>"
	for _, line := range strings.Split(statusOut, "\n") {
		if strings.HasPrefix(line, "# branch.ab ") {
			parts := strings.Fields(line)
			for _, part := range parts {
				if strings.HasPrefix(part, "-") && part != "-0" {
					// We're behind the remote
					return false, nil
				}
			}
		}
	}

	return true, nil
}

// WaitForRemoteSync waits for the dotfiles-sync repo to be up to date with remote.
// Returns true if successful, false if context cancelled or error.
func (w *Watcher) WaitForRemoteSync(ctx context.Context, maxWait time.Duration) bool {
	deadline := time.Now().Add(maxWait)
	for {
		if time.Now().After(deadline) {
			slog.Warn("DotfilesWatcher: timeout waiting for remote sync")
			return false
		}

		upToDate, err := w.CheckRemoteSyncStatus(ctx)
		switch {
		case err != nil:
			slog.Debug("DotfilesWatcher: error checking remote sync status", "error", err)
		case upToDate:
			slog.Info("DotfilesWatcher: repo is up to date with remote")
			return true
		default:
			slog.Info("DotfilesWatcher: repo is behind remote, waiting for sync...")
		}

		// Wait before checking again
		select {
		case <-ctx.Done():
			return false
		case <-time.After(5 * time.Second):
			// Continue loop
		}
	}
}

// maxGitLockChecks bounds the retry that follows a remediated index.lock. It
// used to recurse into itself, so a lock that kept reappearing recursed without
// a limit.
const maxGitLockChecks = 3

// clearStaleIndexLock removes a stale index.lock before any other git command
// runs. checkIndexLock only remediates on its second consecutive failure, so
// this repeats the check; without it a crash that left both index.lock and a
// rebase directory could never reach `git rebase --abort`.
func (w *Watcher) clearStaleIndexLock(ctx context.Context) error {
	var err error
	for attempt := 1; attempt <= maxGitLockChecks; attempt++ {
		var locked bool
		locked, err = w.checkIndexLockState(ctx)
		if err == nil && !locked {
			return nil
		}
	}
	return err
}

func (w *Watcher) checkGitLocks(ctx context.Context) error {
	for attempt := 1; attempt <= maxGitLockChecks; attempt++ {
		locked, err := w.checkIndexLockState(ctx)
		if err != nil {
			return err
		}
		if locked {
			continue
		}
		if err := w.checkRepositoryOperation(ctx); err != nil {
			if errors.Is(err, errGitStateRetry) {
				continue
			}
			return err
		}
		return nil
	}
	return fmt.Errorf("%s", gitIndexLockedMsg)
}

// errGitStateRetry means a stale lock was removed and the whole check should run
// again.
var errGitStateRetry = errors.New("git state changed, re-check")

func (w *Watcher) checkIndexLockState(ctx context.Context) (bool, error) {
	statusOutput, err := w.runGitProbe(ctx, "status", "--porcelain=v2", "--branch")
	if w.gitIndexLockExists() {
		statusOutput += "\n.git/index.lock exists"
	}
	locked, lockErr := w.checkIndexLock(ctx, statusOutput)
	if lockErr != nil {
		return false, lockErr
	}
	if locked {
		return true, nil
	}
	if err != nil {
		return false, fmt.Errorf("git status: %s", firstLineOf(strings.TrimSpace(statusOutput)))
	}
	return false, nil
}

func (w *Watcher) checkRepositoryOperation(ctx context.Context) error {
	detached, err := w.headDetached(ctx)
	if err != nil {
		return err
	}
	if detached {
		return errors.New("detached HEAD: refusing to commit until the branch is checked out")
	}

	gitDir := w.gitDirPath()
	rebaseHeadFile := filepath.Join(gitDir, gitRefRebaseHead)
	_, rebaseHeadStatErr := os.Stat(rebaseHeadFile)
	rebaseHeadExists := rebaseHeadStatErr == nil
	if !rebaseHeadExists {
		rebaseHeadExists, _ = w.gitRefExists(ctx, gitRefRebaseHead)
	}

	hasRebaseDir := false
	for _, dirName := range []string{gitRebaseMergeDir, gitRebaseApplyDir} {
		dirPath := filepath.Join(gitDir, dirName)
		if info, statErr := os.Stat(dirPath); statErr == nil && info.IsDir() {
			hasRebaseDir = true
			if rebaseHeadExists {
				return fmt.Errorf("rebase in progress")
			}
			unmerged, unmergedErr := w.hasUnmergedPaths(ctx)
			if unmergedErr != nil {
				return unmergedErr
			}
			if unmerged {
				return fmt.Errorf("rebase in progress (unmerged paths remain; resolve them manually)")
			}
			slog.Warn("DotfilesWatcher: removing orphaned stale rebase directory", "dir", dirPath)
			if rmErr := os.RemoveAll(dirPath); rmErr != nil {
				return fmt.Errorf("rebase in progress (stale .git/%s directory present and could not be removed: %v)", dirName, rmErr)
			}
		}
	}

	if rebaseHeadExists && !hasRebaseDir {
		slog.Warn("DotfilesWatcher: removing orphaned stale REBASE_HEAD file", "file", rebaseHeadFile)
		if rmErr := os.Remove(rebaseHeadFile); rmErr != nil && !os.IsNotExist(rmErr) {
			slog.Warn("DotfilesWatcher: failed to remove REBASE_HEAD file", "error", rmErr)
		}
		_, _ = w.runGitProbe(ctx, "update-ref", "-d", gitRefRebaseHead)
	}

	checks := []struct {
		ref string
		msg string
	}{
		{gitRefRebaseHead, "Rebase in progress"},
		{gitRefMergeHead, "Merge in progress"},
		{gitRefCherryPickHead, "Cherry-pick in progress"},
		{gitRefRevertHead, "Revert in progress"},
	}
	// These refs only exist while an operation is in progress, so the on-disk
	// file is a trustworthy negative check: a missing file means the probe would
	// report "no" anyway. That skips four `git rev-parse` forks per sync in the
	// common case. A linked worktree keeps its refs behind a .git *file*, so the
	// fast path is disabled there and every ref is probed through git as before.
	gitDir, canStatRefs := w.gitDirForRefProbe()
	for _, check := range checks {
		if canStatRefs {
			if _, statErr := os.Stat(filepath.Join(gitDir, check.ref)); errors.Is(statErr, os.ErrNotExist) {
				continue
			}
		}
		exists, probeErr := w.gitRefExists(ctx, check.ref)
		if probeErr != nil {
			return probeErr
		}
		if exists {
			return fmt.Errorf("%s", check.msg)
		}
	}

	bisectOutput, bisectErr := w.runGitProbe(ctx, "bisect", "log")
	locked, lockErr := w.checkIndexLock(ctx, bisectOutput)
	if lockErr != nil {
		return lockErr
	}
	if locked {
		return errGitStateRetry
	}
	if bisectInProgressOutput(bisectOutput, bisectErr) {
		return fmt.Errorf("bisect in progress")
	}

	return nil
}

func (w *Watcher) rebaseInProgress() bool {
	for _, dirName := range []string{gitRebaseMergeDir, gitRebaseApplyDir} {
		if info, err := os.Stat(filepath.Join(w.gitDirPath(), dirName)); err == nil && info.IsDir() {
			return true
		}
	}
	return false
}

func (w *Watcher) hasUnmergedPaths(ctx context.Context) (bool, error) {
	output, err := w.runGitProbe(ctx, "diff", "--name-only", "--diff-filter=U")
	if err != nil {
		return false, fmt.Errorf("git diff --diff-filter=U: %w", err)
	}
	return strings.TrimSpace(output) != "", nil
}

// headDetached reports whether HEAD points at no branch. `symbolic-ref -q HEAD`
// exits 1 exactly when it is detached; any other failure means the probe could
// not run, which the caller's status check reports instead.
func (w *Watcher) headDetached(ctx context.Context) (bool, error) {
	output, err := w.runGitProbe(ctx, "symbolic-ref", "-q", "HEAD")
	if err != nil {
		var exitErr *exec.ExitError
		if errors.As(err, &exitErr) && exitErr.ExitCode() == 1 {
			return true, nil
		}
		return false, nil
	}
	return strings.TrimSpace(output) == "", nil
}

func (w *Watcher) rebaseMarkerPath() string {
	return filepath.Join(w.gitDirPath(), dotfilesRebaseMarker)
}

func (w *Watcher) writeRebaseMarker() error {
	if err := os.WriteFile(w.rebaseMarkerPath(), nil, 0o600); err != nil {
		return fmt.Errorf("record the rebase in progress: %w", err)
	}
	return nil
}

func (w *Watcher) clearRebaseMarker() {
	if err := os.Remove(w.rebaseMarkerPath()); err != nil && !errors.Is(err, os.ErrNotExist) {
		slog.Warn("DotfilesWatcher: failed to clear the rebase marker", "error", err)
	}
}

// recoverInterruptedRebase clears a rebase this watcher started and never
// finished, which is what a kill in the middle of a sync leaves behind.
// A rebase without the marker belongs to someone else and is left alone.
// Everything else is left exactly as git wrote it: deleting .git/rebase-merge
// after a failed abort detaches HEAD and leaves conflict markers that the next
// auto-commit would commit and push to the other machine.
func (w *Watcher) recoverInterruptedRebase(ctx context.Context) error {
	if !w.rebaseInProgress() {
		w.clearRebaseMarker()
		return nil
	}
	if _, statErr := os.Stat(w.rebaseMarkerPath()); statErr != nil {
		gitDir := w.gitDirPath()
		rebaseHeadPath := filepath.Join(gitDir, gitRefRebaseHead)
		if _, headErr := os.Stat(rebaseHeadPath); headErr == nil {
			return fmt.Errorf("rebase in progress (not started by this watcher); finish or abort it manually")
		}
		// No marker and no REBASE_HEAD: orphaned metadata with no operation to
		// protect. checkGitLocks removes it once nothing is unmerged.
		return nil
	}
	_, abortErr := w.runGitCommand(ctx, []string{"git", "rebase", "--abort"}, 1)
	if abortErr == nil {
		slog.Info("DotfilesWatcher: aborted the rebase left by an interrupted sync")
		w.clearRebaseMarker()
		return nil
	}
	slog.Warn("DotfilesWatcher: could not abort the interrupted rebase", "error", abortErr)

	unmerged, err := w.hasUnmergedPaths(ctx)
	if err != nil {
		return err
	}
	if unmerged {
		return fmt.Errorf("rebase in progress with unresolved conflicts; resolve them manually")
	}
	detached, err := w.headDetached(ctx)
	if err != nil {
		return err
	}
	if detached {
		return fmt.Errorf("rebase in progress on a detached HEAD; recover it manually")
	}

	gitDir := w.gitDirPath()
	for _, dirName := range []string{gitRebaseMergeDir, gitRebaseApplyDir} {
		dirPath := filepath.Join(gitDir, dirName)
		if err := os.RemoveAll(dirPath); err != nil {
			return fmt.Errorf("remove stale .git/%s: %w", dirName, err)
		}
	}
	_ = os.Remove(filepath.Join(gitDir, gitRefRebaseHead))
	_, _ = w.runGitProbe(ctx, "update-ref", "-d", gitRefRebaseHead)
	w.clearRebaseMarker()
	return nil
}

// abortRebase undoes a rebase this watcher started and never removes git's
// rebase metadata itself. A failed abort keeps the marker so the next sync
// retries the recovery instead of committing onto a half-rebased worktree.
func (w *Watcher) abortRebase(ctx context.Context) {
	if !w.rebaseInProgress() {
		w.clearRebaseMarker()
		return
	}
	if _, err := w.runGitCommand(ctx, []string{"git", "rebase", "--abort"}, 1); err != nil {
		slog.Warn("DotfilesWatcher: failed to abort rebase", "error", err)
		return
	}
	w.clearRebaseMarker()
}

// gitDirForRefProbe returns the repository's .git directory when it is a real
// directory, which is the only layout where a missing ref file proves the ref is
// absent. Worktrees and submodules use a .git file, so they report false.
func (w *Watcher) gitDirForRefProbe() (string, bool) {
	gitDir := filepath.Join(w.repoPath, gitDirName)
	info, err := os.Stat(gitDir)
	if err != nil || !info.IsDir() {
		return "", false
	}
	return gitDir, true
}

func (w *Watcher) gitIndexLockExists() bool {
	_, err := os.Stat(filepath.Join(w.gitDirPath(), gitIndexLockName))
	return err == nil
}

func (w *Watcher) checkIndexLock(ctx context.Context, output string) (bool, error) {
	if !gitProbeShowsIndexLock(output) {
		w.indexLockErrorCount = 0
		return false, nil
	}

	w.indexLockErrorCount++
	if w.indexLockErrorCount > 1 && w.tryRemediateStaleIndexLock(ctx) {
		w.indexLockErrorCount = 0
		return true, nil
	}
	return true, fmt.Errorf("%s", gitIndexLockedMsg)
}

func (w *Watcher) tryRemediateStaleIndexLock(ctx context.Context) bool {
	lockPath := filepath.Join(w.gitDirPath(), gitIndexLockName)
	info, err := os.Stat(lockPath)
	if err != nil {
		return false
	}
	if time.Since(info.ModTime()) < staleIndexLockAge {
		slog.Warn("DotfilesWatcher: index.lock is too recent to remove", "path", lockPath, "age", time.Since(info.ModTime()))
		return false
	}

	processCheck := w.gitProcessCheck
	if processCheck == nil {
		processCheck = func() bool { return hasActiveGitProcess(ctx, w.repoPath) }
	}
	if processCheck() {
		slog.Warn("DotfilesWatcher: active git process detected; keeping index.lock", "path", lockPath)
		return false
	}

	if err := os.Remove(lockPath); err != nil && !os.IsNotExist(err) {
		slog.Warn("DotfilesWatcher: failed to remove stale index.lock", "path", lockPath, "error", err)
		return false
	}
	slog.Warn("DotfilesWatcher: removed stale index.lock", "path", lockPath, "age", time.Since(info.ModTime()))
	return true
}

func hasActiveGitProcess(ctx context.Context, repoPath string) bool {
	gitDir, gitDirErr := resolveGitDirPath(repoPath)
	lockPath := filepath.Join(repoPath, gitDirName, gitIndexLockName)
	if gitDirErr == nil {
		lockPath = filepath.Join(gitDir, gitIndexLockName)
	}
	if fuser, err := exec.LookPath("fuser"); err == nil {
		output, runErr := exec.CommandContext(ctx, fuser, lockPath).Output()
		if runErr == nil {
			return true
		}
		if exitErr, ok := runErr.(*exec.ExitError); !ok || exitErr.ExitCode() != 1 || len(output) != 0 {
			return true
		}
		return false
	}
	if runtime.GOOS != "linux" {
		return true
	}
	repoRoot, err := filepath.EvalSymlinks(repoPath)
	if err != nil {
		return true
	}
	processes, err := os.ReadDir("/proc")
	if err != nil {
		return true
	}
	for _, process := range processes {
		pid, err := strconv.Atoi(process.Name())
		if err != nil || pid == os.Getpid() {
			continue
		}
		comm, err := os.ReadFile(filepath.Join("/proc", process.Name(), "comm"))
		if errors.Is(err, os.ErrNotExist) {
			continue
		}
		if err != nil {
			return true
		}
		if strings.TrimSpace(string(comm)) != "git" {
			continue
		}
		cwd, err := filepath.EvalSymlinks(filepath.Join("/proc", process.Name(), "cwd"))
		if err != nil {
			return true
		}
		if pathWithinRoot(cwd, repoRoot) || (gitDirErr == nil && pathWithinRoot(cwd, gitDir)) {
			return true
		}
		cmdline, err := os.ReadFile(filepath.Join("/proc", process.Name(), "cmdline"))
		if errors.Is(err, os.ErrNotExist) {
			continue
		}
		if err != nil {
			return true
		}
		for _, rawArg := range strings.Split(string(cmdline), "\x00") {
			if rawArg == "" || !filepath.IsAbs(rawArg) {
				continue
			}
			candidate := filepath.Clean(rawArg)
			if resolved, evalErr := filepath.EvalSymlinks(candidate); evalErr == nil {
				candidate = resolved
			}
			if pathWithinRoot(candidate, repoRoot) || (gitDirErr == nil && pathWithinRoot(candidate, gitDir)) {
				return true
			}
		}
	}
	return false
}

func (w *Watcher) gitRefExists(ctx context.Context, ref string) (bool, error) {
	output, err := w.runGitProbe(ctx, "rev-parse", "-q", "--verify", ref)
	if gitProbeShowsIndexLock(output) {
		return false, fmt.Errorf("%s", gitIndexLockedMsg)
	}
	if err != nil {
		return false, nil
	}
	return strings.TrimSpace(output) != "", nil
}

func (w *Watcher) runGitProbe(ctx context.Context, args ...string) (string, error) {
	cmd := exec.CommandContext(ctx, "git", args...)
	cmd.Dir = w.repoPath
	// A read-only probe must not refresh the index: `git status` takes
	// .git/index.lock to update its stat cache, which raced the sync's own
	// commit/rebase inside this same process.
	cmd.Env = append(os.Environ(), "GIT_OPTIONAL_LOCKS=0")
	out, err := cmd.CombinedOutput()
	return string(out), err
}

func gitProbeShowsIndexLock(output string) bool {
	lower := strings.ToLower(output)
	return strings.Contains(lower, gitIndexLockName) || strings.Contains(lower, "another git process seems to be running")
}

func bisectInProgressOutput(output string, err error) bool {
	if err == nil {
		return strings.TrimSpace(output) != ""
	}
	return !strings.Contains(output, "We are not bisecting.")
}

var networkErrorPatterns = []string{
	"could not resolve host",
	"failed to connect",
	"connection timed out",
	"network is unreachable",
	"temporary failure in name resolution",
	"connection reset by peer",
	"ssl connection error",
	"502 bad gateway",
	"503 service unavailable",
	"upstream connect error",
	"no healthy upstream",
	"connection refused",
	"broken pipe",
	"mux_client_request_session",
	"fatal: could not read from remote repository",
}

// pushRejectedPatterns match git's non-fast-forward rejection: the normal
// outcome of two machines pushing, whose fix is to fetch and rebase.
var pushRejectedPatterns = []string{
	"[rejected]",
	"non-fast-forward",
	"fetch first",
}

// localWriteRacePatterns describe a tracked file being rewritten between our
// commit and the rebase (KWin, EasyEffects and OpenLinkHub all write
// continuously). The next cycle commits the new content, so this is a retry,
// not a failure worth a desktop notification.
var localWriteRacePatterns = []string{
	"you have unstaged changes",
	"would be overwritten by",
	"your index contains uncommitted changes",
}

func isRejectedPush(output string) bool {
	lower := strings.ToLower(output)
	return lo.SomeBy(pushRejectedPatterns, func(pattern string) bool { return strings.Contains(lower, pattern) })
}

func isNetworkError(output string) bool {
	lower := strings.ToLower(output)
	return lo.SomeBy(networkErrorPatterns, func(pattern string) bool { return strings.Contains(lower, pattern) })
}

func isIndexLockError(err error) bool {
	if err == nil {
		return false
	}
	lower := strings.ToLower(err.Error())
	return strings.Contains(lower, gitIndexLockName) ||
		strings.Contains(lower, "index locked") ||
		strings.Contains(lower, "another git process seems to be running")
}

func isTransientError(err error) bool {
	if err == nil {
		return false
	}
	if isIndexLockError(err) {
		return true
	}
	lower := strings.ToLower(err.Error())
	if strings.Contains(lower, "conflict") || strings.Contains(lower, "not a git repository") {
		return false
	}
	if strings.Contains(lower, "lock") || strings.Contains(lower, "locked") {
		return true
	}
	if isRejectedPush(lower) {
		// The sync already retried with a fetch; a push that lost a race is a
		// non-event, not something worth a desktop notification.
		return true
	}
	if lo.SomeBy(localWriteRacePatterns, func(pattern string) bool { return strings.Contains(lower, pattern) }) {
		return true
	}
	return lo.SomeBy(networkErrorPatterns, func(pattern string) bool {
		return strings.Contains(lower, pattern)
	})
}
