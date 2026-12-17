package twitch

import (
	"context"
	"encoding/json"
	"fmt"
	"net/http"
	"os"
	"path/filepath"
	"slices"
	"sync"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
)

// testChannels opts every channel into notifications; tests that exercise the
// notify flag construct config.TwitchChannel values explicitly.
func testChannels(names ...string) []config.TwitchChannel {
	channels := make([]config.TwitchChannel, len(names))
	for i, name := range names {
		channels[i] = config.TwitchChannel{Name: name, Notify: true}
	}
	return channels
}

func TestAtomicCheckGuard(t *testing.T) {
	n := NewTestNotifier(testChannels("ch1"))
	n.CheckStreams(context.Background())
	if n.isChecking.Load() {
		t.Error("isChecking should be false after check completes")
	}
}

// TestRunChecksImmediatelyAtStartup locks in the startup behavior: the first
// check must not wait for the polling interval.
func TestRunChecksImmediatelyAtStartup(t *testing.T) {
	n := NewTestNotifier(testChannels("ch1"))
	n.markerFile = filepath.Join(t.TempDir(), "twitch_notifier")
	if err := os.WriteFile(n.markerFile, []byte{}, 0o644); err != nil {
		t.Fatal(err)
	}

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	go n.Run(ctx)

	deadline := time.Now().Add(2 * time.Second)
	for n.CurrentStatus() != notifierStatusOK {
		if time.Now().After(deadline) {
			t.Fatalf("startup check did not complete immediately; status=%q", n.CurrentStatus())
		}
		time.Sleep(5 * time.Millisecond)
	}
}

func TestNotificationFiredOnNewLive(t *testing.T) {
	n := NewTestNotifier(testChannels("streamer1"))
	var notified bool
	var mu sync.Mutex
	n.OnNotification = func(_, _, _, _, _ string) {
		mu.Lock()
		notified = true
		mu.Unlock()
	}

	n.SimulateStreamUpdate(map[string]Stream{
		"streamer1": {UserName: "streamer1", Title: "Test Stream"},
	})

	mu.Lock()
	defer mu.Unlock()
	if !notified {
		t.Error("expected notification to fire when streamer goes live")
	}
}

// TestFirstCheckSeedsStateWithoutNotifying covers a process restart: the
// startup check must populate the widget/menu state but never replay
// notifications for channels that are already live. A later transition still
// notifies.
func TestFirstCheckSeedsStateWithoutNotifying(t *testing.T) {
	n := NewTestNotifier(testChannels("already", "later"))
	n.mu.Lock()
	n.state.startupCheckDone = false
	n.mu.Unlock()

	var notified []string
	var mu sync.Mutex
	n.OnNotification = func(_, _, _, channel, _ string) {
		mu.Lock()
		notified = append(notified, channel)
		mu.Unlock()
	}

	n.SimulateStreamUpdate(map[string]Stream{
		"already": {UserName: "already", Title: "Was live before restart"},
	})

	mu.Lock()
	if len(notified) != 0 {
		t.Errorf("startup check must not notify, got %v", notified)
	}
	mu.Unlock()
	if _, ok := n.LiveStreams()["already"]; !ok {
		t.Error("startup check must still seed the live streams snapshot")
	}

	n.SimulateStreamUpdate(map[string]Stream{
		"already": {UserName: "already", Title: "Was live before restart"},
		"later":   {UserName: "later", Title: "Went live later"},
	})

	mu.Lock()
	defer mu.Unlock()
	if !slices.Equal(notified, []string{"later"}) {
		t.Errorf("expected only the later transition to notify, got %v", notified)
	}
}

func TestNotificationHonoursPerChannelNotifyFlag(t *testing.T) {
	n := NewTestNotifier([]config.TwitchChannel{
		{Name: "loud", Notify: true},
		{Name: "quiet"},
	})

	var notified []string
	var mu sync.Mutex
	n.OnNotification = func(_, _, _, channel, _ string) {
		mu.Lock()
		notified = append(notified, channel)
		mu.Unlock()
	}

	n.SimulateStreamUpdate(map[string]Stream{
		"loud":  {UserName: "loud", Title: "Loud stream"},
		"quiet": {UserName: "quiet", Title: "Quiet stream"},
	})

	mu.Lock()
	defer mu.Unlock()
	if !slices.Equal(notified, []string{"loud"}) {
		t.Errorf("expected only the notify-enabled channel to notify, got %v", notified)
	}
	if _, ok := n.LiveStreams()["quiet"]; !ok {
		t.Error("a quiet channel must still appear in the live streams snapshot")
	}
}

