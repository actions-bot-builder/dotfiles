package hackernews

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"testing/synctest"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

// isolateTestEnvironment keeps tests off the real desktop: every XDG path,
// temporary directory, and display variable points at a throwaway tree.
func isolateTestEnvironment(t *testing.T) string {
	t.Helper()
	root := t.TempDir()
	for _, name := range []string{"home", "config", "cache", "data", "state", "tmp"} {
		if err := os.MkdirAll(filepath.Join(root, name), 0o700); err != nil {
			t.Fatal(err)
		}
	}
	t.Setenv("HOME", filepath.Join(root, "home"))
	t.Setenv("XDG_CONFIG_HOME", filepath.Join(root, "config"))
	t.Setenv("XDG_CACHE_HOME", filepath.Join(root, "cache"))
	t.Setenv("XDG_DATA_HOME", filepath.Join(root, "data"))
	t.Setenv("XDG_STATE_HOME", filepath.Join(root, "state"))
	t.Setenv("TMPDIR", filepath.Join(root, "tmp"))
	t.Setenv("DOTFILES_SYNC_REPO", "")
	t.Setenv("DISPLAY", "")
	t.Setenv("WAYLAND_DISPLAY", "")
	t.Setenv("QT_QPA_PLATFORM", "offscreen")
	return root
}

type testPluginHarness struct {
	plugin *Plugin
	now    time.Time

	mu                sync.Mutex
	notificationCalls int
	onOpenCallbacks   []func()
	openPaths         []string
	releaseCalls      int
	notificationErr   error
	openErr           error
	onNotification    func(context.Context)
}

func newTestHarness(t *testing.T, now time.Time) *testPluginHarness {
	t.Helper()
	isolateTestEnvironment(t)
	h := &testPluginHarness{now: now}
	p := &Plugin{
		cfg:        &config.AppConfig{HackerNews: config.HackerNewsConfig{Enabled: true}},
		client:     NewClient(nil),
		statePath:  filepath.Join(t.TempDir(), "hackernews", digestStateFilename),
		digestPath: filepath.Join(t.TempDir(), "hackernews", digestHTMLFilename),
		now: func() time.Time {
			h.mu.Lock()
			defer h.mu.Unlock()
			return h.now
		},
		releaseMemory: func() {
			h.mu.Lock()
			h.releaseCalls++
			h.mu.Unlock()
		},
	}
	p.fetchStoryDetails = func(context.Context, []int) ([]Story, error) { return nil, nil }
	p.startDigestNotification = func(ctx context.Context, onOpen func()) error {
		h.mu.Lock()
		h.notificationCalls++
		h.onOpenCallbacks = append(h.onOpenCallbacks, onOpen)
		onNotify := h.onNotification
		err := h.notificationErr
		h.mu.Unlock()
		if onNotify != nil {
			onNotify(ctx)
		}
		return err
	}
	p.openDigestFile = func(path string) error {
		h.mu.Lock()
		defer h.mu.Unlock()
		h.openPaths = append(h.openPaths, path)
		return h.openErr
	}
	p.state = DigestState{Stories: make(map[int]Story)}
	h.plugin = p
	return h
}

func newSynctestHarness(t *testing.T) *testPluginHarness {
	t.Helper()
	h := newTestHarness(t, time.Time{})
	// Shift off the half hour so 30-minute fetches do not race the 08:00 digest.
	h.plugin.now = func() time.Time {
		return time.Now().UTC().Add(37 * time.Minute)
	}
	return h
}

func (h *testPluginHarness) setNow(now time.Time) {
	h.mu.Lock()
	h.now = now
	h.mu.Unlock()
}

func (h *testPluginHarness) notificationCount() int {
	h.mu.Lock()
	defer h.mu.Unlock()
	return h.notificationCalls
}

func (h *testPluginHarness) openedFiles() []string {
	h.mu.Lock()
	defer h.mu.Unlock()
	return append([]string(nil), h.openPaths...)
}

func (h *testPluginHarness) clickOpen(t *testing.T, index int) {
	t.Helper()
	h.mu.Lock()
	if index >= len(h.onOpenCallbacks) {
		h.mu.Unlock()
		t.Fatalf("notification %d has no Open callback", index)
	}
	callback := h.onOpenCallbacks[index]
	h.mu.Unlock()
	if callback == nil {
		t.Fatal("notification Open callback is nil")
	}
	callback()
}

func (h *testPluginHarness) releases() int {
	h.mu.Lock()
	defer h.mu.Unlock()
	return h.releaseCalls
}

