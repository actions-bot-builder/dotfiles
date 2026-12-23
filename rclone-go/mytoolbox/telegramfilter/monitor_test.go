package telegramfilter

import (
	"context"
	"fmt"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
)

type fixturePost struct {
	id   int
	text string
	date time.Time
}

func previewHTML(posts ...fixturePost) string {
	var out strings.Builder
	for _, post := range posts {
		fmt.Fprintf(&out, "<div class=\"tgme_widget_message\" data-post=\"alpha/%d\"><div class=\"tgme_widget_message_text\">%s</div><a class=\"tgme_widget_message_date\"><time datetime=\"%s\"></time></a></div>\n",
			post.id, post.text, post.date.Format(time.RFC3339))
	}
	return out.String()
}

func newTestMonitor(t *testing.T, previewURL, telegramURL string, now time.Time) *Monitor {
	t.Helper()
	m := &Monitor{
		cfg: config.TelegramFilterConfig{
			Enabled:         true,
			PollingInterval: time.Minute,
			Channels:        []string{"alpha"},
			Queries:         [][]string{{"sample game"}},
		},
		preview: &PreviewClient{
			client:  http.DefaultClient,
			baseURL: previewURL,
		},
		telegram: &TelegramClient{
			client:   http.DefaultClient,
			botToken: "TOKEN",
			chatID:   "-1",
			baseURL:  telegramURL,
		},
		hostname:  "sender",
		election:  fixedElection{master: true, node: "sender"},
		statePath: filepath.Join(t.TempDir(), "state.json"),
		marker:    filepath.Join(t.TempDir(), "marker"),
		now:       func() time.Time { return now },
	}
	m.state = persistedState{LastPostIDs: make(map[string]int)}
	m.ensurePoller()
	return m
}

func TestMonitorSendsOnlyNewMatchesAndPersistsState(t *testing.T) {
	now := time.Date(2024, 1, 2, 12, 0, 0, 0, time.UTC)
	page := previewHTML(
		fixturePost{id: 101, text: "Sample Game old deal", date: now.Add(-26 * time.Hour)},
		fixturePost{id: 102, text: "Sample Game available", date: now.Add(-9 * time.Hour)},
		fixturePost{id: 103, text: "Wireless Headphones", date: now.Add(-8 * time.Hour)},
	)
	previewServer := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		_, _ = w.Write([]byte(page))
	}))
	defer previewServer.Close()

	var (
		mu   sync.Mutex
		sent []string
	)
	telegramServer := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if err := r.ParseForm(); err != nil {
			t.Errorf("ParseForm: %v", err)
		}
		mu.Lock()
		sent = append(sent, r.PostForm.Get("text"))
		mu.Unlock()
		_, _ = w.Write([]byte("{\"ok\":true}"))
	}))
	defer telegramServer.Close()

	m := newTestMonitor(t, previewServer.URL, telegramServer.URL, now)
	m.preview.client = previewServer.Client()
	m.telegram.client = telegramServer.Client()

	m.check(context.Background())

	mu.Lock()
	if len(sent) != 1 {
		t.Fatalf("sent = %d, want 1: %v", len(sent), sent)
	}
	if !strings.Contains(sent[0], "Sample Game") {
		t.Fatalf("sent text = %q", sent[0])
	}
	mu.Unlock()

	if got := m.CurrentStatus(); got != statusOK {
		t.Fatalf("status = %q", got)
	}
	if got := m.lastPostID("alpha"); got != 103 {
		t.Fatalf("last post ID = %d, want 103", got)
	}
	state := loadPersistedState(m.statePath)
	if state.LastPostIDs["alpha"] != 103 {
		t.Fatalf("persisted last post ID = %d", state.LastPostIDs["alpha"])
	}

	m.check(context.Background())
	mu.Lock()
	defer mu.Unlock()
	if len(sent) != 1 {
		t.Fatalf("second check resent a post: %v", sent)
	}
}

