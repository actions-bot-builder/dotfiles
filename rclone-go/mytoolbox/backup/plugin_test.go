package backup

import (
	"bytes"
	"context"
	"errors"
	"log/slog"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

func newTestPlugin(t *testing.T, enabled bool, jobs ...config.BackupJob) *BackupPlugin {
	t.Helper()
	for idx := range jobs {
		if jobs[idx].Strategy == "" {
			jobs[idx].Strategy = config.BackupStrategyJSONRootChecksum
		}
		if jobs[idx].Debounce <= 0 {
			jobs[idx].Debounce = 10 * time.Millisecond
		}
	}
	p := NewBackupPlugin(&config.AppConfig{
		Backup: config.BackupConfig{Enabled: enabled, Jobs: jobs},
	})
	// Never reach the desktop notifier from tests: running the suite must not
	// pop notifications on a developer's machine. Tests that assert on
	// notifications install their own recorder with SetNotifyFunc.
	p.SetNotifyFunc(func(string, string) {})
	return p
}

func TestBackupPluginCopiesWatchedFileChanges(t *testing.T) {
	dir := t.TempDir()
	source := filepath.Join(dir, "Bookmarks")
	destination := filepath.Join(dir, "sync-root", "chrome", "Bookmarks")
	writeChecksumDocument(t, source, "aaaa")

	p := newTestPlugin(t, true, config.BackupJob{
		Name:        "Chrome bookmarks",
		Source:      source,
		Destination: destination,
	})
	p.SetNotifyFunc(func(title, body string) { t.Logf("notification: %s: %s", title, body) })

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	done := make(chan struct{})
	go func() {
		defer close(done)
		p.Run(ctx, func() {})
	}()

	waitForChecksum(t, destination, "aaaa", 5*time.Second)

	// The watcher may still be arming, so keep rewriting the source until the
	// change is observed.
	deadline := time.Now().Add(5 * time.Second)
	for {
		writeChecksumDocument(t, source, "bbbb")
		if checksum, err := jsonRootChecksum(destination); err == nil && checksum == "bbbb" {
			break
		}
		if time.Now().After(deadline) {
			t.Fatal("timed out waiting for the backup plugin to copy the change")
		}
		time.Sleep(50 * time.Millisecond)
	}

	cancel()
	select {
	case <-done:
	case <-time.After(5 * time.Second):
		t.Fatal("BackupPlugin.Run did not return after cancellation")
	}
}

func TestBackupPluginReportsMissingSource(t *testing.T) {
	dir := t.TempDir()
	p := newTestPlugin(t, true, config.BackupJob{
		Name:        "Chrome bookmarks",
		Source:      filepath.Join(dir, "missing", "Bookmarks"),
		Destination: filepath.Join(dir, "out", "Bookmarks"),
	})

	notified := make(chan string, 1)
	p.SetNotifyFunc(func(title, body string) {
		notified <- title + ": " + body
	})

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	done := make(chan struct{})
	go func() {
		defer close(done)
		p.Run(ctx, func() {})
	}()

	select {
	case message := <-notified:
		if !strings.Contains(message, backupErrorTitle) || !strings.Contains(message, ErrSourceMissing.Error()) {
			t.Fatalf("notification = %q, want a %s mentioning the missing source", message, backupErrorTitle)
		}
	case <-time.After(5 * time.Second):
		t.Fatal("expected a notification for the missing backup source")
	}

	if got := p.IconContribution(); got != pluginapi.IconError {
		t.Fatalf("missing source icon contribution = %v, want Error", got)
	}
	if message, ok := p.WidgetData()[widgetKeyBackupError].(string); !ok || !strings.Contains(message, ErrSourceMissing.Error()) {
		t.Fatalf("widget data = %v, want backup_error mentioning the missing source", p.WidgetData())
	}

	cancel()
	select {
	case <-done:
	case <-time.After(5 * time.Second):
		t.Fatal("BackupPlugin.Run did not return after cancellation")
	}
}

// syncBuffer is a log sink the plugin's goroutines can write to while the test
// reads it.
type syncBuffer struct {
	mu  sync.Mutex
	buf bytes.Buffer
}

func (b *syncBuffer) Write(p []byte) (int, error) {
	b.mu.Lock()
	defer b.mu.Unlock()
	return b.buf.Write(p)
}

func (b *syncBuffer) String() string {
	b.mu.Lock()
	defer b.mu.Unlock()
	return b.buf.String()
}

// A source that is absent on this host is usually an application that is not
// installed here or a path meant for another machine, so it has to be visible
// at startup and not only in a failing watcher later on.
func TestBackupPluginWarnsAboutMissingSourcesAtStartup(t *testing.T) {
	dir := t.TempDir()
	present := filepath.Join(dir, "Bookmarks")
	writeChecksumDocument(t, present, "aaaa")
	missing := filepath.Join(dir, "missing", "Notes")

	p := newTestPlugin(t, true,
		config.BackupJob{
			Name:        "present",
			Source:      present,
			Destination: filepath.Join(dir, "out", "present", "Bookmarks"),
		},
		config.BackupJob{
			Name:        "absent",
			Source:      missing,
			Destination: filepath.Join(dir, "out", "absent", "Notes"),
		},
	)

	logs := &syncBuffer{}
	previous := slog.Default()
	slog.SetDefault(slog.New(slog.NewTextHandler(logs, &slog.HandlerOptions{Level: slog.LevelDebug})))
	defer slog.SetDefault(previous)

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	done := make(chan struct{})
	go func() {
		defer close(done)
		p.Run(ctx, func() {})
	}()

	const wantMessage = "configured source is missing on this host"
	deadline := time.Now().Add(5 * time.Second)
	for !strings.Contains(logs.String(), wantMessage) {
		if time.Now().After(deadline) {
			t.Fatalf("timed out waiting for the startup warning, logs:\n%s", logs.String())
		}
		time.Sleep(10 * time.Millisecond)
	}

	warning := logs.String()
	if got := strings.Count(warning, wantMessage); got != 1 {
		t.Fatalf("startup warning logged %d times, want once:\n%s", got, warning)
	}
	if !strings.Contains(warning, `job=absent`) || !strings.Contains(warning, missing) {
		t.Fatalf("startup warning does not name the missing job and source:\n%s", warning)
	}

	cancel()
	select {
	case <-done:
	case <-time.After(5 * time.Second):
		t.Fatal("BackupPlugin.Run did not return after cancellation")
	}
}

// A shared config.yaml is synced to every machine, so jobs that name other
// hostnames must not start here.
func TestBackupPluginSkipsJobsForOtherHostnames(t *testing.T) {
	hostname, err := os.Hostname()
	if err != nil {
		t.Fatalf("failed to read hostname: %v", err)
	}

	dir := t.TempDir()
	writeChecksumDocument(t, filepath.Join(dir, "Bookmarks"), "aaaa")
	p := newTestPlugin(t, true,
		config.BackupJob{
			Name:        "global",
			Source:      filepath.Join(dir, "Bookmarks"),
			Destination: filepath.Join(dir, "out", "global", "Bookmarks"),
		},
		config.BackupJob{
			Name:        "other host",
			Source:      filepath.Join(dir, "Bookmarks"),
			Destination: filepath.Join(dir, "out", "other", "Bookmarks"),
			Hostnames:   []string{"__not-" + hostname + "__"},
		},
		config.BackupJob{
			Name:        "this host",
			Source:      filepath.Join(dir, "Bookmarks"),
			Destination: filepath.Join(dir, "out", "this", "Bookmarks"),
			Hostnames:   []string{"__not-" + hostname + "__", hostname},
		},
	)

	names := make([]string, 0, len(p.Jobs()))
	for _, job := range p.Jobs() {
		names = append(names, job.Config().Name)
	}
	if want := []string{"global", "this host"}; strings.Join(names, ",") != strings.Join(want, ",") {
		t.Fatalf("started jobs = %v, want %v", names, want)
	}

	items := p.MenuItems()
	if len(items) != 1 {
		t.Fatalf("MenuItems() returned %d items, want 1", len(items))
	}
	if strings.Contains(items[0].Label, "other host") {
		t.Fatalf("menu root %q must not mention the job of another hostname", items[0].Label)
	}
	for _, child := range items[0].Children {
		if strings.Contains(child.Label, "other host") {
			t.Fatalf("menu contains the job of another hostname: %q", child.Label)
		}
	}
}

// "{hostname}" gives every machine its own backup file, so two hosts syncing
// into the same destination directory never overwrite each other.
func TestBackupPluginExpandsHostnamePlaceholder(t *testing.T) {
	hostname, err := os.Hostname()
	if err != nil {
		t.Fatalf("failed to read hostname: %v", err)
	}

	dir := t.TempDir()
	source := filepath.Join(dir, "Bookmarks")
	writeChecksumDocument(t, source, "aaaa")
	destinationPattern := filepath.Join(dir, "sync-root", config.BackupHostnamePlaceholder, "chrome", "Bookmarks")

	p := newTestPlugin(t, true, config.BackupJob{
		Name:        "Chrome bookmarks",
		Source:      source,
		Destination: destinationPattern,
		Hostnames:   []string{hostname},
	})

	jobs := p.Jobs()
	if len(jobs) != 1 {
		t.Fatalf("expected 1 started job, got %d", len(jobs))
	}
	wantDestination := filepath.Join(dir, "sync-root", hostname, "chrome", "Bookmarks")
	if got := jobs[0].Config().Destination; got != wantDestination {
		t.Fatalf("resolved destination = %q, want %q", got, wantDestination)
	}

	p.HandleAction(context.Background(), actionSyncNow, "Chrome bookmarks")
	waitForChecksum(t, wantDestination, "aaaa", 5*time.Second)
	if _, err := os.Stat(destinationPattern); !errors.Is(err, os.ErrNotExist) {
		t.Fatalf("expected no file at the unexpanded path %q, stat error = %v", destinationPattern, err)
	}
}

func TestBackupPluginDisabledHasNoMenuItems(t *testing.T) {
	p := newTestPlugin(t, false, config.BackupJob{
		Name:        "Chrome bookmarks",
		Source:      "/tmp/Bookmarks",
		Destination: "/tmp/Bookmarks.copy",
	})

	if items := p.MenuItems(); items != nil {
		t.Fatalf("disabled plugin MenuItems() = %v, want nil", items)
	}
	if got := p.IconContribution(); got != pluginapi.IconNormal {
		t.Fatalf("disabled plugin icon contribution = %v, want Normal", got)
	}
}

func TestBackupPluginSyncNowActionCopiesJob(t *testing.T) {
	dir := t.TempDir()
	source := filepath.Join(dir, "Bookmarks")
	destination := filepath.Join(dir, "out", "Bookmarks")
	writeChecksumDocument(t, source, "aaaa")

	p := newTestPlugin(t, true, config.BackupJob{
		Name:        "Chrome bookmarks",
		Source:      source,
		Destination: destination,
	})

	p.HandleAction(context.Background(), actionSyncNow, "Chrome bookmarks")
	waitForChecksum(t, destination, "aaaa", 5*time.Second)
}
