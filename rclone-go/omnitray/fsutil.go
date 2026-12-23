// Atomic file, JSON and durable write helpers.

package omnitray

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"time"
)

// WriteFileAtomic: same-dir temp file, fsync, rename over path, and directory fsync.
func WriteFileAtomic(path string, data []byte, perm os.FileMode) error {
	dir := filepath.Dir(path)
	if err := os.MkdirAll(dir, 0o750); err != nil {
		return fmt.Errorf("WriteFileAtomic mkdir %s: %w", dir, err)
	}
	tmp, err := os.CreateTemp(dir, filepath.Base(path)+".*.tmp")
	if err != nil {
		return fmt.Errorf("WriteFileAtomic create temp: %w", err)
	}
	tmpPath := tmp.Name()
	cleanup := func() {
		_ = os.Remove(tmpPath)
	}

	if _, err := tmp.Write(data); err != nil {
		_ = tmp.Close()
		cleanup()
		return fmt.Errorf("WriteFileAtomic write temp: %w", err)
	}
	if err := tmp.Chmod(perm); err != nil {
		_ = tmp.Close()
		cleanup()
		return fmt.Errorf("WriteFileAtomic chmod temp: %w", err)
	}
	if err := tmp.Sync(); err != nil {
		_ = tmp.Close()
		cleanup()
		return fmt.Errorf("WriteFileAtomic sync temp: %w", err)
	}
	if err := tmp.Close(); err != nil {
		cleanup()
		return fmt.Errorf("WriteFileAtomic close temp: %w", err)
	}
	if err := os.Rename(tmpPath, path); err != nil {
		cleanup()
		return fmt.Errorf("WriteFileAtomic rename: %w", err)
	}
	if err := SyncDir(dir); err != nil {
		return fmt.Errorf("WriteFileAtomic sync directory after publishing %s: %w", path, err)
	}
	return nil
}

func WriteJSONFile(path string, v any, perm os.FileMode) error {
	data, err := json.MarshalIndent(v, "", "  ")
	if err != nil {
		return fmt.Errorf("marshal JSON: %w", err)
	}
	return WriteFileAtomic(path, data, perm)
}

func ReadJSONFile(path string, out any) error {
	data, err := os.ReadFile(path)
	if err != nil {
		return err
	}
	if err := json.Unmarshal(data, out); err != nil {
		return fmt.Errorf("decode JSON %s: %w", path, err)
	}
	return nil
}

func WriteFileDurable(path string, data []byte, perm os.FileMode) error {
	file, err := os.OpenFile(path, os.O_CREATE|os.O_TRUNC|os.O_WRONLY, perm)
	if err != nil {
		return err
	}
	if _, err := file.Write(data); err != nil {
		_ = file.Close()
		return err
	}
	if err := file.Sync(); err != nil {
		_ = file.Close()
		return err
	}
	return file.Close()
}

// WriteFileExclusive writes only if path does not exist yet, then fsyncs.
// os.ErrExist-wrapping errors are returned unchanged so callers can retry with
// another name.
func WriteFileExclusive(path string, data []byte, perm os.FileMode) error {
	file, err := os.OpenFile(path, os.O_WRONLY|os.O_CREATE|os.O_EXCL, perm)
	if err != nil {
		return err
	}
	if _, err := file.Write(data); err != nil {
		_ = file.Close()
		_ = os.Remove(path)
		return err
	}
	if err := file.Sync(); err != nil {
		_ = file.Close()
		_ = os.Remove(path)
		return err
	}
	if err := file.Close(); err != nil {
		_ = os.Remove(path)
		return err
	}
	return nil
}

func SyncDir(dir string) error {
	handle, err := os.Open(dir)
	if err != nil {
		return fmt.Errorf("open directory %s for sync: %w", dir, err)
	}
	if err := handle.Sync(); err != nil {
		_ = handle.Close()
		return fmt.Errorf("sync directory %s: %w", dir, err)
	}
	if err := handle.Close(); err != nil {
		return fmt.Errorf("close directory %s: %w", dir, err)
	}
	return nil
}

// UniquePath returns a non-existing path in dir from base+extension,
// appending -1, -2, ... on collisions.
func UniquePath(dir, base, extension string) (string, error) {
	for suffix := 0; suffix < 1000; suffix++ {
		name := base + extension
		if suffix > 0 {
			name = fmt.Sprintf("%s-%d%s", base, suffix, extension)
		}
		candidate := filepath.Join(dir, name)
		if _, err := os.Stat(candidate); errors.Is(err, os.ErrNotExist) {
			return candidate, nil
		} else if err != nil {
			return "", err
		}
	}
	return "", fmt.Errorf("cannot allocate a unique file path in %s", dir)
}

// QuarantineFile renames src into destDir under a collision-free
// <prefix>-<UTC timestamp>-<pid> name and syncs both directories.
func QuarantineFile(src, destDir, prefix, extension string) (string, error) {
	if err := os.MkdirAll(destDir, 0o750); err != nil {
		return "", err
	}
	stamp := time.Now().UTC().Format("20060102T150405.000000000")
	dest, err := UniquePath(destDir, fmt.Sprintf("%s-%s-%d", prefix, stamp, os.Getpid()), extension)
	if err != nil {
		return "", err
	}
	if err := os.Rename(src, dest); err != nil {
		return "", err
	}
	_ = SyncDir(destDir)
	_ = SyncDir(filepath.Dir(src))
	return dest, nil
}
