package hackernews

import (
	"context"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"sync/atomic"
	"testing"
	"testing/synctest"
	"time"
	_ "time/tzdata"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
)

func testLocation(t *testing.T, name string) *time.Location {
	t.Helper()
	location, err := time.LoadLocation(name)
	if err != nil {
		t.Fatalf("LoadLocation(%q) error = %v", name, err)
	}
	return location
}

func TestDigestScheduleEdges(t *testing.T) {
	newYork := testLocation(t, "America/New_York")
	utc := time.UTC
	cases := []struct {
		name          string
		now           time.Time
		wantNext      time.Time
		wantLatest    time.Time
		wantDur       time.Duration
		checkOffset   bool
		wantOffsetNow int
		wantOffsetNxt int
	}{
		{
			name:       "just-before-0800",
			now:        time.Date(2026, 12, 28, 7, 59, 59, 999_999_999, utc),
			wantNext:   time.Date(2026, 12, 28, 8, 0, 0, 0, utc),
			wantLatest: time.Date(2026, 12, 27, 8, 0, 0, 0, utc),
			wantDur:    time.Nanosecond,
		},
		{
			name:          "exactly-0800",
			now:           time.Date(2026, 12, 28, 8, 0, 0, 0, utc),
			wantNext:      time.Date(2026, 12, 29, 8, 0, 0, 0, utc),
			wantLatest:    time.Date(2026, 12, 28, 8, 0, 0, 0, utc),
			wantDur:       24 * time.Hour,
			checkOffset:   true,
			wantOffsetNow: 0,
			wantOffsetNxt: 0,
		},
		{
			name:       "just-after-0800",
			now:        time.Date(2026, 12, 28, 8, 0, 0, 1, utc),
			wantNext:   time.Date(2026, 12, 29, 8, 0, 0, 0, utc),
			wantLatest: time.Date(2026, 12, 28, 8, 0, 0, 0, utc),
			wantDur:    24*time.Hour - time.Nanosecond,
		},
		{
			name:          "spring-forward-before-digest",
			now:           time.Date(2026, 3, 8, 0, 23, 0, 0, newYork),
			wantNext:      time.Date(2026, 3, 8, 8, 0, 0, 0, newYork),
			wantLatest:    time.Date(2026, 3, 7, 8, 0, 0, 0, newYork),
			wantDur:       6*time.Hour + 37*time.Minute,
			checkOffset:   true,
			wantOffsetNow: -5 * 3600,
			wantOffsetNxt: -4 * 3600,
		},
		{
			name:          "fall-back-before-digest",
			now:           time.Date(2026, 11, 1, 0, 23, 0, 0, newYork),
			wantNext:      time.Date(2026, 11, 1, 8, 0, 0, 0, newYork),
			wantLatest:    time.Date(2026, 10, 31, 8, 0, 0, 0, newYork),
			wantDur:       8*time.Hour + 37*time.Minute,
			checkOffset:   true,
			wantOffsetNow: -4 * 3600,
			wantOffsetNxt: -5 * 3600,
		},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			if got := nextDigestTime(tc.now); !got.Equal(tc.wantNext) {
				t.Fatalf("nextDigestTime(%v) = %v, want %v", tc.now, got, tc.wantNext)
			}
			if got := latestScheduledDigest(tc.now); !got.Equal(tc.wantLatest) {
				t.Fatalf("latestScheduledDigest(%v) = %v, want %v", tc.now, got, tc.wantLatest)
			}
			if got := nextDigestTime(tc.now).Sub(tc.now); got != tc.wantDur {
				t.Fatalf("next digest delay = %v, want %v", got, tc.wantDur)
			}
			if tc.checkOffset {
				_, offsetNow := tc.now.Zone()
				_, offsetNext := nextDigestTime(tc.now).Zone()
				if offsetNow != tc.wantOffsetNow || offsetNext != tc.wantOffsetNxt {
					t.Fatalf("offsets = (%d, %d), want (%d, %d)", offsetNow, offsetNext, tc.wantOffsetNow, tc.wantOffsetNxt)
				}
			}
		})
	}
}

