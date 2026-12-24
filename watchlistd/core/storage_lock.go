// In-process and cross-process storage locks, plus the storage configuration.

package core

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
	StorageMu     WatchlistRWMutex
	CustomStorage *StorageConfig

	fileMu WatchlistMutex

	CheckCacheMu WatchlistRWMutex
	CheckCache   = make(map[string]time.Time)
)

func LockStorageFiles() (func(), bool) {
	return LockStorageFilesAt(GetBaseDir())
}

func LockStorageFilesAt(baseDir string) (func(), bool) {
	releaseProcessLock, err := AcquireWatchlistLock(baseDir)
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

var ErrStorageUnlocked = errors.New("could not lock watchlist storage")

// Returns T's zero value when the lock cannot be acquired.
func WithStorageLock[T any](fn func() T) T {
	unlock, ok := LockStorageFiles()
	if !ok {
		var zero T
		return zero
	}
	defer unlock()
	return fn()
}

func WithStorageLock2[T, U any](fn func() (T, U)) (T, U) {
	unlock, ok := LockStorageFiles()
	if !ok {
		var zeroT T
		var zeroU U
		return zeroT, zeroU
	}
	defer unlock()
	return fn()
}

func WithStorageLockErr[T any](fn func() (T, error)) (T, error) {
	unlock, ok := LockStorageFiles()
	if !ok {
		var zero T
		return zero, ErrStorageUnlocked
	}
	defer unlock()
	return fn()
}

func DoWithStorageLock(fn func()) {
	unlock, ok := LockStorageFiles()
	if !ok {
		return
	}
	defer unlock()
	fn()
}

func CleanID(id string) string {
	return strings.ToLower(strings.TrimSpace(id))
}

func CleanMediaID(id string) (string, bool) {
	cid := CleanID(id)
	return cid, cid != "" && MediaIDPattern.MatchString(cid)
}

var htmlTagRegex = regexp.MustCompile(`<[^>]*>`)
var htmlBreakRegex = regexp.MustCompile(`(?i)<br\s*/?>`)
var htmlParagraphStartRegex = regexp.MustCompile(`(?i)<p(?:\s[^>]*)?>`)
var htmlParagraphEndRegex = regexp.MustCompile(`(?i)</p\s*>`)
var horizontalWhitespaceRegex = regexp.MustCompile(`[\t\f\v\r ]+`)
var newlineWhitespaceRegex = regexp.MustCompile(` *\n *`)
var repeatedNewlineRegex = regexp.MustCompile(`\n{3,}`)

func CleanHTMLSummary(s string) string {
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

func TrimmedPointer(value *string) *string {
	return CleanedPointer(value, strings.TrimSpace)
}

func CleanedPointer(value *string, clean func(string) string) *string {
	if value == nil {
		return nil
	}
	return lo.EmptyableToPtr(clean(*value))
}
