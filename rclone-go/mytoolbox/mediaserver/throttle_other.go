//go:build !unix

package mediaserver

import "os/exec"

func pauseProcess(_ *exec.Cmd) bool  { return false }
func resumeProcess(_ *exec.Cmd) bool { return false }