func TestDigestDueBoundary(t *testing.T) {
	now := time.Date(2026, 12, 28, 8, 0, 0, 0, time.UTC)
	cases := []struct {
		name         string
		lastDigestAt time.Time
		want         bool
	}{
		{name: "equal-to-boundary", lastDigestAt: now, want: false},
		{name: "one-nanosecond-before-boundary", lastDigestAt: now.Add(-time.Nanosecond), want: true},
		{name: "zero-never-digests", lastDigestAt: time.Time{}, want: false},
		{name: "after-boundary", lastDigestAt: now.Add(time.Hour), want: false},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			h := newTestHarness(t, now)
			h.plugin.state.LastDigestAt = tc.lastDigestAt
			if got := h.plugin.digestDue(now); got != tc.want {
				t.Fatalf("digestDue() = %v, want %v", got, tc.want)
			}
		})
	}
}

func TestDigestWindowBoundary(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)
	cutoff := now.Add(-digestWindow)
	h := newTestHarness(t, now)
	p := h.plugin
	p.state = DigestState{
		LastDigestAt: time.Date(2026, 12, 27, 8, 0, 0, 0, time.UTC),
		Stories: map[int]Story{
			1: {ID: 1, Title: "At cutoff", Count: 100, SeenAt: cutoff},
			2: {ID: 2, Title: "One nanosecond too old", Count: 1000, SeenAt: cutoff.Add(-time.Nanosecond)},
			3: {ID: 3, Title: "One nanosecond inside", Count: 50, SeenAt: cutoff.Add(time.Nanosecond)},
			4: {ID: 4, Title: "Blank title", Count: 2000, SeenAt: now.Add(-time.Hour)},
		},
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
	content := string(data)
	if !strings.Contains(content, ">At cutoff</a>") || !strings.Contains(content, ">One nanosecond inside</a>") {
		t.Fatalf("digest omitted boundary stories:\n%s", content)
	}
	if strings.Contains(content, "One nanosecond too old") || strings.Contains(content, "Mostly blank") {
		t.Fatalf("digest included excluded stories:\n%s", content)
	}
	if len(p.state.Stories) != 0 {
		t.Fatalf("stories after digest = %d, want 0", len(p.state.Stories))
	}
}

func TestDigestWithNoStoriesSkipsNotificationAndAdvances(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)
	h := newTestHarness(t, now)
	p := h.plugin
	p.state = DigestState{
		LastDigestAt: time.Date(2026, 12, 27, 8, 0, 0, 0, time.UTC),
		Stories: map[int]Story{
			99: {ID: 99, Title: "Expired", Count: 500, SeenAt: now.Add(-digestWindow - time.Second)},
		},
	}

	p.runDigestIfDue(context.Background(), now)

	if got := h.notificationCount(); got != 0 {
		t.Fatalf("empty digest sent %d notifications, want 0", got)
	}
	if got := len(h.openedFiles()); got != 0 {
		t.Fatalf("empty digest opened %d files, want 0", got)
	}
	if got := h.releases(); got != 1 {
		t.Fatalf("release calls = %d, want 1", got)
	}
	if !p.state.LastDigestAt.Equal(now) {
		t.Fatalf("LastDigestAt = %v, want %v", p.state.LastDigestAt, now)
	}
	if len(p.state.Stories) != 0 {
		t.Fatalf("stories after empty digest = %d, want 0", len(p.state.Stories))
	}
	persisted, _, err := loadDigestState(p.statePath)
	if err != nil {
		t.Fatal(err)
	}
	if !persisted.LastDigestAt.Equal(now) || len(persisted.Stories) != 0 {
		t.Fatalf("persisted empty digest state = %+v", persisted)
	}
}