func TestDigestCatchesUpAtStartupNotifiesAndOpensLinkedDigest(t *testing.T) {
	// Waking or starting at 11:00 must still show today's 08:00 digest-ready notification.
	now := time.Date(2026, 12, 28, 11, 0, 0, 0, time.Local)
	h := newTestHarness(t, now)
	p := h.plugin
	p.state = DigestState{
		LastDigestAt: time.Date(2026, 12, 27, 8, 0, 0, 0, time.Local),
		Stories: map[int]Story{
			1: {ID: 1, Title: "Too old", Count: 999, SeenAt: now.Add(-25 * time.Hour)},
			2: {ID: 2, Title: "Big story", URL: "https://example.com/big-story", Count: 5, SeenAt: now.Add(-2 * time.Hour)},
			3: {ID: 3, Title: "Small story", Count: 1, SeenAt: now.Add(-23 * time.Hour)},
			4: {ID: 4, Title: "", Count: 1000, SeenAt: now.Add(-time.Hour)},
		},
	}

	p.runDigestIfDue(context.Background(), now)

	if got := h.notificationCount(); got != 1 {
		t.Fatalf("notification calls = %d, want 1", got)
	}
	if got := len(h.openedFiles()); got != 0 {
		t.Fatalf("digest opened automatically %d time(s), want 0", got)
	}
	if _, err := os.Stat(p.digestPath); !os.IsNotExist(err) {
		t.Fatalf("digest file exists before Open was clicked: %v", err)
	}
	if got := h.releases(); got != 1 {
		t.Fatalf("release calls = %d, want 1", got)
	}
	if len(p.state.Stories) != 0 {
		t.Fatalf("stories after digest = %d, want 0", len(p.state.Stories))
	}
	if !p.state.LastDigestAt.Equal(now) {
		t.Fatalf("LastDigestAt = %v, want %v", p.state.LastDigestAt, now)
	}

	persisted, _, err := loadDigestState(p.statePath)
	if err != nil {
		t.Fatal(err)
	}
	if len(persisted.Stories) != 0 {
		t.Fatalf("persisted stories after digest = %d, want 0", len(persisted.Stories))
	}
	if !persisted.LastDigestAt.Equal(now) {
		t.Fatalf("persisted LastDigestAt = %v, want %v", persisted.LastDigestAt, now)
	}

	p.runDigestIfDue(context.Background(), now)
	if got := h.notificationCount(); got != 1 {
		t.Fatalf("digest repeated after completion: notification calls = %d", got)
	}

	h.clickOpen(t, 0)
	opened := h.openedFiles()
	if len(opened) != 1 || opened[0] != p.digestPath {
		t.Fatalf("opened files = %v, want [%s]", opened, p.digestPath)
	}
	data, err := os.ReadFile(p.digestPath)
	if err != nil {
		t.Fatal(err)
	}
	html := string(data)
	if !strings.Contains(html, `<a href="https://news.ycombinator.com/item?id=2"`) || !strings.Contains(html, ">Big story</a>") {
		t.Fatalf("digest HTML missing comments link for story 2:\n%s", html)
	}
	if strings.Contains(html, "https://example.com") {
		t.Fatalf("digest HTML used stored external story URL:\n%s", html)
	}
	if !strings.Contains(html, `href="https://news.ycombinator.com/item?id=3"`) || !strings.Contains(html, ">Small story</a>") {
		t.Fatalf("digest HTML missing comments link for story 3:\n%s", html)
	}
	if strings.Index(html, "Big story") > strings.Index(html, "Small story") {
		t.Fatalf("digest is not sorted by count:\n%s", html)
	}
	if strings.Contains(html, "Too old") || strings.Contains(html, "×") {
		t.Fatalf("digest included an old story or occurrence count:\n%s", html)
	}
	if strings.Contains(html, "item?id=4") {
		t.Fatalf("digest included a blank-title story:\n%s", html)
	}
	if !strings.Contains(html, "2h ago") || !strings.Contains(html, "23h ago") {
		t.Fatalf("digest missing relative publication times:\n%s", html)
	}
}

func TestDigestFetchesMissingStoryDetailsAndUsesCounts(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.Local)
	h := newTestHarness(t, now)
	p := h.plugin
	var requested []int
	p.fetchStoryDetails = func(_ context.Context, ids []int) ([]Story, error) {
		requested = append(requested, ids...)
		return []Story{
			{ID: 20, Title: "Frequent", URL: "https://example.com/frequent", PubDate: now.Add(-3 * time.Hour)},
			{ID: 10, Title: "Rare", PubDate: now.Add(-24 * time.Hour)},
		}, nil
	}
	p.state = DigestState{
		LastDigestAt: time.Date(2026, 12, 27, 8, 0, 0, 0, time.Local),
		Stories: map[int]Story{
			10: {ID: 10, Count: 2, SeenAt: now.Add(-time.Hour)},
			20: {ID: 20, Count: 9, SeenAt: now.Add(-time.Hour)},
		},
	}

	p.runDigestIfDue(context.Background(), now)
	if len(requested) != 2 {
		t.Fatalf("detail requests = %v, want both missing stories", requested)
	}
	h.clickOpen(t, 0)
	data, err := os.ReadFile(p.digestPath)
	if err != nil {
		t.Fatal(err)
	}
	html := string(data)
	if strings.Index(html, "Frequent") > strings.Index(html, "Rare") {
		t.Fatalf("digest is not sorted by count:\n%s", html)
	}
	if strings.Contains(html, "https://example.com") {
		t.Fatalf("digest used fetched external story URL:\n%s", html)
	}
	if !strings.Contains(html, `href="https://news.ycombinator.com/item?id=20"`) || !strings.Contains(html, ">Frequent</a>") {
		t.Fatalf("digest missing comments link for fetched story metadata:\n%s", html)
	}
	if !strings.Contains(html, `href="https://news.ycombinator.com/item?id=10"`) || !strings.Contains(html, ">Rare</a>") {
		t.Fatalf("digest missing comments link for rare story:\n%s", html)
	}
	if !strings.Contains(html, "3h ago") || !strings.Contains(html, "24h ago") {
		t.Fatalf("digest missing relative pubDates:\n%s", html)
	}
	if strings.Contains(html, "×") || strings.Contains(html, ">9<") || strings.Contains(html, ">2<") {
		t.Fatalf("digest displayed occurrence counts:\n%s", html)
	}
}

func TestDigestDetailFailureKeepsStateForRetry(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.Local)
	h := newTestHarness(t, now)
	p := h.plugin
	last := time.Date(2026, 12, 27, 8, 0, 0, 0, time.Local)
	p.fetchStoryDetails = func(context.Context, []int) ([]Story, error) {
		return nil, errors.New("api unavailable")
	}
	p.state = DigestState{
		LastDigestAt: last,
		Stories: map[int]Story{
			1: {ID: 1, Count: 8, SeenAt: now.Add(-time.Hour)},
		},
	}

	p.runDigestIfDue(context.Background(), now)
	if got := h.notificationCount(); got != 0 {
		t.Fatalf("notifications after detail failure = %d, want 0", got)
	}
	if len(p.state.Stories) != 1 || !p.state.LastDigestAt.Equal(last) {
		t.Fatalf("state after detail failure = %+v, want retained stories and digest deadline", p.state)
	}

	var requested []int
	p.fetchStoryDetails = func(_ context.Context, ids []int) ([]Story, error) {
		requested = append(requested, ids...)
		return []Story{{ID: 1, Title: "Recovered story"}}, nil
	}
	p.runDigestIfDue(context.Background(), now)
	if got := h.notificationCount(); got != 1 {
		t.Fatalf("retry notifications = %d, want 1", got)
	}
	if len(requested) != 1 || requested[0] != 1 {
		t.Fatalf("retry detail requests = %v, want [1]", requested)
	}
}

