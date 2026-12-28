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

	mu            sync.Mutex
	dialogTexts   []string
	releaseCalls  int
	dialogErr     error
	onDialogStart func(context.Context)
}

func newTestHarness(t *testing.T, now time.Time) *testPluginHarness {
	t.Helper()
	isolateTestEnvironment(t)
	h := &testPluginHarness{now: now}
	p := &Plugin{
		cfg:       &config.AppConfig{HackerNews: config.HackerNewsConfig{Enabled: true}},
		client:    NewClient(nil),
		statePath: filepath.Join(t.TempDir(), "hackernews", digestStateFilename),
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
	p.runDialog = func(ctx context.Context, text string) error {
		h.mu.Lock()
		onStart := h.onDialogStart
		err := h.dialogErr
		h.mu.Unlock()
		if onStart != nil {
			onStart(ctx)
		}
		h.mu.Lock()
		h.dialogTexts = append(h.dialogTexts, text)
		h.mu.Unlock()
		return err
	}
	p.state = DigestState{Stories: make(map[int]Story)}
	h.plugin = p
	return h
}

func newSynctestHarness(t *testing.T) *testPluginHarness {
	t.Helper()
	h := newTestHarness(t, time.Time{})
	// Shift off the hour so hourly fetches do not race the 14:00 digest.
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

func (h *testPluginHarness) dialogCount() int {
	h.mu.Lock()
	defer h.mu.Unlock()
	return len(h.dialogTexts)
}

func (h *testPluginHarness) texts() []string {
	h.mu.Lock()
	defer h.mu.Unlock()
	return append([]string(nil), h.dialogTexts...)
}

func (h *testPluginHarness) releases() int {
	h.mu.Lock()
	defer h.mu.Unlock()
	return h.releaseCalls
}

func TestDigestCatchesUpAtStartupAndResetsAfterDialogCloses(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.Local)
	h := newTestHarness(t, now)
	p := h.plugin
	p.state = DigestState{
		LastDigestAt: time.Date(2026, 12, 27, 14, 0, 0, 0, time.Local),
		Stories: map[int]Story{
			1: {ID: 1, Title: "Too old", Points: 999, SeenAt: now.Add(-25 * time.Hour)},
			2: {ID: 2, Title: "Big story", Points: 500, SeenAt: now.Add(-2 * time.Hour)},
			3: {ID: 3, Title: "Small story", Points: 10, SeenAt: now.Add(-23 * time.Hour)},
			4: {ID: 4, Title: "", Points: 1000, SeenAt: now.Add(-time.Hour)},
		},
	}

	p.runDigestIfDue(context.Background(), now)

	if got := h.dialogCount(); got != 1 {
		t.Fatalf("dialog calls = %d, want 1", got)
	}
	text := h.texts()[0]
	if !strings.Contains(text, "Big story") || !strings.Contains(text, "Small story") {
		t.Fatalf("digest text missing stories:\n%s", text)
	}
	if strings.Index(text, "Big story") > strings.Index(text, "Small story") {
		t.Fatalf("digest is not sorted by points:\n%s", text)
	}
	if strings.Contains(text, "Too old") || strings.Contains(text, "999") {
		t.Fatalf("digest included an old story:\n%s", text)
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
	if got := h.dialogCount(); got != 1 {
		t.Fatalf("digest repeated after completion: dialog calls = %d", got)
	}
}

func TestDigestWaitsFor1400AndRunsAtBoundary(t *testing.T) {
	now := time.Date(2026, 12, 28, 13, 59, 0, 0, time.Local)
	h := newTestHarness(t, now)
	p := h.plugin
	p.state = DigestState{
		LastDigestAt: time.Date(2026, 12, 27, 14, 0, 0, 0, time.Local),
		Stories: map[int]Story{
			1: {ID: 1, Title: "Story", Points: 10, SeenAt: now.Add(-time.Hour)},
		},
	}

	p.runDigestIfDue(context.Background(), now)
	if got := h.dialogCount(); got != 0 {
		t.Fatalf("digest ran before 14:00: %d dialog calls", got)
	}

	boundary := time.Date(2026, 12, 28, 14, 0, 0, 0, time.Local)
	h.setNow(boundary)
	p.runDigestIfDue(context.Background(), boundary)
	if got := h.dialogCount(); got != 1 {
		t.Fatalf("digest did not run at 14:00: %d dialog calls", got)
	}

	if got, want := nextDigestTime(boundary), time.Date(2026, 12, 29, 14, 0, 0, 0, time.Local); !got.Equal(want) {
		t.Fatalf("nextDigestTime(14:00) = %v, want %v", got, want)
	}
	if got, want := nextDigestTime(now), boundary; !got.Equal(want) {
		t.Fatalf("nextDigestTime(13:59) = %v, want %v", got, want)
	}
	if got, want := latestScheduledDigest(now), time.Date(2026, 12, 27, 14, 0, 0, 0, time.Local); !got.Equal(want) {
		t.Fatalf("latestScheduledDigest(13:59) = %v, want %v", got, want)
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
	if got := h.dialogCount(); got != 0 {
		t.Fatalf("fresh state opened %d digest dialogs", got)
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

func TestDigestShowsTopFiftyByPoints(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.Local)
	h := newTestHarness(t, now)
	p := h.plugin
	stories := make(map[int]Story, 60)
	for id := 1; id <= 60; id++ {
		stories[id] = Story{
			ID:     id,
			Title:  fmt.Sprintf("Story %d", id),
			Points: id,
			SeenAt: now.Add(-time.Hour),
		}
	}
	p.state = DigestState{
		LastDigestAt: time.Date(2026, 12, 27, 14, 0, 0, 0, time.Local),
		Stories:      stories,
	}

	p.runDigestIfDue(context.Background(), now)

	if got := h.dialogCount(); got != 1 {
		t.Fatalf("dialog calls = %d, want 1", got)
	}
	text := h.texts()[0]
	if !strings.Contains(text, "Story 60") || !strings.Contains(text, "Story 11") {
		t.Fatalf("digest missing top stories:\n%s", text)
	}
	if strings.Contains(text, "Story 10") {
		t.Fatalf("digest included story outside top 50:\n%s", text)
	}
	if count := strings.Count(text, " pts "); count != 50 {
		t.Fatalf("digest lines = %d, want 50", count)
	}
	if strings.Index(text, "Story 60") > strings.Index(text, "Story 59") {
		t.Fatalf("digest is not sorted by points:\n%s", text)
	}
}

func TestDigestDialogErrorStillResetsState(t *testing.T) {
	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.Local)
	h := newTestHarness(t, now)
	h.dialogErr = errors.New("kdialog missing")
	p := h.plugin
	p.state = DigestState{
		LastDigestAt: time.Date(2026, 12, 27, 14, 0, 0, 0, time.Local),
		Stories: map[int]Story{
			1: {ID: 1, Title: "Story", Points: 10, SeenAt: now.Add(-time.Hour)},
		},
	}

	p.runDigestIfDue(context.Background(), now)

	if got := h.releases(); got != 1 {
		t.Fatalf("release calls = %d, want 1", got)
	}
	if len(p.state.Stories) != 0 {
		t.Fatalf("stories after failed dialog = %d, want 0", len(p.state.Stories))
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
	h.onDialogStart = func(context.Context) { cancel() }
	h.dialogErr = context.Canceled
	originalLast := time.Date(2026, 12, 27, 14, 0, 0, 0, time.Local)
	p.state = DigestState{
		LastDigestAt: originalLast,
		Stories: map[int]Story{
			1: {ID: 1, Title: "Story", Points: 10, SeenAt: now.Add(-time.Hour)},
		},
	}

	p.runDigestIfDue(ctx, now)

	if got := h.releases(); got != 0 {
		t.Fatalf("release calls = %d, want 0", got)
	}
	if len(p.state.Stories) != 1 {
		t.Fatalf("stories after cancelled dialog = %d, want 1", len(p.state.Stories))
	}
	if !p.state.LastDigestAt.Equal(originalLast) {
		t.Fatalf("LastDigestAt = %v, want %v", p.state.LastDigestAt, originalLast)
	}
}

func TestFetchOnceMergesFrontPageAndPrunesOldStories(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch r.URL.Path {
		case "/topstories.json":
			_ = json.NewEncoder(w).Encode([]int{1, 2})
		case "/item/1.json":
			_ = json.NewEncoder(w).Encode(map[string]any{"id": 1, "title": "Fresh title", "score": 777})
		case "/item/2.json":
			_ = json.NewEncoder(w).Encode(map[string]any{"id": 2, "title": "Second", "score": 5})
		default:
			http.NotFound(w, r)
		}
	}))
	defer server.Close()

	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)
	h := newTestHarness(t, now)
	p := h.plugin
	p.client = NewClient(server.Client())
	p.client.apiBaseURL = server.URL
	p.state = DigestState{
		LastDigestAt: now.Add(-time.Hour),
		Stories: map[int]Story{
			1:  {ID: 1, Title: "Old title", Points: 10, SeenAt: now.Add(-time.Hour)},
			99: {ID: 99, Title: "Expired", Points: 50, SeenAt: now.Add(-25 * time.Hour)},
		},
	}

	p.fetchOnce(context.Background())

	if len(p.state.Stories) != 2 {
		t.Fatalf("stories after fetch = %d, want 2", len(p.state.Stories))
	}
	story1 := p.state.Stories[1]
	if story1.Title != "Fresh title" || story1.Points != 777 || !story1.SeenAt.Equal(now) {
		t.Fatalf("story 1 = %+v", story1)
	}
	if _, ok := p.state.Stories[99]; ok {
		t.Fatal("expired story was not pruned")
	}
	if p.state.Stories[2].Title != "Second" || p.state.Stories[2].Points != 5 {
		t.Fatalf("story 2 = %+v", p.state.Stories[2])
	}
	persisted, _, err := loadDigestState(p.statePath)
	if err != nil {
		t.Fatal(err)
	}
	if len(persisted.Stories) != 2 {
		t.Fatalf("persisted stories = %d, want 2", len(persisted.Stories))
	}
}

