// Captures remote file metadata before sync overwrites.

package watcher

import (
	"bufio"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/history"
)

type remoteFileStat struct {
	IsDir   *bool      `json:"IsDir"`
	Size    int64      `json:"Size"`
	ModTime *time.Time `json:"ModTime"`
}

// remoteListingEntry is one entry of the recursive lsjson listing used to
// resolve several paths at once. Path is relative to the listed root.
type remoteListingEntry struct {
	Path    string     `json:"Path"`
	IsDir   *bool      `json:"IsDir"`
	Size    int64      `json:"Size"`
	ModTime *time.Time `json:"ModTime"`
}

func (w *Watcher) captureHistoryBeforeSync(ctx context.Context, remote *config.RcloneRemoteConfig, configPath, exe string) ([]string, map[string]uint64, error) {
	store := history.NewStore(remote.LocalPath, remote.FileHistory.Directory)
	if err := store.Ensure(); err != nil {
		return nil, nil, fmt.Errorf("prepare configured history directory: %w", err)
	}
	localPaths, remotePaths := w.inFlightHistoryPaths(remote.LocalPath)
	recoveryPaths, err := store.PendingSyncPaths()
	if err != nil {
		return nil, nil, fmt.Errorf("read pending recovery sync paths: %w", err)
	}
	remoteIntentVersions, err := store.PendingRemoteChanges()
	if err != nil {
		return nil, nil, fmt.Errorf("read pending Box change paths: %w", err)
	}
	recoveryIntents := make(map[string]struct{}, len(recoveryPaths))
	for _, relative := range recoveryPaths {
		recoveryIntents[relative] = struct{}{}
	}
	paths := make(map[string]struct{}, len(localPaths)+len(remotePaths)+len(recoveryIntents)+len(remoteIntentVersions))
	for relative := range localPaths {
		paths[relative] = struct{}{}
	}
	for relative := range remotePaths {
		paths[relative] = struct{}{}
	}
	for relative := range recoveryIntents {
		paths[relative] = struct{}{}
	}
	for relative := range remoteIntentVersions {
		paths[relative] = struct{}{}
	}
	if len(paths) == 0 {
		return nil, nil, nil
	}
	if err := store.RemoveStaleStaging(); err != nil {
		return nil, nil, fmt.Errorf("prepare local history staging: %w", err)
	}
	ordered := slices.Sorted(func(yield func(string) bool) {
		for relative := range paths {
			if !yield(relative) {
				return
			}
		}
	})

	// Validate every path before touching the network: an invalid path must
	// stop the capture before any remote work.
	candidates := make([]string, 0, len(ordered))
	for _, relative := range ordered {
		if markerFile := remote.MarkerFile; markerFile != nil && relative == *markerFile {
			continue
		}
		if err := store.ValidateRelativePath(relative); err != nil {
			return nil, nil, fmt.Errorf("invalid history path %q: %w", relative, err)
		}
		candidates = append(candidates, relative)
	}

	remoteStats, err := w.statRemoteFiles(ctx, exe, configPath, remote.RemotePath, candidates)
	if err != nil {
		return nil, nil, fmt.Errorf("inspect remote files for history: %w", err)
	}

	// Decide every path first: local archives happen in place, while the Box
	// copies are collected so they share one backend login instead of one
	// `copyto` process per file.
	type captureAction struct {
		localArchive      bool
		localArchiveCause string
	}
	actions := make(map[string]captureAction, len(candidates))
	var boxDownloads []string
	for _, relative := range candidates {
		localInfo, localRegular, err := regularFileInfo(filepath.Join(remote.LocalPath, filepath.FromSlash(relative)))
		if err != nil {
			return nil, nil, fmt.Errorf("inspect local file %q for history: %w", relative, err)
		}
		remoteStat, remoteExists := remoteStats[relative]
		_, localPending := localPaths[relative]
		_, remoteChanged := remotePaths[relative]
		_, recoveryPending := recoveryIntents[relative]
		_, remoteChangePending := remoteIntentVersions[relative]

		if !remoteExists {
			if (remoteChanged || remoteChangePending) && localRegular {
				actions[relative] = captureAction{localArchive: true, localArchiveCause: "before remote deletion"}
			}
			continue
		}
		if remoteStat.IsDir == nil {
			return nil, nil, fmt.Errorf("rclone returned no file type for %q", relative)
		}
		if *remoteStat.IsDir {
			if localRegular {
				return nil, nil, fmt.Errorf("remote history source %q is a directory", relative)
			}
			continue
		}

		if (remoteChanged || remoteChangePending) && !localPending && !recoveryPending && localRegular && sameBisyncMetadata(localInfo, remoteStat) {
			// Change notifications can echo our own successful upload. Matching
			// stat data means bisync will not replace the local file.
			continue
		}
		switch {
		case localPending || recoveryPending:
			boxDownloads = append(boxDownloads, relative)
			actions[relative] = captureAction{localArchive: localRegular, localArchiveCause: "before bisync"}
		case (remoteChanged || remoteChangePending) && localRegular:
			actions[relative] = captureAction{localArchive: true, localArchiveCause: "before remote update"}
		}
	}

	if err := w.archiveRemoteFiles(ctx, store, configPath, exe, remote.RemotePath, boxDownloads); err != nil {
		return nil, nil, fmt.Errorf("preserve %d Box files locally before bisync: %w", len(boxDownloads), err)
	}

	for _, relative := range candidates {
		action := actions[relative]
		if !action.localArchive {
			continue
		}
		if _, err := store.Archive(relative); err != nil {
			return nil, nil, fmt.Errorf("preserve local file %q %s: %w", relative, action.localArchiveCause, err)
		}
	}
	return recoveryPaths, remoteIntentVersions, nil
}

