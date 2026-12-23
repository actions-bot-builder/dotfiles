// Recursive filesystem watch registration for sync roots.

package watcher

import (
	"context"
	"errors"
	"log/slog"
	"os"
	"path/filepath"
	"strings"
	"syscall"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/fsnotify/fsnotify"
)

func (w *Watcher) onFileChanged(path string) {
	w.onFileChangedForRemotes(path, w.Cfg.RcloneWatcher.Remotes)
}

func (w *Watcher) onFileChangedForRemotes(path string, remotes []config.RcloneRemoteConfig) {
	shouldExport := false
	w.mu.Lock()

	for i := range remotes {
		remote := &remotes[i]
		if !IsRemoteEnabled(remote) {
			continue
		}
		remoteRoot := strings.TrimRight(remote.LocalPath, "/")
		matchedRoot := remoteRoot
		remoteDir := remoteRoot + "/"
		matched := path == remoteRoot || strings.HasPrefix(path, remoteDir)

		if !matched {
			if resolvedRoot, ok := w.state.resolvedPaths[remote.LocalPath]; ok {
				resolvedRoot = strings.TrimRight(resolvedRoot, "/")
				if resolvedRoot != remoteRoot {
					resolvedDir := resolvedRoot + "/"
					matched = path == resolvedRoot || strings.HasPrefix(path, resolvedDir)
					matchedRoot = resolvedRoot
				}
			}
		}

		if matched {
			if len(remote.WatcherExcludePrefixes) > 0 && PathIsExcluded(path, remote.WatcherExcludePrefixes) {
				continue
			}
			relativePaths := relativePendingPaths(matchedRoot, path)
			if len(relativePaths) == 1 &&
				w.isHistoryPendingPath(remote.LocalPath, relativePaths[0]) {
				continue
			}
			if !w.state.changedPaths[remote.LocalPath] {
				slog.Debug("File change detected", "path", path, "remote", remote.LocalPath)
				w.state.changedPaths[remote.LocalPath] = true
			}
			if w.markPendingPathsLocked(remote.LocalPath, relativePendingPaths(matchedRoot, path)) {
				shouldExport = true
			}
			break
		}
	}
	w.mu.Unlock()

	if shouldExport {
		if err := w.exportDolphinPendingState(); err != nil {
			slog.Warn("Failed to export dolphin pending state", "error", err)
		}
	}
}

func (w *Watcher) onDebounceTimeout() {
	w.mu.Lock()
	paths := make([]string, 0, len(w.state.changedPaths))
	for p := range w.state.changedPaths {
		paths = append(paths, p)
	}
	w.state.changedPaths = make(map[string]bool)
	w.mu.Unlock()

	for _, p := range paths {
		slog.Debug("Debounce fired: triggering WATCHER bisync", "path", p)
		if !omnitray.TrySend(w.TriggerCh, QueuedCommand{CmdType: CmdBisync, LocalPath: p, FromWatcher: true}) {
			slog.Warn("Trigger channel full; command dropped from debounce", "path", p)
		}
	}
}