func TestNotificationNotFiredWhenAlreadyLive(t *testing.T) {
	n := NewTestNotifier(testChannels("streamer1"))
	n.mu.Lock()
	n.state.channelStatus["streamer1"] = true
	n.mu.Unlock()

	var notified bool
	var mu sync.Mutex
	n.OnNotification = func(_, _, _, _, _ string) {
		mu.Lock()
		notified = true
		mu.Unlock()
	}

	n.SimulateStreamUpdate(map[string]Stream{
		"streamer1": {UserName: "streamer1", Title: "Test Stream"},
	})

	mu.Lock()
	defer mu.Unlock()
	if notified {
		t.Error("expected no notification when already live")
	}
}

func TestRefireAfterOffline(t *testing.T) {
	n := NewTestNotifier(testChannels("streamer1"))
	notifyCount := 0
	var mu sync.Mutex
	n.OnNotification = func(_, _, _, _, _ string) {
		mu.Lock()
		notifyCount++
		mu.Unlock()
	}

	n.SimulateStreamUpdate(map[string]Stream{
		"streamer1": {UserName: "streamer1", Title: "Stream 1"},
	})

	n.SimulateStreamUpdate(map[string]Stream{})

	n.SimulateStreamUpdate(map[string]Stream{
		"streamer1": {UserName: "streamer1", Title: "Stream 2"},
	})

	mu.Lock()
	defer mu.Unlock()
	if notifyCount != 2 {
		t.Errorf("expected 2 notifications (live→offline→live), got %d", notifyCount)
	}
}

func TestMultipleCycles(t *testing.T) {
	n := NewTestNotifier(testChannels("ch1", "ch2"))
	notifyCount := 0
	var mu sync.Mutex
	n.OnNotification = func(_, _, _, _, _ string) {
		mu.Lock()
		notifyCount++
		mu.Unlock()
	}

	n.SimulateStreamUpdate(map[string]Stream{
		"ch1": {UserName: "ch1", Title: "Hello"},
	})

	n.SimulateStreamUpdate(map[string]Stream{
		"ch1": {UserName: "ch1", Title: "Hello"},
		"ch2": {UserName: "ch2", Title: "World"},
	})

	mu.Lock()
	defer mu.Unlock()
	if notifyCount != 2 {
		t.Errorf("expected 2 notifications total, got %d", notifyCount)
	}
}

func TestUserLoginMatching(t *testing.T) {
	n := NewTestNotifier(testChannels("StreamerMixed"))
	var notifiedChannel string
	var mu sync.Mutex
	n.OnNotification = func(_, _, _, channel, _ string) {
		mu.Lock()
		notifiedChannel = channel
		mu.Unlock()
	}

	// API returns user_login as lowercase
	n.SimulateStreamUpdate(map[string]Stream{
		"streamermixed": {UserName: "StreamerMixed", Title: "Test"},
	})

	mu.Lock()
	defer mu.Unlock()
	if notifiedChannel != "StreamerMixed" {
		t.Errorf("expected channel 'StreamerMixed', got %q", notifiedChannel)
	}
}

func TestToggleDisablesAndClears(t *testing.T) {
	n := NewTestNotifier(testChannels("ch1"))
	n.Toggle(context.Background())
	if !n.Enabled() {
		t.Fatal("expected enabled after toggle")
	}

	n.mu.Lock()
	n.state.liveStreams["ch1"] = Stream{UserName: "ch1", Title: "Test"}
	n.mu.Unlock()

	n.Toggle(context.Background())
	if n.Enabled() {
		t.Fatal("expected disabled after second toggle")
	}

	streams := n.LiveStreams()
	if len(streams) != 0 {
		t.Errorf("expected streams cleared after disable, got %d", len(streams))
	}
}

func TestLiveStreamsReturnsSnapshot(t *testing.T) {
	n := NewTestNotifier(testChannels("ch1"))
	n.mu.Lock()
	n.state.liveStreams["ch1"] = Stream{UserName: "ch1", Title: "Test"}
	n.mu.Unlock()

	streams := n.LiveStreams()
	if len(streams) != 1 {
		t.Errorf("expected 1 live stream, got %d", len(streams))
	}
	if streams["ch1"].Title != "Test" {
		t.Errorf("expected title 'Test', got %q", streams["ch1"].Title)
	}

	delete(streams, "ch1")
	n.mu.RLock()
	if len(n.state.liveStreams) != 1 {
		t.Error("mutating returned map should not affect internal state")
	}
	n.mu.RUnlock()
}