func TestDigestWaitsFor0800AndNotifiesAtBoundary(t *testing.T) {
	now := time.Date(2026, 12, 28, 7, 59, 0, 0, time.Local)
	h := newTestHarness(t, now)
	p := h.plugin
	p.state = DigestState{
		LastDigestAt: time.Date(2026, 12, 27, 8, 0, 0, 0, time.Local),
		Stories: map[int]Story{
			1: {ID: 1, Title: "Story", Count: 3, SeenAt: now.Add(-time.Hour)},
		},
	}

	p.runDigestIfDue(context.Background(), now)
	if got := h.notificationCount(); got != 0 {
		t.Fatalf("digest ran before 08:00: %d notification calls", got)
	}

	boundary := time.Date(2026, 12, 28, 8, 0, 0, 0, time.Local)
	h.setNow(boundary)
	p.runDigestIfDue(context.Background(), boundary)
	if got := h.notificationCount(); got != 1 {
		t.Fatalf("digest did not notify at 08:00: %d notification calls", got)
	}
	if got := len(h.openedFiles()); got != 0 {
		t.Fatalf("digest opened before Open was clicked: %d", got)
	}

	if got, want := nextDigestTime(boundary), time.Date(2026, 12, 29, 8, 0, 0, 0, time.Local); !got.Equal(want) {
		t.Fatalf("nextDigestTime(08:00) = %v, want %v", got, want)
	}
	if got, want := nextDigestTime(now), boundary; !got.Equal(want) {
		t.Fatalf("nextDigestTime(07:59) = %v, want %v", got, want)
	}
	if got, want := latestScheduledDigest(now), time.Date(2026, 12, 27, 8, 0, 0, 0, time.Local); !got.Equal(want) {
		t.Fatalf("latestScheduledDigest(07:59) = %v, want %v", got, want)
	}
}

func TestFreshStateWaitsForNextDigest(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.Local)
	h := newTestHarness(t, now)
	p := h.plugin

	p.ensureBaseline()
	if p.digestDue(now) {
		t.Fatal("fresh baseline at 15:00 must not trigger a catch-up digest")
	}
	p.runDigestIfDue(context.Background(), now)
	if got := h.notificationCount(); got != 0 {
		t.Fatalf("fresh state sent %d digest notifications", got)
	}
	if !p.state.LastDigestAt.Equal(now) {
		t.Fatalf("baseline LastDigestAt = %v, want %v", p.state.LastDigestAt, now)
	}
	persisted, _, err := loadDigestState(p.statePath)
	if err != nil {
		t.Fatal(err)
	}
	if !persisted.LastDigestAt.Equal(now) {
		t.Fatalf("persisted baseline = %v, want %v", persisted.LastDigestAt, now)
	}
}

func TestDigestShowsTopSixtyByCount(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.Local)
	h := newTestHarness(t, now)
	p := h.plugin
	stories := make(map[int]Story, 80)
	for id := 1; id <= 80; id++ {
		stories[id] = Story{
			ID:     id,
			Title:  fmt.Sprintf("Story %d", id),
			Count:  id,
			SeenAt: now.Add(-time.Hour),
		}
	}
	p.state = DigestState{
		LastDigestAt: time.Date(2026, 12, 27, 8, 0, 0, 0, time.Local),
		Stories:      stories,
	}

	p.runDigestIfDue(context.Background(), now)

	if got := h.notificationCount(); got != 1 {
		t.Fatalf("notification calls = %d, want 1", got)
	}
	if got := len(h.openedFiles()); got != 0 {
		t.Fatalf("digest opened automatically %d time(s), want 0", got)
	}
	h.clickOpen(t, 0)
	data, err := os.ReadFile(p.digestPath)
	if err != nil {
		t.Fatal(err)
	}
	html := string(data)
	if !strings.Contains(html, ">Story 80</a>") || !strings.Contains(html, ">Story 21</a>") {
		t.Fatalf("digest missing top stories:\n%s", html)
	}
	if strings.Contains(html, ">Story 20</a>") {
		t.Fatalf("digest included story outside top 60:\n%s", html)
	}
	if count := strings.Count(html, "<li><a href="); count != 60 {
		t.Fatalf("digest links = %d, want 60", count)
	}
	if strings.Index(html, ">Story 80</a>") > strings.Index(html, ">Story 79</a>") {
		t.Fatalf("digest is not sorted by count:\n%s", html)
	}
}

func TestDigestNotificationErrorStillResetsState(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.Local)
	h := newTestHarness(t, now)
	h.notificationErr = errors.New("notify-send missing")
	p := h.plugin
	p.state = DigestState{
		LastDigestAt: time.Date(2026, 12, 27, 8, 0, 0, 0, time.Local),
		Stories: map[int]Story{
			1: {ID: 1, Title: "Story", Count: 4, SeenAt: now.Add(-time.Hour)},
		},
	}

	p.runDigestIfDue(context.Background(), now)

	if got := h.notificationCount(); got != 1 {
		t.Fatalf("notification calls = %d, want 1", got)
	}
	if got := len(h.openedFiles()); got != 0 {
		t.Fatalf("failed notification opened digest %d time(s), want 0", got)
	}
	if got := h.releases(); got != 1 {
		t.Fatalf("release calls = %d, want 1", got)
	}
	if len(p.state.Stories) != 0 {
		t.Fatalf("stories after failed notification = %d, want 0", len(p.state.Stories))
	}
	if !p.state.LastDigestAt.Equal(now) {
		t.Fatalf("LastDigestAt = %v, want %v", p.state.LastDigestAt, now)
	}
}

