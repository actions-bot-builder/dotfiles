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
			name:       "just-before-1400",
			now:        time.Date(2026, 12, 28, 13, 59, 59, 999_999_999, utc),
			wantNext:   time.Date(2026, 12, 28, 14, 0, 0, 0, utc),
			wantLatest: time.Date(2026, 12, 27, 14, 0, 0, 0, utc),
			wantDur:    time.Nanosecond,
		},
		{
			name:          "exactly-1400",
			now:           time.Date(2026, 12, 28, 14, 0, 0, 0, utc),
			wantNext:      time.Date(2026, 12, 29, 14, 0, 0, 0, utc),
			wantLatest:    time.Date(2026, 12, 28, 14, 0, 0, 0, utc),
			wantDur:       24 * time.Hour,
			checkOffset:   true,
			wantOffsetNow: 0,
			wantOffsetNxt: 0,
		},
		{
			name:       "just-after-1400",
			now:        time.Date(2026, 12, 28, 14, 0, 0, 1, utc),
			wantNext:   time.Date(2026, 12, 29, 14, 0, 0, 0, utc),
			wantLatest: time.Date(2026, 12, 28, 14, 0, 0, 0, utc),
			wantDur:    24*time.Hour - time.Nanosecond,
		},
		{
			name:          "spring-forward-before-digest",
			now:           time.Date(2026, 3, 8, 0, 23, 0, 0, newYork),
			wantNext:      time.Date(2026, 3, 8, 14, 0, 0, 0, newYork),
			wantLatest:    time.Date(2026, 3, 7, 14, 0, 0, 0, newYork),
			wantDur:       12*time.Hour + 37*time.Minute,
			checkOffset:   true,
			wantOffsetNow: -5 * 3600,
			wantOffsetNxt: -4 * 3600,
		},
		{
			name:          "spring-forward-boundary",
			now:           time.Date(2026, 3, 8, 14, 0, 0, 0, newYork),
			wantNext:      time.Date(2026, 3, 9, 14, 0, 0, 0, newYork),
			wantLatest:    time.Date(2026, 3, 8, 14, 0, 0, 0, newYork),
			wantDur:       24 * time.Hour,
			checkOffset:   true,
			wantOffsetNow: -4 * 3600,
			wantOffsetNxt: -4 * 3600,
		},
		{
			name:          "fall-back-before-digest",
			now:           time.Date(2026, 11, 1, 0, 23, 0, 0, newYork),
			wantNext:      time.Date(2026, 11, 1, 14, 0, 0, 0, newYork),
			wantLatest:    time.Date(2026, 10, 31, 14, 0, 0, 0, newYork),
			wantDur:       14*time.Hour + 37*time.Minute,
			checkOffset:   true,
			wantOffsetNow: -4 * 3600,
			wantOffsetNxt: -5 * 3600,
		},
		{
			name:          "fall-back-boundary",
			now:           time.Date(2026, 11, 1, 14, 0, 0, 0, newYork),
			wantNext:      time.Date(2026, 11, 2, 14, 0, 0, 0, newYork),
			wantLatest:    time.Date(2026, 11, 1, 14, 0, 0, 0, newYork),
			wantDur:       24 * time.Hour,
			checkOffset:   true,
			wantOffsetNow: -5 * 3600,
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
	now := time.Date(2026, 12, 28, 14, 0, 0, 0, time.UTC)
	h := newTestHarness(t, now)
	p := h.plugin

	p.state.LastDigestAt = now
	if p.digestDue(now) {
		t.Fatal("digest is due when LastDigestAt equals the boundary")
	}
	p.state.LastDigestAt = now.Add(-time.Nanosecond)
	if !p.digestDue(now) {
		t.Fatal("digest is not due immediately before the boundary")
	}
	p.state.LastDigestAt = time.Time{}
	if p.digestDue(now) {
		t.Fatal("zero LastDigestAt must not trigger a digest")
	}
}

func TestDigestWindowBoundaryAndEmptyTitle(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)
	cutoff := now.Add(-digestWindow)
	h := newTestHarness(t, now)
	p := h.plugin
	p.state = DigestState{
		LastDigestAt: time.Date(2026, 12, 27, 14, 0, 0, 0, time.UTC),
		Stories: map[int]Story{
			1: {ID: 1, Title: "At cutoff", Points: 100, SeenAt: cutoff},
			2: {ID: 2, Title: "One nanosecond too old", Points: 1000, SeenAt: cutoff.Add(-time.Nanosecond)},
			3: {ID: 3, Title: "One nanosecond inside", Points: 50, SeenAt: cutoff.Add(time.Nanosecond)},
			4: {ID: 4, Title: "", Points: 2000, SeenAt: now.Add(-time.Hour)},
		},
	}

	p.runDigestIfDue(context.Background(), now)

	if got := h.dialogCount(); got != 1 {
		t.Fatalf("dialog calls = %d, want 1", got)
	}
	text := h.texts()[0]
	if !strings.Contains(text, "At cutoff") || !strings.Contains(text, "One nanosecond inside") {
		t.Fatalf("digest omitted boundary stories:\n%s", text)
	}
	if strings.Contains(text, "One nanosecond too old") || strings.Contains(text, "2000") {
		t.Fatalf("digest included excluded stories:\n%s", text)
	}
	if len(p.state.Stories) != 0 {
		t.Fatalf("stories after digest = %d, want 0", len(p.state.Stories))
	}
}

