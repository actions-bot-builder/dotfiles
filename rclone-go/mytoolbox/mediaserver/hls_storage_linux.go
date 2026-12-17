//go:build linux

package mediaserver

import (
	"fmt"
	"syscall"
)

func verifyHLSRAMFilesystem(path string) error {
	const tmpfsMagic = 0x01021994
	var stat syscall.Statfs_t
	if err := syscall.Statfs(path, &stat); err != nil {
		return fmt.Errorf("mediaserver: cannot verify HLS RAM storage %q: %w", path, err)
	}
	if stat.Type != tmpfsMagic {
		return fmt.Errorf("mediaserver: HLS storage %q is not tmpfs (filesystem type %#x); refusing disk-backed transcoding", path, stat.Type)
	}
	return nil
}
