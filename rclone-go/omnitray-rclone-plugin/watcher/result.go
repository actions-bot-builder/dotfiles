// Result types for completed rclone sync commands.

package watcher

import (
	"bytes"

	"github.com/samber/lo"
)

// SyncResult classifies the outcome of a bisync invocation.
type SyncResult int

const (
	SyncSuccess SyncResult = iota
	SyncAuthError
	SyncLockError
	SyncResyncNeeded
	SyncMaxDeleteReached
	SyncNetworkError
	SyncProcessCrash
	SyncMarkerError
	SyncFatalError
	SyncLimitsExceeded
	SyncUnknownError
)

// syncResultNames maps each result to the string persisted in sync history.
// SyncUnknownError is absent: it's the fallback in both directions.
var syncResultNames = map[SyncResult]string{
	SyncSuccess:          "SUCCESS",
	SyncAuthError:        "AUTH_ERROR",
	SyncLockError:        "LOCK_ERROR",
	SyncResyncNeeded:     "RESYNC_NEEDED",
	SyncMaxDeleteReached: "MAX_DELETE_REACHED",
	SyncNetworkError:     "NETWORK_ERROR",
	SyncProcessCrash:     "CRASH",
	SyncMarkerError:      "MARKER_ERROR",
	SyncFatalError:       "FATAL_ERROR",
	SyncLimitsExceeded:   "LIMITS_EXCEEDED",
}

func (r SyncResult) String() string {
	if name, ok := syncResultNames[r]; ok {
		return name
	}
	return "UNKNOWN"
}

func ParseSyncResult(s string) SyncResult {
	result, ok := lo.FindKeyBy(syncResultNames, func(_ SyncResult, name string) bool { return name == s })
	if !ok {
		return SyncUnknownError
	}
	return result
}

// DetermineSyncResult inspects the trailing log output to classify the failure mode.
func DetermineSyncResult(output string) SyncResult {
	return DetermineSyncResultBytes([]byte(output))
}

func DetermineSyncResultBytes(output []byte) SyncResult {
	const maxInspect = 4 * 1024
	tail := output
	if len(tail) > maxInspect {
		tail = tail[len(tail)-maxInspect:]
	}
	switch {
	case bytesContainsFoldASCII(tail, []byte("invalid_grant")),
		bytesContainsFoldASCII(tail, []byte("expired_access_token")):
		return SyncAuthError
	case bytesContainsFoldASCII(tail, []byte("couldn't fetch token")):
		if bytesContainsFoldASCII(tail, []byte("dial tcp")) ||
			bytesContainsFoldASCII(tail, []byte("timeout")) ||
			bytesContainsFoldASCII(tail, []byte("connection failed")) ||
			bytesContainsFoldASCII(tail, []byte("connection reset by peer")) ||
			bytesContainsFoldASCII(tail, []byte("eof")) ||
			bytesContainsFoldASCII(tail, []byte("no such host")) {
			return SyncNetworkError
		}
		return SyncAuthError
	case bytes.Contains(tail, []byte("prior lock file found")):
		return SyncLockError
	case bytes.Contains(tail, []byte("cannot find prior Path1 or Path2 listings")):
		return SyncResyncNeeded
	case bytesContainsFoldASCII(tail, []byte("safety abort: too many deletes")),
		bytesContainsFoldASCII(tail, []byte("failed to bisync: too many deletes")),
		bytesContainsFoldASCII(tail, []byte("--max-delete threshold reached")),
		bytesContainsFoldASCII(tail, []byte("--max-delete-size threshold reached")):
		return SyncMaxDeleteReached
	case bytesContainsFoldASCII(tail, []byte("connection failed")),
		bytesContainsFoldASCII(tail, []byte("timeout")),
		bytesContainsFoldASCII(tail, []byte("dial tcp")),
		bytesContainsFoldASCII(tail, []byte("temporary failure in name resolution")):
		return SyncNetworkError
	default:
		return SyncUnknownError
	}
}

// bytesContainsFoldASCII performs case-insensitive ASCII substring search without allocations.
func bytesContainsFoldASCII(haystack, needle []byte) bool {
	if len(needle) == 0 {
		return true
	}
	limit := len(haystack) - len(needle)
	for index := 0; index <= limit; index++ {
		if bytesEqualFoldASCIIPrefix(haystack[index:], needle) {
			return true
		}
	}
	return false
}

func bytesEqualFoldASCIIPrefix(value, needle []byte) bool {
	for index := 0; index < len(needle); index++ {
		if asciiLower(value[index]) != asciiLower(needle[index]) {
			return false
		}
	}
	return true
}

func asciiLower(value byte) byte {
	if value >= 'A' && value <= 'Z' {
		return value + ('a' - 'A')
	}
	return value
}

func ClassifySyncResult(exitCode int, output string) SyncResult {
	return ClassifySyncResultBytes(exitCode, []byte(output))
}

func ClassifySyncResultBytes(exitCode int, output []byte) SyncResult {
	if result := DetermineSyncResultBytes(output); result != SyncUnknownError {
		return result
	}
	switch exitCode {
	case 0, 9:
		return SyncSuccess
	case 5:
		return SyncNetworkError
	case 8, 10:
		return SyncLimitsExceeded
	case 2, 3, 4, 6, 7:
		return SyncFatalError
	default:
		return SyncUnknownError
	}
}

func MarkerFileInLsfOutput(output, markerFile string) bool {
	return MarkerFileInLsfOutputBytes([]byte(output), markerFile)
}

func MarkerFileInLsfOutputBytes(output []byte, markerFile string) bool {
	return lo.ContainsBy(bytes.Split(output, []byte{'\n'}), func(line []byte) bool {
		return string(bytes.TrimSpace(line)) == markerFile
	})
}
