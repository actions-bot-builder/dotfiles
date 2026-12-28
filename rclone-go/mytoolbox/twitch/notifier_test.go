package twitch

import (
	"context"
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"reflect"
	"slices"
	"strings"
	"sync"
	"sync/atomic"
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

func TestRunningPollDoesNotReNotifySameStreamIDAfterOfflineGap(t *testing.T) {
	n := NewTestNotifier(testChannels("streamer1"))
	var notified []string
	n.OnNotification = func(_, _, _, channel, _ string) {
		notified = append(notified, channel)
	}

	n.SimulateStreamUpdate(map[string]Stream{
		"streamer1": {ID: "stream-1", UserName: "streamer1", Title: "First broadcast"},
	})
	n.SimulateStreamUpdate(map[string]Stream{})
	n.SimulateStreamUpdate(map[string]Stream{
		"streamer1": {ID: "stream-1", UserName: "streamer1", Title: "Same broadcast after transient offline"},
	})
	if !slices.Equal(notified, []string{"streamer1"}) {
		t.Fatalf("notified = %v, want same stream ID notified once", notified)
	}

	n.SimulateStreamUpdate(map[string]Stream{})
	n.SimulateStreamUpdate(map[string]Stream{
		"streamer1": {ID: "stream-2", UserName: "streamer1", Title: "Second broadcast"},
	})
	if !slices.Equal(notified, []string{"streamer1", "streamer1"}) {
		t.Fatalf("notified = %v, want a new stream ID to notify", notified)
	}
}

func TestCheckMissedStreamsNotifiesOnlyNotifyEnabledChannelsAndOpensVODURL(t *testing.T) {
	now := time.Date(2026, 12, 20, 18, 0, 0, 0, time.UTC)
	stateDir := t.TempDir()
	stateFile := filepath.Join(stateDir, "notified-streams.json")

	seed := map[string]channelNotifyHistory{
		"loud": {
			BaselineAt:      now.Add(-2 * time.Hour),
			NotifiedStreams: []string{"stream-old"},
		},
	}
	if err := saveNotifiedHistoryFile(stateFile, seed); err != nil {
		t.Fatal(err)
	}

	var userQueries []string
	var videoQueries []string
	var mu sync.Mutex
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch r.URL.Path {
		case "/streams":
			_ = json.NewEncoder(w).Encode(streamResponse{})
		case "/users":
			mu.Lock()
			userQueries = append(userQueries, r.URL.RawQuery)
			mu.Unlock()
			_ = json.NewEncoder(w).Encode(usersResponse{
				Data: []userData{{
					ID:              "1001",
					Login:           "loud",
					ProfileImageURL: "",
				}},
			})
		case "/videos":
			mu.Lock()
			videoQueries = append(videoQueries, r.URL.RawQuery)
			mu.Unlock()
			s1 := "stream-missed-2"
			s2 := "stream-missed-1"
			sOld := "stream-old"
			sPre := "stream-pre-baseline"
			_ = json.NewEncoder(w).Encode(videosResponse{
				Data: []videoData{
					{
						ID:        "202",
						StreamID:  &s1,
						UserLogin: "loud",
						Title:     "Second missed stream",
						URL:       "https://www.twitch.tv/videos/202",
						CreatedAt: now.Add(-30 * time.Minute).Format(time.RFC3339),
						Type:      "archive",
					},
					{
						ID:        "201",
						StreamID:  &s2,
						UserLogin: "loud",
						Title:     "First missed stream",
						URL:       "https://www.twitch.tv/videos/201",
						CreatedAt: now.Add(-90 * time.Minute).Format(time.RFC3339),
						Type:      "archive",
					},
					{
						ID:        "200",
						StreamID:  &sOld,
						UserLogin: "loud",
						Title:     "Already notified stream",
						URL:       "https://www.twitch.tv/videos/200",
						CreatedAt: now.Add(-100 * time.Minute).Format(time.RFC3339),
						Type:      "archive",
					},
					{
						ID:        "199",
						StreamID:  &sPre,
						UserLogin: "loud",
						Title:     "Pre-baseline stream",
						URL:       "https://www.twitch.tv/videos/199",
						CreatedAt: now.Add(-3 * time.Hour).Format(time.RFC3339),
						Type:      "archive",
					},
				},
			})
		default:
			http.NotFound(w, r)
		}
	}))
	defer srv.Close()

	cfg := &config.AppConfig{
		TwitchNotifier: config.TwitchNotifierConfig{
			ClientID: "cid",
			Channels: []config.TwitchChannel{
				{Name: "loud", Notify: true},
				{Name: "quiet", Notify: false},
			},
		},
	}
	n := NewTestNotifier(cfg.TwitchNotifier.Channels)
	n.cfg = cfg
	n.testMode = false
	n.apiBaseURL = srv.URL
	n.client = srv.Client()
	n.oauthClient = srv.Client()
	n.notifiedStateFile = stateFile
	n.avatarCacheDir = stateDir
	n.now = func() time.Time { return now }
	n.state.startupCheckDone = false
	n.state.notifyHistory, _, _ = loadNotifiedHistory(stateFile, notifyEnabledSet(cfg.TwitchNotifier.Channels))

	type pastNotice struct {
		body   string
		vodURL string
	}
	var notices []pastNotice
	n.OnPastNotification = func(_, body, _, _, vodURL, _ string) {
		notices = append(notices, pastNotice{body: body, vodURL: vodURL})
	}

	n.CheckStreams(context.Background())

	if len(notices) != 2 {
		t.Fatalf("got %d missed stream notices, want 2: %+v", len(notices), notices)
	}
	if notices[0].body != "First missed stream" || notices[0].vodURL != "https://www.twitch.tv/videos/201" {
		t.Errorf("first notice = %+v, want chronological oldest missed VOD", notices[0])
	}
	if notices[1].body != "Second missed stream" || notices[1].vodURL != "https://www.twitch.tv/videos/202" {
		t.Errorf("second notice = %+v, want newest missed VOD", notices[1])
	}

	mu.Lock()
	if len(userQueries) != 1 || strings.Contains(userQueries[0], "quiet") {
		t.Errorf("unexpected /users queries (must exclude notify:false): %v", userQueries)
	}
	if len(videoQueries) != 1 {
		t.Errorf("expected 1 /videos query, got %v", videoQueries)
	}
	mu.Unlock()

	// Subsequent polls in the same process must not re-query /videos.
	n.CheckStreams(context.Background())
	mu.Lock()
	if len(videoQueries) != 1 {
		t.Errorf("second poll re-queried /videos: %v", videoQueries)
	}
	mu.Unlock()

	// Persisted state must store only notify:true channels and include newly notified IDs.
	loaded, _, _ := loadNotifiedHistory(stateFile, map[string]bool{"loud": true, "quiet": true})
	if _, hasQuiet := loaded["quiet"]; hasQuiet {
		t.Fatal("notified-streams state must not store entries for notify:false channels")
	}
	if !slices.Equal(loaded["loud"].NotifiedStreams, []string{"stream-old", "stream-missed-1", "stream-missed-2"}) {
		t.Fatalf("persisted streams = %v", loaded["loud"].NotifiedStreams)
	}

	// A restarted process loading the same state file must not re-notify.
	restarted := NewTestNotifier(cfg.TwitchNotifier.Channels)
	restarted.cfg = cfg
	restarted.testMode = false
	restarted.apiBaseURL = srv.URL
	restarted.client = srv.Client()
	restarted.oauthClient = srv.Client()
	restarted.notifiedStateFile = stateFile
	restarted.avatarCacheDir = stateDir
	restarted.now = func() time.Time { return now.Add(time.Minute) }
	restarted.state.startupCheckDone = false
	restarted.state.notifyHistory, _, _ = loadNotifiedHistory(stateFile, notifyEnabledSet(cfg.TwitchNotifier.Channels))
	var replayed int
	restarted.OnPastNotification = func(_, _, _, _, _, _ string) { replayed++ }
	restarted.CheckStreams(context.Background())
	if replayed != 0 {
		t.Fatalf("restarted notifier replayed %d missed notifications", replayed)
	}
}

