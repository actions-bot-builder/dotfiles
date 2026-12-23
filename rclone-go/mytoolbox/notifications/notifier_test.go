package notifications

import (
	"context"
	"encoding/json"
	"errors"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"slices"
	"sync/atomic"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/stretchr/testify/require"
)

func newTestConfig(gist, file string) *config.AppConfig {
	return &config.AppConfig{
		GlobalNotifications: config.GlobalNotificationsConfig{
			Enabled: true,
			Gist:    gist,
			File:    file,
		},
	}
}

func TestDefaultStatePathUsesXDGDataHomeAndFallback(t *testing.T) {
	dataDir := t.TempDir()
	t.Setenv("XDG_DATA_HOME", dataDir)
	require.Equal(t, filepath.Join(dataDir, "mytoolbox", notificationsFilename), defaultStatePath())

	homeDir := t.TempDir()
	t.Setenv("HOME", homeDir)
	t.Setenv("XDG_DATA_HOME", "")
	require.Equal(t, filepath.Join(homeDir, ".local", "share", "mytoolbox", notificationsFilename), defaultStatePath())
}

func TestSyncAndNotifyFetchesGistDeduplicatesAndRetriesFailedDeliveries(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())
	t.Setenv("GH_TOKEN", "")
	t.Setenv("GITHUB_TOKEN", "")

	gistContent := "Run migration A\n\nRun migration B\nRun migration A\n"
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/gists/abc123" {
			http.NotFound(w, r)
			return
		}
		_ = json.NewEncoder(w).Encode(map[string]any{
			"files": map[string]any{
				"notifications.txt": map[string]any{
					"content": gistContent,
				},
			},
		})
	}))
	defer srv.Close()

	cfg := newTestConfig("abc123", "")
	var delivered []string
	n := NewNotifier(cfg)
	n.githubBase = srv.URL
	n.client = srv.Client()
	n.retryDelay = time.Millisecond
	n.sendNotify = func(_ context.Context, title, body string) error {
		require.Equal(t, notificationTitle, title)
		if body == "Run migration B" {
			return errors.New("dbus unavailable")
		}
		delivered = append(delivered, body)
		return nil
	}

	require.NoError(t, n.SyncAndNotify(context.Background()))
	require.Equal(t, []string{"Run migration A"}, delivered)

	rawState, err := os.ReadFile(n.statePath)
	require.NoError(t, err)
	require.Equal(t, "Run migration A\n", string(rawState))

	// Simulate duplicate lines already in notifications.txt plus a newly added
	// gist line; the previously failed line B must also be retried.
	require.NoError(t, os.WriteFile(n.statePath, []byte("Run migration A\nRun migration A\n"), 0o600))
	gistContent = "Run migration A\nRun migration B\nRun migration C\n"
	delivered = nil
	n2 := NewNotifier(cfg)
	n2.githubBase = srv.URL
	n2.client = srv.Client()
	n2.retryDelay = time.Millisecond
	n2.sendNotify = func(_ context.Context, title, body string) error {
		require.Equal(t, notificationTitle, title)
		delivered = append(delivered, body)
		return nil
	}

	require.NoError(t, n2.SyncAndNotify(context.Background()))
	require.Equal(t, []string{"Run migration B", "Run migration C"}, delivered)

	rawState, err = os.ReadFile(n2.statePath)
	require.NoError(t, err)
	require.Equal(t, "Run migration A\nRun migration B\nRun migration C\n", string(rawState))

	// A restart with unchanged gist must neither notify nor rewrite duplicates.
	delivered = nil
	n3 := NewNotifier(cfg)
	n3.githubBase = srv.URL
	n3.client = srv.Client()
	n3.retryDelay = time.Millisecond
	n3.sendNotify = func(_ context.Context, _, body string) error {
		delivered = append(delivered, body)
		return nil
	}
	require.NoError(t, n3.SyncAndNotify(context.Background()))
	require.Empty(t, delivered)
}

