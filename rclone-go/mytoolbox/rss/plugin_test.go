package rss

import (
	"context"
	"errors"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"testing/synctest"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

func isolateTestEnvironment(t *testing.T) {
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
}

func testConfig(sources ...config.RSSSource) *config.AppConfig {
	return &config.AppConfig{
		RSS: config.RSSConfig{
			Enabled:         true,
			PollingInterval: 15 * time.Minute,
			Sources:         sources,
		},
	}
}

func newsItem(title, url, source string, minute int) News {
	return News{
		ID:        url,
		Title:     title,
		URL:       url,
		Source:    source,
		Published: time.Date(2026, 12, 8, 12, minute, 0, 0, time.UTC),
	}
}

func TestDisabledOrUnconfiguredPluginHasNoSurfaceAndRunWaitsForCancel(t *testing.T) {
	for _, tc := range []struct {
		name string
		cfg  *config.AppConfig
	}{
		{name: "disabled", cfg: &config.AppConfig{RSS: config.RSSConfig{Enabled: false, Sources: []config.RSSSource{{URL: "https://example.com/feed"}}}}},
		{name: "no-sources", cfg: &config.AppConfig{RSS: config.RSSConfig{Enabled: true}}},
	} {
		t.Run(tc.name, func(t *testing.T) {
			isolateTestEnvironment(t)
			p := NewPlugin(tc.cfg)
			if p.MenuItems() != nil {
				t.Fatalf("MenuItems() = %+v, want nil", p.MenuItems())
			}
			if p.WidgetData() != nil {
				t.Fatalf("WidgetData() = %+v, want nil", p.WidgetData())
			}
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
				t.Fatal("inactive plugin Run did not return on cancellation")
			}
		})
	}
}

func TestPluginMenuHasSeeRSSFeedAction(t *testing.T) {
	isolateTestEnvironment(t)
	p := NewPlugin(testConfig(config.RSSSource{Name: "Example", URL: "https://example.com/feed"}))
	items := p.MenuItems()
	if len(items) != 1 {
		t.Fatalf("MenuItems() length = %d, want 1", len(items))
	}
	item := items[0]
	if item.Label != "See RSS feed" {
		t.Fatalf("menu label = %q, want See RSS feed", item.Label)
	}
	if item.Type != pluginapi.MenuItemAction || !item.Enabled || item.Action.Type != pluginapi.ActionPlugin || item.Action.Action != actionSeeFeed {
		t.Fatalf("menu item = %+v, want enabled see_feed plugin action", item)
	}
	if item.Key != "rss_see_feed" {
		t.Fatalf("menu key = %q, want rss_see_feed", item.Key)
	}
}

func TestFetchOnceUsesSourcesFromYAMLConfig(t *testing.T) {
	isolateTestEnvironment(t)

	var mu sync.Mutex
	hits := map[string]int{}
	serverA := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/alpha.xml" {
			http.NotFound(w, r)
			return
		}
		mu.Lock()
		hits["alpha"]++
		mu.Unlock()
		_, _ = w.Write([]byte(`<rss><channel><title>Alpha Feed</title>
			<item><title>Alpha Story</title><link>https://example.com/alpha</link><pubDate>Tue, 08 Dec 2026 10:00:00 GMT</pubDate></item>
			</channel></rss>`))
	}))
	defer serverA.Close()
	serverB := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/beta.xml" {
			http.NotFound(w, r)
			return
		}
		mu.Lock()
		hits["beta"]++
		mu.Unlock()
		_, _ = w.Write([]byte(`<rss><channel><title>Beta Feed</title>
			<item><title>Beta Story</title><link>https://example.com/beta</link><pubDate>Tue, 08 Dec 2026 11:00:00 GMT</pubDate></item>
			</channel></rss>`))
	}))
	defer serverB.Close()

	configPath := filepath.Join(t.TempDir(), "config.yaml")
	configYAML := "version: 1\nrss:\n  polling_interval: 10m\n  sources:\n" +
		"    - name: Alpha Configured\n      url: " + serverA.URL + "/alpha.xml\n" +
		"    - " + serverB.URL + "/beta.xml\n"
	if err := os.WriteFile(configPath, []byte(configYAML), 0o600); err != nil {
		t.Fatal(err)
	}
	cfg, err := config.Load(configPath)
	if err != nil {
		t.Fatalf("config.Load() error = %v", err)
	}
	if len(cfg.RSS.Sources) != 2 ||
		cfg.RSS.Sources[0].URL != serverA.URL+"/alpha.xml" ||
		cfg.RSS.Sources[1].URL != serverB.URL+"/beta.xml" {
		t.Fatalf("loaded RSS sources = %+v, want YAML-configured endpoints", cfg.RSS.Sources)
	}

	p := NewPlugin(cfg)
	p.fetchOnce(context.Background())
	items := p.snapshot()
	if len(items) != 2 {
		t.Fatalf("snapshot = %+v, want one item from each configured feed", items)
	}
	if items[0].Title != "Beta Story" || items[0].Source != "Beta Feed" || items[0].URL != "https://example.com/beta" {
		t.Fatalf("newest item = %+v, want Beta Story from the feed title", items[0])
	}
	if items[1].Title != "Alpha Story" || items[1].Source != "Alpha Configured" || items[1].URL != "https://example.com/alpha" {
		t.Fatalf("older item = %+v, want Alpha Story with configured name", items[1])
	}
	mu.Lock()
	defer mu.Unlock()
	if hits["alpha"] != 1 || hits["beta"] != 1 || len(hits) != 2 {
		t.Fatalf("feed endpoint hits = %v, want one request to each YAML-configured source", hits)
	}
}

