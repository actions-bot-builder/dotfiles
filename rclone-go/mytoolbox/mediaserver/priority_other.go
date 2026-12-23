//go:build !linux

package mediaserver

import "os/exec"

// lowerProcessPriority is a no-op where the transcode priorities are not
// managed: the media server targets Linux, and the other builds only need the
// symbol to exist.
func lowerProcessPriority(*exec.Cmd) {}
