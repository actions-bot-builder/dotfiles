package watchlist

import (
	"context"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/config"
	"github.com/stretchr/testify/require"
)

func TestMasterPublicationConsultsRemoteBeforeWriting(t *testing.T) {
	root := t.TempDir()
	remote := filepath.Join(root, "remote.git")
	incumbent := filepath.Join(root, "incumbent")
	returning := filepath.Join(root, "returning")
	host, err := os.Hostname()
	require.NoError(t, err)
	peer := "higher-priority-peer"
	require.NotEqual(t, host, peer)
	now := time.Now().UTC()

	runTestGit(t, "", "init", "--bare", "--initial-branch=main", remote)
	runTestGit(t, "", "clone", remote, incumbent)
	runTestGit(t, incumbent, "config", "user.name", "Lease Test")
	runTestGit(t, incumbent, "config", "user.email", "leases@example.invalid")
	require.NoError(t, os.Mkdir(filepath.Join(incumbent, leasesDirName), 0o755))
	writeLeaseForTest(t, filepath.Join(incumbent, leasesDirName), Lease{
		Hostname: host, Priority: 100, CandidateSince: now.Add(-time.Hour),
		Heartbeat: now, ExpiresAt: now.Add(time.Hour),
	})
	runTestGit(t, incumbent, "add", leasesDirName)
	runTestGit(t, incumbent, "commit", "-m", "incumbent lease")
	runTestGit(t, incumbent, "push", "--set-upstream", "origin", "main")
	runTestGit(t, "", "clone", remote, returning)
	runTestGit(t, returning, "config", "user.name", "Lease Test")
	runTestGit(t, returning, "config", "user.email", "leases@example.invalid")

	cfg := &config.Settings{}
	cfg.Watchlist.LeaseRepoPath = incumbent
	daemon := NewDaemon(cfg)
	daemon.isMaster.Store(true)
	job := daemon.masterPublicationContext(context.Background())
	require.NoError(t, checkMasterPublication(job))

	writeLeaseForTest(t, filepath.Join(returning, leasesDirName), Lease{
		Hostname: peer, Priority: 200, CandidateSince: now.Add(-LeaseClaimPeriod),
		Heartbeat: now, ExpiresAt: now.Add(time.Hour),
	})
	runTestGit(t, returning, "add", leasesDirName)
	runTestGit(t, returning, "commit", "-m", "higher-priority claim")
	runTestGit(t, returning, "push", "origin", "main")

	require.NoFileExists(t, filepath.Join(incumbent, leasesDirName, peer+".json"))
	require.ErrorContains(t, checkMasterPublication(job), peer)
}