func TestFetchOnceSortsByRecencyDedupesAndCapsAtSixty(t *testing.T) {
	isolateTestEnvironment(t)
	sourceA := config.RSSSource{Name: "A", URL: "https://a.example/feed"}
	sourceB := config.RSSSource{Name: "B", URL: "https://b.example/feed"}
	p := NewPlugin(testConfig(sourceA, sourceB))
	p.fetchSource = func(_ context.Context, source config.RSSSource) ([]News, error) {
		items := make([]News, 0, 70)
		if source.URL == sourceA.URL {
			// 70 older items, deliberately unsorted.
			for i := 0; i < 70; i++ {
				title := "A " + strconv.Itoa(i)
				items = append(items, newsItem(title, "https://a.example/"+strconv.Itoa(i), "A", i%60))
			}
		} else {
			// Newest item plus a duplicate of A's newest to exercise dedupe.
			items = append(items, newsItem("Newest B", "https://b.example/newest", "B", 60))
			items = append(items, newsItem("Duplicate A", "https://a.example/59", "B", 50))
		}
		return items, nil
	}

	p.fetchOnce(context.Background())

	items := p.snapshot()
	if len(items) != maxNewsItems {
		t.Fatalf("snapshot length = %d, want %d", len(items), maxNewsItems)
	}
	if items[0].Title != "Newest B" || items[0].URL != "https://b.example/newest" {
		t.Fatalf("newest item = %+v, want B newest", items[0])
	}
	dupCount := 0
	for index := 1; index < len(items); index++ {
		if items[index].URL == "https://a.example/59" {
			dupCount++
		}
		if items[index].Published.After(items[index-1].Published) {
			t.Fatalf("items not sorted newest first at %d: %+v", index, items)
		}
	}
	if dupCount != 1 {
		t.Fatalf("duplicate URL kept %d times, want 1", dupCount)
	}
	for _, item := range items {
		if item.Title == "" || item.URL == "" || item.Source == "" {
			t.Fatalf("invalid item retained: %+v", item)
		}
	}
	retainedAcrossSources := 0
	p.mu.RLock()
	for _, sourceItems := range p.bySource {
		retainedAcrossSources += len(sourceItems)
	}
	p.mu.RUnlock()
	if retainedAcrossSources > maxNewsItems {
		t.Fatalf("per-source cache holds %d items, want at most %d", retainedAcrossSources, maxNewsItems)
	}

	data := p.WidgetData()
	if data == nil {
		t.Fatal("WidgetData() = nil, want rss_news")
	}
	widgetItems, ok := data[widgetKeyNews].([]News)
	if !ok {
		t.Fatalf("widget data type = %T, want []News", data[widgetKeyNews])
	}
	if len(widgetItems) != maxNewsItems || widgetItems[0].Title != "Newest B" {
		t.Fatalf("widget items = %+v", widgetItems[0])
	}
}

func TestWidgetDataReturnsEmptyArrayBeforeFirstFetch(t *testing.T) {
	isolateTestEnvironment(t)
	p := NewPlugin(testConfig(config.RSSSource{Name: "Example", URL: "https://example.com/feed"}))
	data := p.WidgetData()
	if data == nil {
		t.Fatal("WidgetData() = nil, want rss_news field")
	}
	items, ok := data[widgetKeyNews].([]News)
	if !ok || items == nil || len(items) != 0 {
		t.Fatalf("initial widget items = %#v, want empty non-nil []News", data[widgetKeyNews])
	}
}

