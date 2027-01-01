// Detects processes that still hold a directory or file handle inside a folder
// about to be activated.
package protection

import (
	"os"
	"path/filepath"
	"strconv"
	"strings"
)

// HandleUse is one process reference that could bypass a newly mounted FUSE
// layer because it was opened before the mount.
type HandleUse struct {
	PID  int
	Path string
}

// ActiveHandlesUnder returns open cwd/fd references below root for other
// processes. Permission errors on other users' processes are ignored. A
// negative excludePID disables self-exclusion (used by tests).
func ActiveHandlesUnder(root string, excludePID int) []HandleUse {
	root = filepath.Clean(root)
	entries, err := os.ReadDir("/proc")
	if err != nil {
		return nil
	}
	var uses []HandleUse
	for _, entry := range entries {
		if !entry.IsDir() {
			continue
		}
		pid, err := strconv.Atoi(entry.Name())
		if err != nil || pid <= 0 || pid == excludePID {
			continue
		}
		procDir := filepath.Join("/proc", entry.Name())
		if target, readlinkErr := os.Readlink(filepath.Join(procDir, "cwd")); readlinkErr == nil {
			target = strings.TrimSuffix(target, " (deleted)")
			if pathWithin(root, target) {
				uses = append(uses, HandleUse{PID: pid, Path: target})
			}
		}
		fdDir, err := os.ReadDir(filepath.Join(procDir, "fd"))
		if err != nil {
			continue
		}
		for _, fd := range fdDir {
			target, readlinkErr := os.Readlink(filepath.Join(procDir, "fd", fd.Name()))
			if readlinkErr != nil {
				continue
			}
			target = strings.TrimSuffix(target, " (deleted)")
			if !filepath.IsAbs(target) {
				continue
			}
			if pathWithin(root, target) {
				uses = append(uses, HandleUse{PID: pid, Path: target})
			}
		}
	}
	return uses
}
