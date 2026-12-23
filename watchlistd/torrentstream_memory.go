// Applies the daemon-wide torrent streaming heap limit.

package watchlist

import (
	"math"
	"runtime/debug"
)

// ConfigureTorrentHeapLimit applies the streaming heap budget for the daemon
// process. Keep this out of newTorrentService: tests and embedded handlers can
// construct services without changing the memory policy of their whole process.
func ConfigureTorrentHeapLimit() {
	if debug.SetMemoryLimit(-1) == math.MaxInt64 {
		// The piece cache is only half of the daemon's heap: readers and torrent
		// metadata need headroom above the configured cache budget.
		debug.SetMemoryLimit(torrentCacheBytesFromEnv() + 96<<20)
	}
}
