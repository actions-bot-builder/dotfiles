// Named-pipe listener for newline-delimited plugin commands.

package omnitray

import (
	"bufio"
	"context"
	"errors"
	"io"
	"log/slog"
	"os"
	"strings"
	"sync"
	"syscall"
)

// FIFOListener triggers its channel for each line written to a named pipe.
type FIFOListener struct {
	path      string
	triggerCh chan<- struct{}
}

func NewFIFOListener(path string, triggerCh chan<- struct{}) *FIFOListener {
	return &FIFOListener{path: path, triggerCh: triggerCh}
}

// Run blocks until ctx is done, serving the FIFO.
func (l *FIFOListener) Run(ctx context.Context) {
	if l.path == "" {
		slog.Warn("FIFO listener: no path configured")
		<-ctx.Done()
		return
	}

	if _, err := os.Stat(l.path); os.IsNotExist(err) {
		if err := syscall.Mkfifo(l.path, 0o600); err != nil {
			slog.Error("FIFO: failed to create", "path", l.path, "error", err)
			<-ctx.Done()
			return
		}
	}

	slog.Debug("FIFO listener started", "path", l.path)

	file, err := os.OpenFile(l.path, os.O_RDWR, 0)
	if err != nil {
		slog.Error("FIFO: open error", "path", l.path, "error", err)
		<-ctx.Done()
		return
	}

	var closeOnce sync.Once
	closeFile := func(reason string) {
		closeOnce.Do(func() {
			if closeErr := file.Close(); closeErr != nil && !errors.Is(closeErr, os.ErrClosed) {
				slog.Warn(reason, "path", l.path, "error", closeErr)
			}
		})
	}
	stopClose := context.AfterFunc(ctx, func() {
		closeFile("FIFO: close on cancel failed")
	})
	defer func() {
		stopClose()
		closeFile("FIFO: close on shutdown failed")
	}()

	lineCh := make(chan string, 8)
	errCh := make(chan error, 1)
	go func() {
		errCh <- scanFIFOLines(ctx, file, func(line string) bool { return SendOrDone(ctx, lineCh, line) })
	}()

	for {
		select {
		case <-ctx.Done():
			return
		case line := <-lineCh:
			if strings.TrimSpace(line) != "" {
				l.trigger()
			}
		case err := <-errCh:
			if err != nil && !errors.Is(err, context.Canceled) && !errors.Is(err, io.EOF) {
				slog.Warn("FIFO: scan error", "path", l.path, "error", err)
			}
			return
		}
	}
}

func (l *FIFOListener) trigger() { Signal(l.triggerCh) }

func scanFIFOLines(ctx context.Context, reader io.Reader, handleLine func(string) bool) error {
	scanner := bufio.NewScanner(reader)

	for scanner.Scan() {
		if ctx.Err() != nil {
			return context.Canceled
		}
		if !handleLine(scanner.Text()) {
			return context.Canceled
		}
	}
	if err := scanner.Err(); err != nil {
		return err
	}
	if ctx.Err() != nil {
		return context.Canceled
	}
	return nil
}