func (w *Watcher) inFlightHistoryPaths(localPath string) (map[string]uint64, map[string]uint64) {
	w.mu.RLock()
	defer w.mu.RUnlock()
	rs := w.state.peekRemoteState(localPath)
	if rs == nil {
		return nil, nil
	}
	return clonePendingVersions(rs.InFlightPendingPaths), clonePendingVersions(rs.InFlightRemoteHistoryPaths)
}

// statRemoteFiles resolves the remote metadata of every relative path with one
// rclone process. Each rclone invocation pays a backend login (seconds on a
// cloud backend), so stat'ing hundreds of pending paths one by one holds the
// bisync behind minutes of logins. A recursive listing of the remote root
// answers all of them in one run; a single path keeps the cheaper --stat.
func (w *Watcher) statRemoteFiles(ctx context.Context, exe, configPath, remoteRoot string, relatives []string) (map[string]remoteFileStat, error) {
	stats := make(map[string]remoteFileStat, len(relatives))
	if len(relatives) == 0 {
		return stats, nil
	}
	if len(relatives) == 1 {
		stat, exists, err := w.statRemoteFile(ctx, exe, configPath, remotePathForFile(remoteRoot, relatives[0]))
		if err != nil {
			return nil, err
		}
		if exists {
			stats[relatives[0]] = stat
		}
		return stats, nil
	}

	wanted := make(map[string]struct{}, len(relatives))
	for _, relative := range relatives {
		wanted[relative] = struct{}{}
	}

	var mu sync.Mutex
	streamed := false
	handleLine := func(line string) {
		entry, ok := parseRemoteListingLine(line)
		mu.Lock()
		defer mu.Unlock()
		streamed = true
		if !ok {
			return
		}
		if _, wanted := wanted[entry.Path]; !wanted {
			return
		}
		stats[entry.Path] = remoteFileStat{IsDir: entry.IsDir, Size: entry.Size, ModTime: entry.ModTime}
	}

	listingCtx, cancel := context.WithTimeout(ctx, RemoteListingTimeout)
	defer cancel()
	output, exitCode, err := w.commander.RunRclone(listingCtx, exe,
		[]string{rcloneFlagConfig, configPath, rcloneCmdLsjson, remoteRoot, rcloneFlagRecursive},
		ExecutionOptions{MaxOutputBuffer: MaxOutputBuffer, StdoutOnlyOnSuccess: true, OnOutputLine: handleLine})
	if errors.Is(err, context.Canceled) {
		return nil, err
	}
	if trimmed := strings.TrimSpace(output); trimmed != "" {
		mu.Lock()
		alreadyStreamed := streamed
		mu.Unlock()
		if !alreadyStreamed {
			// Commanders without line streaming only return buffered output.
			scanner := bufio.NewScanner(strings.NewReader(trimmed))
			scanner.Buffer(make([]byte, 64*1024), 1024*1024)
			for scanner.Scan() {
				handleLine(scanner.Text())
			}
		}
	}
	if err != nil || exitCode != 0 {
		if err == nil {
			err = fmt.Errorf("rclone lsjson %s failed", rcloneFlagRecursive)
		}
		return nil, fmt.Errorf("rclone lsjson %s failed (exit %d): %s: %w", rcloneFlagRecursive, exitCode, strings.TrimSpace(output), err)
	}
	return stats, nil
}