func TestTopStoriesSelection(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)
	cutoff := now.Add(-digestWindow)
	stories := map[int]Story{
		30: {ID: 30, Title: "Thirty", Count: 5, SeenAt: now},
		10: {ID: 10, Title: "Ten", Count: 5, SeenAt: now},
		20: {ID: 20, Title: "Twenty", Count: 5, SeenAt: now},
		40: {ID: 40, Title: "Forty", Count: 1, SeenAt: now},
		50: {ID: 50, Title: "Old", Count: 99, SeenAt: cutoff.Add(-time.Nanosecond)},
		60: {ID: 60, Title: "Zero", Count: 0, SeenAt: now},
		70: {ID: 70, Title: "Negative", Count: -1, SeenAt: now},
	}
	cases := []struct {
		name    string
		stories map[int]Story
		cutoff  time.Time
		limit   int
		wantIDs []int
	}{
		{
			name:    "orders-by-count-then-id-and-drops-expired-irrelevant",
			stories: stories,
			cutoff:  cutoff,
			limit:   0,
			wantIDs: []int{10, 20, 30, 40},
		},
		{
			name:    "respects-limit",
			stories: stories,
			cutoff:  cutoff,
			limit:   2,
			wantIDs: []int{10, 20},
		},
		{
			name:    "limit-larger-than-matches",
			stories: stories,
			cutoff:  cutoff,
			limit:   100,
			wantIDs: []int{10, 20, 30, 40},
		},
		{
			name: "includes-story-seen-exactly-at-cutoff",
			stories: map[int]Story{
				1: {ID: 1, Count: 3, SeenAt: cutoff},
				2: {ID: 2, Count: 4, SeenAt: cutoff.Add(-time.Nanosecond)},
			},
			cutoff:  cutoff,
			limit:   0,
			wantIDs: []int{1},
		},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			top := topStories(tc.stories, tc.cutoff, tc.limit)
			if len(top) != len(tc.wantIDs) {
				t.Fatalf("topStories length = %d, want %d: %+v", len(top), len(tc.wantIDs), top)
			}
			for index, wantID := range tc.wantIDs {
				if top[index].ID != wantID {
					t.Fatalf("topStories[%d].ID = %d, want %d", index, top[index].ID, wantID)
				}
			}
		})
	}
}

func TestRunDigestAcrossDSTTransitionsHeadless(t *testing.T) {
	newYork := testLocation(t, "America/New_York")
	cases := []struct {
		name         string
		start        time.Time
		wantBoundary time.Time
	}{
		{
			name:         "spring-forward",
			start:        time.Date(2026, 3, 8, 0, 23, 0, 0, newYork),
			wantBoundary: time.Date(2026, 3, 8, 8, 0, 0, 0, newYork),
		},
		{
			name:         "fall-back",
			start:        time.Date(2026, 11, 1, 0, 23, 0, 0, newYork),
			wantBoundary: time.Date(2026, 11, 1, 8, 0, 0, 0, newYork),
		},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			synctest.Test(t, func(t *testing.T) {
				h := newTestHarness(t, time.Time{})
				p := h.plugin
				offset := tc.start.UTC().Sub(time.Now().UTC())
				p.now = func() time.Time {
					return time.Now().UTC().Add(offset).In(newYork)
				}
				p.fetchTopStories = func(context.Context) ([]int, error) { return []int{1}, nil }
				p.fetchStoryDetails = func(context.Context, []int) ([]Story, error) {
					return []Story{{ID: 1, Title: "DST story"}}, nil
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

				if got := p.now(); !got.Equal(tc.start) {
					t.Fatalf("start now = %v, want %v", got, tc.start)
				}
				boundary := nextDigestTime(p.now())
				if !boundary.Equal(tc.wantBoundary) {
					t.Fatalf("next digest = %v, want %v", boundary, tc.wantBoundary)
				}
				time.Sleep(boundary.Sub(p.now()) - time.Second)
				synctest.Wait()
				if got := h.notificationCount(); got != 0 {
					t.Fatalf("digest notified before DST boundary: %d", got)
				}
				time.Sleep(2 * time.Second)
				synctest.Wait()
				if got := h.notificationCount(); got != 1 {
					t.Fatalf("digest notifications at DST boundary = %d, want 1", got)
				}
				if got := len(h.openedFiles()); got != 0 {
					t.Fatalf("digest opened automatically at DST boundary: %d", got)
				}
				if got := h.releases(); got != 1 {
					t.Fatalf("release calls = %d, want 1", got)
				}
				p.mu.Lock()
				lastDigest := p.state.LastDigestAt
				stories := len(p.state.Stories)
				p.mu.Unlock()
				if lastDigest.Before(boundary) {
					t.Fatalf("LastDigestAt = %v, want >= %v", lastDigest, boundary)
				}
				if stories != 0 {
					t.Fatalf("stories after digest = %d, want 0", stories)
				}
				time.Sleep(time.Hour)
				synctest.Wait()
				if got := h.notificationCount(); got != 1 {
					t.Fatalf("digest repeated after DST boundary: %d", got)
				}
			})
		})
	}
}

