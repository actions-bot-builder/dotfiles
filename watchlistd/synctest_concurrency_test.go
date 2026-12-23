package watchlist

import (
	"context"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"testing/synctest"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

func TestAniListPacerUsesVirtualTime(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		const interval = time.Second
		pacer := newAniListPacer(interval)
		results := make(chan error, 2)
		for range 2 {
			go func() { results <- pacer.wait(context.Background()) }()
		}
		synctest.Wait()
		if len(results) != 1 {
			t.Fatalf("before the next slot, got %d completed waits; want 1", len(results))
		}
		if err := <-results; err != nil {
			t.Fatal(err)
		}

		time.Sleep(interval)
		synctest.Wait()
		if len(results) != 1 {
			t.Fatalf("after advancing one interval, got %d completed waits; want 1", len(results))
		}
		if err := <-results; err != nil {
			t.Fatal(err)
		}
	})
}

func TestLANRetryStopsAfterSupersedingRequestAtVirtualDeadline(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		service := NewLANService("")
		t.Cleanup(service.retryCancel)
		var actions []lanAction
		service.broadcastFn = func(message lanMessage) { actions = append(actions, message.Action) }
		service.reqSeq = 1
		go service.resendRequest(1, lanMessage{Action: lanActionStart}, time.Second)
		synctest.Wait()

		service.reqMu.Lock()
		service.reqSeq = 2
		service.reqMu.Unlock()
		time.Sleep(time.Second)
		synctest.Wait()
		if len(actions) != 0 {
			t.Fatalf("superseded command was retried: %v", actions)
		}
	})
}

func TestMpvDebounceUsesVirtualQuietAndMaximumDeadlines(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		const quiet = 750 * time.Millisecond
		debounce := omnitray.NewDebounce(quiet, 5*time.Second)
		defer debounce.Stop()

		debounce.Trigger(time.Now())
		synctest.Wait()
		time.Sleep(quiet - time.Millisecond)
		synctest.Wait()
		select {
		case <-debounce.C():
			t.Fatal("debounce fired before the quiet period")
		default:
		}

		time.Sleep(time.Millisecond)
		synctest.Wait()
		select {
		case <-debounce.C():
		default:
			t.Fatal("debounce did not fire at its deadline")
		}
	})
}

func TestWatchlistSSEHeartbeatUsesVirtualTime(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		root := t.TempDir()
		store, err := NewJSONLStore(root, "node-a")
		if err != nil {
			t.Fatal(err)
		}
		useTestStorageWithStore(t, root, store)
		SaveItem(MediaItem{ID: "tt9800090", Title: "SSE heartbeat"})

		previous := sseHeartbeatInterval
		sseHeartbeatInterval = 5 * time.Second
		t.Cleanup(func() { sseHeartbeatInterval = previous })
		requestCtx, disconnect := context.WithCancel(context.Background())
		writer := newSSEWriter()
		request := httptest.NewRequestWithContext(requestCtx, http.MethodGet, "/api/events", nil)
		done := make(chan struct{})
		go func() {
			serveWatchlistEvents(context.Background(), writer, request)
			close(done)
		}()
		synctest.Wait()
		if !strings.Contains(writer.String(), "event: state") {
			t.Fatal("stream did not send its initial state")
		}

		time.Sleep(sseHeartbeatInterval)
		synctest.Wait()
		if !strings.Contains(writer.String(), ": keep-alive") {
			t.Fatal("stream did not send a heartbeat at its virtual deadline")
		}
		disconnect()
		synctest.Wait()
		select {
		case <-done:
		default:
			t.Fatal("stream did not stop after the request was cancelled")
		}
	})
}

func TestTorrentIdleReaperUsesVirtualTime(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		service := newTorrentService(torrentServiceConfig{CacheBytes: 1 << 20})
		// Keep the heap-release branch out of this timer check; the test covers
		// the idle cutoff and marks the stream dropped before service shutdown.
		service.storage = newMemoryPieceStorage(2)
		service.storage.used.Add(1)
		stream := &torrentStream{hash: "idle", lastUsed: time.Now()}
		service.mu.Lock()
		service.streams[stream.hash] = stream
		service.mu.Unlock()
		t.Cleanup(func() {
			stream.mu.Lock()
			stream.dropped = true
			stream.mu.Unlock()
			service.Close()
		})

		service.reapIdle()
		if stream.purged {
			t.Fatal("stream was purged before the idle cutoff")
		}
		time.Sleep(torrentIdleTimeout)
		synctest.Wait()
		service.reapIdle()
		if !stream.purged {
			t.Fatal("stream was not purged at the idle cutoff")
		}
	})
}