func TestFetchOnceFailureKeepsExistingStories(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		http.Error(w, "down", http.StatusServiceUnavailable)
	}))
	defer server.Close()

	now := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)
	h := newTestHarness(t, now)
	p := h.plugin
	p.client = NewClient(server.Client())
	p.client.apiBaseURL = server.URL
	p.state = DigestState{
		LastDigestAt: now.Add(-time.Hour),
		Stories: map[int]Story{
			1: {ID: 1, Title: "Existing", Points: 10, SeenAt: now.Add(-time.Hour)},
		},
	}

	p.fetchOnce(context.Background())

	if len(p.state.Stories) != 1 || p.state.Stories[1].Title != "Existing" {
		t.Fatalf("stories after failed fetch = %+v", p.state.Stories)
	}
}

func TestRunFetchesEveryHourHeadless(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		h := newSynctestHarness(t)
		p := h.plugin
		var fetches atomic.Int32
		p.fetchFrontPage = func(context.Context) ([]Story, error) {
			fetches.Add(1)
			return []Story{{ID: 1, Title: "Headless story", Points: 10}}, nil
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
		time.Sleep(59 * time.Minute)
		synctest.Wait()
		if got := fetches.Load(); got != 1 {
			t.Fatalf("fetches before one hour = %d, want 1", got)
		}
		time.Sleep(2 * time.Minute)
		synctest.Wait()
		if got := fetches.Load(); got != 2 {
			t.Fatalf("fetches after one hour = %d, want 2", got)
		}
		if got := h.dialogCount(); got != 0 {
			t.Fatalf("unexpected digest in the first hour: %d", got)
		}
	})
}