func TestCheckMissedStreamsSeedsBaselineWithoutSpammingOldVODsOnFirstRun(t *testing.T) {
	now := time.Date(2026, 12, 20, 18, 0, 0, 0, time.UTC)
	stateFile := filepath.Join(t.TempDir(), "notified-streams.json")

	var videoCalls atomic.Int32
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch r.URL.Path {
		case "/streams":
			_ = json.NewEncoder(w).Encode(streamResponse{})
		case "/videos":
			videoCalls.Add(1)
			_ = json.NewEncoder(w).Encode(videosResponse{})
		default:
			http.NotFound(w, r)
		}
	}))
	defer srv.Close()

	cfg := &config.AppConfig{
		TwitchNotifier: config.TwitchNotifierConfig{
			ClientID: "cid",
			Channels: []config.TwitchChannel{
				{Name: "loud", Notify: true},
				{Name: "quiet", Notify: false},
			},
		},
	}
	n := NewTestNotifier(cfg.TwitchNotifier.Channels)
	n.cfg = cfg
	n.testMode = false
	n.apiBaseURL = srv.URL
	n.client = srv.Client()
	n.oauthClient = srv.Client()
	n.notifiedStateFile = stateFile
	n.now = func() time.Time { return now }
	n.state.startupCheckDone = false

	var notified int
	n.OnPastNotification = func(_, _, _, _, _, _ string) { notified++ }
	n.CheckStreams(context.Background())

	if notified != 0 || videoCalls.Load() != 0 {
		t.Fatalf("first run without baseline notified=%d videoCalls=%d, want 0/0", notified, videoCalls.Load())
	}
	loaded, _, _ := loadNotifiedHistory(stateFile, map[string]bool{"loud": true, "quiet": true})
	if _, hasQuiet := loaded["quiet"]; hasQuiet {
		t.Fatal("first run stored state for notify:false channel")
	}
	if !loaded["loud"].BaselineAt.Equal(now) {
		t.Fatalf("baseline = %v, want %v", loaded["loud"].BaselineAt, now)
	}
}

