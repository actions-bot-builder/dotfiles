// Restores an archived file version to its tracked path.

package history

import (
	"bytes"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"time"
)

var ErrVersionUnavailable = errors.New("historical version is unavailable")

// Restore installs a selected history file after durably queuing its next sync
// and archiving the current live file.
func Restore(root, relativePath string, epoch int64) (bool, error) {
	return NewStore(root, "").Restore(relativePath, epoch)
}

func (s Store) Restore(relativePath string, epoch int64) (bool, error) {
	if err := s.ValidateRelativePath(relativePath); err != nil {
		return false, err
	}
	live, err := secureRegularPath(s.root, relativePath)
	if err != nil {
		return false, err
	}
	versions, err := s.ListVersions(relativePath)
	if err != nil {
		return false, err
	}
	var selected Version
	for _, version := range versions {
		if version.Epoch == epoch {
			selected = version
			break
		}
	}
	if selected.Path == "" {
		return false, ErrVersionUnavailable
	}
	selectedInfo, err := os.Lstat(selected.Path)
	if err != nil || !selectedInfo.Mode().IsRegular() {
		return false, ErrVersionUnavailable
	}
	selectedHash, err := fileHash(selected.Path)
	if err != nil {
		return false, err
	}
	liveHash, err := fileHash(live)
	if err != nil {
		return false, err
	}
	if bytes.Equal(selectedHash[:], liveHash[:]) {
		return true, nil
	}

	liveInfo, err := os.Lstat(live)
	if err != nil {
		return false, err
	}
	temporary, err := os.CreateTemp(filepath.Dir(live), ".history-tmp-restore-")
	if err != nil {
		return false, err
	}
	temporaryPath := temporary.Name()
	defer func() { _ = os.Remove(temporaryPath) }()
	selectedFile, err := os.Open(selected.Path)
	if err != nil {
		_ = temporary.Close()
		return false, err
	}
	_, copyErr := io.Copy(temporary, selectedFile)
	closeErr := selectedFile.Close()
	if copyErr != nil {
		_ = temporary.Close()
		return false, copyErr
	}
	if closeErr != nil {
		_ = temporary.Close()
		return false, closeErr
	}
	if err := temporary.Chmod(liveInfo.Mode().Perm()); err != nil {
		_ = temporary.Close()
		return false, err
	}
	freshTime := time.Now().Add(2 * time.Second)
	if freshTime.Before(liveInfo.ModTime().Add(2 * time.Second)) {
		freshTime = liveInfo.ModTime().Add(2 * time.Second)
	}
	if err := temporary.Sync(); err != nil {
		_ = temporary.Close()
		return false, err
	}
	if err := temporary.Close(); err != nil {
		return false, err
	}
	if err := os.Chtimes(temporaryPath, freshTime, freshTime); err != nil {
		return false, err
	}
	stagedFile, err := os.OpenFile(temporaryPath, os.O_RDONLY, 0)
	if err != nil {
		return false, err
	}
	syncErr := stagedFile.Sync()
	closeErr = stagedFile.Close()
	if syncErr != nil {
		return false, syncErr
	}
	if closeErr != nil {
		return false, closeErr
	}
	stagedHash, err := fileHash(temporaryPath)
	if err != nil || stagedHash != selectedHash {
		return false, fmt.Errorf("staged recovery copy failed verification")
	}

	if err := s.MarkPendingSync(relativePath); err != nil {
		return false, fmt.Errorf("queue recovery sync before replacement: %w", err)
	}
	archived, err := s.Archive(relativePath)
	if err != nil {
		return false, fmt.Errorf("archive current file before restore: %w", err)
	}
	_ = archived
	current, err := os.Lstat(live)
	if err != nil || !sameFileState(liveInfo, current) {
		return false, fmt.Errorf("live file changed during recovery")
	}
	currentHash, err := fileHash(live)
	if err != nil || currentHash != liveHash {
		return false, fmt.Errorf("live file contents changed during recovery")
	}
	if err := os.Rename(temporaryPath, live); err != nil {
		return false, err
	}
	if err := syncDirectory(filepath.Dir(live)); err != nil {
		return false, err
	}
	return false, nil
}
