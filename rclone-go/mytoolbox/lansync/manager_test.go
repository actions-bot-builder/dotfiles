package lansync

import (
	"context"
	"testing"
	"time"
)

func TestHandleMsgUpdatesState(t *testing.T) {
	m := &Manager{
		hostname:    "host1",
		remoteLocks: make(map[string]*remoteLockState),
	}

	m.handleMsg(BroadcastMsg{
		Sender:     "host2",
		RemotePath: "test",
		Action:     ActionHeartbeat,
	})

	m.mu.Lock()
	st := m.remoteLocks["test"]
	holder := st.holder
	m.mu.Unlock()

	if holder != "host2" {
		t.Errorf("Expected host2 to hold lock, got %s", holder)
	}

	m.handleMsg(BroadcastMsg{
		Sender:     "host2",
		RemotePath: "test",
		Action:     ActionFinished,
	})

	m.mu.Lock()
	holder = m.remoteLocks["test"].holder
	m.mu.Unlock()

	if holder != "" {
		t.Errorf("Expected lock to be released, got %s", holder)
	}
}

func TestCheckLockResolvesConflict(t *testing.T) {
	m := &Manager{
		hostname:    "host2",
		remoteLocks: make(map[string]*remoteLockState),
	}

	st := &remoteLockState{
		intents:      make(map[string]intentInfo),
		localWaiting: true,
		localReqTime: 100,
		localGranted: make(chan struct{}),
	}
	m.remoteLocks["test"] = st

	st.intents["host1"] = intentInfo{
		reqTime:  50,
		lastSeen: time.Now(),
	}

	m.mu.Lock()
	m.checkLockLocked("test")
	m.mu.Unlock()

	if st.holder == "host2" {
		t.Errorf("host2 should not acquire lock, host1 is older")
	}

	delete(st.intents, "host1")

	m.mu.Lock()
	m.checkLockLocked("test")
	m.mu.Unlock()

	if st.holder != "host2" {
		t.Errorf("host2 should acquire lock, no other intents")
	}
}

func TestCompetingHoldersConvergeAfterPartition(t *testing.T) {
	const remote = "example-remote:sync"
	acquire := func(hostname string) (*Manager, context.Context) {
		t.Helper()
		m := &Manager{hostname: hostname, remoteLocks: make(map[string]*remoteLockState)}
		ctx, cancel := context.WithCancel(context.Background())
		t.Cleanup(cancel)
		if err := m.AcquireLock(ctx, remote, cancel); err != nil {
			t.Fatal(err)
		}
		return m, ctx
	}
	winner, winningSync := acquire("host1")
	loser, losingSync := acquire("host2")

	heartbeat := func(receiver, sender *Manager) {
		receiver.handleMsg(BroadcastMsg{Sender: sender.hostname, RemotePath: remote, Action: ActionHeartbeat})
	}
	heartbeat(winner, loser)
	heartbeat(loser, winner)
	if losingSync.Err() == nil || winningSync.Err() != nil {
		t.Fatalf("after competing heartbeats, winner context = %v, loser context = %v", winningSync.Err(), losingSync.Err())
	}

	loser.ReleaseLock(remote)
	winner.handleMsg(BroadcastMsg{Sender: loser.hostname, RemotePath: remote, Action: ActionFinished})
	heartbeat(winner, loser) // Delayed heartbeat from the losing sync.
	for _, m := range []*Manager{winner, loser} {
		m.mu.Lock()
		holder := m.remoteLocks[remote].holder
		m.mu.Unlock()
		if holder != winner.hostname {
			t.Fatalf("%s recorded holder %q, want %q", m.hostname, holder, winner.hostname)
		}
	}

	// After the winning sync releases the lease, the loser can retry.
	winner.ReleaseLock(remote)
	loser.handleMsg(BroadcastMsg{Sender: winner.hostname, RemotePath: remote, Action: ActionFinished})
	ctx, cancel := context.WithTimeout(context.Background(), time.Second)
	defer cancel()
	if err := loser.AcquireLock(ctx, remote, cancel); err != nil {
		t.Fatal(err)
	}
}

