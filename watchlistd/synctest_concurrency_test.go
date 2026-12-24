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
	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	lan "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	storagepkg "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	streaming "github.com/actions-bot-builder/dotfiles/watchlistd/streaming"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
)

func TestAniListPacerUsesVirtualTime(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		const interval = time.Second
		pacer := watchorder.NewAniListPacer(interval)
		results := make(chan error, 2)
		for range 2 {
			go func() { results <- pacer.Wait(context.Background()) }()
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
		service := lan.NewLANService("")
		t.Cleanup(service.RetryCancel)
		var actions []lan.LanAction
		service.BroadcastFn = func(message lan.LanMessage) { actions = append(actions, message.Action) }
		service.ReqSeq = 1
		go service.ResendRequest(1, lan.LanMessage{Action: lan.LanActionStart}, time.Second)
		synctest.Wait()

		service.ReqMu.Lock()
		service.ReqSeq = 2
		service.ReqMu.Unlock()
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
		store, err := storagepkg.NewJSONLStore(root, "node-a")
		if err != nil {
			t.Fatal(err)
		}
		useTestStorageWithStore(t, root, store)
		storagepkg.SaveItem(core.MediaItem{ID: "tt9800090", Title: "SSE heartbeat"})

		previous := app.SseHeartbeatInterval
		app.SseHeartbeatInterval = 5 * time.Second
		t.Cleanup(func() { app.SseHeartbeatInterval = previous })
		requestCtx, disconnect := context.WithCancel(context.Background())
		writer := newSSEWriter()
		request := httptest.NewRequestWithContext(requestCtx, http.MethodGet, "/api/events", nil)
		done := make(chan struct{})
		go func() {
			app.ServeWatchlistEvents(context.Background(), writer, request)
			close(done)
		}()
		synctest.Wait()
		if !strings.Contains(writer.String(), "event: state") {
			t.Fatal("stream did not send its initial state")
		}

		time.Sleep(app.SseHeartbeatInterval)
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
		service := streaming.NewTorrentService(streaming.TorrentServiceConfig{CacheBytes: 1 << 20})
		// Keep the heap-release branch out of this timer check; the test covers
		// the idle cutoff and marks the stream dropped before service shutdown.
		service.Storage = streaming.NewMemoryPieceStorage(2)
		service.Storage.Used.Add(1)
		stream := &streaming.TorrentStream{Hash: "idle", LastUsed: time.Now()}
		service.Mu.Lock()
		service.Streams[stream.Hash] = stream
		service.Mu.Unlock()
		t.Cleanup(func() {
			stream.Mu.Lock()
			stream.Dropped = true
			stream.Mu.Unlock()
			service.Close()
		})

		service.ReapIdle()
		if stream.Purged {
			t.Fatal("stream was purged before the idle cutoff")
		}
		time.Sleep(streaming.TorrentIdleTimeout)
		synctest.Wait()
		service.ReapIdle()
		if !stream.Purged {
			t.Fatal("stream was not purged at the idle cutoff")
		}
	})
}
