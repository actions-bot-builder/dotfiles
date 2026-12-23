// Coordinates LAN-wide rclone bisync locks between peers.

package lansync

import (
	"context"
	"encoding/json"
	"log/slog"
	"maps"
	"net"
	"os"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/lanpeer"
	"github.com/samber/lo"
)

// Action is the message verb exchanged over the LAN sync UDP protocol.
type Action string

const (
	ActionIntent    Action = "intent"
	ActionHeartbeat Action = "heartbeat"
	ActionFinished  Action = "finished"
	ActionTrigger   Action = "trigger"
)

type BroadcastMsg struct {
	Sender     string `json:"sender"`
	RemotePath string `json:"remote_path"`
	Action     Action `json:"action"`
	Timestamp  int64  `json:"timestamp"`
}

type intentInfo struct {
	reqTime  int64
	lastSeen time.Time
}

type remoteLockState struct {
	holder        string
	lastHeartbeat time.Time
	intents       map[string]intentInfo

	localWaiting bool
	localReqTime int64
	localGranted chan struct{}
	cancelSync   context.CancelFunc
}

type Manager struct {
	hostname    string
	port        int
	bus         *lanpeer.Bus
	mu          sync.Mutex
	remoteLocks map[string]*remoteLockState
	triggerCb   func(remotePath string)

	settleDelay time.Duration
}

func normalizeRemotePath(remotePath string) string {
	return strings.TrimRight(strings.TrimSpace(remotePath), "/")
}

func NewManager(port int, triggerCb func(remotePath string)) (*Manager, error) {
	hostname, _ := os.Hostname()
	if hostname == "" {
		hostname = "unknown"
	}

	bus, err := lanpeer.Listen(port)
	if err != nil {
		return nil, err
	}

	return &Manager{
		hostname:    hostname,
		port:        port,
		bus:         bus,
		remoteLocks: make(map[string]*remoteLockState),
		triggerCb:   triggerCb,
		settleDelay: 6 * time.Second,
	}, nil
}

func (m *Manager) Run(ctx context.Context) {
	slog.Info("LAN sync manager listening", "port", m.port, "hostname", m.hostname)
	m.bus.Run(ctx, func(_ net.IP, payload []byte) {
		var msg BroadcastMsg
		if err := json.Unmarshal(payload, &msg); err != nil {
			return
		}
		if msg.Sender == m.hostname {
			return
		}
		m.handleMsg(msg)
	})
}

func (m *Manager) getLockStateLocked(remotePath string) *remoteLockState {
	st, ok := m.remoteLocks[remotePath]
	if !ok {
		st = &remoteLockState{intents: make(map[string]intentInfo)}
		m.remoteLocks[remotePath] = st
	}
	return st
}

func (m *Manager) broadcast(msg BroadcastMsg) {
	if m.bus == nil {
		// A manager built without a socket has no peers to tell.
		return
	}
	msg.Sender = m.hostname
	msg.RemotePath = normalizeRemotePath(msg.RemotePath)
	if msg.Timestamp == 0 {
		msg.Timestamp = time.Now().UnixNano()
	}
	payload, err := json.Marshal(msg)
	if err != nil {
		slog.Warn("LAN sync: failed to marshal broadcast payload", "error", err)
		return
	}

	if err := m.bus.Broadcast(payload); err != nil {
		slog.Debug("LAN sync: failed to broadcast payload", "error", err)
	}
}

func (m *Manager) handleMsg(msg BroadcastMsg) {
	msg.RemotePath = normalizeRemotePath(msg.RemotePath)
	switch msg.Action {
	case ActionIntent:
		slog.Debug("LAN sync lock: received intent", "remote", msg.RemotePath, "sender", msg.Sender)
	case ActionFinished:
		slog.Debug("LAN sync lock: received finished", "remote", msg.RemotePath, "sender", msg.Sender)
	}

	m.mu.Lock()
	defer m.mu.Unlock()

	st := m.getLockStateLocked(msg.RemotePath)

	switch msg.Action {
	case ActionIntent:
		st.intents[msg.Sender] = intentInfo{
			reqTime:  msg.Timestamp,
			lastSeen: time.Now(),
		}
		if st.holder == m.hostname {
			go m.broadcast(BroadcastMsg{
				RemotePath: msg.RemotePath,
				Action:     ActionHeartbeat,
			})
		}
		m.checkLockLocked(msg.RemotePath)

	case ActionHeartbeat:
		now := time.Now()
		// Concurrent holders can meet after a network partition. Every peer
		// chooses the same hostname regardless of packet order or clock skew.
		if st.holder != "" && st.holder != msg.Sender {
			if (st.holder == m.hostname || now.Sub(st.lastHeartbeat) <= 15*time.Second) && st.holder < msg.Sender {
				break
			}
			if st.holder == m.hostname && st.cancelSync != nil {
				slog.Warn("LAN sync lock lost to competing holder", "remote", msg.RemotePath, "winner", msg.Sender)
				st.cancelSync()
				st.cancelSync = nil
			}
		}
		st.holder = msg.Sender
		st.lastHeartbeat = now
		delete(st.intents, msg.Sender)

	case ActionFinished:
		if st.holder == msg.Sender {
			st.holder = ""
		}
		delete(st.intents, msg.Sender)
		m.checkLockLocked(msg.RemotePath)

	case ActionTrigger:
		if m.triggerCb != nil {
			go m.triggerCb(msg.RemotePath)
		}
	}
}

