// Stages incoming files for atomic publish into history.

package history

import (
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strings"
)

const (
	stagingDirectory = ".staging"
	// stageFilePrefix names a transfer target that PublishStaged can commit.
	stageFilePrefix = ".stage-"
	// downloadDirectoryPrefix names a batch of files rclone downloaded into
	// the staging tree, one per remote path, before each one is published.
	downloadDirectoryPrefix = ".download-"
)

// NewStagingFile creates an empty transfer target on the history filesystem.
// rclone can write the remote object there, then PublishStaged adds its final
// name without replacing an earlier version.
func NewStagingFile(root string) (string, error) {
	return NewStore(root, "").NewStagingFile()
}

func (s Store) NewStagingFile() (string, error) {
	historyRoot, err := s.ensureHistoryParent(".")
	if err != nil {
		return "", err
	}
	stagingRoot := filepath.Join(historyRoot, stagingDirectory)
	if err := ensureDirectory(stagingRoot); err != nil {
		return "", err
	}
	file, err := os.CreateTemp(stagingRoot, stageFilePrefix)
	if err != nil {
		return "", err
	}
	path := file.Name()
	if err := file.Close(); err != nil {
		_ = os.Remove(path)
		return "", err
	}
	return path, nil
}

// NewDownloadDirectory creates the directory a batched remote download writes
// into. It lives inside the staging tree so an interrupted download is removed
// with the other abandoned transfers, and so staging each downloaded file is a
// rename on the history filesystem.
func (s Store) NewDownloadDirectory() (string, error) {
	historyRoot, err := s.ensureHistoryParent(".")
	if err != nil {
		return "", err
	}
	stagingRoot := filepath.Join(historyRoot, stagingDirectory)
	if err := ensureDirectory(stagingRoot); err != nil {
		return "", err
	}
	return os.MkdirTemp(stagingRoot, downloadDirectoryPrefix)
}

// PublishStaged commits a downloaded file to history without replacing an
// existing archive. The staging file must be in this store's .staging directory.
func PublishStaged(root, relativePath, stagingPath string) (string, error) {
	return NewStore(root, "").PublishStaged(relativePath, stagingPath)
}

func (s Store) PublishStaged(relativePath, stagingPath string) (string, error) {
	if err := s.ValidateRelativePath(relativePath); err != nil {
		return "", err
	}
	historyRoot, err := s.ensureHistoryParent(filepath.Dir(relativePath))
	if err != nil {
		return "", err
	}
	stagingRoot := filepath.Join(historyRoot, stagingDirectory)
	canonicalStagingRoot, err := filepath.EvalSymlinks(stagingRoot)
	if err != nil {
		return "", err
	}
	canonicalStage, err := filepath.Abs(stagingPath)
	if err != nil {
		return "", err
	}
	expectedParent, err := filepath.Abs(canonicalStagingRoot)
	if err != nil || filepath.Dir(canonicalStage) != expectedParent || !strings.HasPrefix(filepath.Base(canonicalStage), ".stage-") {
		return "", fmt.Errorf("staging file is outside the history staging directory")
	}
	stageInfo, err := os.Lstat(canonicalStage)
	if err != nil {
		return "", err
	}
	if !stageInfo.Mode().IsRegular() {
		return "", fmt.Errorf("staging file must be a regular file")
	}
	stageFile, err := os.Open(canonicalStage)
	if err != nil {
		return "", err
	}
	syncErr := stageFile.Sync()
	closeErr := stageFile.Close()
	if syncErr != nil {
		return "", syncErr
	}
	if closeErr != nil {
		return "", closeErr
	}
	epoch, err := nextArchiveEpoch(historyRoot, relativePath)
	if err != nil {
		return "", err
	}
	for ; ; epoch++ {
		destination, err := ArchivePath(historyRoot, relativePath, epoch)
		if err != nil {
			return "", err
		}
		if err := os.Link(canonicalStage, destination); errors.Is(err, os.ErrExist) {
			continue
		} else if err != nil {
			return "", err
		}
		if err := syncDirectory(filepath.Dir(destination)); err != nil {
			_ = os.Remove(destination)
			return "", err
		}
		if err := os.Remove(canonicalStage); err != nil {
			return "", err
		}
		if err := syncDirectory(stagingRoot); err != nil {
			return "", err
		}
		return destination, nil
	}
}

// RemoveStaleStaging removes only abandoned transfer files after the caller has
// acquired the root's operation lock. Incomplete downloads are never history.
func RemoveStaleStaging(root string) error {
	return NewStore(root, "").RemoveStaleStaging()
}

func (s Store) RemoveStaleStaging() error {
	historyRoot, err := s.ensureHistoryParent(".")
	if err != nil {
		return err
	}
	stagingRoot := filepath.Join(historyRoot, stagingDirectory)
	if err := ensureDirectory(stagingRoot); err != nil {
		return err
	}
	entries, err := os.ReadDir(stagingRoot)
	if err != nil {
		return err
	}
	for _, entry := range entries {
		if entry.IsDir() {
			// A download batch that never finished is abandoned transfer
			// data, exactly like a leftover staging file.
			if strings.HasPrefix(entry.Name(), downloadDirectoryPrefix) {
				if err := os.RemoveAll(filepath.Join(stagingRoot, entry.Name())); err != nil {
					return err
				}
			}
			continue
		}
		if entry.Type()&os.ModeSymlink != 0 || !strings.HasPrefix(entry.Name(), stageFilePrefix) {
			continue
		}
		if err := os.Remove(filepath.Join(stagingRoot, entry.Name())); err != nil && !errors.Is(err, os.ErrNotExist) {
			return err
		}
	}
	return syncDirectory(stagingRoot)
}
