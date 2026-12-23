// Tracks pending sync paths and remote changes across restarts.

package history

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"slices"
)

const (
	pendingSyncName         = ".pending-sync.json"
	pendingRemoteChangeName = ".pending-remote-change.json"
)

// MarkPendingSync persists a recovery path so the watcher can preserve the Box
// copy before its next bisync, including when the tray is currently stopped.
func MarkPendingSync(root, relativePath string) error {
	return NewStore(root, "").MarkPendingSync(relativePath)
}

func (s Store) MarkPendingSync(relativePath string) error {
	return s.markPendingPath(pendingSyncName, relativePath)
}

// MarkPendingRemoteChange persists a Box-originated change so the watcher can
// preserve the local file that a later bisync may replace.
func MarkPendingRemoteChange(root, relativePath string) error {
	return NewStore(root, "").MarkPendingRemoteChange(relativePath)
}

func (s Store) MarkPendingRemoteChange(relativePath string) error {
	if err := s.ValidateRelativePath(relativePath); err != nil {
		return err
	}
	return withPendingStateLock(s.root, func() error {
		historyRoot, err := s.ensureHistoryParent(".")
		if err != nil {
			return err
		}
		changes, err := readPendingRemoteChanges(historyRoot)
		if err != nil {
			return err
		}
		if changes[relativePath] == ^uint64(0) {
			return fmt.Errorf("pending Box change generation overflow for %q", relativePath)
		}
		changes[relativePath]++
		return writePendingRemoteChanges(historyRoot, changes)
	})
}

func (s Store) markPendingPath(name, relativePath string) error {
	if err := s.ValidateRelativePath(relativePath); err != nil {
		return err
	}
	return withPendingStateLock(s.root, func() error {
		historyRoot, err := s.ensureHistoryParent(".")
		if err != nil {
			return err
		}
		paths, err := readPendingPaths(historyRoot, name)
		if err != nil {
			return err
		}
		paths[relativePath] = struct{}{}
		return writePendingPaths(historyRoot, name, paths)
	})
}

// PendingSyncPaths returns recovery paths that still need their remote source
// captured before the next bisync.
func PendingSyncPaths(root string) ([]string, error) {
	return NewStore(root, "").PendingSyncPaths()
}

func (s Store) PendingSyncPaths() ([]string, error) {
	return s.pendingPaths(pendingSyncName)
}

// PendingRemoteChangePaths returns Box-originated paths that still need their
// local source captured before the next bisync.
func PendingRemoteChangePaths(root string) ([]string, error) {
	return NewStore(root, "").PendingRemoteChangePaths()
}

func (s Store) PendingRemoteChangePaths() ([]string, error) {
	changes, err := s.PendingRemoteChanges()
	if err != nil {
		return nil, err
	}
	return slices.Sorted(func(yield func(string) bool) {
		for path := range changes {
			if !yield(path) {
				return
			}
		}
	}), nil
}

// PendingRemoteChanges returns Box-originated paths and their durable marker
// generations. A generation lets a successful sync acknowledge only the exact
// notifications it captured, even if the same path changes again meanwhile.
func PendingRemoteChanges(root string) (map[string]uint64, error) {
	return NewStore(root, "").PendingRemoteChanges()
}

func (s Store) PendingRemoteChanges() (map[string]uint64, error) {
	var result map[string]uint64
	err := withPendingStateLock(s.root, func() error {
		historyRoot, err := s.DirectoryPath()
		if err != nil {
			return err
		}
		info, err := os.Lstat(historyRoot)
		if errors.Is(err, os.ErrNotExist) {
			result = make(map[string]uint64)
			return nil
		}
		if err != nil {
			return err
		}
		if info.Mode()&os.ModeSymlink != 0 || !info.IsDir() {
			return fmt.Errorf("history root is not a real directory")
		}
		result, err = readPendingRemoteChanges(historyRoot)
		return err
	})
	return result, err
}

func (s Store) pendingPaths(name string) ([]string, error) {
	var result []string
	err := withPendingStateLock(s.root, func() error {
		historyRoot, err := s.DirectoryPath()
		if err != nil {
			return err
		}
		info, err := os.Lstat(historyRoot)
		if errors.Is(err, os.ErrNotExist) {
			return nil
		}
		if err != nil {
			return err
		}
		if info.Mode()&os.ModeSymlink != 0 || !info.IsDir() {
			return fmt.Errorf("history root is not a real directory")
		}
		paths, err := readPendingPaths(historyRoot, name)
		if err != nil {
			return err
		}
		result = slices.Sorted(func(yield func(string) bool) {
			for path := range paths {
				if !yield(path) {
					return
				}
			}
		})
		return nil
	})
	return result, err
}

// AcknowledgePendingSync removes only recovery paths captured before a
// successful bisync.
func AcknowledgePendingSync(root string, acknowledged []string) error {
	return NewStore(root, "").AcknowledgePendingSync(acknowledged)
}

func (s Store) AcknowledgePendingSync(acknowledged []string) error {
	return s.acknowledgePendingPaths(pendingSyncName, acknowledged)
}

// AcknowledgePendingRemoteChanges removes only change paths captured before a
// successful bisync.
func AcknowledgePendingRemoteChanges(root string, acknowledged map[string]uint64) error {
	return NewStore(root, "").AcknowledgePendingRemoteChanges(acknowledged)
}

