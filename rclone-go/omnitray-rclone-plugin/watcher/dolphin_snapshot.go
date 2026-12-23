// Snapshots file changes for Dolphin's pending indicators.

package watcher

import (
	"bufio"
	"encoding/base64"
	"fmt"
	"io/fs"
	"log/slog"
	"os"
	"path/filepath"
	"strings"
	"syscall"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/history"
)

func (w *Watcher) startSnapshotBuild(localPath string, buildSeq uint64, inFlight map[string]uint64) {
	go func() {
		tempPath, err := w.buildSnapshotTempFile(localPath, inFlight)
		w.snapshotDoneCh <- snapshotBuilt{
			localPath:       localPath,
			buildSeq:        buildSeq,
			inFlightPending: inFlight,
			tempPath:        tempPath,
			err:             err,
		}
	}()
}

func (w *Watcher) onSnapshotBuilt(result snapshotBuilt) {
	if result.tempPath != "" {
		defer func() {
			if err := os.Remove(result.tempPath); err != nil && !os.IsNotExist(err) {
				slog.Warn("Failed to remove stale snapshot temp file", "path", result.tempPath, "error", err)
			}
		}()
	}

	w.mu.Lock()
	rs := w.state.getRemoteState(result.localPath)
	if rs.SnapshotBuildSeq != result.buildSeq {
		w.mu.Unlock()
		return
	}

	err := result.err
	if err == nil && result.tempPath != "" {
		snapshotPath := config.DolphinSnapshotPath(result.localPath)
		if renameErr := os.Rename(result.tempPath, snapshotPath); renameErr != nil {
			err = fmt.Errorf("commit snapshot %s: %w", snapshotPath, renameErr)
		}
	}
	if err == nil {
		w.acknowledgePendingVersionsLocked(result.localPath, result.inFlightPending)
	}
	w.mu.Unlock()

	if err != nil {
		slog.Warn("Failed to build synced snapshot", "path", result.localPath, "error", err)
		return
	}
	if err := w.exportDolphinPendingState(); err != nil {
		slog.Warn("Failed to export dolphin pending state", "error", err)
	}
}

func (w *Watcher) buildSnapshotTempFile(localPath string, inFlight map[string]uint64) (string, error) {
	parent := filepath.Dir(config.DolphinSnapshotPath(localPath))
	if err := os.MkdirAll(parent, 0o750); err != nil {
		return "", fmt.Errorf("create snapshot dir %s: %w", parent, err)
	}

	remote := configForPath(w.Cfg, localPath)
	historyEnabled := remote != nil && remote.FileHistory.Enabled
	var historyDirectories []string
	if historyEnabled {
		var err error
		historyDirectories, err = history.NewStore(remote.LocalPath, remote.FileHistory.Directory).ExcludedDirectories()
		if err != nil {
			return "", fmt.Errorf("resolve history directories for snapshot: %w", err)
		}
	}

	tmpFile, err := os.CreateTemp(parent, ".snapshot-*.tmp")
	if err != nil {
		return "", fmt.Errorf("create snapshot temp file: %w", err)
	}
	defer func() {
		_ = tmpFile.Close()
	}()

	writer := bufio.NewWriter(tmpFile)
	walkErr := filepath.WalkDir(localPath, func(currentPath string, _ fs.DirEntry, walkErr error) error {
		if walkErr != nil {
			return walkErr
		}

		info, err := os.Lstat(currentPath)
		if err != nil {
			return err
		}

		relPath := "."
		if currentPath != localPath {
			relPath, err = filepath.Rel(localPath, currentPath)
			if err != nil {
				return err
			}
			relPath = filepath.ToSlash(relPath)
		}

		if historyEnabled && isHistoryTreePath(relPath, historyDirectories) {
			if info.IsDir() {
				return filepath.SkipDir
			}
			return nil
		}

		if !w.shouldIncludeSnapshotEntry(localPath, relPath, inFlight) {
			return nil
		}

		entryType := "f"
		size := info.Size()
		if info.IsDir() {
			entryType = "d"
			size = 0
		} else if info.Mode()&os.ModeSymlink != 0 {
			entryType = "l"
		}

		ctimeMs, err := snapshotChangeTimeMillis(info)
		if err != nil {
			return err
		}

		encodedPath := base64.StdEncoding.EncodeToString([]byte(relPath))
		if _, err := fmt.Fprintf(writer, "%s\t%d\t%d\t%d\t%s\n", entryType, size, info.ModTime().UTC().UnixMilli(), ctimeMs, encodedPath); err != nil {
			return err
		}
		return nil
	})
	if walkErr != nil {
		return tmpFile.Name(), walkErr
	}
	if err := writer.Flush(); err != nil {
		return tmpFile.Name(), fmt.Errorf("flush snapshot temp file: %w", err)
	}
	if err := tmpFile.Chmod(0o644); err != nil {
		return tmpFile.Name(), fmt.Errorf("chmod snapshot temp file: %w", err)
	}
	if err := tmpFile.Close(); err != nil {
		return tmpFile.Name(), fmt.Errorf("close snapshot temp file: %w", err)
	}
	return tmpFile.Name(), nil
}

func isHistoryTreePath(relativePath string, directories []string) bool {
	clean := filepath.ToSlash(filepath.Clean(relativePath))
	for _, directory := range directories {
		directory = filepath.ToSlash(filepath.Clean(directory))
		if clean == directory || strings.HasPrefix(clean, directory+"/") {
			return true
		}
	}
	return false
}

// snapshotChangeTimeMillis returns the inode change time, which -- unlike the
// modification time -- also moves when only permissions or ownership change.
func snapshotChangeTimeMillis(info os.FileInfo) (int64, error) {
	stat, ok := info.Sys().(*syscall.Stat_t)
	if !ok || stat == nil {
		return 0, fmt.Errorf("missing unix stat data")
	}
	return stat.Ctim.Sec*1000 + stat.Ctim.Nsec/1_000_000, nil
}

func (w *Watcher) shouldIncludeSnapshotEntry(localPath, relPath string, inFlight map[string]uint64) bool {
	w.mu.RLock()
	defer w.mu.RUnlock()

	rs := w.state.peekRemoteState(localPath)
	if rs == nil {
		return true
	}
	currentVersion, currentlyPending := rs.PendingPaths[relPath]
	if !currentlyPending {
		return true
	}
	inFlightVersion, wasInFlight := inFlight[relPath]
	return wasInFlight && currentVersion == inFlightVersion
}