func TestCheckStreamsStartupDoesNotReplayNotifiedLiveStreamAndNotifiesUnnotifiedLiveStream(t *testing.T) {
	now := time.Date(2026, 12, 20, 18, 0, 0, 0, time.UTC)
	stateFile := filepath.Join(t.TempDir(), "notified-streams.json")
	seed := map[string]channelNotifyHistory{
		"already": {BaselineAt: now.Add(-2 * time.Hour), NotifiedStreams: []string{"stream-already"}},
		"missed":  {BaselineAt: now.Add(-2 * time.Hour)},
	}
	if err := saveNotifiedHistoryFile(stateFile, seed); err != nil {
		t.Fatal(err)
	}

	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch r.URL.Path {
		case "/streams":
			_ = json.NewEncoder(w).Encode(streamResponse{
				Data: []streamData{
					{ID: "stream-already", UserLogin: "already", UserName: "Already", Title: "Old live"},
					{ID: "stream-missed", UserLogin: "missed", UserName: "Missed", Title: "Started while off"},
				},
			})
		case "/users":
			allUsers := map[string]userData{
				"already": {ID: "1", Login: "already"},
				"missed":  {ID: "2", Login: "missed"},
			}
			var resp usersResponse
			for _, login := range r.URL.Query()["login"] {
				if u, ok := allUsers[strings.ToLower(login)]; ok {
					resp.Data = append(resp.Data, u)
				}
			}
			_ = json.NewEncoder(w).Encode(resp)
		case "/videos":
			switch r.URL.Query().Get("user_id") {
			case "1":
				sAlready := "stream-already"
				_ = json.NewEncoder(w).Encode(videosResponse{
					Data: []videoData{{
						ID:        "300",
						StreamID:  &sAlready,
						Title:     "Old live",
						URL:       "https://www.twitch.tv/videos/300",
						CreatedAt: now.Add(-45 * time.Minute).Format(time.RFC3339),
						Type:      "archive",
					}},
				})
			case "2":
				// Twitch also lists the archive VOD while the stream is live.
				sMissed := "stream-missed"
				_ = json.NewEncoder(w).Encode(videosResponse{
					Data: []videoData{{
						ID:        "301",
						StreamID:  &sMissed,
						Title:     "Started while off",
						URL:       "https://www.twitch.tv/videos/301",
						CreatedAt: now.Add(-15 * time.Minute).Format(time.RFC3339),
						Type:      "archive",
					}},
				})
			default:
				_ = json.NewEncoder(w).Encode(videosResponse{})
			}
		default:
			http.NotFound(w, r)
		}
	}))
	defer srv.Close()

	cfg := &config.AppConfig{
		TwitchNotifier: config.TwitchNotifierConfig{
			ClientID: "cid",
			Channels: []config.TwitchChannel{
				{Name: "already", Notify: true},
				{Name: "missed", Notify: true},
			},
		},
	}
	n := NewTestNotifier(cfg.TwitchNotifier.Channels)
	n.cfg = cfg
	n.testMode = false
	n.apiBaseURL = srv.URL
	n.client = srv.Client()
	n.oauthClient = srv.Client()
	n.notifiedStateFile = stateFile
	n.avatarCacheDir = t.TempDir()
	n.now = func() time.Time { return now }
	n.state.startupCheckDone = false
	n.state.notifyHistory, _, _ = loadNotifiedHistory(stateFile, notifyEnabledSet(cfg.TwitchNotifier.Channels))

	var liveNotified []string
	var pastNotified []string
	n.OnNotification = func(_, _, _, channel, _ string) {
		liveNotified = append(liveNotified, channel)
	}
	n.OnPastNotification = func(_, _, _, channel, _, _ string) {
		pastNotified = append(pastNotified, channel)
	}

	n.CheckStreams(context.Background())

	if !slices.Equal(liveNotified, []string{"missed"}) {
		t.Fatalf("liveNotified = %v, want [missed] (must not replay already)", liveNotified)
	}
	if len(pastNotified) != 0 {
		t.Fatalf("pastNotified = %v, want none while stream is live", pastNotified)
	}
}