func TestDigestCancellationKeepsStateForNextStartup(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.Local)
	h := newTestHarness(t, now)
	p := h.plugin
	ctx, cancel := context.WithCancel(context.Background())
	h.onNotification = func(context.Context) { cancel() }
	h.notificationErr = context.Canceled
	originalLast := time.Date(2026, 12, 27, 8, 0, 0, 0, time.Local)
	p.state = DigestState{
		LastDigestAt: originalLast,
		Stories: map[int]Story{
			1: {ID: 1, Title: "Story", Count: 4, SeenAt: now.Add(-time.Hour)},
		},
	}

	p.runDigestIfDue(ctx, now)

	if got := h.releases(); got != 0 {
		t.Fatalf("release calls = %d, want 0", got)
	}
	if len(p.state.Stories) != 1 {
		t.Fatalf("stories after cancelled notification = %d, want 1", len(p.state.Stories))
	}
	if !p.state.LastDigestAt.Equal(originalLast) {
		t.Fatalf("LastDigestAt = %v, want %v", p.state.LastDigestAt, originalLast)
	}
}

func TestFetchOnceCountsTopStoryAppearancesAndPrunesOldStories(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)
	h := newTestHarness(t, now)
	p := h.plugin
	p.fetchTopStories = func(context.Context) ([]int, error) {
		// Duplicate IDs count only once per poll.
		return []int{1, 2, 2, 0, -5}, nil
	}
	p.state = DigestState{
		LastDigestAt: now.Add(-time.Hour),
		Stories: map[int]Story{
			1:  {ID: 1, Title: "Old title", URL: "https://example.com/old", Count: 2, SeenAt: now.Add(-time.Hour)},
			99: {ID: 99, Title: "Expired", Count: 50, SeenAt: now.Add(-25 * time.Hour)},
		},
	}

	p.fetchOnce(context.Background())

	if len(p.state.Stories) != 2 {
		t.Fatalf("stories after fetch = %d, want 2: %+v", len(p.state.Stories), p.state.Stories)
	}
	story1 := p.state.Stories[1]
	if story1.Title != "" || story1.URL != "" || story1.Count != 3 || !story1.SeenAt.Equal(now) {
		t.Fatalf("story 1 = %+v, want only count and transient seen time", story1)
	}
	if _, ok := p.state.Stories[99]; ok {
		t.Fatal("expired story was not pruned")
	}
	story2 := p.state.Stories[2]
	if story2.Count != 1 || !story2.SeenAt.Equal(now) {
		t.Fatalf("story 2 = %+v", story2)
	}
	persisted, _, err := loadDigestState(p.statePath)
	if err != nil {
		t.Fatal(err)
	}
	if len(persisted.Stories) != 2 || persisted.Stories[1].Count != 3 || persisted.Stories[2].Count != 1 {
		t.Fatalf("persisted stories = %+v", persisted.Stories)
	}
}

func TestPluginFetchesTopStoriesFromJSONEndpointAndBuildsDigest(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)
	h := newTestHarness(t, now)
	p := h.plugin
	p.fetchTopStories = nil
	p.fetchStoryDetails = nil
	p.state = DigestState{
		LastDigestAt: time.Date(2026, 12, 27, 8, 0, 0, 0, time.UTC),
		Stories: map[int]Story{
			10: {ID: 10, Count: 1, SeenAt: now.Add(-time.Hour)},
		},
	}

	var mu sync.Mutex
	topRequests := 0
	itemRequests := make(map[int]int)
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		mu.Lock()
		defer mu.Unlock()
		if r.URL.Path == "/topstories.json" {
			topRequests++
			ids := []int{30, 10, 20}
			if topRequests == 1 {
				// Duplicate and invalid IDs must count only once or not at all.
				ids = []int{30, 10, 20, 30, 0}
			}
			_ = json.NewEncoder(w).Encode(ids)
			return
		}
		var id int
		if _, err := fmt.Sscanf(r.URL.Path, "/item/%d.json", &id); err != nil {
			http.NotFound(w, r)
			return
		}
		itemRequests[id]++
		_ = json.NewEncoder(w).Encode(map[string]any{
			"id":    id,
			"title": fmt.Sprintf("Story %d", id),
			"url":   fmt.Sprintf("https://example.com/%d", id),
			"time":  now.Add(-time.Duration(id/10) * time.Hour).Unix(),
		})
	}))
	defer server.Close()
	p.client = NewClient(server.Client())
	p.client.apiBaseURL = server.URL + "/"

	p.fetchOnce(context.Background())
	p.fetchOnce(context.Background())
	p.mu.Lock()
	counts := map[int]int{}
	for id, story := range p.state.Stories {
		counts[id] = story.Count
	}
	p.mu.Unlock()
	wantCounts := map[int]int{10: 3, 20: 2, 30: 2}
	if len(counts) != len(wantCounts) {
		t.Fatalf("story counts = %v, want %v", counts, wantCounts)
	}
	for id, want := range wantCounts {
		if counts[id] != want {
			t.Fatalf("story counts = %v, want %v", counts, wantCounts)
		}
	}

	p.runDigestIfDue(context.Background(), now)
	if got := h.notificationCount(); got != 1 {
		t.Fatalf("digest notifications = %d, want 1", got)
	}
	h.clickOpen(t, 0)
	data, err := os.ReadFile(p.digestPath)
	if err != nil {
		t.Fatal(err)
	}
	html := string(data)
	for _, want := range []string{
		">Story 10</a>", ">Story 20</a>", ">Story 30</a>",
		`href="https://news.ycombinator.com/item?id=10"`,
		`href="https://news.ycombinator.com/item?id=20"`,
		`href="https://news.ycombinator.com/item?id=30"`,
		"1h ago", "2h ago", "3h ago",
	} {
		if !strings.Contains(html, want) {
			t.Fatalf("digest HTML missing %q:\n%s", want, html)
		}
	}
	if strings.Contains(html, "×") || strings.Contains(html, "https://example.com") {
		t.Fatalf("digest HTML kept counts or external links:\n%s", html)
	}
	i10 := strings.Index(html, "Story 10")
	i20 := strings.Index(html, "Story 20")
	i30 := strings.Index(html, "Story 30")
	if i10 >= i20 || i20 >= i30 {
		t.Fatalf("digest is not sorted by count then recency:\n%s", html)
	}
	mu.Lock()
	defer mu.Unlock()
	if topRequests != 2 {
		t.Fatalf("topstories JSON requests = %d, want 2", topRequests)
	}
	if len(itemRequests) != 3 {
		t.Fatalf("detail requests = %v, want IDs 10, 20, and 30 only", itemRequests)
	}
	for _, id := range []int{10, 20, 30} {
		if itemRequests[id] != 1 {
			t.Fatalf("detail requests = %v, want one request for story %d", itemRequests, id)
		}
	}
}

