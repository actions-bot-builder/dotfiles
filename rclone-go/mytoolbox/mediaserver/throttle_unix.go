//go:build unix

package mediaserver

import (
	"os/exec"
	"syscall"
)

func pauseProcess(cmd *exec.Cmd) bool {
	if cmd == nil || cmd.Process == nil {
		return false
	}
	return cmd.Process.Signal(syscall.SIGSTOP) == nil
}

func resumeProcess(cmd *exec.Cmd) bool {
	if cmd == nil || cmd.Process == nil {
		return false
	}
	return cmd.Process.Signal(syscall.SIGCONT) == nil
}
