//go:build !linux

package mediaserver

import "fmt"

func verifyHLSRAMFilesystem(path string) error {
	return fmt.Errorf("mediaserver: cannot verify tmpfs storage at %q on this platform", path)
}
