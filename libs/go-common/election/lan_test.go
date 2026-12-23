package election

import (
	"testing"
	"time"
)

func newTestLAN(nodeID string, priority int) *LAN {
	lan := NewLAN(LANConfig{NodeID: nodeID, Priority: priority, Policy: testPolicy()})
	lan.now = func() time.Time { return testNow }
	lan.running = true
	lan.claimedSince = testNow.Add(-time.Minute)

	return lan
}

func TestLANOwnsTheElectionWhenNoPeerAnswers(t *testing.T) {
	lan := newTestLAN("laptop", 0)

	if !lan.IsMaster() {
		t.Fatal("a lone node must own the election once its claim period elapsed")
	}
	if want := "laptop"; lan.Master() != want {
		t.Fatalf("Master = %q, want %q", lan.Master(), want)
	}
}

func TestLANStandsByUntilItsClaimPeriodElapsed(t *testing.T) {
	lan := newTestLAN("laptop", 0)
	lan.claimedSince = testNow.Add(-5 * time.Second)

	if lan.IsMaster() {
		t.Fatal("a node must not act as master during its own claim period")
	}
	if want := "laptop"; lan.Master() != want {
		t.Fatalf("Master = %q, want %q", lan.Master(), want)
	}
}

func TestLANYieldsToHigherPriorityPeer(t *testing.T) {
	lan := newTestLAN("laptop", 0)
	lan.acceptBeacon(lanBeacon{NodeID: "desktop", Priority: 100, ClaimForMillis: int64(time.Minute.Milliseconds())}, testNow)

	if lan.IsMaster() {
		t.Fatal("the higher-priority node must own delivery")
	}
	if want := "desktop"; lan.Master() != want {
		t.Fatalf("Master = %q, want %q", lan.Master(), want)
	}
}

// A peer that just restarted is not a candidate yet, so it cannot preempt the
// incumbent with a higher priority.
func TestLANDoesNotLetAFreshPeerPreemptTheIncumbent(t *testing.T) {
	lan := newTestLAN("laptop", 0)
	lan.acceptBeacon(lanBeacon{NodeID: "desktop", Priority: 100, ClaimForMillis: int64((5 * time.Second).Milliseconds())}, testNow)

	if !lan.IsMaster() {
		t.Fatal("a fresh claim must not take over an established one")
	}
}

func TestLANDropsPeerWhoseBeaconsStop(t *testing.T) {
	lan := newTestLAN("laptop", 0)
	lan.acceptBeacon(lanBeacon{NodeID: "desktop", Priority: 100, ClaimForMillis: int64(time.Minute.Milliseconds())}, testNow.Add(-time.Minute))

	if !lan.IsMaster() {
		t.Fatal("a peer that stopped beaconing must be replaced")
	}
}

func TestLANIgnoresItsOwnBeacon(t *testing.T) {
	lan := newTestLAN("laptop", 0)
	lan.acceptBeacon(lanBeacon{NodeID: "laptop", Priority: 500, ClaimForMillis: 0}, testNow)

	if len(lan.peers) != 0 {
		t.Fatalf("recorded %d peers, want 0", len(lan.peers))
	}
}

func TestLANStandsByWhenTheFeatureIsDisabled(t *testing.T) {
	lan := newTestLAN("laptop", 0)
	lan.cfg.Enabled = func() bool { return false }

	if lan.IsMaster() {
		t.Fatal("a disabled node must not claim the election")
	}
	if lan.Master() != "" {
		t.Fatalf("Master = %q, want no winner", lan.Master())
	}
}

func TestLANStandsByBeforeItRuns(t *testing.T) {
	lan := NewLAN(LANConfig{NodeID: "laptop", Policy: testPolicy()})

	if lan.IsMaster() {
		t.Fatal("a node that is not listening must not claim mastership")
	}
}

func TestLANPrunesLongSilentPeers(t *testing.T) {
	lan := newTestLAN("laptop", 0)
	lan.acceptBeacon(lanBeacon{NodeID: "desktop", Priority: 100}, testNow.Add(-time.Hour))

	lan.prunePeers()

	if len(lan.peers) != 0 {
		t.Fatalf("kept %d silent peers, want 0", len(lan.peers))
	}
}