func TestDigestWithNoStoriesSkipsDialogAndAdvances(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)
	h := newTestHarness(t, now)
	p := h.plugin
	p.state = DigestState{
		LastDigestAt: time.Date(2026, 12, 27, 14, 0, 0, 0, time.UTC),
		Stories: map[int]Story{
			99: {ID: 99, Title: "Expired", Points: 500, SeenAt: now.Add(-digestWindow - time.Second)},
		},
	}

	p.runDigestIfDue(context.Background(), now)

	if got := h.dialogCount(); got != 0 {
		t.Fatalf("empty digest opened %d dialogs, want 0", got)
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

func TestTopStoriesTieBreakAndLimit(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)
	cutoff := now.Add(-digestWindow)
	stories := map[int]Story{
		30: {ID: 30, Title: "Thirty", Points: 100, SeenAt: now},
		10: {ID: 10, Title: "Ten", Points: 100, SeenAt: now},
		20: {ID: 20, Title: "Twenty", Points: 100, SeenAt: now},
		40: {ID: 40, Title: "Forty", Points: 5, SeenAt: now},
	}
	top := topStories(stories, cutoff, 0)
	wantIDs := []int{10, 20, 30, 40}
	if len(top) != len(wantIDs) {
		t.Fatalf("topStories length = %d, want %d", len(top), len(wantIDs))
	}
	for index, wantID := range wantIDs {
		if top[index].ID != wantID {
			t.Fatalf("topStories[%d].ID = %d, want %d", index, top[index].ID, wantID)
		}
	}
	limited := topStories(stories, cutoff, 2)
	if len(limited) != 2 || limited[0].ID != 10 || limited[1].ID != 20 {
		t.Fatalf("limited topStories = %+v", limited)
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
			wantBoundary: time.Date(2026, 3, 8, 14, 0, 0, 0, newYork),
		},
		{
			name:         "fall-back",
			start:        time.Date(2026, 11, 1, 0, 23, 0, 0, newYork),
			wantBoundary: time.Date(2026, 11, 1, 14, 0, 0, 0, newYork),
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
				p.fetchFrontPage = func(context.Context) ([]Story, error) {
					return []Story{{ID: 1, Title: "DST story", Points: 42}}, nil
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
				if got := h.dialogCount(); got != 0 {
					t.Fatalf("digest opened before DST boundary: %d", got)
				}
				time.Sleep(2 * time.Second)
				synctest.Wait()
				if got := h.dialogCount(); got != 1 {
					t.Fatalf("digest calls at DST boundary = %d, want 1", got)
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
				if got := h.dialogCount(); got != 1 {
					t.Fatalf("digest repeated after DST boundary: %d", got)
				}
			})
		})
	}
}

type restartCallbacks struct {
	now          time.Time
	dialogTexts  []string
	releaseCalls int
}

func attachRestartCallbacks(p *Plugin, now time.Time) *restartCallbacks {
	callbacks := &restartCallbacks{now: now}
	p.now = func() time.Time { return callbacks.now }
	p.runDialog = func(_ context.Context, text string) error {
		callbacks.dialogTexts = append(callbacks.dialogTexts, text)
		return nil
	}
	p.releaseMemory = func() { callbacks.releaseCalls++ }
	return callbacks
}