func TestRunShowsDigestAt1400AndResetsHeadless(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		h := newSynctestHarness(t)
		p := h.plugin
		p.fetchFrontPage = func(context.Context) ([]Story, error) {
			return []Story{{ID: 1, Title: "Headless story", Points: 42}}, nil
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
		if got := h.dialogCount(); got != 0 {
			t.Fatalf("digest opened before 14:00: %d", got)
		}

		time.Sleep(2 * time.Second)
		synctest.Wait()
		if got := h.dialogCount(); got != 1 {
			t.Fatalf("digest calls at 14:00 = %d, want 1", got)
		}
		if text := h.texts()[0]; !strings.Contains(text, "Headless story") {
			t.Fatalf("digest text missing fetched story:\n%s", text)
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

		time.Sleep(time.Hour)
		synctest.Wait()
		if got := h.dialogCount(); got != 1 {
			t.Fatalf("digest repeated after completion: %d", got)
		}
	})
}

func TestRunCatchesUpMissedDigestAtStartupHeadless(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		h := newSynctestHarness(t)
		p := h.plugin
		p.state.LastDigestAt = p.now().Add(-25 * time.Hour)
		p.fetchFrontPage = func(context.Context) ([]Story, error) {
			return []Story{{ID: 1, Title: "Missed digest story", Points: 7}}, nil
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

		if got := h.dialogCount(); got != 1 {
			t.Fatalf("startup catch-up digest calls = %d, want 1", got)
		}
		if text := h.texts()[0]; !strings.Contains(text, "Missed digest story") {
			t.Fatalf("startup digest text:\n%s", text)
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
	})
}

func TestShowKDialogUsesScrollableTextboxHeadless(t *testing.T) {
	isolateTestEnvironment(t)
	dir := t.TempDir()
	argsPath := filepath.Join(dir, "args")
	bodyPath := filepath.Join(dir, "body")
	scriptPath := filepath.Join(dir, "kdialog")
	script := "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$KD_ARGS\"\n/bin/cat \"$4\" > \"$KD_BODY\"\n"
	if err := os.WriteFile(scriptPath, []byte(script), 0o755); err != nil {
		t.Fatal(err)
	}
	t.Setenv("PATH", dir)
	t.Setenv("KD_ARGS", argsPath)
	t.Setenv("KD_BODY", bodyPath)

	if err := showKDialog(context.Background(), "digest body\n"); err != nil {
		t.Fatalf("showKDialog() error = %v", err)
	}
	argsBytes, err := os.ReadFile(argsPath)
	if err != nil {
		t.Fatal(err)
	}
	args := strings.Split(strings.TrimSpace(string(argsBytes)), "\n")
	if len(args) != 6 || args[0] != "--title" || args[1] != dialogTitle || args[2] != "--textbox" || args[4] != "900" || args[5] != "600" {
		t.Fatalf("kdialog args = %q", args)
	}
	body, err := os.ReadFile(bodyPath)
	if err != nil {
		t.Fatal(err)
	}
	if string(body) != "digest body\n" {
		t.Fatalf("textbox body = %q", body)
	}
	if _, err := os.Stat(args[3]); !os.IsNotExist(err) {
		t.Fatalf("digest temp file %q was not removed: %v", args[3], err)
	}
	entries, err := os.ReadDir(os.Getenv("TMPDIR"))
	if err != nil {
		t.Fatal(err)
	}
	if len(entries) != 0 {
		t.Fatalf("digest left temporary files behind: %v", entries)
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
