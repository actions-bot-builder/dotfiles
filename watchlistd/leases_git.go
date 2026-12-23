// Publishes the local lease into the shared git checkout.

package watchlist

import (
	"context"
	"errors"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"syscall"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/filelock"
)

const leaseGitCommandTimeout = 2 * time.Minute

func syncLeaseRepository(ctx context.Context, repoPath, hostname string, priority int, now time.Time) error {
	if strings.TrimSpace(repoPath) == "" {
		return errors.New("watchlist lease repository path is empty")
	}
	info, err := os.Stat(repoPath)
	if err != nil {
		return fmt.Errorf("inspect watchlist lease repository %q: %w", repoPath, err)
	}
	if !info.IsDir() {
		return fmt.Errorf("watchlist lease repository %q is not a directory", repoPath)
	}
	unlock, err := lockLeaseRepository(ctx, repoPath)
	if err != nil {
		return fmt.Errorf("lock watchlist lease repository: %w", err)
	}
	defer unlock()

	if _, err := runLeaseGit(ctx, repoPath, "rev-parse", "--show-toplevel"); err != nil {
		return fmt.Errorf("watchlist lease path is not a Git repository: %w", err)
	}
	if _, err := runLeaseGit(ctx, repoPath, "pull", "--rebase", "--autostash"); err != nil {
		return fmt.Errorf("pull and rebase lease repository: %w", err)
	}
	if _, err := RenewLease(repoPath, hostname, priority, now); err != nil {
		return err
	}

	leasePath := filepath.ToSlash(filepath.Join(leasesDirName, hostname+".json"))
	if _, err := runLeaseGit(ctx, repoPath, "add", "--", leasePath); err != nil {
		return fmt.Errorf("stage lease update: %w", err)
	}
	_, diffErr := runLeaseGit(ctx, repoPath, "diff", "--cached", "--quiet", "--", leasePath)
	switch {
	case diffErr == nil:
	case isLeaseGitExitCode(diffErr, 1):
		message := fmt.Sprintf("Renew watchlist lease from %s", hostname)
		if _, err := runLeaseGit(ctx, repoPath, "commit", "--only", "-m", message, "--", leasePath); err != nil {
			return fmt.Errorf("commit lease update: %w", err)
		}
	default:
		return fmt.Errorf("check staged lease update: %w", diffErr)
	}

	if _, err := runLeaseGit(ctx, repoPath, "push"); err == nil {
		return nil
	} else {
		pushErr := err
		if _, pullErr := runLeaseGit(ctx, repoPath, "pull", "--rebase", "--autostash"); pullErr != nil {
			return fmt.Errorf("push lease update: %w; retry rebase failed: %w", pushErr, pullErr)
		}
		if _, retryErr := runLeaseGit(ctx, repoPath, "push"); retryErr != nil {
			return fmt.Errorf("push lease update after rebase: %w", retryErr)
		}
	}
	return nil
}

// lockLeaseRepository serializes the Git operations that may update the clone's
// object database or worktree. The lock lives in Git's private directory, so it
// never appears in the shared lease repository.
func lockLeaseRepository(ctx context.Context, repoPath string) (func(), error) {
	lockPath, err := runLeaseGit(ctx, repoPath, "rev-parse", "--git-path", "watchlistd-lease-publication.lock")
	if err != nil {
		return nil, fmt.Errorf("resolve lease repository lock path: %w", err)
	}
	lockPath = strings.TrimSpace(lockPath)
	if lockPath == "" {
		return nil, errors.New("git returned an empty lease repository lock path")
	}
	if !filepath.IsAbs(lockPath) {
		lockPath = filepath.Join(repoPath, lockPath)
	}
	for {
		unlock, err := filelock.TryLockPaths(lockPath)
		if err == nil {
			return unlock, nil
		}
		if !errors.Is(err, syscall.EWOULDBLOCK) && !errors.Is(err, syscall.EAGAIN) {
			return nil, err
		}
		timer := time.NewTimer(25 * time.Millisecond)
		select {
		case <-ctx.Done():
			if !timer.Stop() {
				<-timer.C
			}
			return nil, ctx.Err()
		case <-timer.C:
		}
	}
}

func runLeaseGit(ctx context.Context, repoPath string, args ...string) (string, error) {
	commandCtx, cancel := context.WithTimeout(ctx, leaseGitCommandTimeout)
	defer cancel()

	command := exec.CommandContext(commandCtx, "git", append([]string{"-C", repoPath}, args...)...)
	output, err := command.CombinedOutput()
	if err != nil {
		commandLine := "git " + strings.Join(args, " ")
		if detail := strings.TrimSpace(string(output)); detail != "" {
			return string(output), fmt.Errorf("%s: %w: %s", commandLine, err, detail)
		}
		return string(output), fmt.Errorf("%s: %w", commandLine, err)
	}
	return string(output), nil
}

func isLeaseGitExitCode(err error, code int) bool {
	var exitErr *exec.ExitError
	return errors.As(err, &exitErr) && exitErr.ExitCode() == code
}