// parseRemoteListingLine decodes one entry of a streamed recursive lsjson
// listing, skipping non-JSON lines that rclone notices interleave on it.
func parseRemoteListingLine(raw string) (remoteListingEntry, bool) {
	line, ok := trimLsjsonArrayLine(raw)
	if !ok {
		return remoteListingEntry{}, false
	}
	var entry remoteListingEntry
	if err := json.Unmarshal([]byte(line), &entry); err != nil {
		return remoteListingEntry{}, false
	}
	if entry.Path == "" {
		return remoteListingEntry{}, false
	}
	return entry, true
}

func (w *Watcher) statRemoteFile(ctx context.Context, exe, configPath, remotePath string) (remoteFileStat, bool, error) {
	checkCtx, cancel := context.WithTimeout(ctx, 30*time.Second)
	defer cancel()
	output, exitCode, err := w.commander.RunRclone(checkCtx, exe,
		[]string{rcloneFlagConfig, configPath, rcloneCmdLsjson, "--stat", remotePath},
		ExecutionOptions{MaxOutputBuffer: MaxOutputBuffer, StdoutOnlyOnSuccess: true})
	trimmed := strings.TrimSpace(output)
	if errors.Is(err, context.Canceled) {
		return remoteFileStat{}, false, err
	}
	if trimmed == "null" {
		return remoteFileStat{}, false, nil
	}
	if err != nil || exitCode != 0 {
		if markerCheckReportsMissing(output, exitCode) && exitCode != 0 {
			return remoteFileStat{}, false, nil
		}
		if err != nil {
			return remoteFileStat{}, false, fmt.Errorf("rclone lsjson --stat failed (exit %d): %s: %w", exitCode, trimmed, err)
		}
		return remoteFileStat{}, false, fmt.Errorf("rclone lsjson --stat failed (exit %d): %s", exitCode, trimmed)
	}
	if trimmed == "" {
		return remoteFileStat{}, false, fmt.Errorf("rclone lsjson --stat returned an empty response for %q", remotePath)
	}
	var stat remoteFileStat
	if err := json.Unmarshal([]byte(trimmed), &stat); err != nil {
		return remoteFileStat{}, false, fmt.Errorf("invalid lsjson --stat response: %w", err)
	}
	if stat.IsDir == nil {
		return remoteFileStat{}, false, fmt.Errorf("invalid lsjson --stat response: %s", trimmed)
	}
	return stat, true, nil
}