func TestExcludeWordsMatchLiteralWhitespaceAndSymbols(t *testing.T) {
	terms := []string{"  marker+[x]  "}
	items := []News{
		newsItem("Synthetic  MARKER+[X]  title", "https://example.test/literal-match", "Synthetic", 3),
		newsItem("Synthetic marker+[x] title", "https://example.test/trimmed", "Synthetic", 2),
		newsItem("Synthetic  marker [x]  title", "https://example.test/different-symbol", "Synthetic", 1),
	}

	got := excludeMatchingTitles(items, terms)
	if len(got) != 2 {
		t.Fatalf("retained items = %+v, want only the two titles without the exact literal", got)
	}
	if got[0].URL != "https://example.test/trimmed" || got[1].URL != "https://example.test/different-symbol" {
		t.Fatalf("retained URLs = [%s, %s], want trimmed and different-symbol titles", got[0].URL, got[1].URL)
	}
}

func TestFetchOnceFiltersAndHighlightsSyntheticTitlesCaseInsensitively(t *testing.T) {
	isolateTestEnvironment(t)
	cfg := testConfig(config.RSSSource{Name: "Synthetic", URL: "https://example.test/feed"})
	cfg.RSS.ExcludeWords = []string{"muerto", "víctima", "fallecido", "canari"}
	cfg.RSS.HighlightWords = []string{"Andalucía", "Córdoba", "DGT", "Hacienda"}
	p := NewPlugin(cfg)
	p.fetchSource = func(context.Context, config.RSSSource) ([]News, error) {
		return []News{
			newsItem("Synthetic fixture xMUERTOx marker", "https://example.test/exclude-one", "Synthetic", 9),
			newsItem("Synthetic fixture VÍCTIMA-42 marker", "https://example.test/exclude-two", "Synthetic", 8),
			newsItem("Synthetic fixture FALLECIDO_marker", "https://example.test/exclude-three", "Synthetic", 7),
			newsItem("Synthetic fixture xCaNaRi_tail", "https://example.test/exclude-four", "Synthetic", 6),
			newsItem("Synthetic fixture prefixCÓRDOBAsuffix", "https://example.test/highlight-one", "Synthetic", 5),
			newsItem("Synthetic fixture ANDALUCÍA marker", "https://example.test/highlight-two", "Synthetic", 4),
			newsItem("Synthetic fixture DgT marker", "https://example.test/highlight-three", "Synthetic", 3),
			newsItem("Synthetic fixture hAcIeNdA marker", "https://example.test/highlight-four", "Synthetic", 2),
			newsItem("Fictional package build reached stable state", "https://example.test/plain", "Synthetic", 1),
		}, nil
	}

	p.fetchOnce(context.Background())
	items := p.snapshot()
	if len(items) != 5 {
		t.Fatalf("retained items = %+v, want four excluded and five kept", items)
	}
	wantURLs := []string{
		"https://example.test/highlight-one",
		"https://example.test/highlight-two",
		"https://example.test/highlight-three",
		"https://example.test/highlight-four",
		"https://example.test/plain",
	}
	for index, wantURL := range wantURLs {
		if items[index].URL != wantURL {
			t.Fatalf("retained item %d = %+v, want URL %q", index, items[index], wantURL)
		}
	}
	for _, item := range items {
		if item.Highlighted {
			t.Fatalf("internal news snapshot unexpectedly marked highlighted: %+v", item)
		}
	}

	data := p.WidgetData()
	widgetItems, ok := data[widgetKeyNews].([]News)
	if !ok || len(widgetItems) != 5 {
		t.Fatalf("widget data = %#v, want five items", data[widgetKeyNews])
	}
	for index := range widgetItems {
		wantHighlighted := index < 4
		if widgetItems[index].Highlighted != wantHighlighted {
			t.Fatalf("widget item %d highlighted = %t, want %t", index, widgetItems[index].Highlighted, wantHighlighted)
		}
	}
}