type restartCallbacks struct {
	now           time.Time
	notifications int
	openCallbacks []func()
	openPaths     []string
	releaseCalls  int
}

func attachRestartCallbacks(p *Plugin, now time.Time) *restartCallbacks {
	callbacks := &restartCallbacks{now: now}
	p.now = func() time.Time { return callbacks.now }
	p.fetchStoryDetails = func(context.Context, []int) ([]Story, error) { return nil, nil }
	p.startDigestNotification = func(_ context.Context, onOpen func()) error {
		callbacks.notifications++
		callbacks.openCallbacks = append(callbacks.openCallbacks, onOpen)
		return nil
	}
	p.openDigestFile = func(path string) error {
		callbacks.openPaths = append(callbacks.openPaths, path)
		return nil
	}
	p.digestPath = filepath.Join(filepath.Dir(p.statePath), digestHTMLFilename)
	p.releaseMemory = func() { callbacks.releaseCalls++ }
	return callbacks
}

func TestRestartPreservesStateAndDoesNotRepeatDigestHeadless(t *testing.T) {
	isolateTestEnvironment(t)
	cfg := &config.AppConfig{HackerNews: config.HackerNewsConfig{Enabled: true}}
	statePath := config.AppCachePath(filepath.Join("hackernews", digestStateFilename))

	baselineAt := time.Date(2026, 12, 27, 20, 0, 0, 0, time.UTC)
	fetchAt := time.Date(2026, 12, 28, 7, 0, 0, 0, time.UTC)
	digestAt := time.Date(2026, 12, 28, 8, 0, 0, 0, time.UTC)
	restartAt := time.Date(2026, 12, 28, 11, 0, 0, 0, time.UTC)

	p1 := NewPlugin(cfg)
	cb1 := attachRestartCallbacks(p1, baselineAt)
	p1.ensureBaseline()
	p1.fetchTopStories = func(context.Context) ([]int, error) { return []int{7}, nil }
	cb1.now = fetchAt
	p1.fetchOnce(context.Background())
	p1.fetchOnce(context.Background())

	saved, needsRewrite, err := loadDigestState(statePath)
	if err != nil {
		t.Fatal(err)
	}
	if needsRewrite {
		t.Fatal("fresh state must not request a rewrite")
	}
	if !saved.LastDigestAt.Equal(baselineAt) || saved.Stories[7].Count != 2 ||
		!saved.Stories[7].SeenAt.Equal(fetchAt) {
		t.Fatalf("persisted state before restart = %+v", saved)
	}

	p2 := NewPlugin(cfg)
	cb2 := attachRestartCallbacks(p2, digestAt)
	p2.fetchStoryDetails = func(context.Context, []int) ([]Story, error) {
		return []Story{{ID: 7, Title: "Before restart", PubDate: digestAt.Add(-2 * time.Hour)}}, nil
	}
	if p2.state.Stories[7].Count != 2 || !p2.state.Stories[7].SeenAt.Equal(fetchAt) ||
		p2.state.Stories[7].Title != "" {
		t.Fatalf("restarted plugin did not load compact story state: %+v", p2.state.Stories)
	}
	p2.runDigestIfDue(context.Background(), digestAt)
	if cb2.notifications != 1 {
		t.Fatalf("restart catch-up notifications = %d, want 1", cb2.notifications)
	}
	if len(cb2.openPaths) != 0 {
		t.Fatalf("restart catch-up opened digest automatically: %v", cb2.openPaths)
	}
	if cb2.releaseCalls != 1 {
		t.Fatalf("restart release calls = %d, want 1", cb2.releaseCalls)
	}
	if len(p2.state.Stories) != 0 || !p2.state.LastDigestAt.Equal(digestAt) {
		t.Fatalf("state after restart digest = %+v", p2.state)
	}
	if len(cb2.openCallbacks) != 1 || cb2.openCallbacks[0] == nil {
		t.Fatalf("restart notification missing Open callback: %v", cb2.openCallbacks)
	}
	cb2.openCallbacks[0]()
	if len(cb2.openPaths) != 1 || cb2.openPaths[0] != p2.digestPath {
		t.Fatalf("restart Open paths = %v, want [%s]", cb2.openPaths, p2.digestPath)
	}
	htmlData, err := os.ReadFile(p2.digestPath)
	if err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(string(htmlData), ">Before restart</a>") || !strings.Contains(string(htmlData), "2h ago") {
		t.Fatalf("restart digest HTML missing story or relative time:\n%s", htmlData)
	}

	p3 := NewPlugin(cfg)
	cb3 := attachRestartCallbacks(p3, restartAt)
	if len(p3.state.Stories) != 0 || !p3.state.LastDigestAt.Equal(digestAt) {
		t.Fatalf("second restart resurrected old state: %+v", p3.state)
	}
	p3.runDigestIfDue(context.Background(), restartAt)
	if cb3.notifications != 0 || len(cb3.openPaths) != 0 || cb3.releaseCalls != 0 {
		t.Fatalf("digest repeated after restart: notifications=%d opens=%v releases=%d", cb3.notifications, cb3.openPaths, cb3.releaseCalls)
	}
}

