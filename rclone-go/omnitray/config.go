// Shared OmniTray path, terminal and shell quoting helpers.

package omnitray

import (
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync"
	"time"
)

var (
	preferredTerminal   string
	preferredTerminalMu sync.Mutex
)

func homeDir() string {
	h, err := os.UserHomeDir()
	if err != nil || h == "" {
		return os.TempDir()
	}
	return h
}

func SetPreferredTerminal(cmd string) {
	preferredTerminalMu.Lock()
	defer preferredTerminalMu.Unlock()
	preferredTerminal = cmd
}

func getPreferredTerminal() string {
	preferredTerminalMu.Lock()
	defer preferredTerminalMu.Unlock()
	return preferredTerminal
}

func ExpandPath(path string) string {
	if path == "" {
		return ""
	}
	if path == "~" {
		return homeDir()
	}
	if strings.HasPrefix(path, "~/") {
		return filepath.Join(homeDir(), path[2:])
	}
	return path
}

func ShellQuote(s string) string {
	if s == "" {
		return "''"
	}

	if isShellSafe(s) {
		return s
	}

	var b strings.Builder
	b.WriteByte('\'')
	b.WriteString(strings.ReplaceAll(s, "'", "'\\''"))
	b.WriteByte('\'')
	return b.String()
}

func isShellSafe(s string) bool {
	for _, c := range s {
		switch {
		case c >= 'a' && c <= 'z':
		case c >= 'A' && c <= 'Z':
		case c >= '0' && c <= '9':
		case strings.ContainsRune("_@%+=:,./-", c):
		default:
			return false
		}
	}
	return true
}

func FormatRelativeTime(t time.Time) string {
	d := time.Since(t)
	if d < 0 {
		return "0s"
	}
	switch {
	case d < time.Minute:
		return fmt.Sprintf("%ds", int(d.Seconds()))
	case d < time.Hour:
		return fmt.Sprintf("%dm", int(d.Minutes()))
	case d < 24*time.Hour:
		return fmt.Sprintf("%dh", int(d.Hours()))
	default:
		return fmt.Sprintf("%dd", int(d.Hours())/24)
	}
}

// releaseStartedProcess detaches a helper the tray does not wait on, while still
// reaping it. Process.Release alone leaves the child unreaped, so it stays a
// zombie until this process exits, and it keeps exec's context watcher goroutine
// alive; the tray runs for days and opens a helper per notification action.
func releaseStartedProcess(cmd *exec.Cmd) error {
	if cmd == nil || cmd.Process == nil {
		return nil
	}
	go func() {
		// A helper that exits non-zero or is killed has nothing to report.
		_ = cmd.Wait()
	}()
	return nil
}