func TestFetchOnceKeepsPreviousItemsWhenOneSourceFailsAndForgetsRemovedSources(t *testing.T) {
	isolateTestEnvironment(t)
	sourceA := config.RSSSource{Name: "A", URL: "https://a.example/feed"}
	sourceB := config.RSSSource{Name: "B", URL: "https://b.example/feed"}
	p := NewPlugin(testConfig(sourceA, sourceB))
	call := 0
	p.fetchSource = func(_ context.Context, source config.RSSSource) ([]News, error) {
		call++
		if call <= 2 {
			if source.URL == sourceA.URL {
				return []News{newsItem("A old", "https://a.example/old", "A", 1)}, nil
			}
			return []News{newsItem("B old", "https://b.example/old", "B", 2)}, nil
		}
		if source.URL == sourceA.URL {
			return nil, errors.New("offline")
		}
		return []News{newsItem("B new", "https://b.example/new", "B", 3)}, nil
	}
	p.fetchOnce(context.Background())
	p.fetchOnce(context.Background())

	items := p.snapshot()
	if len(items) != 2 {
		t.Fatalf("items after one source failure = %+v, want A old and B new", items)
	}
	if items[0].Title != "B new" || items[1].Title != "A old" {
		t.Fatalf("items after partial failure = %+v", items)
	}

	// Config no longer lists B: its old items must not linger in memory.
	p.cfg.RSS.Sources = []config.RSSSource{sourceA}
	p.fetchSource = func(_ context.Context, source config.RSSSource) ([]News, error) {
		return nil, errors.New("offline")
	}
	p.fetchOnce(context.Background())
	if items := p.snapshot(); len(items) != 1 || items[0].Title != "A old" {
		t.Fatalf("items after source removal = %+v, want only A old", items)
	}
}

func TestRunPollsOnIntervalAndNotifies(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		isolateTestEnvironment(t)
		p := NewPlugin(&config.AppConfig{RSS: config.RSSConfig{
			Enabled:         true,
			PollingInterval: 15 * time.Minute,
			Sources:         []config.RSSSource{{Name: "A", URL: "https://a.example/feed"}},
		}})
		var fetches atomic.Int32
		p.fetchSource = func(context.Context, config.RSSSource) ([]News, error) {
			fetches.Add(1)
			return []News{newsItem("Story", "https://a.example/story", "A", 1)}, nil
		}
		var updates atomic.Int32
		ctx, cancel := context.WithCancel(context.Background())
		done := make(chan struct{})
		go func() {
			defer close(done)
			p.Run(ctx, func() { updates.Add(1) })
		}()
		defer func() {
			cancel()
			<-done
		}()
		synctest.Wait()
		if got := fetches.Load(); got != 1 {
			t.Fatalf("startup fetches = %d, want 1", got)
		}
		if got := updates.Load(); got != 1 {
			t.Fatalf("startup updates = %d, want 1", got)
		}
		time.Sleep(14 * time.Minute)
		synctest.Wait()
		if got := fetches.Load(); got != 1 {
			t.Fatalf("fetches before interval = %d, want 1", got)
		}
		time.Sleep(2 * time.Minute)
		synctest.Wait()
		if got := fetches.Load(); got != 2 {
			t.Fatalf("fetches after interval = %d, want 2", got)
		}
		if got := updates.Load(); got != 2 {
			t.Fatalf("updates after interval = %d, want 2", got)
		}
	})
}

func TestHandleActionSeeFeedOpensDialogWithAllNews(t *testing.T) {
	isolateTestEnvironment(t)
	p := NewPlugin(testConfig(config.RSSSource{Name: "A", URL: "https://a.example/feed"}))
	p.fetchSource = func(context.Context, config.RSSSource) ([]News, error) {
		return []News{
			newsItem("First", "https://a.example/1", "A", 2),
			newsItem("Second", "https://a.example/2", "A", 1),
		}, nil
	}
	p.fetchOnce(context.Background())

	var mu sync.Mutex
	var shown []News
	p.showFeed = func(_ context.Context, items []News) error {
		mu.Lock()
		defer mu.Unlock()
		shown = append([]News(nil), items...)
		return nil
	}
	p.HandleAction(context.Background(), actionSeeFeed, "")
	mu.Lock()
	defer mu.Unlock()
	if len(shown) != 2 || shown[0].Title != "First" || shown[1].Title != "Second" {
		t.Fatalf("shown news = %+v, want both in recency order", shown)
	}

	p.HandleAction(context.Background(), "unknown", "")
	if len(shown) != 2 {
		t.Fatalf("unknown action changed shown news = %+v", shown)
	}
}