func (s Store) AcknowledgePendingRemoteChanges(acknowledged map[string]uint64) error {
	if len(acknowledged) == 0 {
		return nil
	}
	return withPendingStateLock(s.root, func() error {
		historyRoot, err := s.ensureHistoryParent(".")
		if err != nil {
			return err
		}
		changes, err := readPendingRemoteChanges(historyRoot)
		if err != nil {
			return err
		}
		for path, generation := range acknowledged {
			if changes[path] == generation {
				delete(changes, path)
			}
		}
		if len(changes) == 0 {
			path := filepath.Join(historyRoot, pendingRemoteChangeName)
			if err := os.Remove(path); err != nil && !errors.Is(err, os.ErrNotExist) {
				return err
			}
			return syncDirectory(historyRoot)
		}
		return writePendingRemoteChanges(historyRoot, changes)
	})
}

func (s Store) acknowledgePendingPaths(name string, acknowledged []string) error {
	if len(acknowledged) == 0 {
		return nil
	}
	return withPendingStateLock(s.root, func() error {
		historyRoot, err := s.ensureHistoryParent(".")
		if err != nil {
			return err
		}
		paths, err := readPendingPaths(historyRoot, name)
		if err != nil {
			return err
		}
		for _, path := range acknowledged {
			delete(paths, path)
		}
		if len(paths) == 0 {
			path := filepath.Join(historyRoot, name)
			if err := os.Remove(path); err != nil && !errors.Is(err, os.ErrNotExist) {
				return err
			}
			return syncDirectory(historyRoot)
		}
		return writePendingPaths(historyRoot, name, paths)
	})
}

func withPendingStateLock(root string, operation func() error) error {
	release, err := lockPendingState(root)
	if err != nil {
		return fmt.Errorf("lock pending history state: %w", err)
	}
	defer release()
	return operation()
}

func readPendingPaths(historyRoot, name string) (map[string]struct{}, error) {
	path := filepath.Join(historyRoot, name)
	info, err := os.Lstat(path)
	if errors.Is(err, os.ErrNotExist) {
		return make(map[string]struct{}), nil
	}
	if err != nil {
		return nil, err
	}
	if !info.Mode().IsRegular() {
		return nil, fmt.Errorf("pending history marker %s is not a regular file", name)
	}
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	var names []string
	if err := json.Unmarshal(data, &names); err != nil {
		return nil, fmt.Errorf("decode pending history marker %s: %w", name, err)
	}
	paths := make(map[string]struct{}, len(names))
	for _, path := range names {
		if err := ValidateRelativePath(path); err != nil {
			return nil, fmt.Errorf("invalid path in pending history marker %s: %w", name, err)
		}
		paths[path] = struct{}{}
	}
	return paths, nil
}

func readPendingRemoteChanges(historyRoot string) (map[string]uint64, error) {
	path := filepath.Join(historyRoot, pendingRemoteChangeName)
	info, err := os.Lstat(path)
	if errors.Is(err, os.ErrNotExist) {
		return make(map[string]uint64), nil
	}
	if err != nil {
		return nil, err
	}
	if !info.Mode().IsRegular() {
		return nil, fmt.Errorf("pending history marker %s is not a regular file", pendingRemoteChangeName)
	}
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	var changes map[string]uint64
	if err := json.Unmarshal(data, &changes); err != nil || changes == nil {
		// Older releases stored this marker as a path array. Treat each legacy
		// path as generation 1 and rewrite it in the new format on the next mark.
		var paths []string
		if legacyErr := json.Unmarshal(data, &paths); legacyErr != nil || paths == nil {
			if err != nil {
				return nil, fmt.Errorf("decode pending history marker %s: %w", pendingRemoteChangeName, err)
			}
			return nil, fmt.Errorf("decode pending history marker %s: expected an object or legacy path array", pendingRemoteChangeName)
		}
		changes = make(map[string]uint64, len(paths))
		for _, path := range paths {
			changes[path] = 1
		}
	}
	for path, generation := range changes {
		if err := ValidateRelativePath(path); err != nil {
			return nil, fmt.Errorf("invalid path in pending history marker %s: %w", pendingRemoteChangeName, err)
		}
		if generation == 0 {
			return nil, fmt.Errorf("invalid generation for path %q in pending history marker %s", path, pendingRemoteChangeName)
		}
	}
	return changes, nil
}

func writePendingPaths(historyRoot, name string, paths map[string]struct{}) error {
	names := make([]string, 0, len(paths))
	for path := range paths {
		names = append(names, path)
	}
	slices.Sort(names)
	data, err := json.Marshal(names)
	if err != nil {
		return err
	}
	return writePendingMarker(historyRoot, name, data)
}

func writePendingRemoteChanges(historyRoot string, changes map[string]uint64) error {
	data, err := json.Marshal(changes)
	if err != nil {
		return err
	}
	return writePendingMarker(historyRoot, pendingRemoteChangeName, data)
}

func writePendingMarker(historyRoot, name string, data []byte) error {
	file, err := os.CreateTemp(historyRoot, ".pending-history-tmp-")
	if err != nil {
		return err
	}
	tempPath := file.Name()
	defer func() { _ = os.Remove(tempPath) }()
	if _, err := file.Write(data); err != nil {
		_ = file.Close()
		return err
	}
	if err := file.Sync(); err != nil {
		_ = file.Close()
		return err
	}
	if err := file.Close(); err != nil {
		return err
	}
	if err := os.Rename(tempPath, filepath.Join(historyRoot, name)); err != nil {
		return err
	}
	return syncDirectory(historyRoot)
}
