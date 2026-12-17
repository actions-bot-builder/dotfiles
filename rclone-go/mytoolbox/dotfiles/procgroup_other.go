//go:build !unix

package dotfiles

import "os/exec"

// configureChildProcess keeps the platform default (kill on cancel): there is no
// process group to signal, and git has no SIGTERM to clean up with.
func configureChildProcess(cmd *exec.Cmd) {
	cmd.Cancel = func() error {
		if cmd.Process == nil {
			return nil
		}
		return cmd.Process.Kill()
	}
}