func TestCheckMissedStreamsPrunesDisabledChannelsFromPersistedState(t *testing.T) {
	stateFile := filepath.Join(t.TempDir(), "notified-streams.json")
	err := saveNotifiedHistoryFile(stateFile, map[string]channelNotifyHistory{
		"quiet": {BaselineAt: time.Now().UTC(), NotifiedStreams: []string{"old"}},
	})
	if err != nil {
		t.Fatal(err)
	}

	notifySet := notifyEnabledSet([]config.TwitchChannel{{Name: "quiet", Notify: false}})
	loaded, pruned, err := loadNotifiedHistory(stateFile, notifySet)
	if err != nil {
		t.Fatal(err)
	}
	if !pruned || len(loaded) != 0 {
		t.Fatalf("loadNotifiedHistory = (%v, %v), want empty + pruned", loaded, pruned)
	}
	if err := saveNotifiedHistoryFile(stateFile, loaded); err != nil {
		t.Fatal(err)
	}
	if _, statErr := os.Stat(stateFile); !os.IsNotExist(statErr) {
		t.Fatalf("expected state file to be removed when no notify:true channels remain, stat err = %v", statErr)
	}
}

func TestCheckMissedStreamsRetriesAfterTransientVideoError(t *testing.T) {
	now := time.Date(2026, 12, 20, 18, 0, 0, 0, time.UTC)
	stateFile := filepath.Join(t.TempDir(), "notified-streams.json")
	if err := saveNotifiedHistoryFile(stateFile, map[string]channelNotifyHistory{
		"loud": {BaselineAt: now.Add(-2 * time.Hour)},
	}); err != nil {
		t.Fatal(err)
	}

	var videoAttempt atomic.Int32
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch r.URL.Path {
		case "/streams":
			_ = json.NewEncoder(w).Encode(streamResponse{})
		case "/users":
			_ = json.NewEncoder(w).Encode(usersResponse{
				Data: []userData{{ID: "1001", Login: "loud"}},
			})
		case "/videos":
			if videoAttempt.Add(1) == 1 {
				w.WriteHeader(http.StatusServiceUnavailable)
				return
			}
			s1 := "stream-retry"
			_ = json.NewEncoder(w).Encode(videosResponse{
				Data: []videoData{{
					ID:        "401",
					StreamID:  &s1,
					Title:     "Recovered VOD",
					URL:       "https://www.twitch.tv/videos/401",
					CreatedAt: now.Add(-30 * time.Minute).Format(time.RFC3339),
					Type:      "archive",
				}},
			})
		default:
			http.NotFound(w, r)
		}
	}))
	defer srv.Close()

	cfg := &config.AppConfig{
		TwitchNotifier: config.TwitchNotifierConfig{
			ClientID: "cid",
			Channels: []config.TwitchChannel{{Name: "loud", Notify: true}},
		},
	}
	n := NewTestNotifier(cfg.TwitchNotifier.Channels)
	n.cfg = cfg
	n.testMode = false
	n.apiBaseURL = srv.URL
	n.client = srv.Client()
	n.oauthClient = srv.Client()
	n.notifiedStateFile = stateFile
	n.avatarCacheDir = t.TempDir()
	n.now = func() time.Time { return now }
	n.state.startupCheckDone = false
	n.state.notifyHistory, _, _ = loadNotifiedHistory(stateFile, notifyEnabledSet(cfg.TwitchNotifier.Channels))

	var gotURLs []string
	n.OnPastNotification = func(_, _, _, _, vodURL, _ string) {
		gotURLs = append(gotURLs, vodURL)
	}

	n.CheckStreams(context.Background())
	if len(gotURLs) != 0 {
		t.Fatalf("expected no notification on 503 failure, got %v", gotURLs)
	}

	n.CheckStreams(context.Background())
	if !slices.Equal(gotURLs, []string{"https://www.twitch.tv/videos/401"}) {
		t.Fatalf("gotURLs = %v, want retry to deliver VOD URL", gotURLs)
	}
}

