// Prunes expired history archives and empty directories.

package history

import (
	"io/fs"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"time"
)

// Prune removes recognized archive files at or beyond their retention cutoff.
func Prune(root string, retention time.Duration, now time.Time) (int, error) {
	return NewStore(root, "").Prune(retention, now)
}

func (s Store) Prune(retention time.Duration, now time.Time) (int, error) {
	if retention <= 0 {
		return 0, nil
	}
	historyRoot, err := s.DirectoryPath()
	if err != nil {
		return 0, err
	}
	rootInfo, err := os.Lstat(historyRoot)
	if os.IsNotExist(err) {
		return 0, nil
	}
	if err != nil {
		return 0, err
	}
	if rootInfo.Mode()&os.ModeSymlink != 0 || !rootInfo.IsDir() {
		return 0, nil
	}
	cutoff := now.Add(-retention).UnixNano()
	removed := 0
	err = filepath.WalkDir(historyRoot, func(path string, entry fs.DirEntry, walkErr error) error {
		if walkErr != nil {
			return walkErr
		}
		if path == historyRoot {
			return nil
		}
		if entry.Type()&os.ModeSymlink != 0 {
			if entry.IsDir() {
				return filepath.SkipDir
			}
			return nil
		}
		if entry.IsDir() {
			relative, err := filepath.Rel(historyRoot, path)
			if err != nil {
				return err
			}
			if relative == ".staging" || strings.HasPrefix(relative, ".staging"+string(filepath.Separator)) {
				return filepath.SkipDir
			}
			return nil
		}
		original, timestamp, ok := ParseArchiveName(entry.Name())
		if !ok || original == "" {
			return nil
		}
		if timestamp.UnixNano() > cutoff {
			return nil
		}
		// path comes from a validated archive directory walk and a parsed archive
		// name, so the TOCTOU window the rule describes is bounded to that root.
		if err := os.Remove(path); err != nil { // #nosec G122 -- archival prune of its own directory
			return err
		}
		removed++
		return nil
	})
	if err != nil {
		return removed, err
	}
	if err := removeEmptyHistoryDirs(historyRoot); err != nil {
		return removed, err
	}
	return removed, nil
}

func removeEmptyHistoryDirs(root string) error {
	var directories []string
	if err := filepath.WalkDir(root, func(path string, entry fs.DirEntry, err error) error {
		if err != nil {
			return err
		}
		if path != root && entry.IsDir() && entry.Type()&os.ModeSymlink == 0 {
			relative, err := filepath.Rel(root, path)
			if err != nil {
				return err
			}
			if relative == stagingDirectory || strings.HasPrefix(relative, stagingDirectory+string(filepath.Separator)) {
				return filepath.SkipDir
			}
			directories = append(directories, path)
		}
		return nil
	}); err != nil {
		return err
	}
	sort.Slice(directories, func(i, j int) bool {
		return len(directories[i]) > len(directories[j])
	})
	for _, directory := range directories {
		if err := os.Remove(directory); err != nil && !os.IsNotExist(err) && !os.IsExist(err) {
			return err
		}
	}
	return nil
}
