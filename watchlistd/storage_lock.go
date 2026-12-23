// In-process and cross-process storage locks, plus the storage configuration.

package watchlist

import (
	"errors"
	"html"
	"log/slog"
	"regexp"
	"strings"
	"time"

	"github.com/samber/lo"
)

type StorageConfig struct {
	BaseDir  string
	StateDir string
	Store    WatchlistStore
}

var (
	storageMu     watchlistRWMutex
	customStorage *StorageConfig

	fileMu watchlistMutex

	checkCacheMu watchlistRWMutex
	checkCache   = make(map[string]time.Time)
)

func lockStorageFiles() (func(), bool) {
	return lockStorageFilesAt(getBaseDir())
}

func lockStorageFilesAt(baseDir string) (func(), bool) {
	releaseProcessLock, err := acquireWatchlistLock(baseDir)
	if err != nil {
		slog.Error("Failed to acquire watchlist lock", "error", err)
		return nil, false
	}
	fileMu.Lock()
	return func() {
		fileMu.Unlock()
		releaseProcessLock()
	}, true
}

var errStorageUnlocked = errors.New("could not lock watchlist storage")

// Returns T's zero value when the lock cannot be acquired.
func withStorageLock[T any](fn func() T) T {
	unlock, ok := lockStorageFiles()
	if !ok {
		var zero T
		return zero
	}
	defer unlock()
	return fn()
}

func withStorageLock2[T, U any](fn func() (T, U)) (T, U) {
	unlock, ok := lockStorageFiles()
	if !ok {
		var zeroT T
		var zeroU U
		return zeroT, zeroU
	}
	defer unlock()
	return fn()
}

func withStorageLockErr[T any](fn func() (T, error)) (T, error) {
	unlock, ok := lockStorageFiles()
	if !ok {
		var zero T
		return zero, errStorageUnlocked
	}
	defer unlock()
	return fn()
}

func doWithStorageLock(fn func()) {
	unlock, ok := lockStorageFiles()
	if !ok {
		return
	}
	defer unlock()
	fn()
}

func cleanID(id string) string {
	return strings.ToLower(strings.TrimSpace(id))
}

func cleanMediaID(id string) (string, bool) {
	cid := cleanID(id)
	return cid, cid != "" && mediaIDPattern.MatchString(cid)
}

var htmlTagRegex = regexp.MustCompile(`<[^>]*>`)
var htmlBreakRegex = regexp.MustCompile(`(?i)<br\s*/?>`)
var htmlParagraphStartRegex = regexp.MustCompile(`(?i)<p(?:\s[^>]*)?>`)
var htmlParagraphEndRegex = regexp.MustCompile(`(?i)</p\s*>`)
var horizontalWhitespaceRegex = regexp.MustCompile(`[\t\f\v\r ]+`)
var newlineWhitespaceRegex = regexp.MustCompile(` *\n *`)
var repeatedNewlineRegex = regexp.MustCompile(`\n{3,}`)

func cleanHTMLSummary(s string) string {
	if s == "" {
		return ""
	}
	res := htmlParagraphStartRegex.ReplaceAllString(s, "")
	res = htmlParagraphEndRegex.ReplaceAllString(res, "\n\n")
	res = htmlBreakRegex.ReplaceAllString(res, "\n")
	res = htmlTagRegex.ReplaceAllString(res, "")
	res = html.UnescapeString(res)
	res = horizontalWhitespaceRegex.ReplaceAllString(res, " ")
	res = newlineWhitespaceRegex.ReplaceAllString(res, "\n")
	res = repeatedNewlineRegex.ReplaceAllString(res, "\n\n")
	return strings.TrimSpace(res)
}

func trimmedPointer(value *string) *string {
	return cleanedPointer(value, strings.TrimSpace)
}

func cleanedPointer(value *string, clean func(string) string) *string {
	if value == nil {
		return nil
	}
	return lo.EmptyableToPtr(clean(*value))
}
