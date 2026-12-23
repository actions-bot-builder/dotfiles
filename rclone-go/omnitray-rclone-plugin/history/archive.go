// Archives tracked file versions before remote overwrites.

package history

import (
	"crypto/sha256"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
	"time"
)

// Archive copies a regular file into history without replacing an existing entry.
func Archive(root, relativePath string) (string, error) {
	return NewStore(root, "").Archive(relativePath)
}

func (s Store) Archive(relativePath string) (string, error) {
	if err := s.ValidateRelativePath(relativePath); err != nil {
		return "", err
	}
	live, err := secureRegularPath(s.root, relativePath)
	if err != nil {
		return "", err
	}
	historyRoot, err := s.ensureHistoryParent(filepath.Dir(relativePath))
	if err != nil {
		return "", err
	}
	return archiveSource(historyRoot, relativePath, live)
}

func archiveSource(historyRoot, relativePath, sourcePath string) (string, error) {
	info, err := os.Lstat(sourcePath)
	if err != nil {
		return "", err
	}
	if !info.Mode().IsRegular() {
		return "", fmt.Errorf("history supports regular files only")
	}
	epoch, err := nextArchiveEpoch(historyRoot, relativePath)
	if err != nil {
		return "", err
	}
	for {
		destination, err := ArchivePath(historyRoot, relativePath, epoch)
		if err != nil {
			return "", err
		}
		if _, err := os.Lstat(destination); err == nil {
			epoch++
			continue
		} else if !errors.Is(err, os.ErrNotExist) {
			return "", err
		}
		if err := copyPublish(sourcePath, destination, info.Mode().Perm(), true); errors.Is(err, os.ErrExist) {
			epoch++
			continue
		} else if err != nil {
			return "", err
		}
		return destination, nil
	}
}

func nextArchiveEpoch(historyRoot, relativePath string) (int64, error) {
	epoch := time.Now().UnixNano()
	if epoch <= 0 {
		return 0, fmt.Errorf("system clock is outside the supported history timestamp range")
	}
	parent := filepath.Join(historyRoot, filepath.Dir(relativePath))
	entries, err := os.ReadDir(parent)
	if err != nil {
		return 0, err
	}
	name := filepath.Base(relativePath)
	for _, entry := range entries {
		original, timestamp, ok := ParseArchiveName(entry.Name())
		if !ok || original != name {
			continue
		}
		last := timestamp.UnixNano()
		if last == int64(^uint64(0)>>1) {
			return 0, fmt.Errorf("history timestamp range is exhausted for %q", relativePath)
		}
		if last >= epoch {
			epoch = last + 1
		}
	}
	return epoch, nil
}

func ensureDirectory(path string) error {
	err := os.Mkdir(path, 0o700)
	if err != nil && !errors.Is(err, os.ErrExist) {
		return err
	}
	info, err := os.Lstat(path)
	if err != nil {
		return err
	}
	if info.Mode()&os.ModeSymlink != 0 || !info.IsDir() {
		return fmt.Errorf("history directory path contains a non-directory or symbolic link")
	}
	return nil
}

func copyPublish(source, destination string, mode os.FileMode, noReplace bool) error {
	if err := os.MkdirAll(filepath.Dir(destination), 0o700); err != nil {
		return err
	}
	input, err := os.Open(source)
	if err != nil {
		return err
	}
	defer func() { _ = input.Close() }()
	before, err := input.Stat()
	if err != nil {
		return err
	}
	temporary, err := os.CreateTemp(filepath.Dir(destination), ".history-tmp-")
	if err != nil {
		return err
	}
	temporaryPath := temporary.Name()
	defer func() { _ = os.Remove(temporaryPath) }()
	if _, err := io.Copy(temporary, input); err != nil {
		_ = temporary.Close()
		return err
	}
	after, err := input.Stat()
	if err != nil {
		_ = temporary.Close()
		return err
	}
	if !sameFileState(before, after) {
		_ = temporary.Close()
		return fmt.Errorf("source changed while copying")
	}
	if err := temporary.Chmod(mode); err != nil {
		_ = temporary.Close()
		return err
	}
	if err := temporary.Sync(); err != nil {
		_ = temporary.Close()
		return err
	}
	if err := temporary.Close(); err != nil {
		return err
	}
	if noReplace {
		if err := os.Link(temporaryPath, destination); err != nil {
			return err
		}
		if err := os.Remove(temporaryPath); err != nil {
			return err
		}
	} else if err := os.Rename(temporaryPath, destination); err != nil {
		return err
	}
	return syncDirectory(filepath.Dir(destination))
}

func sameFileState(a, b os.FileInfo) bool {
	return os.SameFile(a, b) && a.Size() == b.Size() && a.ModTime().Equal(b.ModTime())
}

func syncDirectory(path string) error {
	directory, err := os.Open(path)
	if err != nil {
		return err
	}
	if err := directory.Sync(); err != nil {
		_ = directory.Close()
		return err
	}
	return directory.Close()
}

func fileHash(path string) ([32]byte, error) {
	file, err := os.Open(path)
	if err != nil {
		return [32]byte{}, err
	}
	defer func() { _ = file.Close() }()
	return hashReader(file)
}

func hashReader(reader io.Reader) ([32]byte, error) {
	var digest [32]byte
	hasher := sha256.New()
	if _, err := io.Copy(hasher, reader); err != nil {
		return digest, err
	}
	copy(digest[:], hasher.Sum(nil))
	return digest, nil
}

func secureRegularPath(root, relative string) (string, error) {
	if err := ValidateRelativePath(relative); err != nil {
		return "", err
	}
	canonicalRoot, err := filepath.EvalSymlinks(root)
	if err != nil {
		return "", err
	}
	current := canonicalRoot
	parts := splitRelative(relative)
	for index, part := range parts {
		current = filepath.Join(current, part)
		info, err := os.Lstat(current)
		if err != nil {
			return "", err
		}
		if info.Mode()&os.ModeSymlink != 0 {
			return "", fmt.Errorf("symbolic links are not supported in history paths")
		}
		if index < len(parts)-1 && !info.IsDir() {
			return "", fmt.Errorf("path parent is not a directory")
		}
	}
	return current, nil
}

func splitRelative(path string) []string {
	return strings.Split(filepath.Clean(path), string(filepath.Separator))
}