func TestMonitorPagesBackToLastProcessedPost(t *testing.T) {
	now := time.Date(2024, 1, 2, 12, 0, 0, 0, time.UTC)
	var requests atomic.Int32
	previewServer := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		requests.Add(1)
		before := r.URL.Query().Get("before")
		var posts []fixturePost
		if before == "" {
			for id := 20; id >= 11; id-- {
				text := "ordinary deal"
				if id == 20 {
					text = "Sample Game 20"
				}
				posts = append(posts, fixturePost{id: id, text: text, date: now.Add(-time.Duration(21-id) * time.Minute)})
			}
		} else {
			for id := 10; id >= 1; id-- {
				text := "ordinary deal"
				if id == 10 {
					text = "Sample Game 10"
				}
				posts = append(posts, fixturePost{id: id, text: text, date: now.Add(-time.Duration(31-id) * time.Minute)})
			}
		}
		_, _ = w.Write([]byte(previewHTML(posts...)))
	}))
	defer previewServer.Close()

	var (
		mu   sync.Mutex
		sent []string
	)
	telegramServer := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		_ = r.ParseForm()
		mu.Lock()
		sent = append(sent, r.PostForm.Get("text"))
		mu.Unlock()
		_, _ = w.Write([]byte("{\"ok\":true}"))
	}))
	defer telegramServer.Close()

	m := newTestMonitor(t, previewServer.URL, telegramServer.URL, now)
	m.preview.client = previewServer.Client()
	m.telegram.client = telegramServer.Client()
	m.state.LastPostIDs["alpha"] = 5

	m.check(context.Background())

	if got := requests.Load(); got != 2 {
		t.Fatalf("preview requests = %d, want 2", got)
	}
	mu.Lock()
	defer mu.Unlock()
	if len(sent) != 2 {
		t.Fatalf("sent = %d, want 2: %v", len(sent), sent)
	}
	if !strings.Contains(sent[0], "Sample Game 10") || !strings.Contains(sent[1], "Sample Game 20") {
		t.Fatalf("sent posts = %v", sent)
	}
	if got := m.lastPostID("alpha"); got != 20 {
		t.Fatalf("last post ID = %d", got)
	}
}

func TestMonitorInitialRunPagesBackThroughLookback(t *testing.T) {
	now := time.Date(2024, 1, 2, 12, 0, 0, 0, time.UTC)
	var requests atomic.Int32
	previewServer := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		requests.Add(1)
		var posts []fixturePost
		if r.URL.Query().Get("before") == "" {
			for id := 20; id >= 11; id-- {
				text := "ordinary deal"
				if id == 15 {
					text = "Sample Game 15"
				}
				posts = append(posts, fixturePost{id: id, text: text, date: now.Add(-time.Duration(20-id) * time.Hour)})
			}
		} else {
			for id := 10; id >= 1; id-- {
				text := "Sample Game 10"
				posts = append(posts, fixturePost{id: id, text: text, date: now.Add(-time.Duration(35-id) * time.Hour)})
			}
		}
		_, _ = w.Write([]byte(previewHTML(posts...)))
	}))
	defer previewServer.Close()

	var (
		mu   sync.Mutex
		sent []string
	)
	telegramServer := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		_ = r.ParseForm()
		mu.Lock()
		sent = append(sent, r.PostForm.Get("text"))
		mu.Unlock()
		_, _ = w.Write([]byte("{\"ok\":true}"))
	}))
	defer telegramServer.Close()

	m := newTestMonitor(t, previewServer.URL, telegramServer.URL, now)
	m.preview.client = previewServer.Client()
	m.telegram.client = telegramServer.Client()

	m.check(context.Background())

	if got := requests.Load(); got != 2 {
		t.Fatalf("preview requests = %d, want 2", got)
	}
	mu.Lock()
	defer mu.Unlock()
	if len(sent) != 1 {
		t.Fatalf("sent = %d, want 1: %v", len(sent), sent)
	}
	if !strings.Contains(sent[0], "Sample Game 15") {
		t.Fatalf("sent text = %q", sent[0])
	}
	if got := m.lastPostID("alpha"); got != 20 {
		t.Fatalf("last post ID = %d, want 20", got)
	}
}

func TestMonitorStandbyDoesNotFetchOrSend(t *testing.T) {
	var requests atomic.Int32
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		requests.Add(1)
		_, _ = w.Write([]byte("unexpected"))
	}))
	defer server.Close()

	m := newTestMonitor(t, server.URL, server.URL, time.Now().UTC())
	m.preview.client = server.Client()
	m.telegram.client = server.Client()
	m.election = fixedElection{master: false, node: "desktop"}

	m.check(context.Background())

	if got := requests.Load(); got != 0 {
		t.Fatalf("standby made %d HTTP requests", got)
	}
	if got := m.CurrentStatus(); got != statusStandby {
		t.Fatalf("status = %q", got)
	}
}

func TestMonitorFollowsTheElection(t *testing.T) {
	standby := &Monitor{}
	if standby.IsSender() || standby.MasterNode() != "" {
		t.Fatal("a monitor without an election must stand by")
	}

	m := &Monitor{election: fixedElection{master: true, node: "laptop"}}
	if !m.IsSender() || m.MasterNode() != "laptop" {
		t.Fatalf("sender = %v, master = %q", m.IsSender(), m.MasterNode())
	}
}

// fixedElection stands in for the LAN election in unit tests.
type fixedElection struct {
	master bool
	node   string
}

