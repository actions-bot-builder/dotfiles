package backup

import (
	"context"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
)

func writeChecksumDocument(t *testing.T, path, checksum string) {
	t.Helper()
	document := fmt.Sprintf(`{"checksum":%q,"roots":{"bookmark_bar":{"children":[]}}}`, checksum)
	if err := os.WriteFile(path, []byte(document), 0o644); err != nil {
		t.Fatalf("failed to write %s: %v", path, err)
	}
}

func readChecksumDocument(t *testing.T, path string) string {
	t.Helper()
	checksum, err := jsonRootChecksum(path)
	if err != nil {
		t.Fatalf("failed to read checksum from %s: %v", path, err)
	}
	return checksum
}

func newChecksumJob(t *testing.T, source, destination string) *Job {
	t.Helper()
	return NewJob(config.BackupJob{
		Name:        "bookmarks",
		Source:      source,
		Destination: destination,
		Strategy:    config.BackupStrategyJSONRootChecksum,
		Debounce:    time.Millisecond,
	})
}

func TestSyncCopiesOnlyWhenRootChecksumDiffers(t *testing.T) {
	dir := t.TempDir()
	source := filepath.Join(dir, "Bookmarks")
	destination := filepath.Join(dir, "nested", "chrome", "Bookmarks")
	writeChecksumDocument(t, source, "aaaa")

	job := newChecksumJob(t, source, destination)

	copied, err := job.Sync(context.Background())
	if err != nil {
		t.Fatalf("first Sync() failed: %v", err)
	}
	if !copied {
		t.Fatal("expected the first sync to copy the missing destination")
	}
	if got := readChecksumDocument(t, destination); got != "aaaa" {
		t.Fatalf("destination checksum = %q, want %q", got, "aaaa")
	}
	if lastSync := job.State().LastSync; lastSync.IsZero() {
		t.Fatal("expected LastSync to be recorded after a copy")
	}

	copied, err = job.Sync(context.Background())
	if err != nil {
		t.Fatalf("second Sync() failed: %v", err)
	}
	if copied {
		t.Fatal("expected identical checksums to skip the copy")
	}

	writeChecksumDocument(t, source, "bbbb")
	copied, err = job.Sync(context.Background())
	if err != nil {
		t.Fatalf("third Sync() failed: %v", err)
	}
	if !copied {
		t.Fatal("expected a changed checksum to trigger a copy")
	}
	if got := readChecksumDocument(t, destination); got != "bbbb" {
		t.Fatalf("destination checksum = %q, want %q", got, "bbbb")
	}
}

func TestSyncReplacesDestinationWithoutUsableChecksum(t *testing.T) {
	dir := t.TempDir()
	source := filepath.Join(dir, "Bookmarks")
	destination := filepath.Join(dir, "Bookmarks.copy")
	writeChecksumDocument(t, source, "aaaa")
	if err := os.WriteFile(destination, []byte("{not json"), 0o644); err != nil {
		t.Fatalf("failed to write corrupt destination: %v", err)
	}

	copied, err := newChecksumJob(t, source, destination).Sync(context.Background())
	if err != nil {
		t.Fatalf("Sync() failed: %v", err)
	}
	if !copied {
		t.Fatal("expected a corrupt destination to be replaced")
	}
	if got := readChecksumDocument(t, destination); got != "aaaa" {
		t.Fatalf("destination checksum = %q, want %q", got, "aaaa")
	}
}

func TestSyncErrorsWhenSourceIsMissing(t *testing.T) {
	dir := t.TempDir()
	source := filepath.Join(dir, "Bookmarks")
	destination := filepath.Join(dir, "Bookmarks.copy")

	job := newChecksumJob(t, source, destination)
	copied, err := job.Sync(context.Background())
	if copied {
		t.Fatal("expected no copy when the source is missing")
	}
	if !errors.Is(err, ErrSourceMissing) {
		t.Fatalf("Sync() error = %v, want ErrSourceMissing", err)
	}
	if job.State().LastError == "" {
		t.Fatal("expected the missing source to be recorded in the job state")
	}
	if _, statErr := os.Stat(destination); !errors.Is(statErr, os.ErrNotExist) {
		t.Fatalf("expected no destination to be created, stat error = %v", statErr)
	}
}

func TestSyncRejectsDocumentWithoutRootChecksum(t *testing.T) {
	dir := t.TempDir()
	source := filepath.Join(dir, "Bookmarks")
	destination := filepath.Join(dir, "Bookmarks.copy")
	if err := os.WriteFile(source, []byte(`{"roots":{}}`), 0o644); err != nil {
		t.Fatalf("failed to write source: %v", err)
	}

	_, err := newChecksumJob(t, source, destination).Sync(context.Background())
	if !errors.Is(err, ErrChecksumMissing) {
		t.Fatalf("Sync() error = %v, want ErrChecksumMissing", err)
	}
}