func TestNotifiedHistoryMigratesLegacyRevisionAndIsIdempotent(t *testing.T) {
	now := time.Date(2026, 12, 20, 16, 0, 0, 0, time.UTC)
	for _, tc := range []struct {
		name  string
		extra string
	}{
		{name: "missing-revision"},
		{name: "revision-zero", extra: `"data_revision": 0,` + "\n  "},
	} {
		t.Run(tc.name, func(t *testing.T) {
			stateFile := filepath.Join(t.TempDir(), "notified-streams.json")
			legacy := "{\n  " + tc.extra + `"channels": {
    "loud": {
      "baseline_at": "2026-12-20T16:00:00Z",
      "notified_streams": ["stream-1"]
    }
  }
}`
			if err := os.WriteFile(stateFile, []byte(legacy), 0o600); err != nil {
				t.Fatal(err)
			}

			loaded, pruned, err := loadNotifiedHistory(stateFile, map[string]bool{"loud": true})
			if err != nil {
				t.Fatal(err)
			}
			if !pruned {
				t.Fatal("legacy revision must request a rewrite to stamp the current revision")
			}
			if !loaded["loud"].BaselineAt.Equal(now) || !slices.Equal(loaded["loud"].NotifiedStreams, []string{"stream-1"}) {
				t.Fatalf("loaded = %+v", loaded["loud"])
			}
			if err := saveNotifiedHistoryFile(stateFile, loaded); err != nil {
				t.Fatal(err)
			}

			var document map[string]json.RawMessage
			data, err := os.ReadFile(stateFile)
			if err != nil {
				t.Fatal(err)
			}
			if err := json.Unmarshal(data, &document); err != nil {
				t.Fatal(err)
			}
			if string(document["data_revision"]) != "1" {
				t.Fatalf("data_revision = %s, want 1", document["data_revision"])
			}

			reloaded, pruned, err := loadNotifiedHistory(stateFile, map[string]bool{"loud": true})
			if err != nil {
				t.Fatal(err)
			}
			if pruned {
				t.Fatal("current revision must not request another rewrite")
			}
			if !slices.Equal(reloaded["loud"].NotifiedStreams, []string{"stream-1"}) {
				t.Fatalf("reloaded = %+v", reloaded["loud"])
			}
			if err := saveNotifiedHistoryFile(stateFile, reloaded); err != nil {
				t.Fatal(err)
			}
			afterSecondSave, err := os.ReadFile(stateFile)
			if err != nil {
				t.Fatal(err)
			}
			if string(afterSecondSave) != string(data) {
				t.Fatalf("save is not idempotent:\nfirst:  %s\nsecond: %s", data, afterSecondSave)
			}
		})
	}
}