func TestFetchOnceFailureKeepsExistingStories(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)
	h := newTestHarness(t, now)
	p := h.plugin
	p.fetchTopStories = func(context.Context) ([]int, error) {
		return nil, errors.New("offline")
	}
	p.state = DigestState{
		LastDigestAt: now.Add(-time.Hour),
		Stories: map[int]Story{
			1: {ID: 1, Title: "Existing", Count: 2, SeenAt: now.Add(-time.Hour)},
		},
	}

	p.fetchOnce(context.Background())

	if len(p.state.Stories) != 1 || p.state.Stories[1].Title != "Existing" || p.state.Stories[1].Count != 2 {
		t.Fatalf("stories after failed fetch = %+v", p.state.Stories)
	}
}

func TestHackerNewsFetchIntervalIsThirtyMinutes(t *testing.T) {
	if got, want := fetchInterval, 30*time.Minute; got != want {
		t.Fatalf("fetchInterval = %v, want %v", got, want)
	}
}

func TestRunFetchesEveryThirtyMinutesHeadless(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		h := newSynctestHarness(t)
		p := h.plugin
		var fetches atomic.Int32
		p.fetchTopStories = func(context.Context) ([]int, error) {
			fetches.Add(1)
			return []int{1}, nil
		}
		ctx, cancel := context.WithCancel(context.Background())
		done := make(chan struct{})
		go func() {
			defer close(done)
			p.Run(ctx, func() {})
		}()
		defer func() {
			cancel()
			<-done
		}()
		synctest.Wait()

		if got := fetches.Load(); got != 1 {
			t.Fatalf("startup fetches = %d, want 1", got)
		}
		time.Sleep(29 * time.Minute)
		synctest.Wait()
		if got := fetches.Load(); got != 1 {
			t.Fatalf("fetches before thirty minutes = %d, want 1", got)
		}
		time.Sleep(2 * time.Minute)
		synctest.Wait()
		if got := fetches.Load(); got != 2 {
			t.Fatalf("fetches after thirty minutes = %d, want 2", got)
		}
		time.Sleep(30 * time.Minute)
		synctest.Wait()
		if got := fetches.Load(); got != 3 {
			t.Fatalf("fetches after two thirty-minute intervals = %d, want 3", got)
		}
		if got := h.notificationCount(); got != 0 {
			t.Fatalf("unexpected digest notification in the first half hour: %d", got)
		}
	})
}

func TestRunNotifiesDigestAt0800WithoutOpeningHeadless(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		h := newSynctestHarness(t)
		p := h.plugin
		p.fetchTopStories = func(context.Context) ([]int, error) {
			return []int{1}, nil
		}
		p.fetchStoryDetails = func(_ context.Context, ids []int) ([]Story, error) {
			return []Story{{ID: 1, Title: "Headless story", URL: "https://example.com/headless"}}, nil
		}
		ctx, cancel := context.WithCancel(context.Background())
		done := make(chan struct{})
		go func() {
			defer close(done)
			p.Run(ctx, func() {})
		}()
		defer func() {
			cancel()
			<-done
		}()
		synctest.Wait()

		start := p.now()
		boundary := nextDigestTime(start)
		time.Sleep(boundary.Sub(p.now()) - time.Second)
		synctest.Wait()
		if got := h.notificationCount(); got != 0 {
			t.Fatalf("digest notified before 08:00: %d", got)
		}

		time.Sleep(2 * time.Second)
		synctest.Wait()
		if got := h.notificationCount(); got != 1 {
			t.Fatalf("digest notifications at 08:00 = %d, want 1", got)
		}
		if got := len(h.openedFiles()); got != 0 {
			t.Fatalf("digest opened automatically at 08:00: %d", got)
		}
		if got := h.releases(); got != 1 {
			t.Fatalf("release calls = %d, want 1", got)
		}
		p.mu.Lock()
		stories := len(p.state.Stories)
		lastDigest := p.state.LastDigestAt
		p.mu.Unlock()
		if stories != 0 {
			t.Fatalf("stories after digest = %d, want 0", stories)
		}
		if lastDigest.Before(boundary) {
			t.Fatalf("LastDigestAt = %v, want >= %v", lastDigest, boundary)
		}
		persisted, _, err := loadDigestState(p.statePath)
		if err != nil {
			t.Fatal(err)
		}
		if len(persisted.Stories) != 0 {
			t.Fatalf("persisted stories after digest = %d, want 0", len(persisted.Stories))
		}

		h.clickOpen(t, 0)
		data, err := os.ReadFile(p.digestPath)
		if err != nil {
			t.Fatal(err)
		}
		if !strings.Contains(string(data), `<a href="https://news.ycombinator.com/item?id=1"`) || !strings.Contains(string(data), ">Headless story</a>") {
			t.Fatalf("opened digest missing comments link:\n%s", data)
		}
		if strings.Contains(string(data), "https://example.com") {
			t.Fatalf("opened digest used external link:\n%s", data)
		}

		time.Sleep(time.Hour)
		synctest.Wait()
		if got := h.notificationCount(); got != 1 {
			t.Fatalf("digest repeated after completion: %d", got)
		}
	})
}

