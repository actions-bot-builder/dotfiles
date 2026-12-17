// Scans the marked media folders and the books directory into this host's availability snapshot.

package watchlist

import (
	"context"
	"encoding/json/v2"
	"errors"
	"fmt"
	"io/fs"
	"log/slog"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

const LocalAvailabilityExportInterval = 24 * time.Hour

const (
	markedFoldersFilename    = "marked_folders.json"
	incompleteDownloadSuffix = ".!qb"
)

// DATA CONTRACT: fields are additive-only for older daemons reading synced snapshots.
type LocalShowAvailability struct {
	ID        string    `json:"id"`
	Title     string    `json:"title"`
	Type      MediaType `json:"type,omitempty"`
	LocalPath string    `json:"local_path,omitempty"`
}

// LocalAvailabilitySnapshot is the cached per-host inventory, written to
// <baseDir>/availability/<hostname>.json so peers can advertise
// "Available at <hostname>".
type LocalAvailabilitySnapshot struct {
	Hostname   string                  `json:"hostname"`
	ExportedAt time.Time               `json:"exported_at"`
	Shows      []LocalShowAvailability `json:"shows"`
}

var localAvailabilityMu watchlistMutex

func GetAvailabilityDir(baseDir string) string {
	if strings.TrimSpace(baseDir) == "" {
		baseDir = getBaseDir()
	}
	return filepath.Join(baseDir, "availability")
}

func GetAvailabilityFilePath(baseDir, hostname string) string {
	return filepath.Join(GetAvailabilityDir(baseDir), hostname+".json")
}

func ShouldExportLocalAvailability(baseDir, hostname string, now time.Time) bool {
	path := GetAvailabilityFilePath(baseDir, hostname)
	info, err := os.Stat(path)
	if err != nil {
		return true
	}
	var exportedAt time.Time
	if data, err := os.ReadFile(path); err == nil {
		var snapshot LocalAvailabilitySnapshot
		if err := json.Unmarshal(data, &snapshot); err == nil && !snapshot.ExportedAt.IsZero() {
			exportedAt = snapshot.ExportedAt
		}
	}
	if exportedAt.IsZero() {
		exportedAt = info.ModTime()
	}
	// The last attempt lives in the per-machine cache: a no-op export leaves the
	// snapshot's exported_at alone, so it cannot be the throttle clock.
	if stamp, ok := GetAvailabilityExported(hostname); ok && stamp.After(exportedAt) {
		exportedAt = stamp
	}
	return now.Sub(exportedAt) >= LocalAvailabilityExportInterval
}

// ExportLocalAvailability records items with local media on this host. Returns
// false (no-op) when the last snapshot is younger than the export interval and
// force is unset.
func ExportLocalAvailability(ctx context.Context, baseDir, hostname string, force bool) (bool, error) {
	localAvailabilityMu.Lock()
	defer localAvailabilityMu.Unlock()

	if strings.TrimSpace(baseDir) == "" {
		baseDir = getBaseDir()
	}
	hostname = strings.TrimSpace(hostname)
	if hostname == "" {
		h, err := os.Hostname()
		if err != nil {
			return false, fmt.Errorf("resolve hostname: %w", err)
		}
		hostname = h
	}
	now := time.Now().UTC()

	if !force && !ShouldExportLocalAvailability(baseDir, hostname, now) {
		return false, nil
	}

	shows, err := collectLocalAvailability(ctx, baseDir)
	if err != nil {
		return false, err
	}

	targetPath := GetAvailabilityFilePath(baseDir, hostname)
	// Before the comparison below: a scan that no longer sees rows this host
	// published from a folder that is not mounted must not look like a library
	// that shrank.
	if err := refuseLostLibraries(targetPath, baseDir, shows); err != nil {
		return false, err
	}
	snapshot := LocalAvailabilitySnapshot{Hostname: hostname, ExportedAt: now, Shows: shows}
	if !availabilitySnapshotEqual(targetPath, snapshot) {
		data, err := encodeAvailabilitySnapshot(snapshot)
		if err != nil {
			return false, fmt.Errorf("encode local availability snapshot: %w", err)
		}

		if err := os.MkdirAll(GetAvailabilityDir(baseDir), 0o750); err != nil {
			return false, fmt.Errorf("create availability directory: %w", err)
		}
		if err := omnitray.WriteFileAtomic(targetPath, data, 0644); err != nil {
			return false, fmt.Errorf("write local availability snapshot: %w", err)
		}
	}
	RecordAvailabilityExported(hostname, now)

	slog.Debug("Exported locally available media snapshot", "hostname", hostname, "count", len(shows))
	return true, nil
}

func encodeAvailabilitySnapshot(snapshot LocalAvailabilitySnapshot) ([]byte, error) {
	encoded, err := marshalIndent(snapshot, json.Deterministic(true))
	if err != nil {
		return nil, err
	}
	return append(encoded, '\n'), nil
}

// availabilitySnapshotEqual reports whether the snapshot on disk already carries
// exactly the shows this export would write. exported_at is deliberately not
// compared: moving it alone must not rewrite the shared file.
func availabilitySnapshotEqual(path string, next LocalAvailabilitySnapshot) bool {
	current, ok := readAvailabilitySnapshot(path)
	if !ok {
		return false
	}
	return current.Hostname == next.Hostname && slices.Equal(current.Shows, next.Shows)
}

func readAvailabilitySnapshot(path string) (LocalAvailabilitySnapshot, bool) {
	data, err := os.ReadFile(path)
	if err != nil {
		return LocalAvailabilitySnapshot{}, false
	}
	var snapshot LocalAvailabilitySnapshot
	if err := json.Unmarshal(data, &snapshot); err != nil {
		return LocalAvailabilitySnapshot{}, false
	}
	return snapshot, true
}

// availabilityRoots lists every folder an export scans: the marked ones and the
// books directory.
func availabilityRoots(baseDir string) []string {
	roots := loadMarkedFolderPaths(baseDir)
	if booksDir := loadBooksDirectory(baseDir); booksDir != "" {
		roots = append(roots, booksDir)
	}
	return roots
}

// refuseLostLibraries fails the export when this host published rows from a root
// that is missing right now. The roots can be shared through a user-configured
// repository, so a folder that never existed here is normal and is skipped; one that did, and is
// gone after publishing rows, is an unmounted drive, not a library that emptied.
// Rows for files deleted inside a mounted root stay exportable.
func refuseLostLibraries(snapshotPath, baseDir string, shows []LocalShowAvailability) error {
	previous, ok := readAvailabilitySnapshot(snapshotPath)
	if !ok || len(previous.Shows) == 0 {
		return nil
	}
	published := make(map[string]int, len(previous.Shows))
	for _, show := range previous.Shows {
		published[show.LocalPath]++
	}
	stillFound := make(map[string]struct{}, len(shows))
	for _, show := range shows {
		stillFound[show.LocalPath] = struct{}{}
	}
	for _, root := range availabilityRoots(baseDir) {
		if _, err := os.Stat(root); !errors.Is(err, fs.ErrNotExist) {
			continue
		}
		lost := 0
		for localPath := range published {
			if !pathWithin(root, localPath) {
				continue
			}
			if _, found := stillFound[localPath]; !found {
				lost++
			}
		}
		if lost > 0 {
			return fmt.Errorf("marked media folder %q is not available: %d published item(s) would disappear from this host snapshot", root, lost)
		}
	}
	return nil
}

func isReadingType(t MediaType) bool {
	return t == MediaTypeBook || t == MediaTypeManga || t == MediaTypeNovel
}

// collectLocalAvailability matches items against local media. Results are
// sorted by id so snapshots stay stable.
func collectLocalAvailability(ctx context.Context, baseDir string) ([]LocalShowAvailability, error) {
	if err := ctx.Err(); err != nil {
		return nil, err
	}
	// The marked folders and the books directory can be shared through a
	// user-configured repository, so a path from another machine is normal here:
	// only a root that exists but cannot be listed is a fault. A root that is
	// gone after this host published rows from it is caught in
	// refuseLostLibraries.
	mediaRoots := loadMarkedFolderPaths(baseDir)
	booksDir := loadBooksDirectory(baseDir)
	mediaIndex := make([]indexedMediaDir, 0, len(mediaRoots))
	for _, root := range mediaRoots {
		// indexMediaDir swallows a listing error for a subdirectory, where a
		// racing delete is normal.
		if _, err := os.ReadDir(root); err != nil {
			if errors.Is(err, fs.ErrNotExist) {
				continue
			}
			return nil, fmt.Errorf("read marked media folder %q: %w", root, err)
		}
		indexed, err := indexMediaDir(ctx, root, 0)
		if err != nil {
			return nil, err
		}
		if indexed.containsMedia {
			mediaIndex = append(mediaIndex, indexed)
		}
	}
	if booksDir != "" {
		if _, err := os.ReadDir(booksDir); err != nil {
			if !errors.Is(err, fs.ErrNotExist) {
				return nil, fmt.Errorf("read books directory %q: %w", booksDir, err)
			}
			booksDir = ""
		}
	}
	bookFiles, err := prepareBookFilesWithContext(ctx, booksDir)
	if err != nil {
		return nil, err
	}

	var shows []LocalShowAvailability
	// Availability matching only needs identity and title metadata. Avoid cloning
	// notes, synopsis, genres, and other user-facing fields for this filesystem scan.
	for _, item := range LoadItemsMetadata() {
		if err := ctx.Err(); err != nil {
			return nil, err
		}
		var localPath string
		if isReadingType(item.Type) {
			creator := ""
			if item.Creator != nil {
				creator = *item.Creator
			}
			localPath = findMatchingBook(prepareBookTitle(item.Title, creator), bookFiles)
		} else if item.Type == MediaTypeMovie {
			localPath = findMatchingMovie(item.Title, mediaIndex)
		} else {
			localPath = findMatchingMedia(item.Title, mediaIndex)
		}
		if localPath == "" {
			continue
		}
		shows = append(shows, LocalShowAvailability{
			ID:        item.ID,
			Title:     item.Title,
			Type:      item.Type,
			LocalPath: localPath,
		})
	}

	slices.SortFunc(shows, func(a, b LocalShowAvailability) int {
		return strings.Compare(a.ID, b.ID)
	})
	return shows, nil
}

// loadMarkedFolderPaths returns the folders the user marked, whether or not they
// can be listed right now. A caller that treats a missing one as "no library"
// must use this, not loadMarkedFolders, which filters them out.
func loadMarkedFolderPaths(baseDir string) []string {
	data, err := os.ReadFile(filepath.Join(baseDir, markedFoldersFilename))
	if err != nil {
		return nil
	}
	var folders []string
	if err := json.Unmarshal(data, &folders); err != nil {
		return nil
	}
	var cleaned []string
	for _, folder := range folders {
		folder = expandHome(strings.TrimSpace(folder))
		if folder == "" {
			continue
		}
		clean := filepath.Clean(folder)
		if !slices.Contains(cleaned, clean) {
			cleaned = append(cleaned, clean)
		}
	}
	return cleaned
}

func loadMarkedFolders(baseDir string) []string {
	var present []string
	for _, clean := range loadMarkedFolderPaths(baseDir) {
		if info, err := os.Stat(clean); err == nil && info.IsDir() {
			present = append(present, clean)
		}
	}
	return present
}

// loadBooksDirectory resolves the books directory from env, config.json, or the
// OneDrive default.
func loadBooksDirectory(baseDir string) string {
	if env := strings.TrimSpace(os.Getenv("MYMEDIA_BOOKS_DIR")); env != "" {
		return filepath.Clean(expandHome(env))
	}
	cfg, _ := readMymediaConfigIfPresent(baseDir)
	if booksDir := strings.TrimSpace(cfg.BooksDirectory); booksDir != "" {
		return filepath.Clean(expandHome(booksDir))
	}
	if home := os.Getenv("HOME"); home != "" {
		return filepath.Join(home, "OneDrive", "Books")
	}
	return ""
}

func expandHome(path string) string {
	home := os.Getenv("HOME")
	if path == "" || home == "" {
		return path
	}
	if path == "~" {
		return home
	}
	if strings.HasPrefix(path, "~/") {
		return filepath.Join(home, path[2:])
	}
	return path
}

func isMediaFileName(name string) bool {
	lower := strings.ToLower(name)
	lower = strings.TrimSuffix(lower, incompleteDownloadSuffix)
	_, ok := mediaExtensions[filepath.Ext(lower)]
	return ok
}

func isBookFileName(name string) bool {
	_, ok := bookExtensions[filepath.Ext(strings.ToLower(name))]
	return ok
}
