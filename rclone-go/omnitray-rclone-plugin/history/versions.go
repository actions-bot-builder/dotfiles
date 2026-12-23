// Archived version metadata for one tracked file.

package history

import (
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"time"
)

type Version struct {
	Path  string
	Epoch int64
	Time  time.Time
	Size  int64
}

// ListVersions reads one mirrored history directory and sorts newest first.
func ListVersions(root, relativePath string) ([]Version, error) {
	return NewStore(root, "").ListVersions(relativePath)
}

func (s Store) ListVersions(relativePath string) ([]Version, error) {
	if err := s.ValidateRelativePath(relativePath); err != nil {
		return nil, err
	}
	historyRoot, err := s.DirectoryPath()
	if err != nil {
		return nil, err
	}
	historyDir := filepath.Join(historyRoot, filepath.Dir(relativePath))
	if err := validateNoSymlinkPath(historyRoot, filepath.Dir(relativePath)); err != nil {
		return nil, err
	}
	entries, err := os.ReadDir(historyDir)
	if os.IsNotExist(err) {
		return nil, nil
	}
	if err != nil {
		return nil, err
	}
	versions := make([]Version, 0, len(entries))
	for _, entry := range entries {
		original, timestamp, ok := ParseArchiveName(entry.Name())
		if !ok || original != filepath.Base(relativePath) || !entry.Type().IsRegular() {
			continue
		}
		info, err := entry.Info()
		if err != nil {
			return nil, err
		}
		if !info.Mode().IsRegular() {
			continue
		}
		versions = append(versions, Version{
			Path:  filepath.Join(historyDir, entry.Name()),
			Epoch: timestamp.UnixNano(),
			Time:  timestamp,
			Size:  info.Size(),
		})
	}
	sort.Slice(versions, func(i, j int) bool { return versions[i].Epoch > versions[j].Epoch })
	return versions, nil
}

func validateNoSymlinkPath(base, relative string) error {
	info, err := os.Lstat(base)
	if os.IsNotExist(err) {
		return nil
	}
	if err != nil {
		return err
	}
	if info.Mode()&os.ModeSymlink != 0 || !info.IsDir() {
		return fmt.Errorf("history path is not a real directory")
	}
	current := base
	for _, part := range splitRelative(relative) {
		if part == "." {
			continue
		}
		current = filepath.Join(current, part)
		info, err := os.Lstat(current)
		if os.IsNotExist(err) {
			return nil
		}
		if err != nil {
			return err
		}
		if info.Mode()&os.ModeSymlink != 0 || !info.IsDir() {
			return fmt.Errorf("history path contains a symlink or non-directory")
		}
	}
	return nil
}