func TestRunCatchesUpMissedDigestAtStartupHeadless(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		h := newSynctestHarness(t)
		p := h.plugin
		p.state.LastDigestAt = p.now().Add(-25 * time.Hour)
		p.fetchTopStories = func(context.Context) ([]int, error) {
			return []int{1}, nil
		}
		p.fetchStoryDetails = func(_ context.Context, ids []int) ([]Story, error) {
			return []Story{{ID: 1, Title: "Missed digest story"}}, nil
		}
		ctx, cancel := context.WithCancel(context.Background())
		done := make(chan struct{})
		go func() {
			defer close(done)
			p.Run(ctx, func() {})
		}()
		defer func() {
			cancel()
			<-done
		}()
		synctest.Wait()

		if got := h.notificationCount(); got != 1 {
			t.Fatalf("startup catch-up digest notifications = %d, want 1", got)
		}
		if got := len(h.openedFiles()); got != 0 {
			t.Fatalf("startup catch-up opened digest automatically %d time(s), want 0", got)
		}
		if got := h.releases(); got != 1 {
			t.Fatalf("release calls = %d, want 1", got)
		}
		p.mu.Lock()
		stories := len(p.state.Stories)
		p.mu.Unlock()
		if stories != 0 {
			t.Fatalf("stories after startup digest = %d, want 0", stories)
		}
		persisted, _, err := loadDigestState(p.statePath)
		if err != nil {
			t.Fatal(err)
		}
		if len(persisted.Stories) != 0 {
			t.Fatalf("persisted stories after startup digest = %d, want 0", len(persisted.Stories))
		}

		h.clickOpen(t, 0)
		data, err := os.ReadFile(p.digestPath)
		if err != nil {
			t.Fatal(err)
		}
		if !strings.Contains(string(data), `href="https://news.ycombinator.com/item?id=1"`) || !strings.Contains(string(data), ">Missed digest story</a>") {
			t.Fatalf("startup digest missing linked story:\n%s", data)
		}
	})
}

func TestRunCatchesUpAfterWakingPastDigestHourHeadless(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		h := newSynctestHarness(t)
		p := h.plugin
		wall := atomic.Int64{}
		wall.Store(time.Date(2026, 12, 28, 7, 0, 0, 0, time.Local).UnixNano())
		p.now = func() time.Time { return time.Unix(0, wall.Load()).In(time.Local) }
		p.state = DigestState{
			LastDigestAt: time.Date(2026, 12, 27, 8, 0, 0, 0, time.Local),
			Stories: map[int]Story{
				1: {ID: 1, Title: "Wake story", Count: 2, SeenAt: time.Date(2026, 12, 28, 6, 0, 0, 0, time.Local)},
			},
		}
		p.fetchTopStories = func(context.Context) ([]int, error) { return nil, nil }
		p.fetchStoryDetails = func(context.Context, []int) ([]Story, error) { return nil, nil }
		ctx, cancel := context.WithCancel(context.Background())
		done := make(chan struct{})
		go func() {
			defer close(done)
			p.Run(ctx, func() {})
		}()
		defer func() {
			cancel()
			<-done
		}()
		synctest.Wait()

		if got := h.notificationCount(); got != 0 {
			t.Fatalf("digest notified before digest hour: %d", got)
		}
		// The machine sleeps through 08:00 and wakes at 11:00.
		wall.Store(time.Date(2026, 12, 28, 11, 0, 0, 0, time.Local).UnixNano())
		time.Sleep(time.Minute + time.Second)
		synctest.Wait()
		if got := h.notificationCount(); got != 1 {
			t.Fatalf("digest after waking at 11:00 notifications = %d, want 1", got)
		}
		if got := len(h.openedFiles()); got != 0 {
			t.Fatalf("digest opened automatically after waking: %d", got)
		}
		p.mu.Lock()
		lastDigest := p.state.LastDigestAt
		p.mu.Unlock()
		if !lastDigest.Equal(time.Date(2026, 12, 28, 11, 0, 0, 0, time.Local)) {
			t.Fatalf("LastDigestAt = %v, want 11:00 completion", lastDigest)
		}
	})
}

func TestRunRetriesMissedStartupDigestAfterOfflineFetchFailure(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		h := newSynctestHarness(t)
		p := h.plugin
		lastDigest := p.now().Add(-25 * time.Hour)
		p.state = DigestState{LastDigestAt: lastDigest}
		var fetches atomic.Int32
		p.fetchTopStories = func(context.Context) ([]int, error) {
			if fetches.Add(1) == 1 {
				return nil, errors.New("network not ready after boot")
			}
			return []int{7}, nil
		}
		p.fetchStoryDetails = func(_ context.Context, ids []int) ([]Story, error) {
			return []Story{{ID: ids[0], Title: "Boot catch-up story"}}, nil
		}
		ctx, cancel := context.WithCancel(context.Background())
		done := make(chan struct{})
		go func() {
			defer close(done)
			p.Run(ctx, func() {})
		}()
		defer func() {
			cancel()
			<-done
		}()
		synctest.Wait()

		if got := h.notificationCount(); got != 0 {
			t.Fatalf("digest notified during failed startup fetch: %d", got)
		}
		p.mu.Lock()
		startupLastDigest := p.state.LastDigestAt
		p.mu.Unlock()
		if !startupLastDigest.Equal(lastDigest) {
			t.Fatalf("failed startup fetch consumed digest: LastDigestAt = %v, want %v",
				startupLastDigest, lastDigest)
		}

		// The digest loop retries a failed startup fetch within a minute,
		// instead of waiting for the next 30-minute poll.
		time.Sleep(time.Minute + time.Second)
		synctest.Wait()
		if got := fetches.Load(); got != 2 {
			t.Fatalf("fetches after digest retry = %d, want 2", got)
		}
		if got := h.notificationCount(); got != 1 {
			t.Fatalf("digest notifications after retry = %d, want 1", got)
		}
		p.mu.Lock()
		retriedLastDigest := p.state.LastDigestAt
		p.mu.Unlock()
		if !retriedLastDigest.After(lastDigest) {
			t.Fatalf("LastDigestAt not advanced after retry: %v", retriedLastDigest)
		}
		h.clickOpen(t, 0)
		data, err := os.ReadFile(p.digestPath)
		if err != nil {
			t.Fatal(err)
		}
		if !strings.Contains(string(data), ">Boot catch-up story</a>") {
			t.Fatalf("retried digest missing story:\n%s", data)
		}
	})
}