func TestNotifiedHistoryPreservesUnknownKeys(t *testing.T) {
	stateFile := filepath.Join(t.TempDir(), "notified-streams.json")
	original := `{
  "data_revision": 1,
  "future_top_level": {"keep": true},
  "channels": {
    "loud": {
      "baseline_at": "2026-12-20T16:00:00Z",
      "notified_streams": ["stream-old"],
      "future_channel_field": {"nested": [1, 2, 3]}
    }
  }
}`
	if err := os.WriteFile(stateFile, []byte(original), 0o600); err != nil {
		t.Fatal(err)
	}

	loaded, pruned, err := loadNotifiedHistory(stateFile, map[string]bool{"loud": true})
	if err != nil || pruned {
		t.Fatalf("loadNotifiedHistory = (%v, %v, %v), want loaded without rewrite", loaded, pruned, err)
	}
	loaded["loud"] = channelNotifyHistory{
		BaselineAt:      loaded["loud"].BaselineAt,
		NotifiedStreams: []string{"stream-old", "stream-new"},
	}
	if err := saveNotifiedHistoryFile(stateFile, loaded); err != nil {
		t.Fatal(err)
	}

	var got map[string]any
	data, err := os.ReadFile(stateFile)
	if err != nil {
		t.Fatal(err)
	}
	if err := json.Unmarshal(data, &got); err != nil {
		t.Fatal(err)
	}
	wantTop := map[string]any{"keep": true}
	if !reflect.DeepEqual(got["future_top_level"], wantTop) {
		t.Fatalf("future_top_level = %#v, want %#v", got["future_top_level"], wantTop)
	}
	channels, ok := got["channels"].(map[string]any)
	if !ok {
		t.Fatalf("channels = %#v", got["channels"])
	}
	loud, ok := channels["loud"].(map[string]any)
	if !ok {
		t.Fatalf("loud = %#v", channels["loud"])
	}
	wantNested := map[string]any{"nested": []any{float64(1), float64(2), float64(3)}}
	if !reflect.DeepEqual(loud["future_channel_field"], wantNested) {
		t.Fatalf("future_channel_field = %#v, want %#v", loud["future_channel_field"], wantNested)
	}
	if !reflect.DeepEqual(loud["notified_streams"], []any{"stream-old", "stream-new"}) {
		t.Fatalf("notified_streams = %#v", loud["notified_streams"])
	}

	if err := saveNotifiedHistoryFile(stateFile, map[string]channelNotifyHistory{}); err != nil {
		t.Fatal(err)
	}
	data, err = os.ReadFile(stateFile)
	if err != nil {
		t.Fatalf("file with unknown top-level keys must be retained, got %v", err)
	}
	got = nil
	if err := json.Unmarshal(data, &got); err != nil {
		t.Fatal(err)
	}
	if !reflect.DeepEqual(got["future_top_level"], wantTop) {
		t.Fatalf("empty channels lost future_top_level: %#v", got)
	}
	if len(got["channels"].(map[string]any)) != 0 {
		t.Fatalf("channels = %#v, want empty", got["channels"])
	}
}

