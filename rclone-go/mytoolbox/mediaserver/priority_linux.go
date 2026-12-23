//go:build linux

package mediaserver

import (
	"log/slog"
	"os/exec"
	"syscall"
)

// lowerProcessPriority raises the transcoder's nice value so playback yields to
// foreground work. Raising niceness on one's own child needs no privilege, and
// a failure only costs some desktop responsiveness, never the transcode.
func lowerProcessPriority(cmd *exec.Cmd) {
	if cmd == nil || cmd.Process == nil {
		return
	}
	pid := cmd.Process.Pid
	current, err := syscall.Getpriority(syscall.PRIO_PROCESS, pid)
	if err != nil {
		slog.Debug("mediaserver: read ffmpeg priority", "error", err)
		return
	}
	if err := syscall.Setpriority(syscall.PRIO_PROCESS, pid, current+5); err != nil {
		slog.Debug("mediaserver: lower ffmpeg priority", "error", err)
	}
}