func TestNotifyDigestAvailableUsesCriticalUrgencyAndOpenActionHeadless(t *testing.T) {
	isolateTestEnvironment(t)
	dir := t.TempDir()
	argsPath := filepath.Join(dir, "args")
	scriptPath := filepath.Join(dir, "notify-send")
	script := "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$NOTIFY_ARGS\"\nprintf 'Open\\n'\n"
	if err := os.WriteFile(scriptPath, []byte(script), 0o755); err != nil {
		t.Fatal(err)
	}
	t.Setenv("PATH", dir)
	t.Setenv("NOTIFY_ARGS", argsPath)

	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	opened := make(chan struct{})
	if err := notifyDigestAvailable(ctx, func() { close(opened) }); err != nil {
		t.Fatalf("notifyDigestAvailable() error = %v", err)
	}
	select {
	case <-opened:
	case <-time.After(2 * time.Second):
		t.Fatal("Open action callback did not run")
	}

	argsBytes, err := os.ReadFile(argsPath)
	if err != nil {
		t.Fatal(err)
	}
	args := strings.Split(strings.TrimSpace(string(argsBytes)), "\n")
	want := []string{
		"--urgency=critical",
		"--app-name=MyToolbox",
		"--icon=dialog-information",
		"--hint=boolean:resident:true",
		"--action=Open=Open",
		"--wait",
		"HackerNews digest available",
		"Today's digest is ready — click Open to view it.",
	}
	if len(args) != len(want) {
		t.Fatalf("notify-send args = %q, want %q", args, want)
	}
	for index := range want {
		if args[index] != want[index] {
			t.Fatalf("notify-send args = %q, want %q", args, want)
		}
	}
}

func TestNotifyDigestAvailableReportsMissingBinary(t *testing.T) {
	isolateTestEnvironment(t)
	t.Setenv("PATH", t.TempDir())
	err := notifyDigestAvailable(context.Background(), nil)
	if err == nil || !strings.Contains(err.Error(), "notify-send") {
		t.Fatalf("notifyDigestAvailable() error = %v, want notify-send error", err)
	}
}

func TestSelectedDigestAction(t *testing.T) {
	cases := map[string]string{
		"Open\n":            "Open",
		" Open \n":          "Open",
		"Dismiss\n":         "",
		"":                  "",
		"something\nOpen\n": "Open",
	}
	for output, want := range cases {
		if got := selectedDigestAction(output); got != want {
			t.Fatalf("selectedDigestAction(%q) = %q, want %q", output, got, want)
		}
	}
}

func TestRenderDigestHTMLLinksUseCommentsAndRelativePubDates(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)
	stories := []Story{
		{ID: 1, Title: "A & B <script>", URL: "https://example.com/a?x=1&y=2", Count: 10, PubDate: now.Add(-time.Hour)},
		{ID: 2, Title: "Self post", URL: "javascript:alert(1)", Count: 5, PubDate: now.Add(-24 * time.Hour)},
		{ID: 3, Title: "No URL", URL: "", Count: 3, PubDate: now.Add(-90 * time.Minute)},
	}
	output := renderDigestHTML(stories, now)
	for _, want := range []string{
		`href="https://news.ycombinator.com/item?id=1"`,
		`href="https://news.ycombinator.com/item?id=2"`,
		`href="https://news.ycombinator.com/item?id=3"`,
		"1h ago", "24h ago",
	} {
		if !strings.Contains(output, want) {
			t.Fatalf("HTML missing %q:\n%s", want, output)
		}
	}
	if !strings.Contains(output, ">A &amp; B &lt;script&gt;</a>") {
		t.Fatalf("HTML did not escape story title:\n%s", output)
	}
	if strings.Contains(output, "https://example.com") || strings.Contains(output, "javascript:") {
		t.Fatalf("HTML used an external story URL:\n%s", output)
	}
	if count := strings.Count(output, "<li><a href="); count != len(stories) {
		t.Fatalf("HTML story links = %d, want %d", count, len(stories))
	}
	if strings.Contains(output, "×") || strings.Contains(output, ".count") {
		t.Fatalf("HTML displayed occurrence counts:\n%s", output)
	}
}

func TestRenderDigestHTMLSortsByCountThenNewestPubDate(t *testing.T) {
	now := time.Date(2026, 12, 30, 12, 0, 0, 0, time.UTC)
	stories := []Story{
		{ID: 1, Title: "Old high", Count: 5, PubDate: now.Add(-48 * time.Hour)},
		{ID: 2, Title: "New high", Count: 5, PubDate: now.Add(-time.Hour)},
		{ID: 3, Title: "Fewer", Count: 4, PubDate: now.Add(-time.Minute)},
		{ID: 4, Title: "Most", Count: 9, PubDate: now.Add(-24 * time.Hour)},
	}
	output := renderDigestHTML(stories, now)
	order := []string{"Most", "New high", "Old high", "Fewer"}
	previous := -1
	for _, title := range order {
		index := strings.Index(output, ">"+title+"</a>")
		if index < 0 {
			t.Fatalf("HTML missing %q:\n%s", title, output)
		}
		if index <= previous {
			t.Fatalf("digest order wrong at %q:\n%s", title, output)
		}
		previous = index
	}
}

