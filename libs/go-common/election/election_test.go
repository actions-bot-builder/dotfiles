package election

import (
	"slices"
	"testing"
	"time"
)

var testNow = time.Date(2026, 12, 14, 12, 0, 0, 0, time.UTC)

func testPolicy() Policy {
	return Policy{ClaimPeriod: 30 * time.Second, LivenessWindow: 20 * time.Second}
}

func testCandidate(node string, priority int, claimedFor time.Duration) Candidate {
	return Candidate{
		NodeID:         node,
		Priority:       priority,
		CandidateSince: testNow.Add(-claimedFor),
		Heartbeat:      testNow,
	}
}

func TestDecideRanksByPriorityThenNodeID(t *testing.T) {
	decision := Decide([]Candidate{
		testCandidate("node-b", 50, time.Minute),
		testCandidate("node-c", 100, time.Minute),
		testCandidate("node-a", 100, time.Minute),
	}, testCandidate("node-a", 100, time.Minute), testPolicy(), testNow)

	if want := "node-a"; decision.Master != want {
		t.Fatalf("Master = %q, want %q", decision.Master, want)
	}
	if !decision.Settled {
		t.Fatal("an election between long-standing claims must settle")
	}
}

func TestDecideReportsWinnerWithoutSettlingDuringClaimPeriod(t *testing.T) {
	decision := Decide(nil, testCandidate("fresh", 100, 5*time.Second), testPolicy(), testNow)

	if want := "fresh"; decision.Master != want {
		t.Fatalf("Master = %q, want %q", decision.Master, want)
	}
	if decision.Settled {
		t.Fatal("a node must not settle before its claim period elapsed")
	}
}

func TestDecidePrefersEligibleClaimOverFreshHigherPriority(t *testing.T) {
	decision := Decide(
		[]Candidate{testCandidate("desktop", 500, 10*time.Second)},
		testCandidate("incumbent", 100, time.Hour),
		testPolicy(),
		testNow,
	)

	if want := "incumbent"; decision.Master != want {
		t.Fatalf("Master = %q, want %q", decision.Master, want)
	}
	if !decision.Settled {
		t.Fatal("the incumbent's claim is old enough to settle the election")
	}
}

func TestDecideDropsPeerWhoseHeartbeatWentStale(t *testing.T) {
	peer := testCandidate("desktop", 500, time.Hour)
	peer.Heartbeat = testNow.Add(-time.Minute)

	decision := Decide([]Candidate{peer}, testCandidate("laptop", 0, time.Hour), testPolicy(), testNow)

	if want := "laptop"; decision.Master != want {
		t.Fatalf("Master = %q, want %q", decision.Master, want)
	}
	if !decision.Settled {
		t.Fatal("a lone live node owns the election")
	}
}

// The persisted claim decides how long a node has been a candidate: passing a
// fresh local claim must not restart it and unsettle every election.
func TestDecideKeepsThePersistedLocalClaim(t *testing.T) {
	local := testCandidate("node-a", 100, time.Hour)

	decision := Decide([]Candidate{local}, Candidate{NodeID: "node-a", Priority: 100}, testPolicy(), testNow)

	if !decision.Settled {
		t.Fatal("an existing local claim must keep its age")
	}
	if want := "node-a"; decision.Master != want {
		t.Fatalf("Master = %q, want %q", decision.Master, want)
	}
}

func TestDecideAgreesRegardlessOfCandidateOrder(t *testing.T) {
	claims := []Candidate{
		testCandidate("node-a", 100, time.Minute),
		testCandidate("node-b", 100, time.Minute),
		testCandidate("node-c", 50, time.Minute),
	}
	reversed := slices.Clone(claims)
	slices.Reverse(reversed)

	first := Decide(claims, testCandidate("node-b", 100, time.Minute), testPolicy(), testNow)
	second := Decide(reversed, testCandidate("node-b", 100, time.Minute), testPolicy(), testNow)

	if first != second {
		t.Fatalf("nodes disagree: %+v vs %+v", first, second)
	}
}

func TestDecideDoesNotMutateTheCallerSlice(t *testing.T) {
	claims := []Candidate{testCandidate("node-b", 50, time.Minute)}

	Decide(claims, testCandidate("node-a", 100, time.Minute), testPolicy(), testNow)

	if len(claims) != 1 {
		t.Fatalf("candidate slice grew to %d entries", len(claims))
	}
}
