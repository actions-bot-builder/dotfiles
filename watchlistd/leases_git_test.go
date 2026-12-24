package watchlist

import (
	"context"
	"encoding/json/v2"
	"os"
	"os/exec"
	"path/filepath"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

func TestSyncLeaseRepositoryRebasesAndMergesPeerLeases(t *testing.T) {
	root := t.TempDir()
	remote := filepath.Join(root, "remote.git")
	seed := filepath.Join(root, "seed")
	cloneA := filepath.Join(root, "node-a")
	cloneB := filepath.Join(root, "node-b")

	runTestGit(t, "", "init", "--bare", "--initial-branch=main", remote)
	runTestGit(t, "", "clone", remote, seed)
	runTestGit(t, seed, "config", "user.name", "Lease Test")
	runTestGit(t, seed, "config", "user.email", "lease-test@example.invalid")
	if err := os.WriteFile(filepath.Join(seed, "README.md"), []byte("lease test\n"), 0o644); err != nil {
		t.Fatalf("write seed file: %v", err)
	}
	runTestGit(t, seed, "add", "README.md")
	runTestGit(t, seed, "commit", "-m", "initialize lease repository")
	runTestGit(t, seed, "push", "--set-upstream", "origin", "main")
	runTestGit(t, "", "clone", remote, cloneA)
	runTestGit(t, "", "clone", remote, cloneB)
	for _, repoPath := range []string{cloneA, cloneB} {
		runTestGit(t, repoPath, "config", "user.name", "Lease Test")
		runTestGit(t, repoPath, "config", "user.email", "lease-test@example.invalid")
	}

	ctx := context.Background()
	now := time.Now().UTC()
	if err := core.SyncLeaseRepository(ctx, cloneA, "node-a", 100, now); err != nil {
		t.Fatalf("sync node-a lease: %v", err)
	}
	if err := core.SyncLeaseRepository(ctx, cloneB, "node-b", 100, now.Add(core.LeaseHeartbeatInterval)); err != nil {
		t.Fatalf("sync node-b lease: %v", err)
	}
	if err := core.SyncLeaseRepository(ctx, cloneA, "node-a", 100, now.Add(2*core.LeaseHeartbeatInterval)); err != nil {
		t.Fatalf("sync node-a after peer update: %v", err)
	}

	for repoName, repoPath := range map[string]string{"node-a": cloneA, "node-b": cloneB} {
		for _, hostname := range []string{"node-a", "node-b"} {
			path := filepath.Join(repoPath, core.LeasesDirName, hostname+".json")
			data, err := os.ReadFile(path)
			if err != nil {
				t.Fatalf("%s missing %s lease: %v", repoName, hostname, err)
			}
			var lease core.Lease
			if err := json.Unmarshal(data, &lease); err != nil {
				t.Fatalf("decode %s lease in %s: %v", hostname, repoName, err)
			}
			if lease.Hostname != hostname {
				t.Fatalf("%s lease in %s has hostname %q", hostname, repoName, lease.Hostname)
			}
		}
	}
}

func runTestGit(t *testing.T, repoPath string, args ...string) {
	t.Helper()
	if repoPath != "" {
		args = append([]string{"-C", repoPath}, args...)
	}
	command := exec.Command("git", args...)
	if output, err := command.CombinedOutput(); err != nil {
		t.Fatalf("git %v failed: %v\n%s", args, err, output)
	}
}