func (f fixedElection) Run(context.Context) {}

func (f fixedElection) IsMaster() bool { return f.master }

func (f fixedElection) Master() string { return f.node }

func writeConfigAtomic(t *testing.T, path, content string) {
	t.Helper()
	tmp, err := os.CreateTemp(filepath.Dir(path), ".config-*.yaml")
	if err != nil {
		t.Fatal(err)
	}
	tmpName := tmp.Name()
	if _, err := tmp.WriteString(content); err != nil {
		_ = tmp.Close()
		_ = os.Remove(tmpName)
		t.Fatal(err)
	}
	if err := tmp.Close(); err != nil {
		_ = os.Remove(tmpName)
		t.Fatal(err)
	}
	if err := os.Rename(tmpName, path); err != nil {
		_ = os.Remove(tmpName)
		t.Fatal(err)
	}
}

func TestMonitorHotReloadsQueriesChannelsAndCredentials(t *testing.T) {
	now := time.Date(2024, 1, 2, 12, 0, 0, 0, time.UTC)
	dir := t.TempDir()
	configPath := filepath.Join(dir, "config.yaml")

	initialYAML := strings.Join([]string{
		"version: 1",
		"telegram:",
		"  bot_token: token-one",
		"  chat_id: '-100'",
		"  filter:",
		"    enabled: true",
		"    polling_interval: 5m",
		"    channels: [alpha]",
		"    queries: [[sample game]]",
	}, "\n") + "\n"
	writeConfigAtomic(t, configPath, initialYAML)

	var (
		mu         sync.Mutex
		sentPaths  []string
		sentChatID []string
		sentText   []string
	)
	telegramServer := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		_ = r.ParseForm()
		mu.Lock()
		sentPaths = append(sentPaths, r.URL.Path)
		sentChatID = append(sentChatID, r.PostForm.Get("chat_id"))
		sentText = append(sentText, r.PostForm.Get("text"))
		mu.Unlock()
		_, _ = w.Write([]byte(`{"ok":true}`))
	}))
	defer telegramServer.Close()

	previewServer := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		channel := strings.TrimPrefix(r.URL.Path, "/s/")
		html := fmt.Sprintf(
			"<div class=\"tgme_widget_message\" data-post=\"%s/10\"><div class=\"tgme_widget_message_text\">New Deal available</div><a class=\"tgme_widget_message_date\"><time datetime=\"%s\"></time></a></div>\n",
			channel, now.Add(-time.Hour).Format(time.RFC3339),
		)
		_, _ = w.Write([]byte(html))
	}))
	defer previewServer.Close()

	m := newTestMonitor(t, previewServer.URL, telegramServer.URL, now)
	m.configPath = configPath
	m.httpClient = telegramServer.Client()
	m.preview.client = previewServer.Client()
	m.telegram.client = telegramServer.Client()
	m.telegram.botToken = "token-one"
	m.telegram.chatID = "-100"

	updatedYAML := strings.Join([]string{
		"version: 1",
		"telegram:",
		"  bot_token: token-two",
		"  chat_id: '-200'",
		"  filter:",
		"    enabled: true",
		"    polling_interval: 5m",
		"    channels: ['https://t.me/BetaChannel']",
		"    queries: [['new deal']]",
	}, "\n") + "\n"
	writeConfigAtomic(t, configPath, updatedYAML)

	if err := m.reloadConfig(); err != nil {
		t.Fatalf("reloadConfig() error = %v", err)
	}

	gotCfg := m.filterConfig()
	if !slices.Equal(gotCfg.Channels, []string{"betachannel"}) {
		t.Fatalf("reloaded channels = %v, want [betachannel]", gotCfg.Channels)
	}
	if len(gotCfg.Queries) != 1 || !slices.Equal(gotCfg.Queries[0], []string{"new deal"}) {
		t.Fatalf("reloaded queries = %v, want [[new deal]]", gotCfg.Queries)
	}

	m.check(context.Background())

	mu.Lock()
	defer mu.Unlock()
	if len(sentPaths) != 1 || sentPaths[0] != "/bottoken-two/sendMessage" || sentChatID[0] != "-200" {
		t.Fatalf("sent = (%v, %v), want (/bottoken-two/sendMessage, -200)", sentPaths, sentChatID)
	}
	if !strings.Contains(sentText[0], "New Deal available") {
		t.Fatalf("sent text = %q", sentText[0])
	}
}

