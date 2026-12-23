// Package election decides which node of a small cluster is the master.
//
// Every node publishes a claim: a priority, the moment it started claiming, and
// the last time it was seen. Ranking the same claims the same way makes the
// nodes converge on one master without a coordinator. watchlistd feeds claims
// from lease files shared through Git; LAN elects over UDP beacons.
package election

import (
	"cmp"
	"slices"
	"strings"
	"time"
)

// Candidate is one node's standing claim to mastership.
type Candidate struct {
	NodeID   string
	Priority int
	// CandidateSince is when the node started claiming with this priority. A
	// restarted node starts a new claim, so it cannot take over immediately.
	CandidateSince time.Time
	// Heartbeat is when the node was last seen. It is always compared against
	// the local clock, so the nodes do not need synchronised clocks to rank.
	Heartbeat time.Time
}

// Policy holds the windows every node of a cluster must agree on.
type Policy struct {
	// ClaimPeriod is how long a node must keep claiming before it can win. It
	// stops two nodes started together from both acting as master meanwhile.
	ClaimPeriod time.Duration
	// LivenessWindow is how stale a heartbeat may be before the node counts as
	// offline, even when its claim record is still valid.
	LivenessWindow time.Duration
}

// Decision is the outcome of ranking a set of claims.
type Decision struct {
	// Master is the winning node. Nodes that rank the same claims agree on it
	// even before the election settles.
	Master string
	// Settled is false while the winner is still inside its claim period. No
	// node may act as master until the election has settled.
	Settled bool
}

// Decide ranks the claims known by this node. local is this node's own claim,
// used only when candidates does not already carry it: the persisted claim
// decides how long the node has been a candidate.
func Decide(candidates []Candidate, local Candidate, policy Policy, now time.Time) Decision {
	claims := slices.Clone(candidates)
	if !slices.ContainsFunc(claims, func(candidate Candidate) bool { return candidate.NodeID == local.NodeID }) {
		claims = append(claims, local)
	}

	// A peer whose heartbeat stopped is gone even while its claim record lives
	// on. The local node always counts as live: it is the one electing.
	live := claims[:0]
	for _, candidate := range claims {
		if candidate.NodeID == local.NodeID || now.Sub(candidate.Heartbeat) <= policy.LivenessWindow {
			live = append(live, candidate)
		}
	}
	if len(live) == 0 {
		return Decision{Master: local.NodeID}
	}

	// A cold-start node must not preempt an incumbent: only claims that outlived
	// the claim period compete, unless none has claimed that long yet.
	eligible := make([]Candidate, 0, len(live))
	for _, candidate := range live {
		if now.Sub(candidate.CandidateSince) >= policy.ClaimPeriod {
			eligible = append(eligible, candidate)
		}
	}
	ranked := live
	if len(eligible) > 0 {
		ranked = eligible
	}
	slices.SortFunc(ranked, func(left, right Candidate) int {
		if compared := cmp.Compare(right.Priority, left.Priority); compared != 0 {
			return compared
		}
		return strings.Compare(left.NodeID, right.NodeID)
	})

	settled := !slices.ContainsFunc(ranked, func(candidate Candidate) bool {
		return now.Sub(candidate.CandidateSince) < policy.ClaimPeriod
	})
	return Decision{Master: ranked[0].NodeID, Settled: settled}
}