func TestRestartKeepsSeenAtSoStaleStoriesDoNotReappearInDigestHeadless(t *testing.T) {
	isolateTestEnvironment(t)
	cfg := &config.AppConfig{HackerNews: config.HackerNewsConfig{Enabled: true}}
	firstSeen := time.Date(2026, 12, 28, 7, 0, 0, 0, time.UTC)
	digestAt := firstSeen.Add(26 * time.Hour)

	p1 := NewPlugin(cfg)
	p1.now = func() time.Time { return firstSeen }
	p1.ensureBaseline()
	p1.fetchTopStories = func(context.Context) ([]int, error) { return []int{7}, nil }
	p1.fetchOnce(context.Background())

	p2 := NewPlugin(cfg)
	callbacks := attachRestartCallbacks(p2, digestAt)
	p2.fetchStoryDetails = func(context.Context, []int) ([]Story, error) {
		return []Story{{ID: 7, Title: "Stale after restart"}}, nil
	}
	loaded := p2.state.Stories[7]
	if loaded.Count != 1 || !loaded.SeenAt.Equal(firstSeen) {
		t.Fatalf("restarted story = %+v, want count 1 and seen_at %v", loaded, firstSeen)
	}

	p2.runDigestIfDue(context.Background(), digestAt)

	if callbacks.notifications != 0 || len(callbacks.openPaths) != 0 {
		t.Fatalf("stale story after restart notified=%d opened=%v, want none",
			callbacks.notifications, callbacks.openPaths)
	}
	if len(p2.state.Stories) != 0 {
		t.Fatalf("stale stories after restart digest = %+v, want empty", p2.state.Stories)
	}
	if !p2.state.LastDigestAt.Equal(digestAt) {
		t.Fatalf("LastDigestAt = %v, want %v", p2.state.LastDigestAt, digestAt)
	}
}