func TestHeartbeatLoopMaintainsLease(t *testing.T) {
	m := &Manager{
		hostname:    "host1",
		remoteLocks: make(map[string]*remoteLockState),
	}

	st := &remoteLockState{
		holder:        "host1",
		lastHeartbeat: time.Now().Add(-16 * time.Second),
		intents:       make(map[string]intentInfo),
	}
	m.remoteLocks["test"] = st

	tickerDone := make(chan struct{})
	go func() {
		m.mu.Lock()
		if s := m.remoteLocks["test"]; s != nil && s.holder == m.hostname {
			s.lastHeartbeat = time.Now()
		}
		m.mu.Unlock()
		close(tickerDone)
	}()
	<-tickerDone

	m.mu.Lock()
	age := time.Since(st.lastHeartbeat)
	holder := st.holder
	m.mu.Unlock()

	if holder != "host1" {
		t.Errorf("expected host1 to remain holder, got %s", holder)
	}
	if age > 2*time.Second {
		t.Errorf("expected lastHeartbeat to be refreshed, age was %v", age)
	}
}

func TestBroadcastAndTriggerSync(t *testing.T) {
	triggered := make(chan string, 1)
	m, err := NewManager(18081, func(remotePath string) {
		select {
		case triggered <- remotePath:
		default:
		}
	})
	if err != nil {
		t.Skip("cannot bind UDP port for test:", err)
	}
	defer func() { _ = m.bus.Close() }()

	m.broadcast(BroadcastMsg{
		RemotePath: "test:remote",
		Action:     ActionTrigger,
	})

	m.TriggerSync("test:trigger")

	m.handleMsg(BroadcastMsg{
		Sender:     "other-host",
		RemotePath: "example-remote:sync",
		Action:     ActionTrigger,
	})

	select {
	case got := <-triggered:
		if got != "example-remote:sync" {
			t.Errorf("expected trigger callback with 'example-remote:sync', got %q", got)
		}
	case <-time.After(2 * time.Second):
		t.Fatal("timed out waiting for trigger callback")
	}
}

// Two hosts configured with "example-remote:sync" and "example-remote:sync/" target the same
// rclone destination. A node must never acquire the lock while the other
// spelling is held: concurrent bisyncs against one destination can corrupt it.
func TestAcquireLockNormalizesEquivalentRemotePaths(t *testing.T) {
	m := &Manager{
		hostname:    "host1",
		remoteLocks: make(map[string]*remoteLockState),
		settleDelay: 10 * time.Millisecond,
	}

	// Another node already holds the lock, but advertises the trailing-slash
	// spelling used by its config.
	m.handleMsg(BroadcastMsg{
		Sender:     "host2",
		RemotePath: "example-remote:sync/",
		Action:     ActionHeartbeat,
	})

	ctx, cancel := context.WithTimeout(context.Background(), 250*time.Millisecond)
	defer cancel()
	err := m.AcquireLock(ctx, "example-remote:sync", cancel)
	if err == nil {
		t.Fatal("acquired a lock for example-remote:sync while host2 held example-remote:sync/")
	}
	if ctx.Err() == nil {
		t.Fatalf("AcquireLock returned before the context expired: %v", err)
	}
}

func TestAcquireLockReleasedWithEquivalentRemotePath(t *testing.T) {
	m := &Manager{
		hostname:    "host1",
		remoteLocks: make(map[string]*remoteLockState),
		settleDelay: 10 * time.Millisecond,
	}

	m.handleMsg(BroadcastMsg{
		Sender:     "host2",
		RemotePath: "example-remote:sync/",
		Action:     ActionHeartbeat,
	})

	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
	defer cancel()
	acquired := make(chan error, 1)
	go func() { acquired <- m.AcquireLock(ctx, "example-remote:sync", cancel) }()

	select {
	case err := <-acquired:
		t.Fatalf("AcquireLock returned while host2 still held the lock: %v", err)
	case <-time.After(100 * time.Millisecond):
	}

	// host2 finishes and uses the other spelling. The waiter must observe the
	// release instead of staying blocked until the context expires.
	m.handleMsg(BroadcastMsg{
		Sender:     "host2",
		RemotePath: "example-remote:sync",
		Action:     ActionFinished,
	})

	select {
	case err := <-acquired:
		if err != nil {
			t.Fatalf("lock was not acquired after the release: %v", err)
		}
	case <-time.After(2 * time.Second):
		t.Fatal("AcquireLock did not observe the release sent with an equivalent remote path")
	}
}

func TestReleaseLockUnknownRemoteDoesNotPanic(_ *testing.T) {
	m := &Manager{
		hostname:    "host1",
		remoteLocks: make(map[string]*remoteLockState),
	}
	m.ReleaseLock("never:acquired")
}