func TestSyncAndNotifyRetriesTransientFetchAndPreservesStateOnFailure(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())

	var hits atomic.Int32
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		if hits.Add(1) < 2 {
			w.WriteHeader(http.StatusServiceUnavailable)
			return
		}
		_, _ = w.Write([]byte("First\nSecond\n"))
	}))
	defer srv.Close()

	cfg := newTestConfig(srv.URL+"/raw", "")
	var delivered []string
	n := NewNotifier(cfg)
	n.client = srv.Client()
	n.retryDelay = time.Millisecond
	n.sendNotify = func(_ context.Context, _, body string) error {
		delivered = append(delivered, body)
		return nil
	}

	require.NoError(t, n.SyncAndNotify(context.Background()))
	require.Equal(t, int32(2), hits.Load())
	require.Equal(t, []string{"First", "Second"}, delivered)

	// A persistent 404 leaves existing notifications.txt untouched.
	badSrv := httptest.NewServer(http.NotFoundHandler())
	defer badSrv.Close()
	nBad := NewNotifier(newTestConfig(badSrv.URL+"/missing", ""))
	nBad.client = badSrv.Client()
	nBad.retryDelay = time.Millisecond
	nBad.sendNotify = func(context.Context, string, string) error {
		t.Fatal("must not notify on fetch failure")
		return nil
	}
	require.Error(t, nBad.SyncAndNotify(context.Background()))

	rawState, err := os.ReadFile(n.statePath)
	require.NoError(t, err)
	require.Equal(t, "First\nSecond\n", string(rawState))
}

func TestSyncAndNotifySupportsTruncatedAndSelectedGistFile(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())

	var srvURL string
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch r.URL.Path {
		case "/gists/multi":
			_ = json.NewEncoder(w).Encode(map[string]any{
				"files": map[string]any{
					"other.txt": map[string]any{"content": "Ignore me\n"},
					"alerts.txt": map[string]any{
						"content":   "truncated",
						"truncated": true,
						"raw_url":   srvURL + "/raw/alerts.txt",
					},
				},
			})
		case "/raw/alerts.txt":
			_, _ = w.Write([]byte("Full alert line\n"))
		default:
			http.NotFound(w, r)
		}
	}))
	defer srv.Close()
	srvURL = srv.URL

	cfg := newTestConfig("https://gist.github.com/example/multi", "alerts.txt")
	var delivered []string
	n := NewNotifier(cfg)
	n.githubBase = srv.URL
	n.client = srv.Client()
	n.retryDelay = time.Millisecond
	n.sendNotify = func(_ context.Context, _, body string) error {
		delivered = append(delivered, body)
		return nil
	}

	require.NoError(t, n.SyncAndNotify(context.Background()))
	require.Equal(t, []string{"Full alert line"}, delivered)
}

func TestPluginRunFetchesOnceOnStartupAndStopsOnCancel(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())

	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		_, _ = w.Write([]byte("Startup notice\n"))
	}))
	defer srv.Close()

	cfg := newTestConfig(srv.URL+"/raw", "")
	p := NewPlugin(cfg)
	p.notifier.client = srv.Client()
	p.notifier.retryDelay = time.Millisecond
	notified := make(chan string, 1)
	p.notifier.sendNotify = func(_ context.Context, _, body string) error {
		notified <- body
		return nil
	}

	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() {
		defer close(done)
		p.Run(ctx, func() {})
	}()

	select {
	case msg := <-notified:
		require.Equal(t, "Startup notice", msg)
	case <-time.After(2 * time.Second):
		t.Fatal("timed out waiting for startup notification")
	}

	cancel()
	select {
	case <-done:
	case <-time.After(2 * time.Second):
		t.Fatal("Plugin.Run did not exit on cancellation")
	}
	require.Nil(t, p.MenuItems())
	require.Nil(t, p.WidgetData())
	require.True(t, slices.Equal([]string{"Startup notice"}, parseNotificationLines(mustReadFile(t, p.notifier.statePath))))
}

func mustReadFile(t *testing.T, path string) string {
	t.Helper()
	data, err := os.ReadFile(path)
	require.NoError(t, err)
	return string(data)
}
