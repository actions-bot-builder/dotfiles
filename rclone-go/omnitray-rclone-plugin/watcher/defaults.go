// Default watcher command, notification and cache implementations.

package watcher

import (
	"bytes"
	"context"
	"io"
	"log/slog"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/types"
)

type defaultCommander struct{ w *Watcher }

func (c *defaultCommander) RunRclone(ctx context.Context, exe string, args []string, opts ExecutionOptions) (string, int, error) {
	cmd := exec.CommandContext(ctx, exe, args...)
	cmd.Cancel = func() error {
		c.w.killProcessGroup(cmd)
		return nil
	}
	c.w.prepareCommand(cmd)
	tb := omnitray.NewTailBuffer(opts.MaxOutputBuffer)

	var outWriter io.Writer = tb
	if opts.LogFilePath != "" {
		if err := os.MkdirAll(filepath.Dir(opts.LogFilePath), 0o750); err == nil {
			if logFile, err := os.OpenFile(opts.LogFilePath, os.O_CREATE|os.O_TRUNC|os.O_WRONLY, 0o600); err == nil {
				defer func() { _ = logFile.Close() }()
				outWriter = io.MultiWriter(tb, logFile)
			} else {
				slog.Warn("Failed to open live rclone log file", "path", opts.LogFilePath, "error", err)
			}
		} else {
			slog.Warn("Failed to create live rclone log directory", "path", filepath.Dir(opts.LogFilePath), "error", err)
		}
	}

	stdout := outWriter
	var stdoutBuffer *omnitray.TailBuffer
	if opts.StdoutOnlyOnSuccess {
		stdoutBuffer = omnitray.NewTailBuffer(opts.MaxOutputBuffer)
		stdout = io.MultiWriter(stdoutBuffer, outWriter)
	}
	cmd.Stdout = stdout
	cmd.Stderr = outWriter

	// rclone streamed commands (lsjson) write one entry per line. When a line
	// handler is installed, hand over each complete line as it arrives instead
	// of relying on the bounded tail buffer, which truncates large listings
	// (jottacloud and other big remotes) from the front and drops the newest
	// entries. stderr stays on the tail buffer so log noise cannot corrupt the
	// JSON stream.
	var lines *lineWriter
	if opts.OnOutputLine != nil {
		lines = &lineWriter{emit: opts.OnOutputLine}
		cmd.Stdout = io.MultiWriter(lines, stdout)
	}

	// rclone logs to stderr, so log-streaming commands install a second line
	// writer there while the combined tail buffer keeps the final output.
	var errLines *lineWriter
	if opts.OnErrorLine != nil {
		errLines = &lineWriter{emit: opts.OnErrorLine}
		cmd.Stderr = io.MultiWriter(errLines, outWriter)
	}

	if err := cmd.Start(); err != nil {
		return "", -1, err
	}
	if opts.OnStart != nil && cmd.Process != nil {
		opts.OnStart(cmd.Process.Pid)
	}

	err := cmd.Wait()
	if lines != nil {
		lines.Flush()
	}
	if errLines != nil {
		errLines.Flush()
	}
	if ctxErr := ctx.Err(); ctxErr != nil {
		return tb.String(), -1, ctxErr
	}
	if err != nil {
		if ee, ok := err.(*exec.ExitError); ok {
			return tb.String(), ee.ExitCode(), nil
		}
		return tb.String(), -1, err
	}
	if stdoutBuffer != nil {
		return stdoutBuffer.String(), 0, nil
	}
	return tb.String(), 0, nil
}

// maxPendingLineBytes caps the partial line kept between writes. rclone's
// progress updates end in '\r' rather than a newline, and the change listener
// runs for hours, so a stream that never breaks a line must not grow with it.
const maxPendingLineBytes = 1 << 20

// lineWriter emits complete lines from a process output stream. rclone writes
// streamed JSON entries as one object per line, so the consumer never has to
// retain the whole listing.
type lineWriter struct {
	mu   sync.Mutex
	buf  []byte
	emit func(string)
	// maxPending overrides maxPendingLineBytes in tests.
	maxPending int
}

func (l *lineWriter) pendingLimit() int {
	if l.maxPending > 0 {
		return l.maxPending
	}
	return maxPendingLineBytes
}

func (l *lineWriter) Write(p []byte) (int, error) {
	l.mu.Lock()
	defer l.mu.Unlock()

	l.buf = append(l.buf, p...)
	for {
		// Both terminators count: rclone separates log lines with '\n' and
		// rewrites progress lines with '\r'.
		idx := bytes.IndexAny(l.buf, "\r\n")
		if idx < 0 {
			break
		}
		line := strings.TrimSpace(string(l.buf[:idx]))
		l.buf = l.buf[idx+1:]
		if line != "" {
			l.emit(line)
		}
	}
	if len(l.buf) > l.pendingLimit() {
		// Nothing usable can come from a line this long; drop it instead of
		// retaining it for the lifetime of the process.
		l.buf = l.buf[:0]
	}
	return len(p), nil
}

// Flush emits the trailing line of a stream that did not end with a newline.
func (l *lineWriter) Flush() {
	l.mu.Lock()
	defer l.mu.Unlock()

	line := strings.TrimSpace(string(l.buf))
	l.buf = l.buf[:0]
	if line != "" {
		l.emit(line)
	}
}

type defaultNotifier struct{ cb NotificationCallback }

func (n *defaultNotifier) Notify(title, msg string, urgency uint8) {
	if n.cb != nil {
		n.cb(title, msg, urgency)
	}
}

type defaultHistoryProvider struct{}

func (h *defaultHistoryProvider) GetHistory(localPath string) []SyncHistoryEntry {
	return GetSyncHistoryUncached(localPath)
}

func (h *defaultHistoryProvider) LogResult(localPath string, result SyncResult, source, details string) {
	logSyncResult(localPath, result, source, details)
}

type defaultLsjsonCache struct{}

func (l *defaultLsjsonCache) LoadLsjson(localPath string) []types.FileChange {
	return readLsjsonCache(localPath)
}

func (l *defaultLsjsonCache) SaveLsjson(localPath string, files []types.FileChange) {
	writeLsjsonCache(localPath, files)
}

func (l *defaultLsjsonCache) LoadAbout(localPath string) *aboutCacheEntry {
	return readAboutCache(localPath)
}

func (l *defaultLsjsonCache) SaveAbout(localPath string, entry *aboutCacheEntry) {
	writeAboutCache(localPath, entry)
}
