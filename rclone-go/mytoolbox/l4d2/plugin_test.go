package l4d2

import (
	"context"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

// menuRoot returns the root submenu item from the plugin's MenuItems output.
// It fails the test if the structure is not as expected.
func menuRoot(t *testing.T, items []pluginapi.MenuItem) pluginapi.MenuItem {
	t.Helper()
	if len(items) != 1 {
		t.Fatalf("expected 1 root menu item, got %d", len(items))
	}
	if items[0].Type != pluginapi.MenuItemSubMenu {
		t.Fatalf("expected root item to be a submenu, got %v", items[0].Type)
	}
	return items[0]
}

// serverURLs returns the URLs of the OpenURL children, i.e. the matched server
// entries the menu exposes.
func serverURLs(parent pluginapi.MenuItem) []string {
	var urls []string
	for _, child := range parent.Children {
		if child != nil && child.Type == pluginapi.MenuItemAction && child.Action.Type == pluginapi.ActionOpenURL {
			urls = append(urls, child.Action.Value)
		}
	}
	return urls
}

func TestL4D2PluginRunPropagatesStateUpdateAndNotifies(t *testing.T) {
	p := NewL4D2Plugin()
	// Override the marker file so the scraper is always disabled on entry,
	// even on machines where the real marker file exists.  A non-existent path
	// in a fresh TempDir guarantees Enabled()=false without network calls.
	p.scraper.markerFile = filepath.Join(t.TempDir(), "l4d2_scraper_test")

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	updateCh := make(chan struct{}, 8)
	go p.Run(ctx, func() {
		select {
		case updateCh <- struct{}{}:
		default:
		}
	})

	// Wait for the initial "Disabled" ping emitted by scraper.Run().
	select {
	case <-updateCh:
	case <-time.After(500 * time.Millisecond):
		t.Fatal("timed out waiting for initial Disabled state propagation")
	}

	p.mu.RLock()
	if p.state.status != scraperStatusDisabled {
		t.Fatalf("expected initial status %q, got %q", scraperStatusDisabled, p.state.status)
	}
	p.mu.RUnlock()

	// Simulate a successful scrape: create the marker file first so that
	// p.scraper.Enabled()=true when the plugin reads the status ping (otherwise
	// MenuItems() hides servers even when p.state.servers is non-empty).
	// The scraper is already past its Enabled() startup check and sitting in
	// the 600-second ticker loop, so creating the file now is safe.
	if err := os.WriteFile(p.scraper.markerFile, []byte{}, 0o644); err != nil {
		t.Fatalf("failed to create test marker file: %v", err)
	}
	defer os.Remove(p.scraper.markerFile)

	// Set both server views directly, then emit a StatusCh ping as the scraper
	// itself would after checkServers().
	now := time.Now()
	p.scraper.mu.Lock()
	p.scraper.state.matchedServers = map[string]Server{
		"http://srv1": {Name: "TestSrv", MapName: "tankrun_v3", URL: "http://srv1"},
	}
	p.scraper.state.servers = map[string]Server{
		"http://srv1": {Name: "TestSrv", MapName: "tankrun_v3", PlayerCount: 6, URL: "http://srv1"},
	}
	p.scraper.mu.Unlock()
	p.scraper.emitStatus(scraperStatusOK, &now)

	// Wait for Run() to propagate the new state via NotifyUpdate().
	select {
	case <-updateCh:
	case <-time.After(500 * time.Millisecond):
		t.Fatal("Run() did not call NotifyUpdate() after a scraper status change")
	}

	// p.state must reflect the scraper's new state.
	p.mu.RLock()
	gotStatus := p.state.status
	gotLen := len(p.state.servers)
	p.mu.RUnlock()

	if gotStatus != scraperStatusOK {
		t.Errorf("expected status %q after update, got %q", scraperStatusOK, gotStatus)
	}
	if gotLen != 1 {
		t.Errorf("expected 1 server after update, got %d", gotLen)
	}

	// MenuItems() must surface the updated state — previously this returned
	// stale "Disabled" data because the Run() loop did not update p.state.
	root := menuRoot(t, p.MenuItems())
	if urls := serverURLs(root); !slices.Equal(urls, []string{"http://srv1"}) {
		t.Errorf("MenuItems() must expose the matched server after Run() state update, got %v", urls)
	}
}

func TestL4D2PluginUsesPollingMinutesConfig(t *testing.T) {
	cfg := &config.AppConfig{
		L4D2: config.L4D2Config{PollingMinutes: 4},
	}
	p := NewL4D2Plugin(cfg)
	if got, want := p.scraper.pollingInterval(), 4*time.Minute; got != want {
		t.Fatalf("plugin scraper polling interval = %v, want %v", got, want)
	}
}

func TestWidgetDataIncludesCompleteLastCheckTimestamp(t *testing.T) {
	p := NewL4D2Plugin()
	checkedAt := time.Date(2026, 12, 8, 10, 22, 0, 0, time.FixedZone("CET", 3600))
	p.mu.Lock()
	p.state.enabled = true
	p.state.lastCheck = &checkedAt
	p.mu.Unlock()

	value, ok := p.WidgetData()[widgetKeyL4D2Check].(string)
	if !ok {
		t.Fatal("expected L4D2 last-check timestamp")
	}
	parsed, err := time.Parse(time.RFC3339, value)
	if err != nil {
		t.Fatalf("last-check value is not a full RFC3339 timestamp %q: %v", value, err)
	}
	if !parsed.Equal(checkedAt) {
		t.Fatalf("got %s, want %s", parsed, checkedAt)
	}
}

func TestWidgetDataPublishesServerMapAndOnlinePlayerCount(t *testing.T) {
	p := NewL4D2Plugin()
	p.mu.Lock()
	p.state.enabled = true
	p.state.servers = map[string]Server{
		"regular-z":  {Name: "Zulu Regular", MapName: "Dead Center (Hotel)", PlayerCount: 7},
		"regular-a":  {Name: "Alpha Regular", MapName: "Dark Carnival (Barns)", PlayerCount: 4},
		"custom-z":   {Name: "Zulu Custom", MapName: "uf2_map", PlayerCount: 12, IP: "192.0.2.12", Port: 27015, Highlight: true},
		"custom-a":   {Name: "Alpha Custom", MapName: "uf10_map", PlayerCount: 9, IP: "192.0.2.11", Port: 27016, Highlight: true},
		"featured-z": {Name: "CORE-SS Zulu", MapName: "Cold Stream (Alpine Creek)", PlayerCount: 10, IP: "192.0.2.13", Port: 27017, Highlight: true},
	}
	p.mu.Unlock()

	data := p.WidgetData()
	entries, ok := data[widgetKeyL4D2].([]map[string]any)
	if !ok {
		t.Fatalf("L4D2 widget data has type %T, want []map[string]any", data[widgetKeyL4D2])
	}
	if len(entries) != 5 {
		t.Fatalf("got %d server entries, want 5", len(entries))
	}
	if entries[0]["map"] != "uf10_map" || entries[0]["players"] != 9 || entries[0]["name"] != "Alpha Custom" || entries[0]["highlight"] != true ||
		entries[0]["ip"] != "192.0.2.11" || entries[0]["port"] != 27016 {
		t.Errorf("unexpected first server entry: %#v", entries[0])
	}
	if entries[1]["name"] != "CORE-SS Zulu" || entries[1]["highlight"] != true {
		t.Errorf("highlighted servers should be ordered by server name: %#v", entries)
	}
	if entries[2]["map"] != "uf2_map" || entries[2]["players"] != 12 || entries[2]["name"] != "Zulu Custom" || entries[2]["highlight"] != true ||
		entries[2]["ip"] != "192.0.2.12" || entries[2]["port"] != 27015 {
		t.Errorf("unexpected third server entry: %#v", entries[2])
	}
	if entries[3]["name"] != "Alpha Regular" || entries[3]["highlight"] != false {
		t.Errorf("regular servers should be ordered by server name after highlighted servers: %#v", entries)
	}
	if entries[4]["name"] != "Zulu Regular" || entries[4]["highlight"] != false {
		t.Errorf("regular servers should be ordered by server name after highlighted servers: %#v", entries)
	}
}

func TestL4D2PluginExposesMappedAndCustomMapsFromScraper(t *testing.T) {
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write([]byte(`{"ok":true,"servers":[` +
			`{"hostname":"Official Host | Mod","ip":"192.0.2.10","port":27015,"map":"c1m1_hotel","online_players":7},` +
			`{"hostname":"Custom Host | Mod","ip":"192.0.2.11","port":27015,"map":"uf1_rooftops","online_players":12}` +
			`]}`))
	}))
	defer srv.Close()

	p := NewL4D2Plugin()
	p.scraper.markerFile = filepath.Join(t.TempDir(), "l4d2_scraper_test")
	p.scraper.urls = []string{srv.URL}
	p.scraper.client = &http.Client{Timeout: time.Second}
	p.scraper.retryBaseDelay = time.Millisecond

	if err := os.WriteFile(p.scraper.markerFile, []byte{}, 0o644); err != nil {
		t.Fatalf("failed to create test marker file: %v", err)
	}

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	updateCh := make(chan struct{}, 8)
	go p.Run(ctx, func() {
		select {
		case updateCh <- struct{}{}:
		default:
		}
	})

	deadline := time.After(2 * time.Second)
	for {
		p.mu.RLock()
		ready := p.state.status == scraperStatusOK && len(p.state.servers) == 2
		p.mu.RUnlock()
		if ready {
			break
		}
		select {
		case <-updateCh:
		case <-deadline:
			t.Fatal("timed out waiting for scraper OK state in plugin")
		}
	}

	root := menuRoot(t, p.MenuItems())
	var actionLabels []string
	for _, child := range root.Children {
		if child != nil && child.Type == pluginapi.MenuItemAction && child.Action.Type == pluginapi.ActionOpenURL {
			actionLabels = append(actionLabels, child.Label)
		}
	}
	if len(actionLabels) != 2 ||
		!strings.Contains(actionLabels[0], "Official Host: Dead Center (Hotel) (7 online)") ||
		!strings.Contains(actionLabels[1], "Custom Host: uf1_rooftops (12 online)") {
		t.Fatalf("unexpected menu server labels: %#v", actionLabels)
	}

	entries, ok := p.WidgetData()[widgetKeyL4D2].([]map[string]any)
	if !ok || len(entries) != 2 {
		t.Fatalf("unexpected widget entries: %#v", p.WidgetData()[widgetKeyL4D2])
	}
	if entries[0]["map"] != "uf1_rooftops" || entries[0]["highlight"] != true ||
		entries[1]["map"] != "Dead Center (Hotel)" || entries[1]["highlight"] != false {
		t.Fatalf("unexpected widget maps: %#v", entries)
	}
	if entries[0]["ip"] != "192.0.2.11" || entries[0]["port"] != 27015 ||
		entries[1]["ip"] != "192.0.2.10" || entries[1]["port"] != 27015 {
		t.Fatalf("unexpected widget server addresses: %#v", entries)
	}
}
