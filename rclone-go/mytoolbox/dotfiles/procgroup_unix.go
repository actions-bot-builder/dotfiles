//go:build unix

package dotfiles

import (
	"os/exec"
	"syscall"
)

// configureChildProcess runs git in its own process group so a cancel reaches
// the hooks and ssh children it spawned, and sends SIGTERM: a SIGKILLed git is
// what leaves .git/index.lock behind.
func configureChildProcess(cmd *exec.Cmd) {
	cmd.SysProcAttr = &syscall.SysProcAttr{Setpgid: true}
	cmd.Cancel = func() error {
		if cmd.Process == nil {
			return nil
		}
		return syscall.Kill(-cmd.Process.Pid, syscall.SIGTERM)
	}
}