// TestNotifierEmitStatusNeverOverflowsAndStoresLatestState verifies that
// rapid-fire emitStatus calls never overflow the channel and always store the
// last status so the consumer can read it via CurrentStatus().
func TestNotifierEmitStatusNeverOverflowsAndStoresLatestState(t *testing.T) {
	n := NewTestNotifier(testChannels("ch1"))

	var wg sync.WaitGroup
	for i := 0; i < 50; i++ {
		wg.Add(1)
		go func() {
			defer wg.Done()
			n.emitStatus(notifierStatusNetworkError, nil)
		}()
	}
	wg.Wait()
	n.emitStatus(notifierStatusOK, nil)

	select {
	case <-n.StatusCh:
	default:
		t.Fatal("expected a pending ping in StatusCh after emitStatus")
	}

	if got := n.CurrentStatus(); got != notifierStatusOK {
		t.Errorf("expected latest status 'OK', got %q", got)
	}

	select {
	case <-n.StatusCh:
		t.Fatal("StatusCh should be empty after draining the single ping")
	default:
	}
}

// TestProcessStreamResponseRemovesOfflineStreams verifies that a channel that
// was live but is no longer in the API response is removed from liveStreams.
func TestProcessStreamResponseRemovesOfflineStreams(t *testing.T) {
	n := NewTestNotifier(testChannels("ch1", "ch2"))

	n.SimulateStreamUpdate(map[string]Stream{
		"ch1": {UserName: "ch1", Title: "Playing"},
	})
	if _, ok := n.LiveStreams()["ch1"]; !ok {
		t.Fatal("expected ch1 to be live")
	}

	n.SimulateStreamUpdate(map[string]Stream{})

	if streams := n.LiveStreams(); len(streams) != 0 {
		t.Errorf("expected liveStreams empty after ch1 goes offline, got %v", streams)
	}
}

// TestSelfHealRateLimitedToFiveMinutes verifies that a second self-heal attempt
// within 5 minutes of the first is skipped.
func TestSelfHealRateLimitedToFiveMinutes(t *testing.T) {
	n := NewTestNotifier(testChannels("ch1"))

	past := time.Now().UTC().Add(-10 * time.Minute)
	n.mu.Lock()
	n.state.lastOKTime = &past
	n.mu.Unlock()

	ctx := context.Background()

	n.onSelfHealTimeout(ctx)
	n.mu.RLock()
	firstHeal := n.state.lastSelfHealAttempt
	n.mu.RUnlock()
	if firstHeal == nil {
		t.Fatal("expected lastSelfHealAttempt to be set after first self-heal")
	}

	n.onSelfHealTimeout(ctx)
	n.mu.RLock()
	secondHeal := n.state.lastSelfHealAttempt
	n.mu.RUnlock()
	if !secondHeal.Equal(*firstHeal) {
		t.Errorf("lastSelfHealAttempt must not advance on rate-limited call: first=%v, second=%v", firstHeal, secondHeal)
	}
}

// TestNotificationNotFiredOnOfflineToOffline verifies no notification fires when
// a channel stays offline across two consecutive updates.
func TestNotificationNotFiredOnOfflineToOffline(t *testing.T) {
	n := NewTestNotifier(testChannels("ch1"))
	var notified bool
	var mu sync.Mutex
	n.OnNotification = func(_, _, _, _, _ string) {
		mu.Lock()
		notified = true
		mu.Unlock()
	}

	n.SimulateStreamUpdate(map[string]Stream{}) // offline
	n.SimulateStreamUpdate(map[string]Stream{}) // still offline

	mu.Lock()
	defer mu.Unlock()
	if notified {
		t.Error("must not fire notification when channel stays offline")
	}
}

// blockingTransport is an http.RoundTripper that blocks until unblockCh is
// closed or the request context is cancelled.
type blockingTransport struct {
	unblockCh <-chan struct{}
}

func (b *blockingTransport) RoundTrip(req *http.Request) (*http.Response, error) {
	select {
	case <-b.unblockCh:
		return nil, fmt.Errorf("test: unblocked")
	case <-req.Context().Done():
		return nil, req.Context().Err()
	}
}