func TestRenderDigestHTMLDeduplicatesTitlesCaseInsensitively(t *testing.T) {
	now := time.Date(2026, 12, 30, 12, 0, 0, 0, time.UTC)
	stories := []Story{
		{ID: 1, Title: "WhatsApp's Metadata Collection Undermines End-to-End Encryption", Count: 1, PubDate: now.Add(-24 * time.Hour)},
		{ID: 2, Title: "WhatsApp's metadata collection undermines end-to-end encryption", Count: 1, PubDate: now.Add(-26 * time.Hour)},
		{ID: 3, Title: "  whatsapp's   Metadata Collection Undermines End-to-End Encryption ", Count: 5, PubDate: now.Add(-30 * time.Hour)},
		{ID: 4, Title: "Different Story", Count: 1, PubDate: now.Add(-time.Hour)},
	}
	output := renderDigestHTML(stories, now)
	if count := strings.Count(output, "<li><a href="); count != 2 {
		t.Fatalf("digest story links = %d, want 2:\n%s", count, output)
	}
	if !strings.Contains(output, `href="https://news.ycombinator.com/item?id=3"`) ||
		!strings.Contains(output, `href="https://news.ycombinator.com/item?id=4"`) {
		t.Fatalf("digest did not keep the highest-ranked unique stories:\n%s", output)
	}
	for _, dropped := range []string{"item?id=1", "item?id=2"} {
		if strings.Contains(output, dropped) {
			t.Fatalf("digest repeated a case-insensitive duplicate (%s):\n%s", dropped, output)
		}
	}
}

func TestDigestDeduplicatesCaseInsensitiveTitlesAndRecordsHistory(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.Local)
	h := newTestHarness(t, now)
	p := h.plugin
	p.fetchStoryDetails = func(_ context.Context, ids []int) ([]Story, error) {
		return []Story{
			{ID: 1, Title: "Shared Story", PubDate: now.Add(-2 * time.Hour)},
			{ID: 2, Title: "shared story", PubDate: now.Add(-4 * time.Hour)},
			{ID: 3, Title: "Unique Story", PubDate: now.Add(-3 * time.Hour)},
		}, nil
	}
	p.state = DigestState{
		LastDigestAt: time.Date(2026, 12, 27, 8, 0, 0, 0, time.Local),
		Stories: map[int]Story{
			1: {ID: 1, Count: 5, SeenAt: now.Add(-time.Hour)},
			2: {ID: 2, Count: 3, SeenAt: now.Add(-time.Hour)},
			3: {ID: 3, Count: 2, SeenAt: now.Add(-time.Hour)},
		},
	}

	p.runDigestIfDue(context.Background(), now)
	if got := h.notificationCount(); got != 1 {
		t.Fatalf("notification calls = %d, want 1", got)
	}
	h.clickOpen(t, 0)
	data, err := os.ReadFile(p.digestPath)
	if err != nil {
		t.Fatal(err)
	}
	html := string(data)
	if count := strings.Count(html, "<li><a href="); count != 2 {
		t.Fatalf("digest story links = %d, want 2:\n%s", count, html)
	}
	if !strings.Contains(html, ">Shared Story</a>") || !strings.Contains(html, ">Unique Story</a>") {
		t.Fatalf("digest missing expected stories:\n%s", html)
	}
	if strings.Contains(html, ">shared story</a>") || strings.Contains(html, "item?id=2") {
		t.Fatalf("digest included case-insensitive duplicate:\n%s", html)
	}

	historyData, err := os.ReadFile(p.digestHistoryPath())
	if err != nil {
		t.Fatal(err)
	}
	if got := string(historyData); got != "1\n2\n3\n" {
		t.Fatalf("digest history = %q, want duplicate ID recorded too", got)
	}
	persisted, needsRewrite, err := loadDigestState(p.statePath)
	if err != nil || needsRewrite {
		t.Fatalf("loadDigestState() = (%+v, %v, %v)", persisted, needsRewrite, err)
	}
	for _, id := range []int{1, 2, 3} {
		if !persisted.DigestHistory[id].Equal(now) {
			t.Fatalf("persisted digest history %d = %v, want %v", id, persisted.DigestHistory[id], now)
		}
	}
}

func TestFormatRelativeTime(t *testing.T) {
	now := time.Date(2026, 12, 30, 12, 0, 0, 0, time.UTC)
	cases := []struct {
		name string
		at   time.Time
		want string
	}{
		{name: "missing", at: time.Time{}, want: ""},
		{name: "just-now", at: now.Add(-30 * time.Second), want: "just now"},
		{name: "minutes", at: now.Add(-5 * time.Minute), want: "5m ago"},
		{name: "one-hour", at: now.Add(-time.Hour), want: "1h ago"},
		{name: "one-day", at: now.Add(-24 * time.Hour), want: "24h ago"},
		{name: "future", at: now.Add(time.Hour), want: "just now"},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			if got := formatRelativeTime(tc.at, now); got != tc.want {
				t.Fatalf("formatRelativeTime(%v) = %q, want %q", tc.at, got, tc.want)
			}
		})
	}
}

func TestPluginDisabledSkipsRunWithoutTouchingDisk(t *testing.T) {
	isolateTestEnvironment(t)
	p := NewPlugin(&config.AppConfig{HackerNews: config.HackerNewsConfig{Enabled: false}})
	ctx, cancel := context.WithCancel(context.Background())
	cancel()
	done := make(chan struct{})
	go func() {
		p.Run(ctx, func() {})
		close(done)
	}()
	select {
	case <-done:
	case <-time.After(time.Second):
		t.Fatal("disabled plugin Run did not return on cancellation")
	}
	if _, err := os.Stat(p.statePath); !os.IsNotExist(err) {
		t.Fatalf("disabled plugin touched its state file: %v", err)
	}
}

func TestPluginInterfaceHasNoMenuOrWidgetSurface(t *testing.T) {
	isolateTestEnvironment(t)
	p := NewPlugin(&config.AppConfig{HackerNews: config.HackerNewsConfig{Enabled: true}})
	if p.ID() != pluginID {
		t.Fatalf("ID() = %q, want %q", p.ID(), pluginID)
	}
	if items := p.MenuItems(); len(items) != 0 {
		t.Fatalf("MenuItems() = %v, want none", items)
	}
	if data := p.WidgetData(); len(data) != 0 {
		t.Fatalf("WidgetData() = %v, want none", data)
	}
	if p.IconContribution() != pluginapi.IconNormal {
		t.Fatalf("IconContribution() = %v", p.IconContribution())
	}
}
