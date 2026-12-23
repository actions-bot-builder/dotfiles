//go:build linux

// Linux file identity checks for journal scan cache validity.

package watchlist

import (
	"os"
	"syscall"
)

// fileIdentity returns the filesystem identity of a stat result: device, inode
// and ctime. Two files with the same size and mtime but a different identity
// were replaced or appended to, so cached scan metadata must not be reused.
func fileIdentity(info os.FileInfo) (device, inode uint64, ctimeNano int64, ok bool) {
	if info == nil {
		return 0, 0, 0, false
	}
	stat, isStat := info.Sys().(*syscall.Stat_t)
	if !isStat || stat == nil {
		return 0, 0, 0, false
	}
	return stat.Dev, stat.Ino, stat.Ctim.Sec*1_000_000_000 + stat.Ctim.Nsec, true
}
