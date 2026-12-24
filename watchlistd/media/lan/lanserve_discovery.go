// LAN peer discovery and the serving toggle.

package lan

import (
	"context"
	"encoding/json/v2"
	"errors"
	"fmt"
	"log/slog"
	"net"
	"net/http"
	"os"
	"slices"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/lanpeer"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

const (
	// LANDiscoveryPort is the UDP port for node announcements and for relaying
	// LAN media server start/stop requests.
	LANDiscoveryPort = 18085
	// LANServePort is the read-only media server's default TCP port.
	LANServePort = 18086

	lanAnnounceInterval = 20 * time.Second
	LanPeerTTL          = 75 * time.Second
	LanInventoryTTL     = 5 * time.Minute

	lanRequestRetries    = 2
	lanRequestRetryDelay = 150 * time.Millisecond

	LanActionAnnounce LanAction = "announce"
	LanActionStart    LanAction = "start"
	LanActionStop     LanAction = "stop"
)

type LanAction string

type LANPeer struct {
	Hostname string    `json:"hostname"`
	Address  string    `json:"address"`
	Port     int       `json:"port"`
	Serving  bool      `json:"serving"`
	LastSeen time.Time `json:"last_seen"`
}

type LANStatus struct {
	Hostname  string `json:"hostname"`
	Serving   bool   `json:"serving"`
	Port      int    `json:"port"`
	BaseURL   string `json:"base_url,omitempty"`
	PeerCount int    `json:"peer_count"`
}

// LANServerStatus is what the media server itself reports to remote peers.
type LANServerStatus struct {
	Hostname  string `json:"hostname"`
	Serving   bool   `json:"serving"`
	Port      int    `json:"port"`
	ItemCount int    `json:"item_count"`
}

type LanMessage struct {
	Hostname string    `json:"hostname"`
	Action   LanAction `json:"action"`
	Port     int       `json:"port,omitempty"`
	Serving  bool      `json:"serving"`
	SentAt   int64     `json:"sent_at"`
}

// LANService discovers LAN peers and, only when explicitly enabled, serves this
// host's available media to them read-only.
type LANService struct {
	baseDir       string
	Hostname      string
	discoveryPort int
	ServePort     int

	mu        core.WatchlistRWMutex
	peers     map[string]*LANPeer
	serving   bool
	boundPort int
	bus       *lanpeer.Bus

	serveMu  core.WatchlistMutex
	server   *http.Server
	listener net.Listener

	invMu         core.WatchlistRWMutex
	invAt         time.Time
	invItems      []LocalShowAvailability
	invRefreshing bool
	invReady      chan struct{}

	// reqMu guards reqSeq, which identifies the newest start/stop request so a
	// superseded request stops retrying instead of chasing a newer one.
	ReqMu  core.WatchlistMutex
	ReqSeq uint64

	// peersServingRequested tracks whether the "Serve from peers" switch is on.
	// When true, newly discovered peers are sent a start command.
	peersServingRequested bool

	// broadcastFn overrides the UDP transport in tests.
	BroadcastFn func(LanMessage)

	Now func() time.Time

	retryCtx    context.Context
	RetryCancel context.CancelFunc
}

func NewLANService(baseDir string) *LANService {
	hostname, _ := os.Hostname()
	retryCtx, retryCancel := context.WithCancel(context.Background()) // #nosec G118 -- stored on the service and canceled on Run shutdown
	return &LANService{
		baseDir:       baseDir,
		Hostname:      strings.TrimSpace(hostname),
		discoveryPort: envPort("MYTOOLBOX_LAN_DISCOVERY_PORT", LANDiscoveryPort),
		ServePort:     envPort("MYTOOLBOX_LAN_SERVE_PORT", LANServePort),
		peers:         make(map[string]*LANPeer),
		Now:           time.Now,
		retryCtx:      retryCtx,
		RetryCancel:   retryCancel,
	}
}

func envPort(name string, fallback int) int {
	if raw := strings.TrimSpace(os.Getenv(name)); raw != "" {
		if port, err := strconv.Atoi(raw); err == nil && port > 0 && port < 65536 {
			return port
		}
	}
	return fallback
}

// Run listens for peer announcements until ctx is cancelled. Discovery is
// independent from serving; the HTTP server starts only on demand.
func (s *LANService) Run(ctx context.Context) {
	context.AfterFunc(ctx, s.RetryCancel)
	defer s.RetryCancel()
	var wg sync.WaitGroup
	wg.Add(1)
	go func() {
		defer wg.Done()
		<-ctx.Done()
		s.stopServing()
	}()

	bus, err := lanpeer.Listen(s.discoveryPort)
	if err != nil {
		slog.Warn("LAN media: discovery socket unavailable, peer discovery disabled", "error", err)
		wg.Wait()
		return
	}
	s.mu.Lock()
	s.bus = bus
	s.mu.Unlock()
	defer func() {
		s.mu.Lock()
		if s.bus == bus {
			s.bus = nil
		}
		s.mu.Unlock()
		_ = bus.Close()
		wg.Wait()
	}()

	wg.Add(1)
	go func() {
		defer wg.Done()
		omnitray.Every(ctx, lanAnnounceInterval, s.announce)
	}()
	s.announce()

	bus.Run(ctx, func(from net.IP, payload []byte) {
		var msg LanMessage
		if err := json.Unmarshal(payload, &msg); err != nil {
			return
		}
		s.HandleMessage(from.String(), msg)
	})
}

func (s *LANService) HandleMessage(fromIP string, msg LanMessage) {
	if msg.Hostname == "" || msg.Hostname == s.Hostname {
		return
	}
	isCommand := msg.Action == LanActionStart || msg.Action == LanActionStop
	switch msg.Action {
	case LanActionStart:
		if err := s.setServing(true); err != nil {
			slog.Warn("LAN media: failed to start serving after peer request", "error", err)
		}
	case LanActionStop:
		s.stopServing()
	}

	s.mu.Lock()
	peer, ok := s.peers[msg.Hostname]
	if !ok {
		peer = &LANPeer{Hostname: msg.Hostname}
		s.peers[msg.Hostname] = peer
	}
	if fromIP != "" {
		peer.Address = fromIP
	}
	// Start/stop are requests, not statements about the sender's own serving
	// state; only the periodic announcement owns that.
	if !isCommand {
		peer.Port = msg.Port
		peer.Serving = msg.Serving
	}
	peer.LastSeen = s.Now()
	s.prunePeersLocked()

	// If "Serve from peers" is enabled and this is an announcement from a peer,
	// send a start command to ensure the peer serves (handles peer restarts).
	shouldRequestServing := !isCommand && s.peersServingRequested
	peerAddress := fromIP
	s.mu.Unlock()

	if shouldRequestServing && peerAddress != "" {
		go s.sendToPeer(peerAddress, LanMessage{
			Hostname: s.Hostname,
			Action:   LanActionStart,
			Serving:  true,
			SentAt:   s.Now().UnixMilli(),
		})
	}
}

// SetServing starts or stops this host's media server. Peers trigger it through a
// start/stop command; the local UI toggle never starts it directly.
func (s *LANService) SetServing(enabled bool) error {
	return s.setServing(enabled)
}

func (s *LANService) setServing(enabled bool) error {
	s.serveMu.Lock()
	if enabled {
		if err := s.startServerLocked(); err != nil {
			s.serveMu.Unlock()
			return err
		}
	} else {
		s.stopServerLocked()
	}
	s.serveMu.Unlock()
	s.announce()
	return nil
}

// RequestPeersServing asks the other watchlistd nodes to start or stop their media
// servers; this host's own server is untouched.
func (s *LANService) RequestPeersServing(enabled bool) {
	action := LanActionStop
	if enabled {
		action = LanActionStart
	}
	message := LanMessage{
		Hostname: s.Hostname,
		Action:   action,
		Serving:  enabled,
		SentAt:   s.Now().UnixMilli(),
	}

	s.mu.Lock()
	s.peersServingRequested = enabled
	s.mu.Unlock()

	s.ReqMu.Lock()
	s.ReqSeq++
	seq := s.ReqSeq
	s.ReqMu.Unlock()
	s.send(message)
	go s.ResendRequest(seq, message, lanRequestRetryDelay)
}

// resendRequest retries a lossy UDP command, but stops as soon as a newer
// request supersedes this one: a retried start landing after the stop that
// followed it would leave peers serving with the switch off.
func (s *LANService) ResendRequest(seq uint64, message LanMessage, delay time.Duration) {
	for range lanRequestRetries {
		if !omnitray.SleepContext(s.retryCtx, delay) {
			return
		}
		if s.requestSuperseded(seq) {
			return
		}
		s.send(message)
	}
}

func (s *LANService) requestSuperseded(seq uint64) bool {
	s.ReqMu.Lock()
	defer s.ReqMu.Unlock()
	return s.ReqSeq != seq
}

func (s *LANService) startServerLocked() error {
	s.mu.RLock()
	alreadyServing := s.listener != nil
	s.mu.RUnlock()
	if alreadyServing {
		return nil
	}

	listener, err := net.Listen("tcp", fmt.Sprintf("0.0.0.0:%d", s.ServePort))
	if err != nil {
		// The preferred port is taken by something else on this machine: the
		// peer asking for serving must still get a server, and announcements
		// carry the bound port, so an ephemeral one reaches the peers too.
		preferredErr := err
		listener, err = net.Listen("tcp", "0.0.0.0:0") // #nosec G102 -- LAN serving must accept peers on every interface
		if err != nil {
			return fmt.Errorf("start LAN media server: %w", err)
		}
		slog.Warn("LAN media: preferred port unavailable, serving on an ephemeral port",
			"preferred_port", s.ServePort,
			"port", listener.Addr().(*net.TCPAddr).Port,
			"error", preferredErr)
	}
	mux := http.NewServeMux()
	mux.HandleFunc("/api/status", s.handleServerStatus)
	mux.HandleFunc("/api/items", s.handleServerItems)
	mux.HandleFunc("/api/items/", s.handleServerItem)
	mux.HandleFunc("/media/", s.handleMedia)
	mux.HandleFunc("/", func(w http.ResponseWriter, r *http.Request) {
		http.Redirect(w, r, "/media/", http.StatusFound)
	})
	server := &http.Server{
		Handler:           mux,
		ReadHeaderTimeout: 5 * time.Second,
		IdleTimeout:       30 * time.Second,
	}

	s.mu.Lock()
	s.listener = listener
	s.server = server
	s.serving = true
	s.boundPort = listener.Addr().(*net.TCPAddr).Port
	s.mu.Unlock()

	go func() {
		if err := server.Serve(listener); err != nil &&
			!errors.Is(err, http.ErrServerClosed) && !errors.Is(err, net.ErrClosed) {
			slog.Error("LAN media server stopped unexpectedly", "error", err)
		}
	}()
	slog.Info("LAN media server started", "port", s.Port())
	return nil
}

func (s *LANService) stopServerLocked() {
	s.mu.Lock()
	server := s.server
	listener := s.listener
	s.server = nil
	s.listener = nil
	s.serving = false
	s.boundPort = 0
	s.mu.Unlock()

	if server != nil {
		_ = server.Close()
	}
	if listener != nil {
		_ = listener.Close()
	}
	if server != nil {
		slog.Info("LAN media server stopped")
	}
}

func (s *LANService) stopServing() {
	_ = s.setServing(false)
}

func (s *LANService) Stop() {
	s.stopServing()
}

func (s *LANService) prunePeersLocked() {
	cutoff := s.Now().Add(-LanPeerTTL)
	for hostname, peer := range s.peers {
		if peer.LastSeen.Before(cutoff) {
			delete(s.peers, hostname)
		}
	}
}

func (s *LANService) Peers() []LANPeer {
	s.mu.Lock()
	defer s.mu.Unlock()
	s.prunePeersLocked()
	peers := make([]LANPeer, 0, len(s.peers))
	for _, peer := range s.peers {
		peers = append(peers, *peer)
	}
	slices.SortFunc(peers, func(a, b LANPeer) int {
		return strings.Compare(a.Hostname, b.Hostname)
	})
	return peers
}

// Status describes the local serving state without touching the filesystem so
// toggling stays snappy.
func (s *LANService) Status() LANStatus {
	s.mu.RLock()
	status := LANStatus{
		Hostname:  s.Hostname,
		Serving:   s.serving,
		Port:      s.boundPort,
		PeerCount: len(s.peers),
	}
	s.mu.RUnlock()
	if status.Serving {
		status.BaseURL = fmt.Sprintf("http://%s:%d", AdvertiseAddress(), status.Port)
	}
	return status
}

func (s *LANService) Port() int {
	s.mu.RLock()
	defer s.mu.RUnlock()
	return s.boundPort
}

func (s *LANService) Serving() bool {
	s.mu.RLock()
	defer s.mu.RUnlock()
	return s.serving
}

func (s *LANService) announce() {
	s.mu.RLock()
	port := s.boundPort
	serving := s.serving
	s.mu.RUnlock()
	s.send(LanMessage{
		Hostname: s.Hostname,
		Action:   LanActionAnnounce,
		Port:     port,
		Serving:  serving,
		SentAt:   s.Now().UnixMilli(),
	})
}

func (s *LANService) send(msg LanMessage) {
	if s.BroadcastFn != nil {
		s.BroadcastFn(msg)
		return
	}
	s.broadcast(msg)
}

func (s *LANService) broadcast(msg LanMessage) {
	s.mu.RLock()
	bus := s.bus
	s.mu.RUnlock()
	if bus == nil {
		return
	}
	payload, err := json.Marshal(msg)
	if err != nil {
		return
	}
	_ = bus.Broadcast(payload)
}

// Unicast, unlike the broadcast announcement: a command must reach only the
// peer it was requested for.
func (s *LANService) sendToPeer(peerIP string, msg LanMessage) {
	s.mu.RLock()
	bus := s.bus
	s.mu.RUnlock()
	if bus == nil {
		return
	}
	ip := net.ParseIP(peerIP)
	if ip == nil {
		return
	}
	payload, err := json.Marshal(msg)
	if err != nil {
		return
	}
	_ = bus.SendTo(ip, s.discoveryPort, payload)
}