func TestMonitorHotReloadKeepsPreviousConfigOnInvalidYAML(t *testing.T) {
	configPath := filepath.Join(t.TempDir(), "config.yaml")
	writeConfigAtomic(t, configPath, "version: 1\ntelegram: [not valid\n")

	m := newTestMonitor(t, "http://127.0.0.1:0", "http://127.0.0.1:0", time.Now().UTC())
	m.configPath = configPath
	origTelegram := m.telegram

	if err := m.reloadConfig(); err == nil {
		t.Fatal("expected reloadConfig() to fail on invalid YAML")
	}
	gotCfg := m.filterConfig()
	if !gotCfg.Enabled || !slices.Equal(gotCfg.Channels, []string{"alpha"}) {
		t.Fatalf("active config changed after failed reload: %+v", gotCfg)
	}
	if m.telegram != origTelegram {
		t.Fatal("telegram client changed after failed reload")
	}
}

func TestMonitorHotReloadIgnoresUnrelatedConfigChanges(t *testing.T) {
	configPath := filepath.Join(t.TempDir(), "config.yaml")
	content := strings.Join([]string{
		"version: 1",
		"global_notifications:",
		"  enabled: true",
		"  gist: abcdef",
		"telegram:",
		"  bot_token: TOKEN",
		"  chat_id: '-1'",
		"  filter:",
		"    enabled: true",
		"    polling_interval: 1m",
		"    channels: [alpha]",
		"    queries: [['sample game']]",
	}, "\n") + "\n"
	writeConfigAtomic(t, configPath, content)

	m := newTestMonitor(t, "http://127.0.0.1:0", "http://127.0.0.1:0", time.Now().UTC())
	m.configPath = configPath
	origTelegram := m.telegram
	restartCh := make(chan struct{}, 1)
	m.pollerRestartCh = restartCh

	if err := m.reloadConfig(); err != nil {
		t.Fatalf("reloadConfig() error = %v", err)
	}
	select {
	case <-restartCh:
		t.Fatal("unrelated config change must not restart the poller")
	default:
	}
	if m.telegram != origTelegram {
		t.Fatal("unrelated config change must not replace telegram client")
	}
}

func TestMonitorHotReloadTogglesEnabledAndRestartsPoller(t *testing.T) {
	now := time.Date(2024, 1, 2, 12, 0, 0, 0, time.UTC)
	configPath := filepath.Join(t.TempDir(), "config.yaml")

	var requests atomic.Int32
	previewServer := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		requests.Add(1)
		_, _ = w.Write([]byte(previewHTML()))
	}))
	defer previewServer.Close()

	disabledYAML := strings.Join([]string{
		"version: 1",
		"telegram:",
		"  bot_token: TOKEN",
		"  chat_id: '-1'",
		"  filter:",
		"    enabled: false",
		"    polling_interval: 5m",
		"    channels: [alpha]",
		"    queries: [['sample game']]",
	}, "\n") + "\n"
	writeConfigAtomic(t, configPath, disabledYAML)

	m := newTestMonitor(t, previewServer.URL, previewServer.URL, now)
	m.cfg.Enabled = false
	m.configPath = configPath
	m.configReloadDebounce = 20 * time.Millisecond
	m.httpClient = previewServer.Client()
	m.preview.client = previewServer.Client()
	m.telegram.client = previewServer.Client()
	if err := os.WriteFile(m.marker, nil, 0o600); err != nil {
		t.Fatal(err)
	}

	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() {
		defer close(done)
		m.Run(ctx)
	}()
	defer func() {
		cancel()
		<-done
	}()

	deadline := time.Now().Add(2 * time.Second)
	for m.CurrentStatus() != statusDisabled {
		if time.Now().After(deadline) {
			t.Fatalf("expected initial Disabled status, got %q", m.CurrentStatus())
		}
		time.Sleep(10 * time.Millisecond)
	}
	if got := requests.Load(); got != 0 {
		t.Fatalf("disabled monitor made %d HTTP requests", got)
	}

	// Atomic rename mirrors editors and dotfiles-sync updates.
	enabledYAML := strings.Replace(disabledYAML, "enabled: false", "enabled: true", 1)
	writeConfigAtomic(t, configPath, enabledYAML)

	deadline = time.Now().Add(3 * time.Second)
	for requests.Load() == 0 {
		if time.Now().After(deadline) {
			t.Fatalf("monitor did not start polling after enabling in config.yaml (status=%q)", m.CurrentStatus())
		}
		time.Sleep(15 * time.Millisecond)
	}

	writeConfigAtomic(t, configPath, disabledYAML)

	deadline = time.Now().Add(3 * time.Second)
	for m.ConfigEnabled() || m.CurrentStatus() != statusDisabled {
		if time.Now().After(deadline) {
			t.Fatalf("monitor did not disable after config reload (configEnabled=%v, status=%q)", m.ConfigEnabled(), m.CurrentStatus())
		}
		time.Sleep(15 * time.Millisecond)
	}
}
