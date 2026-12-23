// Watches configured backup sources and debounces syncs.

package backup

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"time"

	"github.com/fsnotify/fsnotify"
)

// Watch blocks until ctx is cancelled, calling sync after the source file has
// been quiet for its debounce interval. The parent directory is watched rather
// than the file itself because editors and browsers replace files atomically
// (write a temporary file, then rename it over the original), which would
// otherwise leave the watch pointing at a deleted inode.
//
// Watch returns an error when the source is missing or its directory cannot be
// watched; it never returns nil while ctx is still alive.
func (j *Job) Watch(ctx context.Context, sync func(context.Context)) error {
	source := filepath.Clean(j.cfg.Source)
	if info, err := os.Stat(source); err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return fmt.Errorf("%w: %s", ErrSourceMissing, source)
		}
		return fmt.Errorf("stat source %s: %w", source, err)
	} else if info.IsDir() {
		return fmt.Errorf("backup source %s is a directory", source)
	}

	fsWatcher, err := fsnotify.NewWatcher()
	if err != nil {
		return fmt.Errorf("create filesystem watcher: %w", err)
	}
	defer func() {
		if err := fsWatcher.Close(); err != nil {
			slog.Warn("Backup: failed to close filesystem watcher", "file", source, "error", err)
		}
	}()

	dir := filepath.Dir(source)
	if err := fsWatcher.Add(dir); err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return fmt.Errorf("%w: %s", ErrSourceMissing, source)
		}
		return fmt.Errorf("watch directory %s: %w", dir, err)
	}

	var timer *time.Timer
	var timerC <-chan time.Time
	defer func() {
		if timer != nil {
			timer.Stop()
		}
	}()

	debounce := func() {
		if timer == nil {
			timer = time.NewTimer(j.cfg.Debounce)
		} else {
			if !timer.Stop() {
				select {
				case <-timer.C:
				default:
				}
			}
			timer.Reset(j.cfg.Debounce)
		}
		timerC = timer.C
	}

	events := fsWatcher.Events
	errs := fsWatcher.Errors
	for {
		select {
		case <-ctx.Done():
			return ctx.Err()
		case event, ok := <-events:
			if !ok {
				events = nil
				continue
			}
			if filepath.Clean(event.Name) != source {
				continue
			}
			if event.Op&(fsnotify.Write|fsnotify.Create|fsnotify.Rename) == 0 {
				continue
			}
			debounce()
		case watchErr, ok := <-errs:
			if !ok {
				// A closed channel stays ready forever; leaving it selected
				// would spin this loop at 100% CPU for the rest of the run.
				errs = nil
				continue
			}
			slog.Warn("Backup: filesystem watch error", "file", source, "error", watchErr)
		case <-timerC:
			timerC = nil
			sync(ctx)
		}
	}
}
