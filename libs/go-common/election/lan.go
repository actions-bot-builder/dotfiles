// LAN discovery and broadcast-based master election.

package election

import (
	"context"
	"encoding/json"
	"log/slog"
	"net"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/lanpeer"
)

const (
	// DefaultLANPort carries election beacons, so every node must use it.
	DefaultLANPort = 18087

	// A peer is replaced only after it missed several beacons: one lost UDP
	// packet must not hand mastership back and forth.
	defaultBeaconInterval = 15 * time.Second
	defaultLivenessWindow = 45 * time.Second
	defaultClaimPeriod    = 60 * time.Second
	// A disabled node publishes no claim, so it only checks often enough to
	// notice being switched back on without a restart.
	idleCheckInterval = time.Minute
)

// LANConfig configures a LAN election. Zero fields select the defaults.
type LANConfig struct {
	NodeID   string
	Priority int
	Port     int

	BeaconInterval time.Duration
	Policy         Policy

	// Enabled reports whether this node should claim mastership at all. A node
	// that is not enabled still listens, so it is never elected while the
	// feature it would run is switched off. Nil means always enabled.
	Enabled func() bool
}

// lanBeacon is what a node broadcasts every BeaconInterval. It carries the age
// of the claim rather than the claim timestamp: clock skew between machines
// must not change who wins.
type lanBeacon struct {
	NodeID         string `json:"node"`
	Priority       int    `json:"priority"`
	ClaimForMillis int64  `json:"claim_for_ms"`
}

type peerClaim struct {
	priority       int
	candidateSince time.Time
	heartbeat      time.Time
}

// LAN elects a master among the nodes of one broadcast domain. Every node
// beacons its claim and ranks the claims it heard; nothing is persisted, so a
// node that stops beacons is replaced once its heartbeat goes stale.
type LAN struct {
	cfg LANConfig

	mu           sync.Mutex
	peers        map[string]*peerClaim
	claimedSince time.Time
	bus          *lanpeer.Bus
	running      bool

	now func() time.Time
}

func NewLAN(cfg LANConfig) *LAN {
	if cfg.Port == 0 {
		cfg.Port = DefaultLANPort
	}
	if cfg.BeaconInterval <= 0 {
		cfg.BeaconInterval = defaultBeaconInterval
	}
	if cfg.Policy.LivenessWindow <= 0 {
		cfg.Policy.LivenessWindow = defaultLivenessWindow
	}
	if cfg.Policy.ClaimPeriod <= 0 {
		cfg.Policy.ClaimPeriod = defaultClaimPeriod
	}
	if cfg.NodeID == "" {
		cfg.NodeID = "unknown"
	}

	return &LAN{
		cfg:   cfg,
		peers: make(map[string]*peerClaim),
		now:   time.Now,
	}
}

// Run beacons this node's claim and listens for its peers until ctx is
// cancelled. When the port cannot be bound it logs and returns, leaving the
// node a follower: a node that cannot hear its peers must not send twice.
func (l *LAN) Run(ctx context.Context) {
	bus, err := lanpeer.Listen(l.cfg.Port)
	if err != nil {
		slog.Warn("Election: LAN port unavailable, standing by without peer election",
			"port", l.cfg.Port, "error", err)
		return
	}

	l.mu.Lock()
	l.running = true
	l.bus = bus
	l.claimedSince = l.now()
	l.mu.Unlock()
	defer func() {
		l.mu.Lock()
		l.running = false
		l.bus = nil
		l.mu.Unlock()
		_ = bus.Close()
	}()

	go l.beaconLoop(ctx)
	bus.Run(ctx, func(_ net.IP, payload []byte) {
		var beacon lanBeacon
		if json.Unmarshal(payload, &beacon) != nil {
			return
		}
		l.acceptBeacon(beacon, l.now())
	})
}

// Master names the elected node, or "" before the cluster has a winner.
func (l *LAN) Master() string {
	return l.decision().Master
}

// IsMaster reports whether this node may run the work the election guards.
func (l *LAN) IsMaster() bool {
	decision := l.decision()
	return decision.Settled && decision.Master == l.cfg.NodeID
}

func (l *LAN) decision() Decision {
	l.mu.Lock()
	defer l.mu.Unlock()

	if !l.running || !l.enabled() {
		return Decision{}
	}
	now := l.now()
	candidates := make([]Candidate, 0, len(l.peers)+1)
	for node, peer := range l.peers {
		candidates = append(candidates, Candidate{
			NodeID:         node,
			Priority:       peer.priority,
			CandidateSince: peer.candidateSince,
			Heartbeat:      peer.heartbeat,
		})
	}
	local := Candidate{
		NodeID:         l.cfg.NodeID,
		Priority:       l.cfg.Priority,
		CandidateSince: l.claimedSince,
		Heartbeat:      now,
	}

	return Decide(candidates, local, l.cfg.Policy, now)
}

func (l *LAN) enabled() bool {
	return l.cfg.Enabled == nil || l.cfg.Enabled()
}

func (l *LAN) acceptBeacon(beacon lanBeacon, receivedAt time.Time) {
	if beacon.NodeID == "" || beacon.NodeID == l.cfg.NodeID {
		return
	}
	// The claim age is measured from the beacon's arrival on the local clock, so
	// a peer whose clock is off is still ranked like everyone else.
	claimFor := time.Duration(beacon.ClaimForMillis) * time.Millisecond

	l.mu.Lock()
	defer l.mu.Unlock()
	l.peers[beacon.NodeID] = &peerClaim{
		priority:       beacon.Priority,
		candidateSince: receivedAt.Add(-claimFor),
		heartbeat:      receivedAt,
	}
}

func (l *LAN) beaconLoop(ctx context.Context) {
	timer := time.NewTimer(0)
	defer timer.Stop()

	for {
		select {
		case <-ctx.Done():
			return
		case <-timer.C:
		}

		interval := idleCheckInterval
		if l.enabled() {
			l.sendBeacon()
			interval = l.cfg.BeaconInterval
		}
		timer.Reset(interval)
	}
}

func (l *LAN) sendBeacon() {
	l.mu.Lock()
	bus := l.bus
	claimFor := l.now().Sub(l.claimedSince)
	l.mu.Unlock()
	if bus == nil {
		return
	}

	payload, err := json.Marshal(lanBeacon{
		NodeID:         l.cfg.NodeID,
		Priority:       l.cfg.Priority,
		ClaimForMillis: claimFor.Milliseconds(),
	})
	if err != nil {
		return
	}
	if err := bus.Broadcast(payload); err != nil {
		slog.Debug("Election: broadcasting the claim failed", "port", l.cfg.Port, "error", err)
	}
	l.prunePeers()
}

// prunePeers keeps the map bounded: a peer that has been silent for several
// liveness windows is already outside every decision.
func (l *LAN) prunePeers() {
	cutoff := l.now().Add(-5 * l.cfg.Policy.LivenessWindow)

	l.mu.Lock()
	defer l.mu.Unlock()
	for node, peer := range l.peers {
		if peer.heartbeat.Before(cutoff) {
			delete(l.peers, node)
		}
	}
}
