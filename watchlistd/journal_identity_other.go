//go:build !linux

// Fallback file identity that disables journal scan caching off Linux.

package watchlist

import "os"

// fileIdentity is unavailable outside Linux; callers must not trust cached
// metadata when the file identity cannot be proven.
func fileIdentity(os.FileInfo) (device, inode uint64, ctimeNano int64, ok bool) {
	return 0, 0, 0, false
}