func TestSyncSHA256StrategyCopiesChangedContent(t *testing.T) {
	dir := t.TempDir()
	source := filepath.Join(dir, "notes.txt")
	destination := filepath.Join(dir, "backup", "notes.txt")
	if err := os.WriteFile(source, []byte("first"), 0o600); err != nil {
		t.Fatalf("failed to write source: %v", err)
	}

	job := NewJob(config.BackupJob{Name: "notes", Source: source, Destination: destination})
	if job.Config().Strategy != config.BackupStrategySHA256 {
		t.Fatalf("default strategy = %q, want %q", job.Config().Strategy, config.BackupStrategySHA256)
	}

	if copied, err := job.Sync(context.Background()); err != nil || !copied {
		t.Fatalf("first Sync() = (%v, %v), want (true, nil)", copied, err)
	}
	if copied, err := job.Sync(context.Background()); err != nil || copied {
		t.Fatalf("second Sync() = (%v, %v), want (false, nil)", copied, err)
	}

	if err := os.WriteFile(source, []byte("second"), 0o600); err != nil {
		t.Fatalf("failed to rewrite source: %v", err)
	}
	if copied, err := job.Sync(context.Background()); err != nil || !copied {
		t.Fatalf("third Sync() = (%v, %v), want (true, nil)", copied, err)
	}

	content, err := os.ReadFile(destination)
	if err != nil {
		t.Fatalf("failed to read destination: %v", err)
	}
	if string(content) != "second" {
		t.Fatalf("destination content = %q, want %q", content, "second")
	}
	info, err := os.Stat(destination)
	if err != nil {
		t.Fatalf("failed to stat destination: %v", err)
	}
	if got := info.Mode().Perm(); got != 0o600 {
		t.Fatalf("destination permissions = %v, want 0600", got)
	}
}

// Chrome writes Bookmarks by writing a temporary file and renaming it over the
// original, so the watcher must react to a replaced file and not hold a stale
// handle to the old inode.
func TestWatchCopiesAtomicallyReplacedSource(t *testing.T) {
	dir := t.TempDir()
	source := filepath.Join(dir, "Bookmarks")
	destination := filepath.Join(dir, "out", "Bookmarks")
	writeChecksumDocument(t, source, "aaaa")

	job := NewJob(config.BackupJob{
		Name:        "bookmarks",
		Source:      source,
		Destination: destination,
		Strategy:    config.BackupStrategyJSONRootChecksum,
		Debounce:    10 * time.Millisecond,
	})
	if _, err := job.Sync(context.Background()); err != nil {
		t.Fatalf("initial Sync() failed: %v", err)
	}

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()
	go func() { _ = job.Watch(ctx, func(ctx context.Context) { _, _ = job.Sync(ctx) }) }()

	deadline := time.Now().Add(5 * time.Second)
	for {
		tmp, err := os.CreateTemp(dir, ".Bookmarks.tmp-*")
		if err != nil {
			t.Fatalf("failed to create temporary file: %v", err)
		}
		tmpName := tmp.Name()
		if _, err := tmp.WriteString(`{"checksum":"eeee","roots":{}}`); err != nil {
			t.Fatalf("failed to write temporary file: %v", err)
		}
		if err := tmp.Close(); err != nil {
			t.Fatalf("failed to close temporary file: %v", err)
		}
		if err := os.Rename(tmpName, source); err != nil {
			t.Fatalf("failed to replace source: %v", err)
		}

		if checksum, err := jsonRootChecksum(destination); err == nil && checksum == "eeee" {
			return
		}
		if time.Now().After(deadline) {
			t.Fatal("timed out waiting for the atomically replaced source to be copied")
		}
		time.Sleep(50 * time.Millisecond)
	}
}

func TestWatchErrorsWhenSourceIsMissing(t *testing.T) {
	dir := t.TempDir()
	job := newChecksumJob(t, filepath.Join(dir, "missing", "Bookmarks"), filepath.Join(dir, "Bookmarks.copy"))

	err := job.Watch(context.Background(), func(context.Context) {})
	if !errors.Is(err, ErrSourceMissing) {
		t.Fatalf("Watch() error = %v, want ErrSourceMissing", err)
	}
}

func waitForChecksum(t *testing.T, path, want string, timeout time.Duration) {
	t.Helper()
	deadline := time.Now().Add(timeout)
	for time.Now().Before(deadline) {
		if checksum, err := jsonRootChecksum(path); err == nil && checksum == want {
			return
		}
		time.Sleep(10 * time.Millisecond)
	}
	checksum, err := jsonRootChecksum(path)
	t.Fatalf("timed out waiting for %s checksum %q, last read = %q (%v)", path, want, checksum, err)
}
