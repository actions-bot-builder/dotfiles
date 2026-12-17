package watchlist

import (
	"encoding/json/v2"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

func TestElectMasterUsesPriorityThenHostname(t *testing.T) {
	now := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	leasesDir := t.TempDir()
	eligibleSince := now.Add(-LeaseClaimPeriod)
	writeLeaseForTest(t, leasesDir, Lease{Hostname: "node-b", Priority: 50, CandidateSince: eligibleSince, Heartbeat: now, ExpiresAt: now.Add(time.Hour)})
	writeLeaseForTest(t, leasesDir, Lease{Hostname: "node-c", Priority: 100, CandidateSince: eligibleSince, Heartbeat: now, ExpiresAt: now.Add(time.Hour)})
	writeLeaseForTest(t, leasesDir, Lease{Hostname: "node-a", Priority: 100, CandidateSince: eligibleSince, Heartbeat: now, ExpiresAt: now.Add(time.Hour)})

	winner, isMaster, err := ElectMaster(leasesDir, "node-a", 100, now)
	require.NoError(t, err)
	require.Equal(t, "node-a", winner)
	require.True(t, isMaster)

	winner, isMaster, err = ElectMaster(leasesDir, "node-c", 100, now)
	require.NoError(t, err)
	require.Equal(t, "node-a", winner)
	require.False(t, isMaster)
}

func TestElectMasterIgnoresExpiredAndMalformedLeases(t *testing.T) {
	now := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	leasesDir := t.TempDir()
	writeLeaseForTest(t, leasesDir, Lease{Hostname: "expired", Priority: 1000, CandidateSince: now.Add(-3 * time.Hour), Heartbeat: now.Add(-2 * time.Hour), ExpiresAt: now.Add(-time.Hour)})
	require.NoError(t, os.WriteFile(filepath.Join(leasesDir, "broken.json"), []byte("{"), 0o644))

	winner, isMaster, err := ElectMaster(leasesDir, "local-node", 100, now)
	require.NoError(t, err)
	require.Equal(t, "local-node", winner)
	require.False(t, isMaster)
}

func TestElectMasterWaitsForClaimPeriodAndIncludesLocalPriority(t *testing.T) {
	now := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	leasesDir := t.TempDir()
	winner, isMaster, err := ElectMaster(leasesDir, "priority-node", 500, now)
	require.NoError(t, err)
	require.Equal(t, "priority-node", winner)
	require.False(t, isMaster, "a cold-start candidate must observe the claim period")

	writeLeaseForTest(t, leasesDir, Lease{
		Hostname: "priority-node", Priority: 500, CandidateSince: now.Add(-LeaseClaimPeriod),
		Heartbeat: now, ExpiresAt: now.Add(LeaseDuration),
	})
	winner, isMaster, err = ElectMaster(leasesDir, "priority-node", 500, now)
	require.NoError(t, err)
	require.Equal(t, "priority-node", winner)
	require.True(t, isMaster)
}

func TestElectMasterHigherPriorityNodePreemptsAfterClaimPeriod(t *testing.T) {
	now := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	leasesDir := t.TempDir()
	writeLeaseForTest(t, leasesDir, Lease{
		Hostname: "incumbent", Priority: 100, CandidateSince: now.Add(-LeaseClaimPeriod),
		Heartbeat: now, ExpiresAt: now.Add(LeaseDuration),
	})

	winner, isMaster, err := ElectMaster(leasesDir, "desktop", 500, now)
	require.NoError(t, err)
	require.Equal(t, "incumbent", winner)
	require.False(t, isMaster)

	writeLeaseForTest(t, leasesDir, Lease{
		Hostname: "desktop", Priority: 500, CandidateSince: now.Add(-LeaseClaimPeriod),
		Heartbeat: now, ExpiresAt: now.Add(LeaseDuration),
	})
	winner, isMaster, err = ElectMaster(leasesDir, "desktop", 500, now)
	require.NoError(t, err)
	require.Equal(t, "desktop", winner)
	require.True(t, isMaster, "the higher-priority candidate should take over after the claim period")
}

func TestElectMasterColdStartTwoNodesAgreeAfterClaimPeriod(t *testing.T) {
	now := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	leasesDir := t.TempDir()

	winner, isMaster, err := ElectMaster(leasesDir, "node-a", 100, now)
	require.NoError(t, err)
	require.Equal(t, "node-a", winner)
	require.False(t, isMaster, "a cold-start node must not claim mastership immediately")

	winner, isMaster, err = ElectMaster(leasesDir, "node-b", 50, now)
	require.NoError(t, err)
	require.Equal(t, "node-b", winner)
	require.False(t, isMaster, "a cold-start node must not claim mastership immediately")

	writeLeaseForTest(t, leasesDir, Lease{
		Hostname: "node-a", Priority: 100, CandidateSince: now,
		Heartbeat: now, ExpiresAt: now.Add(LeaseDuration),
	})
	writeLeaseForTest(t, leasesDir, Lease{
		Hostname: "node-b", Priority: 50, CandidateSince: now,
		Heartbeat: now, ExpiresAt: now.Add(LeaseDuration),
	})

	duringClaim := now.Add(LeaseClaimPeriod - time.Second)
	winnerA, masterA, err := ElectMaster(leasesDir, "node-a", 100, duringClaim)
	require.NoError(t, err)
	winnerB, masterB, err := ElectMaster(leasesDir, "node-b", 50, duringClaim)
	require.NoError(t, err)
	require.Equal(t, winnerA, winnerB, "nodes must agree on a single temporary winner")
	require.False(t, masterA)
	require.False(t, masterB)

	afterClaim := now.Add(LeaseClaimPeriod + time.Second)
	winnerA, masterA, err = ElectMaster(leasesDir, "node-a", 100, afterClaim)
	require.NoError(t, err)
	winnerB, masterB, err = ElectMaster(leasesDir, "node-b", 50, afterClaim)
	require.NoError(t, err)
	require.Equal(t, "node-a", winnerA)
	require.Equal(t, "node-a", winnerB)
	require.True(t, masterA, "the highest-priority eligible node owns the watchlist")
	require.False(t, masterB)
}

func TestRenewLeasePreservesCandidateSinceAcrossHeartbeats(t *testing.T) {
	now := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	root := t.TempDir()
	first, err := RenewLease(root, "node-a", 100, now)
	require.NoError(t, err)

	second, err := RenewLease(root, "node-a", 100, now.Add(LeaseHeartbeatInterval))
	require.NoError(t, err)
	require.Equal(t, first.CandidateSince, second.CandidateSince)
}

func TestRenewLeaseStartsNewClaimAfterExpiry(t *testing.T) {
	start := time.Date(2026, 11, 13, 0, 0, 0, 0, time.UTC)
	root := t.TempDir()
	_, err := RenewLease(root, "node-a", 100, start)
	require.NoError(t, err)

	restarted := start.Add(LeaseDuration + time.Hour)
	second, err := RenewLease(root, "node-a", 100, restarted)
	require.NoError(t, err)
	require.Equal(t, restarted, second.CandidateSince)

	winner, isMaster, err := ElectMaster(filepath.Join(root, leasesDirName), "node-a", 100, restarted)
	require.NoError(t, err)
	require.Equal(t, "node-a", winner)
	require.False(t, isMaster, "a returning host must claim again after its heartbeat went stale")

	third, err := RenewLease(root, "node-a", 500, restarted)
	require.NoError(t, err)
	require.Equal(t, restarted, third.CandidateSince)

	other, err := RenewLease(root, "node-b", 100, restarted)
	require.NoError(t, err)
	require.Equal(t, restarted, other.CandidateSince)
}

func TestRenewLeaseDiscardsFutureCandidateSince(t *testing.T) {
	now := time.Date(2026, 11, 13, 12, 0, 0, 0, time.UTC)
	root := t.TempDir()
	leasesDir := filepath.Join(root, leasesDirName)
	require.NoError(t, os.MkdirAll(leasesDir, 0o755))
	writeLeaseForTest(t, leasesDir, Lease{
		Hostname:       "node-a",
		Priority:       100,
		CandidateSince: now.Add(time.Hour),
		Heartbeat:      now,
		ExpiresAt:      now.Add(LeaseDuration),
	})

	lease, err := RenewLease(root, "node-a", 100, now)
	require.NoError(t, err)
	require.Equal(t, now, lease.CandidateSince)
}

func TestLeaseSyncFailureKeepsHealthyMaster(t *testing.T) {
	now := time.Date(2026, 11, 13, 10, 30, 0, 0, time.UTC)
	for _, tc := range []struct {
		name           string
		lastSuccessful time.Time
		wantMaster     bool
		wantStatus     string
	}{
		{"recent failure keeps serving", now.Add(-time.Minute), true, string(daemonStatusMasterLeaseSyncPending)},
		{"failure at liveness boundary still serves", now.Add(-LeaseLivenessWindow), true, string(daemonStatusMasterLeaseSyncPending)},
		{"failure past liveness window stands down", now.Add(-LeaseLivenessWindow - time.Second), false, string(daemonStatusElectionDegraded)},
		{"never published in this process stands down", time.Time{}, false, string(daemonStatusElectionDegraded)},
	} {
		t.Run(tc.name, func(t *testing.T) {
			keepMaster, status := leaseSyncFailureState(true, tc.lastSuccessful, now, true)
			require.Equal(t, tc.wantMaster, keepMaster)
			require.Equal(t, tc.wantStatus, string(status))
		})
	}
}

func TestLeaseSyncFailurePreservesFollowerState(t *testing.T) {
	now := time.Date(2026, 11, 13, 10, 30, 0, 0, time.UTC)

	keepMaster, status := leaseSyncFailureState(false, now.Add(-time.Minute), now, true)
	require.False(t, keepMaster)
	require.Empty(t, status, "a follower must keep its last status")

	keepMaster, status = leaseSyncFailureState(false, time.Time{}, now, false)
	require.False(t, keepMaster)
	require.Equal(t, string(daemonStatusElectionPendingLeaseSyncFailed), string(status))
}

func TestRenewLeaseWritesOwnAtomicLease(t *testing.T) {
	now := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	root := t.TempDir()
	lease, err := RenewLease(root, "node-a", 75, now)
	require.NoError(t, err)
	require.Equal(t, now.Truncate(LeaseHeartbeatInterval), lease.Heartbeat)
	require.Equal(t, now.Truncate(LeaseHeartbeatInterval).Add(LeaseDuration), lease.ExpiresAt)

	data, err := os.ReadFile(filepath.Join(root, leasesDirName, "node-a.json"))
	require.NoError(t, err)
	var persisted Lease
	require.NoError(t, json.Unmarshal(data, &persisted))
	require.Equal(t, lease, persisted)
}

func TestRenewLeaseContentStableWithinHeartbeatInterval(t *testing.T) {
	start := time.Date(2026, 10, 19, 12, 0, 0, 0, time.UTC)
	root := t.TempDir()
	leasePath := filepath.Join(root, leasesDirName, "node-a.json")

	_, err := RenewLease(root, "node-a", 100, start)
	require.NoError(t, err)
	first, err := os.ReadFile(leasePath)
	require.NoError(t, err)

	_, err = RenewLease(root, "node-a", 100, start.Add(LeaseHeartbeatInterval-time.Second))
	require.NoError(t, err)
	second, err := os.ReadFile(leasePath)
	require.NoError(t, err)
	require.Equal(t, first, second, "renewals within the same heartbeat bucket must produce identical bytes")

	updated, err := RenewLease(root, "node-a", 100, start.Add(LeaseHeartbeatInterval))
	require.NoError(t, err)
	require.Equal(t, start.Add(LeaseHeartbeatInterval), updated.Heartbeat)
	third, err := os.ReadFile(leasePath)
	require.NoError(t, err)
	require.NotEqual(t, first, third, "the heartbeat must advance once the bucket rolls over")
}

func TestElectMasterIgnoresOfflinePeersWithUnexpiredLeases(t *testing.T) {
	now := time.Date(2026, 10, 28, 19, 30, 0, 0, time.UTC)
	leasesDir := t.TempDir()
	writeLeaseForTest(t, leasesDir, Lease{
		Hostname: "host-b", Priority: 100, CandidateSince: now.Add(-3 * time.Hour),
		Heartbeat: now.Add(-2 * time.Hour), ExpiresAt: now.Add(6 * time.Hour),
	})
	writeLeaseForTest(t, leasesDir, Lease{
		Hostname: "host-a", Priority: 100, CandidateSince: now.Add(-10 * time.Hour),
		Heartbeat: now.Add(-LeaseHeartbeatInterval), ExpiresAt: now.Add(LeaseDuration),
	})

	winner, isMaster, err := ElectMaster(leasesDir, "host-a", 100, now)
	require.NoError(t, err)
	require.Equal(t, "host-a", winner)
	require.True(t, isMaster)
}

func TestElectMasterKeepsPeersSeenWithinLivenessWindow(t *testing.T) {
	now := time.Date(2026, 10, 28, 19, 30, 0, 0, time.UTC)
	leasesDir := t.TempDir()
	eligibleSince := now.Add(-LeaseClaimPeriod)
	writeLeaseForTest(t, leasesDir, Lease{
		Hostname: "host-a", Priority: 100, CandidateSince: eligibleSince,
		Heartbeat: now.Add(-LeaseLivenessWindow), ExpiresAt: now.Add(LeaseDuration),
	})
	writeLeaseForTest(t, leasesDir, Lease{
		Hostname: "host-z", Priority: 100, CandidateSince: eligibleSince,
		Heartbeat: now, ExpiresAt: now.Add(LeaseDuration),
	})

	winner, isMaster, err := ElectMaster(leasesDir, "host-z", 100, now)
	require.NoError(t, err)
	require.Equal(t, "host-a", winner, "a peer seen inside the window still ties on hostname")
	require.False(t, isMaster)
}

func writeLeaseForTest(t *testing.T, dir string, lease Lease) {
	t.Helper()
	data, err := json.Marshal(lease)
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(filepath.Join(dir, lease.Hostname+".json"), data, 0o644))
}