func TestNotifiedHistoryRefusesHigherAndCorruptRevisions(t *testing.T) {
	const channelJSON = `"channels": {"loud": {"baseline_at": "2026-12-20T16:00:00Z", "notified_streams": ["stream-old"]}}`
	cases := []struct {
		name       string
		revision   string
		wantLoaded bool
	}{
		{name: "newer-revision", revision: `"data_revision": 2,`, wantLoaded: true},
		{name: "negative", revision: `"data_revision": -1,`, wantLoaded: true},
		{name: "fractional", revision: `"data_revision": 1.5,`, wantLoaded: true},
		{name: "boolean", revision: `"data_revision": true,`, wantLoaded: true},
		{name: "string", revision: `"data_revision": "1",`, wantLoaded: true},
		{name: "null", revision: `"data_revision": null,`, wantLoaded: true},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			stateFile := filepath.Join(t.TempDir(), "notified-streams.json")
			original := []byte("{" + tc.revision + "\n  " + channelJSON + "}")
			if err := os.WriteFile(stateFile, original, 0o600); err != nil {
				t.Fatal(err)
			}

			loaded, pruned, err := loadNotifiedHistory(stateFile, map[string]bool{"loud": true})
			if err == nil {
				t.Fatal("expected read-only error for unsupported revision")
			}
			if pruned {
				t.Fatal("unsupported revision must not request a rewrite")
			}
			if tc.wantLoaded && !slices.Equal(loaded["loud"].NotifiedStreams, []string{"stream-old"}) {
				t.Fatalf("known fields were not loaded safely: %+v", loaded)
			}
			if err := saveNotifiedHistoryFile(stateFile, map[string]channelNotifyHistory{
				"loud": {BaselineAt: time.Now().UTC(), NotifiedStreams: []string{"stream-new"}},
			}); err == nil {
				t.Fatal("expected save to refuse overwriting unsupported revision")
			}
			after, err := os.ReadFile(stateFile)
			if err != nil {
				t.Fatal(err)
			}
			if string(after) != string(original) {
				t.Fatalf("file was modified:\ngot:  %s\nwant: %s", after, original)
			}
		})
	}
}

func TestNotifiedHistoryPreservesMalformedJSONOnWrite(t *testing.T) {
	cases := []struct {
		name     string
		original string
	}{
		{name: "malformed-json", original: `{"data_revision": 1, "channels": {"loud":`},
		{name: "non-object-root", original: `[]`},
		{name: "invalid-channel-shape", original: `{"data_revision": 1, "channels": {"loud": "bad"}}`},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			stateFile := filepath.Join(t.TempDir(), "notified-streams.json")
			original := []byte(tc.original)
			if err := os.WriteFile(stateFile, original, 0o600); err != nil {
				t.Fatal(err)
			}
			if _, _, err := loadNotifiedHistory(stateFile, map[string]bool{"loud": true}); err == nil {
				t.Fatal("expected load error for malformed state")
			}
			if err := saveNotifiedHistoryFile(stateFile, map[string]channelNotifyHistory{
				"loud": {BaselineAt: time.Now().UTC(), NotifiedStreams: []string{"stream-new"}},
			}); err == nil {
				t.Fatal("expected save to refuse overwriting malformed state")
			}
			after, err := os.ReadFile(stateFile)
			if err != nil {
				t.Fatal(err)
			}
			if string(after) != string(original) {
				t.Fatalf("malformed file was modified:\ngot:  %s\nwant: %s", after, original)
			}
		})
	}
}