func (m *Manager) checkLockLocked(remotePath string) {
	st := m.remoteLocks[remotePath]
	if st == nil {
		return
	}

	now := time.Now()

	maps.DeleteFunc(st.intents, func(_ string, info intentInfo) bool {
		return now.Sub(info.lastSeen) > 15*time.Second
	})

	if st.holder != "" {
		if st.holder != m.hostname && now.Sub(st.lastHeartbeat) > 15*time.Second {
			slog.Warn("LAN sync lock: holder timed out", "holder", st.holder, "remote", remotePath)
			st.holder = ""
		} else {
			return
		}
	}

	if !st.localWaiting {
		return
	}

	yieldingTo, yielding := lo.FindKeyBy(st.intents, func(sender string, info intentInfo) bool {
		return info.reqTime < st.localReqTime || (info.reqTime == st.localReqTime && sender < m.hostname)
	})

	if !yielding {
		st.holder = m.hostname
		st.lastHeartbeat = now
		st.localWaiting = false
		if st.localGranted != nil {
			slog.Debug("LAN sync lock granted to local node", "remote", remotePath)
			close(st.localGranted)
			st.localGranted = nil
		}
	} else {
		slog.Debug("LAN sync lock: waiting on older intent", "remote", remotePath, "older_node", yieldingTo)
	}
}

func (m *Manager) AcquireLock(ctx context.Context, remotePath string, cancelSync context.CancelFunc) error {
	remotePath = normalizeRemotePath(remotePath)
	m.mu.Lock()
	st := m.getLockStateLocked(remotePath)

	reqTime := time.Now().UnixNano()
	st.localReqTime = reqTime
	grantedCh := make(chan struct{})
	st.localGranted = grantedCh
	m.mu.Unlock()

	m.broadcast(BroadcastMsg{
		RemotePath: remotePath,
		Action:     ActionIntent,
		Timestamp:  reqTime,
	})

	if m.settleDelay > 0 {
		timer := time.NewTimer(m.settleDelay)
		defer timer.Stop()
		select {
		case <-ctx.Done():
			m.cancelLocalWait(remotePath)
			return ctx.Err()
		case <-timer.C:
		}
	}

	m.mu.Lock()
	// A peer intent or release received during settling must not grant us
	// ownership before an existing holder has had time to answer.
	st.localWaiting = true
	st.cancelSync = cancelSync
	m.checkLockLocked(remotePath)
	m.mu.Unlock()

	ticker := time.NewTicker(5 * time.Second)
	defer ticker.Stop()

	for {
		select {
		case <-ctx.Done():
			m.cancelLocalWait(remotePath)
			return ctx.Err()

		case <-grantedCh:
			if ctx.Err() != nil {
				m.cancelLocalWait(remotePath)
				return ctx.Err()
			}
			slog.Debug("LAN sync lock acquired", "remote", remotePath)
			go m.heartbeatLoop(ctx, remotePath)
			return nil

		case <-ticker.C:
			m.broadcast(BroadcastMsg{
				RemotePath: remotePath,
				Action:     ActionIntent,
				Timestamp:  reqTime,
			})
			m.mu.Lock()
			m.checkLockLocked(remotePath)
			m.mu.Unlock()
		}
	}
}

func (m *Manager) cancelLocalWait(remotePath string) {
	remotePath = normalizeRemotePath(remotePath)
	m.mu.Lock()
	defer m.mu.Unlock()
	if st, ok := m.remoteLocks[remotePath]; ok {
		st.localWaiting = false
		st.cancelSync = nil
		if st.holder == m.hostname {
			st.holder = ""
			go m.broadcast(BroadcastMsg{
				RemotePath: remotePath,
				Action:     ActionFinished,
			})
		}
	}
}

func (m *Manager) ReleaseLock(remotePath string) {
	remotePath = normalizeRemotePath(remotePath)
	slog.Debug("Releasing LAN sync lock", "remote", remotePath)
	m.mu.Lock()
	st, ok := m.remoteLocks[remotePath]
	if ok && st.holder == m.hostname {
		st.cancelSync = nil
		st.holder = ""
	}
	m.mu.Unlock()

	m.broadcast(BroadcastMsg{
		RemotePath: remotePath,
		Action:     ActionFinished,
	})

	m.mu.Lock()
	m.checkLockLocked(remotePath)
	m.mu.Unlock()
}

func (m *Manager) heartbeatLoop(ctx context.Context, remotePath string) {
	ticker := time.NewTicker(5 * time.Second)
	defer ticker.Stop()
	for ctx.Err() == nil {
		m.mu.Lock()
		st := m.remoteLocks[remotePath]
		if st == nil || st.holder != m.hostname {
			m.mu.Unlock()
			return
		}
		st.lastHeartbeat = time.Now()
		m.mu.Unlock()

		m.broadcast(BroadcastMsg{RemotePath: remotePath, Action: ActionHeartbeat})
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
		}
	}
}

func (m *Manager) TriggerSync(remotePath string) {
	m.broadcast(BroadcastMsg{
		RemotePath: normalizeRemotePath(remotePath),
		Action:     ActionTrigger,
	})
}