func TestShowFeedKDialogWritesTextAndInvokesKDialog(t *testing.T) {
	isolateTestEnvironment(t)
	dir := t.TempDir()
	argsPath := filepath.Join(dir, "args")
	scriptPath := filepath.Join(dir, "kdialog")
	script := "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$KD_ACK\"\n"
	if err := os.WriteFile(scriptPath, []byte(script), 0o755); err != nil {
		t.Fatal(err)
	}
	t.Setenv("PATH", dir)
	t.Setenv("KD_ACK", argsPath)
	path := filepath.Join(t.TempDir(), "feed.txt")
	items := []News{
		{Title: "Feed story", URL: "https://example.com/story", Source: "Example", Published: time.Date(2026, 12, 8, 10, 0, 0, 0, time.UTC)},
		{Title: "Second", URL: "https://example.com/second"},
	}
	if err := showFeedKDialog(context.Background(), path, items); err != nil {
		t.Fatalf("showFeedKDialog() error = %v", err)
	}
	if info, err := os.Stat(path); err != nil {
		t.Fatal(err)
	} else if got := info.Mode().Perm(); got != 0o600 {
		t.Fatalf("feed text mode = %o, want 600", got)
	}
	text, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	content := string(text)
	for _, want := range []string{"Feed story", "https://example.com/story", "Example", "https://example.com/second"} {
		if !strings.Contains(content, want) {
			t.Fatalf("feed text missing %q:\n%s", want, content)
		}
	}
	argsBytes, err := os.ReadFile(argsPath)
	if err != nil {
		t.Fatal(err)
	}
	args := strings.Split(strings.TrimSpace(string(argsBytes)), "\n")
	want := []string{"--title", "RSS Feed", "--textbox", path, "900", "600"}
	if len(args) != len(want) {
		t.Fatalf("kdialog args = %q, want %q", args, want)
	}
	for index := range want {
		if args[index] != want[index] {
			t.Fatalf("kdialog args = %q, want %q", args, want)
		}
	}
}

func TestFormatFeedText(t *testing.T) {
	published := time.Date(2026, 12, 8, 10, 0, 0, 0, time.UTC)
	stamp := published.Local().Format(time.DateTime)
	cases := []struct {
		name  string
		items []News
		want  string
	}{
		{name: "empty", items: nil, want: "No RSS news available.\n"},
		{
			name:  "blank-titles-only",
			items: []News{{Title: "  ", URL: "https://example.com/blank"}},
			want:  "No RSS news available.\n",
		},
		{
			name: "source-and-date",
			items: []News{{
				Title: " Feed story ", URL: " https://example.com/story ",
				Source: " Example ", Published: published,
			}},
			want: "Feed story\n  Example · " + stamp + "\n  https://example.com/story\n\n",
		},
		{
			name:  "date-without-source",
			items: []News{{Title: "Story", URL: "https://example.com/1", Published: published}},
			want:  "Story\n  " + stamp + "\n  https://example.com/1\n\n",
		},
		{
			name:  "source-without-date",
			items: []News{{Title: "Story", URL: "https://example.com/1", Source: "Example"}},
			want:  "Story\n  Example\n  https://example.com/1\n\n",
		},
		{
			name:  "title-only",
			items: []News{{Title: "Story"}},
			want:  "Story\n\n",
		},
		{
			name: "preserves-order-and-skips-blank",
			items: []News{
				{Title: "First", URL: "https://example.com/1"},
				{Title: " ", URL: "https://example.com/skip"},
				{Title: "Second", URL: "https://example.com/2"},
			},
			want: "First\n  https://example.com/1\n\nSecond\n  https://example.com/2\n\n",
		},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			if got := formatFeedText(tc.items); got != tc.want {
				t.Fatalf("formatFeedText() = %q, want %q", got, tc.want)
			}
		})
	}
}

func TestShowFeedKDialogRejectsEmptyPath(t *testing.T) {
	err := showFeedKDialog(context.Background(), "  ", nil)
	if err == nil || !strings.Contains(err.Error(), "path is empty") {
		t.Fatalf("showFeedKDialog() error = %v, want path-empty error", err)
	}
}

func TestShowFeedKDialogReportsMissingBinary(t *testing.T) {
	isolateTestEnvironment(t)
	t.Setenv("PATH", t.TempDir())
	err := showFeedKDialog(context.Background(), filepath.Join(t.TempDir(), "feed.txt"), nil)
	if err == nil || !strings.Contains(err.Error(), "kdialog") {
		t.Fatalf("showFeedKDialog() error = %v, want kdialog error", err)
	}
}