// newBlockingNotifier creates a Notifier whose HTTP client blocks until
// unblockCh is closed. This lets tests observe intermediate state (e.g.
// Initializing) before CheckStreams receives a response.
func newBlockingNotifier(t *testing.T, unblockCh <-chan struct{}) *Notifier {
	t.Helper()

	now := time.Now().UTC()
	channelStatus := map[string]bool{"ch1": false}

	blockingClient := &http.Client{Transport: &blockingTransport{unblockCh: unblockCh}}

	n := &Notifier{
		avatarCacheDir:  t.TempDir(),
		persistenceFile: filepath.Join(t.TempDir(), "twitch_live.json"),
		client:          blockingClient,
		// oauthClient set directly so ensureOAuthClient returns it without a
		// token-endpoint call, but all subsequent Helix API requests still
		// block via the same transport.
		oauthClient: blockingClient,
		cfg: &config.AppConfig{
			TwitchNotifier: config.TwitchNotifierConfig{
				ClientID: "test_id",
				Channels: []config.TwitchChannel{{Name: "ch1", Notify: true}},
			},
		},
		channels: []config.TwitchChannel{{Name: "ch1", Notify: true}},
		state: notifierState{
			lastOKTime:    &now,
			channelStatus: channelStatus,
			liveStreams:   make(map[string]Stream),
		},
		testMode:       false, // force real CheckStreams path so it actually calls Do()
		retryBaseDelay: time.Millisecond,
	}
	n.markerFile = filepath.Join(t.TempDir(), "twitch_test_marker")
	n.StatusCh = make(chan struct{}, 1)
	n.ensurePoller()
	return n
}

// TestNotifierToggleEnableEmitsInitializingBeforeCheckResult mirrors the
// scraper regression test for the Twitch notifier: Toggle(enable) must emit
// notifierStatusInitializing on StatusCh before the Helix API response arrives,
// matching the behaviour of Notifier.Run. Without this the plugin state stays
// at "Disabled" until the full check completes, making the menu appear out of
// date immediately after the user enables the notifier.
func TestNotifierToggleEnableEmitsInitializingBeforeCheckResult(t *testing.T) {
	t.Parallel()

	unblock := make(chan struct{})
	n := newBlockingNotifier(t, unblock)

	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()

	go n.Toggle(ctx)

	select {
	case <-n.StatusCh:
	case <-ctx.Done():
		t.Fatal("timed out: no status emitted before CheckStreams made its HTTP call; Toggle must emit Initializing upfront")
	}

	firstStatus := n.CurrentStatus()
	if firstStatus != notifierStatusInitializing {
		t.Errorf("expected first status to be %q, got %q", notifierStatusInitializing, firstStatus)
	}

	close(unblock)

	select {
	case <-n.StatusCh:
	case <-ctx.Done():
	}

	_ = os.Remove(n.markerFile)
}

func TestSimulatedStreamCarriesLoginAvatarAndCategory(t *testing.T) {
	n := NewTestNotifier(testChannels("ch1"))
	n.SimulateStreamUpdate(map[string]Stream{
		"ch1": {UserName: "Ch1", Title: "Test", Category: "Just Chatting"},
	})

	stream := n.LiveStreams()["ch1"]
	if stream.UserLogin != "ch1" {
		t.Errorf("expected the login to be exported, got %q", stream.UserLogin)
	}
	if stream.AvatarURL == "" {
		t.Error("expected the profile image URL to be exported for the widget")
	}
	if stream.Category != "Just Chatting" {
		t.Errorf("expected the category to be exported, got %q", stream.Category)
	}
}

// TestStreamDataDecodesGameNameAsCategory locks in the Helix wire contract:
// /helix/streams returns the category under "game_name", not "category".
func TestStreamDataDecodesGameNameAsCategory(t *testing.T) {
	var body streamResponse
	payload := []byte(`{"data":[{"user_login":"ch1","user_name":"Ch1","title":"Live","game_name":"Just Chatting"}]}`)
	if err := json.Unmarshal(payload, &body); err != nil {
		t.Fatalf("failed to decode streams response: %v", err)
	}
	if len(body.Data) != 1 {
		t.Fatalf("expected 1 stream, got %d", len(body.Data))
	}
	if body.Data[0].Category != "Just Chatting" {
		t.Errorf("expected game_name to decode into Category, got %q", body.Data[0].Category)
	}
}
