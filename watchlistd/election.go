// Leader election: lease renewal and the master flag.

package watchlist

import (
	"encoding/json/v2"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"strings"
	"sync/atomic"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/election"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/version"
	"github.com/samber/lo"
)

const (
	leasesDirName          = "leases"
	LeaseHeartbeatInterval = 10 * time.Minute
	LeaseDuration          = 8 * time.Hour
	LeaseClaimPeriod       = 2 * LeaseHeartbeatInterval
	// LeaseLivenessWindow marks a node offline after missed heartbeats. It must
	// exceed one heartbeat bucket plus one renewal interval to avoid rollover flaps.
	LeaseLivenessWindow = LeaseClaimPeriod + LeaseHeartbeatInterval
)

var watchlistMasterState atomic.Bool

func IsMasterNode() bool {
	return watchlistMasterState.Load()
}

func setMasterNode(isMaster bool) {
	watchlistMasterState.Store(isMaster)
}

type Lease struct {
	Hostname       string    `json:"hostname"`
	Priority       int       `json:"priority"`
	CandidateSince time.Time `json:"candidate_since"`
	Heartbeat      time.Time `json:"heartbeat"`
	ExpiresAt      time.Time `json:"expires_at"`
	BinaryVersion  string    `json:"binary_version"`
}

func RenewLease(rootDir, hostname string, priority int, now time.Time) (Lease, error) {
	if !validNodeID(hostname) {
		return Lease{}, fmt.Errorf("invalid lease hostname %q", hostname)
	}
	now = now.UTC()
	candidateSince := now
	leasePath := filepath.Join(rootDir, leasesDirName, hostname+".json")
	if data, err := os.ReadFile(leasePath); err == nil {
		var previous Lease
		// Preserve the candidate start across restarts for the same host/priority;
		// reject future timestamps that likely came from clock skew or bad data.
		if json.Unmarshal(data, &previous) == nil && previous.Hostname == hostname &&
			previous.Priority == priority && !previous.CandidateSince.IsZero() &&
			!previous.CandidateSince.After(now) && !previous.Heartbeat.IsZero() &&
			now.Sub(previous.Heartbeat) <= LeaseLivenessWindow {
			candidateSince = previous.CandidateSince
		}
	}
	heartbeat := now.Truncate(LeaseHeartbeatInterval)
	lease := Lease{
		Hostname:       hostname,
		Priority:       priority,
		CandidateSince: candidateSince,
		Heartbeat:      heartbeat,
		ExpiresAt:      heartbeat.Add(LeaseDuration),
		BinaryVersion:  version.GitCommit,
	}
	if err := writeJSONSidecar(leasePath, lease); err != nil {
		return Lease{}, fmt.Errorf("write lease %q: %w", leasePath, err)
	}
	return lease, nil
}

// leaseRecordUsable reports whether a decoded lease names node, carries both
// clocks and has not expired at now. Heartbeat liveness is the caller's policy.
func leaseRecordUsable(lease Lease, node string, now time.Time) bool {
	return lease.Hostname == node && !lease.Heartbeat.IsZero() &&
		!lease.CandidateSince.IsZero() && lease.ExpiresAt.After(now)
}

func ElectMaster(leasesDir, localHostname string, localPriority int, now time.Time) (string, bool, error) {
	if !validNodeID(localHostname) {
		return "", false, fmt.Errorf("invalid local hostname %q", localHostname)
	}
	entries, err := os.ReadDir(leasesDir)
	if errors.Is(err, os.ErrNotExist) {
		return localHostname, false, nil
	}
	if err != nil {
		return "", false, fmt.Errorf("read leases directory: %w", err)
	}

	valid := lo.FilterMap(entries, func(entry os.DirEntry, _ int) (Lease, bool) {
		hostname := strings.TrimSuffix(entry.Name(), ".json")
		if entry.IsDir() || filepath.Ext(entry.Name()) != ".json" || !validNodeID(hostname) {
			return Lease{}, false
		}
		data, readErr := os.ReadFile(filepath.Join(leasesDir, entry.Name()))
		if readErr != nil {
			return Lease{}, false
		}
		var lease Lease
		if json.Unmarshal(data, &lease) != nil || !leaseRecordUsable(lease, hostname, now) {
			return Lease{}, false
		}
		return lease, true
	})
	return electMasterFromLeases(valid, localHostname, localPriority, now)
}

func electMasterFromLeases(valid []Lease, localHostname string, localPriority int, now time.Time) (string, bool, error) {
	candidates := make([]election.Candidate, 0, len(valid)+1)
	for _, lease := range valid {
		// Peers replay the same journal, so a peer on another revision applies
		// different rules to it; make that visible instead of electing it
		// silently. A peer that stopped renewing no longer votes, so it is not
		// worth a warning either.
		if lease.Hostname != localHostname && now.Sub(lease.Heartbeat) <= LeaseLivenessWindow &&
			lease.BinaryVersion != "" && lease.BinaryVersion != version.GitCommit {
			slog.Warn("Watchlist: peer runs a different watchlistd revision",
				"peer", lease.Hostname, "peer_version", lease.BinaryVersion,
				"local_version", version.GitCommit)
		}
		candidates = append(candidates, election.Candidate{
			NodeID:         lease.Hostname,
			Priority:       lease.Priority,
			CandidateSince: lease.CandidateSince,
			Heartbeat:      lease.Heartbeat,
		})
	}
	decision := election.Decide(candidates, election.Candidate{
		NodeID:         localHostname,
		Priority:       localPriority,
		CandidateSince: now,
		Heartbeat:      now,
	}, election.Policy{ClaimPeriod: LeaseClaimPeriod, LivenessWindow: LeaseLivenessWindow}, now)

	return decision.Master, decision.Settled && decision.Master == localHostname, nil
}