func TestRunRetriesAfterStartupFetchFailureHeadless(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		h := newSynctestHarness(t)
		p := h.plugin
		var fetches atomic.Int32
		p.fetchTopStories = func(context.Context) ([]int, error) {
			if fetches.Add(1) == 1 {
				return nil, errors.New("offline")
			}
			return []int{2}, nil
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
		p.mu.Lock()
		startupStories := len(p.state.Stories)
		p.mu.Unlock()
		if startupStories != 0 {
			t.Fatalf("stories after failed startup fetch = %d, want 0", startupStories)
		}
		time.Sleep(30 * time.Minute)
		synctest.Wait()
		if got := fetches.Load(); got != 2 {
			t.Fatalf("fetches after retry = %d, want 2", got)
		}
		p.mu.Lock()
		recovered := p.state.Stories[2]
		p.mu.Unlock()
		if recovered.Count != 1 {
			t.Fatalf("recovered story = %+v", recovered)
		}
		if got := h.notificationCount(); got != 0 {
			t.Fatalf("unexpected digest notification after retry: %d", got)
		}
	})
}

func TestFetchOnceEmptyTopStoriesKeepsFreshStories(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)
	h := newTestHarness(t, now)
	p := h.plugin
	p.state = DigestState{
		LastDigestAt: now,
		Stories: map[int]Story{
			1: {ID: 1, Title: "Keep me", Count: 3, SeenAt: now.Add(-time.Hour)},
		},
	}
	p.fetchTopStories = func(context.Context) ([]int, error) { return nil, nil }

	p.fetchOnce(context.Background())

	if len(p.state.Stories) != 1 || p.state.Stories[1].Title != "Keep me" || p.state.Stories[1].Count != 3 {
		t.Fatalf("fresh stories after empty top list = %+v", p.state.Stories)
	}
	persisted, _, err := loadDigestState(p.statePath)
	if err != nil {
		t.Fatal(err)
	}
	if len(persisted.Stories) != 1 || persisted.Stories[1].Count != 3 {
		t.Fatalf("persisted stories after empty top list = %+v", persisted.Stories)
	}
}

func TestPluginNeverOverwritesFutureOrMalformedStateHeadless(t *testing.T) {
	cases := []struct {
		name     string
		original string
	}{
		{
			name: "future-revision",
			original: `{
  "data_revision": 6,
  "last_digest_at": "2026-12-27T08:00:00Z",
  "stories": {
    "42": {"title": "Future", "count": 10, "seen_at": "2026-12-27T13:00:00Z"}
  },
  "future_top_level": {"keep": true}
}`,
		},
		{name: "malformed", original: `{"data_revision": 2, "stories": {`},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			isolateTestEnvironment(t)
			statePath := config.AppCachePath(filepath.Join("hackernews", digestStateFilename))
			if err := os.MkdirAll(filepath.Dir(statePath), 0o700); err != nil {
				t.Fatal(err)
			}
			if err := os.WriteFile(statePath, []byte(tc.original), 0o600); err != nil {
				t.Fatal(err)
			}
			p := NewPlugin(&config.AppConfig{HackerNews: config.HackerNewsConfig{Enabled: true}})
			if !p.stateReadOnly.Load() {
				t.Fatal("plugin did not mark future or malformed state read-only")
			}
			now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)
			callbacks := attachRestartCallbacks(p, now)
			p.fetchTopStories = func(context.Context) ([]int, error) { return []int{1}, nil }
			p.fetchOnce(context.Background())
			p.runDigestIfDue(context.Background(), now)
			if callbacks.releaseCalls > 1 {
				t.Fatalf("release calls = %d, want at most 1", callbacks.releaseCalls)
			}
			after, err := os.ReadFile(statePath)
			if err != nil {
				t.Fatal(err)
			}
			if string(after) != tc.original {
				t.Fatalf("read-only state was modified:\ngot:  %s\nwant: %s", after, tc.original)
			}
		})
	}
}