func TestRestartPreservesStateAndDoesNotRepeatDigestHeadless(t *testing.T) {
	isolateTestEnvironment(t)
	cfg := &config.AppConfig{HackerNews: config.HackerNewsConfig{Enabled: true}}
	statePath := config.AppCachePath(filepath.Join("hackernews", digestStateFilename))

	baselineAt := time.Date(2026, 12, 28, 12, 0, 0, 0, time.UTC)
	fetchAt := time.Date(2026, 12, 28, 13, 0, 0, 0, time.UTC)
	digestAt := time.Date(2026, 12, 28, 14, 0, 0, 0, time.UTC)
	restartAt := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)

	p1 := NewPlugin(cfg)
	cb1 := attachRestartCallbacks(p1, baselineAt)
	p1.ensureBaseline()
	p1.fetchFrontPage = func(context.Context) ([]Story, error) {
		return []Story{{ID: 7, Title: "Before restart", Points: 88}}, nil
	}
	cb1.now = fetchAt
	p1.fetchOnce(context.Background())

	saved, needsRewrite, err := loadDigestState(statePath)
	if err != nil {
		t.Fatal(err)
	}
	if needsRewrite {
		t.Fatal("fresh state must not request a rewrite")
	}
	if !saved.LastDigestAt.Equal(baselineAt) || saved.Stories[7].Title != "Before restart" {
		t.Fatalf("persisted state before restart = %+v", saved)
	}

	p2 := NewPlugin(cfg)
	cb2 := attachRestartCallbacks(p2, digestAt)
	if len(p2.state.Stories) != 1 || p2.state.Stories[7].Title != "Before restart" {
		t.Fatalf("restarted plugin did not load stories: %+v", p2.state.Stories)
	}
	p2.runDigestIfDue(context.Background(), digestAt)
	if len(cb2.dialogTexts) != 1 || !strings.Contains(cb2.dialogTexts[0], "Before restart") {
		t.Fatalf("restart catch-up digest = %v", cb2.dialogTexts)
	}
	if cb2.releaseCalls != 1 {
		t.Fatalf("restart release calls = %d, want 1", cb2.releaseCalls)
	}
	if len(p2.state.Stories) != 0 || !p2.state.LastDigestAt.Equal(digestAt) {
		t.Fatalf("state after restart digest = %+v", p2.state)
	}

	p3 := NewPlugin(cfg)
	cb3 := attachRestartCallbacks(p3, restartAt)
	if len(p3.state.Stories) != 0 || !p3.state.LastDigestAt.Equal(digestAt) {
		t.Fatalf("second restart resurrected old state: %+v", p3.state)
	}
	p3.runDigestIfDue(context.Background(), restartAt)
	if len(cb3.dialogTexts) != 0 || cb3.releaseCalls != 0 {
		t.Fatalf("digest repeated after restart: texts=%v releases=%d", cb3.dialogTexts, cb3.releaseCalls)
	}
}

func TestRunRetriesAfterStartupFetchFailureHeadless(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		h := newSynctestHarness(t)
		p := h.plugin
		var fetches atomic.Int32
		p.fetchFrontPage = func(context.Context) ([]Story, error) {
			if fetches.Add(1) == 1 {
				return nil, errors.New("offline")
			}
			return []Story{{ID: 2, Title: "Recovered", Points: 5}}, nil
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
		time.Sleep(time.Hour)
		synctest.Wait()
		if got := fetches.Load(); got != 2 {
			t.Fatalf("fetches after retry = %d, want 2", got)
		}
		p.mu.Lock()
		recovered := p.state.Stories[2]
		p.mu.Unlock()
		if recovered.Title != "Recovered" {
			t.Fatalf("recovered story = %+v", recovered)
		}
		if got := h.dialogCount(); got != 0 {
			t.Fatalf("unexpected digest after retry: %d", got)
		}
	})
}

func TestFetchOnceEmptyFrontPageKeepsFreshStories(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)
	h := newTestHarness(t, now)
	p := h.plugin
	p.state = DigestState{
		LastDigestAt: now,
		Stories: map[int]Story{
			1: {ID: 1, Title: "Keep me", Points: 10, SeenAt: now.Add(-time.Hour)},
		},
	}
	p.fetchFrontPage = func(context.Context) ([]Story, error) { return nil, nil }

	p.fetchOnce(context.Background())

	if len(p.state.Stories) != 1 || p.state.Stories[1].Title != "Keep me" {
		t.Fatalf("fresh stories after empty front page = %+v", p.state.Stories)
	}
	persisted, _, err := loadDigestState(p.statePath)
	if err != nil {
		t.Fatal(err)
	}
	if len(persisted.Stories) != 1 || persisted.Stories[1].Title != "Keep me" {
		t.Fatalf("persisted stories after empty front page = %+v", persisted.Stories)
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
  "data_revision": 2,
  "last_digest_at": "2026-12-27T14:00:00Z",
  "stories": {
    "42": {"title": "Future", "points": 10, "seen_at": "2026-12-27T13:00:00Z"}
  },
  "future_top_level": {"keep": true}
}`,
		},
		{name: "malformed", original: `{"data_revision": 1, "stories": {`},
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
			p.fetchFrontPage = func(context.Context) ([]Story, error) {
				return []Story{{ID: 1, Title: "New", Points: 99}}, nil
			}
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