// archiveRemoteFiles downloads the Box copies of several files with one rclone
// process and publishes each one before bisync can replace it. A per-file
// `copyto` pays a backend login for every file (seconds on a cloud backend), so
// hundreds of locally pending files otherwise spend most of an hour logging in.
// One `copy --files-from` shares a single login between every file.
func (w *Watcher) archiveRemoteFiles(ctx context.Context, store history.Store, configPath, exe, remoteRoot string, relatives []string) error {
	if len(relatives) == 0 {
		return nil
	}
	if len(relatives) == 1 {
		_, err := w.archiveRemoteFile(ctx, store, relatives[0], configPath, exe, remotePathForFile(remoteRoot, relatives[0]))
		return err
	}

	downloadRoot, err := store.NewDownloadDirectory()
	if err != nil {
		return fmt.Errorf("prepare Box download directory: %w", err)
	}
	defer func() { _ = os.RemoveAll(downloadRoot) }()

	filesFrom, err := os.CreateTemp(downloadRoot, ".files-from-")
	if err != nil {
		return fmt.Errorf("prepare Box download list: %w", err)
	}
	filesFromPath := filesFrom.Name()
	for _, relative := range relatives {
		if _, err := fmt.Fprintln(filesFrom, relative); err != nil {
			_ = filesFrom.Close()
			return fmt.Errorf("write Box download list: %w", err)
		}
	}
	if err := filesFrom.Close(); err != nil {
		return fmt.Errorf("close Box download list: %w", err)
	}

	output, exitCode, err := w.commander.RunRclone(ctx, exe,
		[]string{rcloneFlagConfig, configPath, rcloneCmdCopy, remoteRoot, downloadRoot, rcloneFlagFilesFrom, filesFromPath},
		ExecutionOptions{MaxOutputBuffer: MaxOutputBuffer, StdoutOnlyOnSuccess: true})
	if err != nil || exitCode != 0 {
		return fmt.Errorf("rclone copy %s failed (exit %d): %s: %w", rcloneFlagFilesFrom, exitCode, strings.TrimSpace(output), err)
	}

	for _, relative := range relatives {
		downloaded := filepath.Join(downloadRoot, filepath.FromSlash(relative))
		info, err := os.Lstat(downloaded)
		if errors.Is(err, os.ErrNotExist) {
			// The Box object disappeared between the listing and the copy.
			continue
		}
		if err != nil {
			return fmt.Errorf("inspect downloaded Box file %q: %w", relative, err)
		}
		if !info.Mode().IsRegular() {
			return fmt.Errorf("downloaded Box path %q is not a regular file", relative)
		}
		stagingPath, err := store.NewStagingFile()
		if err != nil {
			return fmt.Errorf("prepare Box history staging for %q: %w", relative, err)
		}
		// Both paths live on the history filesystem, so move the download into
		// the staging name instead of copying it a second time.
		if err := os.Rename(downloaded, stagingPath); err != nil {
			_ = os.Remove(stagingPath)
			return fmt.Errorf("stage downloaded Box file %q: %w", relative, err)
		}
		if _, err := store.PublishStaged(relative, stagingPath); err != nil {
			return fmt.Errorf("publish downloaded Box file %q: %w", relative, err)
		}
	}
	return nil
}

func (w *Watcher) archiveRemoteFile(ctx context.Context, store history.Store, relative, configPath, exe, remotePath string) (string, error) {
	stagingPath, err := store.NewStagingFile()
	if err != nil {
		return "", err
	}
	defer func() { _ = os.Remove(stagingPath) }()
	output, exitCode, err := w.commander.RunRclone(ctx, exe,
		[]string{rcloneFlagConfig, configPath, "copyto", remotePath, stagingPath},
		ExecutionOptions{MaxOutputBuffer: MaxOutputBuffer, StdoutOnlyOnSuccess: true})
	if err != nil || exitCode != 0 {
		return "", fmt.Errorf("rclone copyto failed (exit %d): %s: %w", exitCode, strings.TrimSpace(output), err)
	}
	return store.PublishStaged(relative, stagingPath)
}

func regularFileInfo(path string) (os.FileInfo, bool, error) {
	info, err := os.Lstat(path)
	if errors.Is(err, os.ErrNotExist) {
		return nil, false, nil
	}
	if err != nil {
		return nil, false, err
	}
	return info, info.Mode().IsRegular(), nil
}

func sameBisyncMetadata(local os.FileInfo, remote remoteFileStat) bool {
	if local == nil || remote.Size != local.Size() || remote.ModTime == nil || remote.ModTime.IsZero() {
		return false
	}
	delta := local.ModTime().Sub(*remote.ModTime)
	if delta < 0 {
		delta = -delta
	}
	return delta <= time.Second
}

func remotePathForFile(remoteRoot, relative string) string {
	return config.RemoteMarkerPath(remoteRoot, filepath.ToSlash(relative))
}