func (w *Watcher) startFileWatching(ctx context.Context, fileChangeCh chan<- string) *fsnotify.Watcher {
	fsWatcher, err := fsnotify.NewWatcher()
	if err != nil {
		slog.Error("Failed to create filesystem watcher", "error", err)
		return nil
	}

	go func() {
		for {
			select {
			case <-ctx.Done():
				return
			case event, ok := <-fsWatcher.Events:
				if !ok {
					return
				}
				if event.Op&(fsnotify.Create|fsnotify.Write|fsnotify.Remove|fsnotify.Rename|fsnotify.Chmod) != 0 {
					if event.Op&(fsnotify.Create|fsnotify.Rename) != 0 {
						if fi, err := os.Stat(event.Name); err == nil && fi.IsDir() {
							for i := range w.Cfg.RcloneWatcher.Remotes {
								remote := &w.Cfg.RcloneWatcher.Remotes[i]
								if !IsRemoteEnabled(remote) {
									continue
								}
								matched := false
								rootPath := remote.LocalPath
								base := strings.TrimRight(remote.LocalPath, "/")
								if event.Name == base || strings.HasPrefix(event.Name, base+"/") {
									matched = true
								} else if resolvedRoot, ok := w.state.resolvedPaths[remote.LocalPath]; ok {
									resolvedBase := strings.TrimRight(resolvedRoot, "/")
									if event.Name == resolvedBase || strings.HasPrefix(event.Name, resolvedBase+"/") {
										matched = true
										rootPath = resolvedRoot
									}
								}
								if matched {
									if !PathIsExcluded(event.Name, remote.WatcherExcludePrefixes) {
										if addErr := fsWatcher.Add(event.Name); addErr != nil && !errors.Is(addErr, os.ErrNotExist) {
											slog.Warn("Failed to add immediate inotify watch for new directory", "dir", event.Name, "error", addErr)
										}
									}
									maxDepth := MaxWatchDepth
									if remote.MaxWatchDepth != nil {
										maxDepth = *remote.MaxWatchDepth
									}
									go addRecursiveWatchesWithNotify(ctx, fsWatcher, event.Name, rootPath, remote.WatcherExcludePrefixes, maxDepth, fileChangeCh)
									break
								}
							}
						}
					}
					if !omnitray.SendOrDone(ctx, fileChangeCh, event.Name) {
						return
					}
				}
			case err, ok := <-fsWatcher.Errors:
				if !ok {
					return
				}
				if errors.Is(err, fsnotify.ErrEventOverflow) || strings.Contains(err.Error(), "overflow") {
					slog.Warn("Filesystem watcher event overflow. Missed file changes. Triggering full resync check.", "error", err)
					w.triggerCmdForAll(CmdBisync)
				} else {
					slog.Warn("Filesystem watcher error", "error", err)
				}
			}
		}
	}()

	for i := range w.Cfg.RcloneWatcher.Remotes {
		remote := &w.Cfg.RcloneWatcher.Remotes[i]
		if IsRemoteEnabled(remote) {
			localPath := remote.LocalPath
			info, err := os.Stat(localPath)
			if err != nil || !info.IsDir() {
				slog.Warn("Local path not a directory, skipping watch", "path", localPath)
				continue
			}
			maxDepth := MaxWatchDepth
			if remote.MaxWatchDepth != nil {
				maxDepth = *remote.MaxWatchDepth
			}
			fails := addRecursiveWatches(ctx, fsWatcher, localPath, localPath, remote.WatcherExcludePrefixes, maxDepth)
			slog.Debug("Watching directory", "path", localPath, "max_depth", maxDepth)
			if fails > 0 {
				slog.Warn("Failed to set up some filesystem watches. You may need to increase fs.inotify.max_user_watches", "path", localPath, "failures", fails)
			}
		}
	}

	return fsWatcher
}

func addRecursiveWatches(ctx context.Context, watcher *fsnotify.Watcher, dir, baselineRoot string, excludedPrefixes []string, maxDepth int) int {
	return addRecursiveWatchesWithNotify(ctx, watcher, dir, baselineRoot, excludedPrefixes, maxDepth, nil)
}

func addRecursiveWatchesWithNotify(ctx context.Context, watcher *fsnotify.Watcher, dir, baselineRoot string, excludedPrefixes []string, maxDepth int, fileChangeCh chan<- string) int {
	cleanRoot := filepath.Clean(baselineRoot)
	rootDepth := strings.Count(cleanRoot, string(os.PathSeparator))
	failCount := 0
	addWatchesInner(ctx, watcher, dir, rootDepth, excludedPrefixes, maxDepth, &failCount, fileChangeCh)
	return failCount
}

func addWatchesInner(ctx context.Context, watcher *fsnotify.Watcher, dir string, rootDepth int, excludedPrefixes []string, maxDepth int, failCount *int, fileChangeCh chan<- string) {
	if ctx != nil && ctx.Err() != nil {
		return
	}

	if PathIsExcluded(dir, excludedPrefixes) {
		return
	}

	if err := watcher.Add(dir); err != nil {
		*failCount++
		if errors.Is(err, syscall.ENOSPC) || strings.Contains(err.Error(), "no space left on device") {
			slog.Error("System inotify watch limit reached (fs.inotify.max_user_watches)! Run: sudo sysctl fs.inotify.max_user_watches=524288",
				"dir", dir, "error", err)
		} else if !errors.Is(err, os.ErrNotExist) {
			slog.Warn("Failed to add inotify watch", "dir", dir, "error", err)
		}
	}

	entries, err := os.ReadDir(dir)
	if err != nil {
		return
	}
	for _, entry := range entries {
		if ctx != nil && ctx.Err() != nil {
			return
		}
		path := filepath.Join(dir, entry.Name())
		isDir := entry.IsDir()
		if !isDir && entry.Type()&os.ModeSymlink != 0 {
			if fi, statErr := os.Stat(path); statErr == nil && fi.IsDir() {
				isDir = true
			}
		}

		if isDir {
			if isIgnoredDirName(path) {
				continue
			}
			depth := strings.Count(path, string(os.PathSeparator)) - rootDepth
			if depth > maxDepth {
				continue
			}
			addWatchesInner(ctx, watcher, path, rootDepth, excludedPrefixes, maxDepth, failCount, fileChangeCh)
		} else if fileChangeCh != nil {
			select {
			case fileChangeCh <- path:
			case <-ctx.Done():
				return
			}
		}
	}
}
