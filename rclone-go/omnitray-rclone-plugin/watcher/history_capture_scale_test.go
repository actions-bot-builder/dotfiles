package watcher

import (
	"context"
	"encoding/json"
	"fmt"
	"io/fs"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/history"
	"github.com/stretchr/testify/require"
)

// slowCloudCommander simulates a cloud backend where every rclone invocation
// pays a login before it answers, which is what makes a per-file round trip
// cost seconds in production. Counting invocations shows the per-file round
// trip that a real remote hides behind minutes of latency.
type slowCloudCommander struct {
	remoteRoot string
	latency    time.Duration

	mu       sync.Mutex
	stats    int
	listings int
	copies   int
}

func (c *slowCloudCommander) RunRclone(ctx context.Context, _ string, args []string, opts ExecutionOptions) (string, int, error) {
	if !omnitray.SleepContext(ctx, c.latency) {
		return "", -1, ctx.Err()
	}
	if len(args) < 4 {
		return "", 1, fmt.Errorf("short rclone arguments: %v", args)
	}
	switch {
	case args[2] == rcloneCmdLsjson && args[3] == "--stat":
		c.mu.Lock()
		c.stats++
		c.mu.Unlock()
		return c.stat(strings.TrimPrefix(args[4], "test:sync/"))
	case args[2] == rcloneCmdLsjson:
		c.mu.Lock()
		c.listings++
		c.mu.Unlock()
		return c.listing(strings.TrimPrefix(args[3], "test:sync/"), opts)
	case args[2] == "copyto":
		c.mu.Lock()
		c.copies++
		c.mu.Unlock()
		return c.copyTo(strings.TrimPrefix(args[3], "test:sync/"), args[4])
	case args[2] == rcloneCmdCopy:
		c.mu.Lock()
		c.copies++
		c.mu.Unlock()
		return c.copyBatch(args[3:])
	default:
		return "", 1, fmt.Errorf("unexpected rclone command %q", args[2])
	}
}

func (c *slowCloudCommander) stat(remotePath string) (string, int, error) {
	info, err := os.Stat(filepath.Join(c.remoteRoot, filepath.FromSlash(remotePath)))
	if os.IsNotExist(err) {
		return "null", 3, nil
	}
	if err != nil {
		return "", 1, err
	}
	return marshalRemoteStat(info), 0, nil
}

// listing streams one entry per line like `rclone lsjson --recursive`, which
// the production code consumes through OnOutputLine.
func (c *slowCloudCommander) listing(root string, opts ExecutionOptions) (string, int, error) {
	base := filepath.Join(c.remoteRoot, filepath.FromSlash(root))
	var lines []string
	err := filepath.WalkDir(base, func(path string, entry fs.DirEntry, walkErr error) error {
		if walkErr != nil {
			return walkErr
		}
		if path == base {
			return nil
		}
		info, err := entry.Info()
		if err != nil {
			return err
		}
		relative, err := filepath.Rel(c.remoteRoot, path)
		if err != nil {
			return err
		}
		line := marshalRemoteListingEntry(filepath.ToSlash(relative), info)
		lines = append(lines, line)
		if opts.OnOutputLine != nil {
			opts.OnOutputLine(line)
		}
		return nil
	})
	if os.IsNotExist(err) {
		return "", 3, nil
	}
	if err != nil {
		return "", 1, err
	}
	return strings.Join(lines, "\n"), 0, nil
}

// copyBatch mirrors `rclone copy <remoteRoot> <destination> --files-from`,
// which downloads every listed path in one process.
func (c *slowCloudCommander) copyBatch(args []string) (string, int, error) {
	if len(args) < 4 || args[2] != rcloneFlagFilesFrom {
		return "", 1, fmt.Errorf("unexpected copy arguments: %v", args)
	}
	remoteRoot := filepath.Join(c.remoteRoot, filepath.FromSlash(strings.TrimPrefix(args[0], "test:sync/")))
	downloadRoot := args[1]
	listed, err := os.ReadFile(args[3])
	if err != nil {
		return "", 1, err
	}
	for _, relative := range strings.Split(strings.TrimSpace(string(listed)), "\n") {
		if relative == "" {
			continue
		}
		data, err := os.ReadFile(filepath.Join(remoteRoot, filepath.FromSlash(relative)))
		if os.IsNotExist(err) {
			continue
		}
		if err != nil {
			return "", 1, err
		}
		destination := filepath.Join(downloadRoot, filepath.FromSlash(relative))
		if err := os.MkdirAll(filepath.Dir(destination), 0o700); err != nil {
			return "", 1, err
		}
		if err := os.WriteFile(destination, data, 0o600); err != nil {
			return "", 1, err
		}
	}
	return "", 0, nil
}

func (c *slowCloudCommander) copyTo(remotePath, destination string) (string, int, error) {
	data, err := os.ReadFile(filepath.Join(c.remoteRoot, filepath.FromSlash(remotePath)))
	if err != nil {
		return "", 1, err
	}
	if err := os.MkdirAll(filepath.Dir(destination), 0o700); err != nil {
		return "", 1, err
	}
	return "", 0, os.WriteFile(destination, data, 0o600)
}

func marshalRemoteStat(info os.FileInfo) string {
	isDir := info.IsDir()
	stat := remoteFileStat{IsDir: &isDir, Size: info.Size(), ModTime: ptrTime(info.ModTime())}
	data, err := json.Marshal(stat)
	if err != nil {
		return "null"
	}
	return string(data)
}

func marshalRemoteListingEntry(relative string, info os.FileInfo) string {
	isDir := info.IsDir()
	entry := remoteListingEntry{Path: relative, IsDir: &isDir, Size: info.Size(), ModTime: ptrTime(info.ModTime())}
	data, err := json.Marshal(entry)
	if err != nil {
		return ""
	}
	return string(data)
}

func ptrTime(value time.Time) *time.Time {
	return &value
}

// The reported failure: a machine that has not synced in months wakes up with
// hundreds of Box-changed files. Every path was resolved with its own
// `rclone lsjson --stat`, and each of those pays a full backend login before
// bisync can start.
func TestCaptureHistoryBeforeSyncUsesOneRemoteListingForManyPaths(t *testing.T) {
	const pending = 500
	const latency = 20 * time.Millisecond

	localRoot := t.TempDir()
	remoteRoot := t.TempDir()
	cfg := config.DefaultAppConfig()
	cfg.RcloneWatcher.Remotes = []config.RcloneRemoteConfig{{
		LocalPath:   localRoot,
		RemotePath:  "test:sync/",
		FileHistory: config.FileHistoryConfig{Enabled: true, Retention: 7 * 24 * time.Hour},
	}}
	w, _ := New(&cfg, make(chan struct{}, 1))
	commander := &slowCloudCommander{remoteRoot: remoteRoot, latency: latency}
	w.commander = commander

	w.mu.Lock()
	rs := w.state.getRemoteState(localRoot)
	rs.RemoteHistoryPaths = make(map[string]uint64, pending)
	for i := range pending {
		relative := fmt.Sprintf("Artist/Album-%02d/song-%03d.mp3", i%20, i)
		writeHistoryFile(t, localRoot, relative, fmt.Sprintf("local version %d", i))
		writeHistoryFile(t, remoteRoot, relative, fmt.Sprintf("Box version %d", i))
		rs.RemoteHistoryPaths[relative] = uint64(i + 1)
	}
	w.beginPendingSyncLocked(localRoot)
	w.mu.Unlock()

	started := time.Now()
	_, _, err := w.captureHistoryBeforeSync(context.Background(), &cfg.RcloneWatcher.Remotes[0], "config", "rclone")
	elapsed := time.Since(started)
	require.NoError(t, err)
	t.Logf("%d pending paths, %s simulated per-rclone latency: %d stats, %d listings, %d Box downloads in %s",
		pending, latency, commander.stats, commander.listings, commander.copies, elapsed)

	require.Equal(t, 1, commander.listings, "one listing must answer every pending path")
	require.Zero(t, commander.stats, "no path may be stat'ed separately once a listing answers all of them")
	require.Zero(t, commander.copies, "an unchanged local file has no Box version to download")
	require.Less(t, elapsed, latency*time.Duration(pending)/2,
		"history capture must not pay one backend round trip per pending path")

	versions, err := history.ListVersions(localRoot, "Artist/Album-00/song-000.mp3")
	require.NoError(t, err)
	require.Len(t, versions, 1, "the local file that bisync may keep is preserved")
	data, err := os.ReadFile(versions[0].Path)
	require.NoError(t, err)
	require.Equal(t, "local version 0", string(data))
}

// A local replacement still downloads the Box version it is about to overwrite,
// one file per `rclone copyto`, but the remote inspection stays a single
// listing instead of one stat per path.
func TestCaptureHistoryBeforeSyncBatchesRemoteInspectionWhenLocalFilesArePending(t *testing.T) {
	const pending = 40
	const latency = 5 * time.Millisecond

	localRoot := t.TempDir()
	remoteRoot := t.TempDir()
	cfg := config.DefaultAppConfig()
	cfg.RcloneWatcher.Remotes = []config.RcloneRemoteConfig{{
		LocalPath:   localRoot,
		RemotePath:  "test:sync/",
		FileHistory: config.FileHistoryConfig{Enabled: true, Retention: 7 * 24 * time.Hour},
	}}
	w, _ := New(&cfg, make(chan struct{}, 1))
	commander := &slowCloudCommander{remoteRoot: remoteRoot, latency: latency}
	w.commander = commander

	w.mu.Lock()
	rs := w.state.getRemoteState(localRoot)
	rs.PendingPaths = make(map[string]uint64, pending)
	for i := range pending {
		relative := fmt.Sprintf("Artist/song-%02d.mp3", i)
		writeHistoryFile(t, localRoot, relative, fmt.Sprintf("new local %d", i))
		writeHistoryFile(t, remoteRoot, relative, fmt.Sprintf("previous Box %d", i))
		rs.PendingPaths[relative] = uint64(i + 1)
	}
	w.beginPendingSyncLocked(localRoot)
	w.mu.Unlock()

	_, _, err := w.captureHistoryBeforeSync(context.Background(), &cfg.RcloneWatcher.Remotes[0], "config", "rclone")
	require.NoError(t, err)
	t.Logf("%d locally pending paths: %d stats, %d listings, %d Box copy batches",
		pending, commander.stats, commander.listings, commander.copies)

	require.Equal(t, 1, commander.listings, "one listing must answer every pending path")
	require.Zero(t, commander.stats)
	require.Equal(t, 1, commander.copies, "one copy must download every replaced Box file")

	for _, relative := range []string{"Artist/song-00.mp3", "Artist/song-39.mp3"} {
		versions, err := history.ListVersions(localRoot, relative)
		require.NoError(t, err)
		require.Len(t, versions, 2, "both sides of a locally pending replacement remain recoverable")
		contents := make(map[string]bool, len(versions))
		for _, version := range versions {
			data, err := os.ReadFile(version.Path)
			require.NoError(t, err)
			contents[string(data)] = true
		}
		require.Len(t, contents, 2)
	}
}

// The batched inspection parses rclone's streamed listing itself, so the real
// CLI keeps the command shape honest: `[`, one entry per line, `]` when stdout
// is a pipe, and a missing file reported as absent instead of an error.
func TestStatRemoteFilesReadsRealRcloneListing(t *testing.T) {
	rclone, err := exec.LookPath("rclone")
	if err != nil {
		t.Skip("rclone is not installed")
	}

	root := t.TempDir()
	writeHistoryFile(t, root, "top.txt", "bb")
	writeHistoryFile(t, root, "Artist/Album/song.mp3", "a")

	cfg := config.DefaultAppConfig()
	cfg.RcloneWatcher.Remotes = []config.RcloneRemoteConfig{{LocalPath: root, RemotePath: root + "/"}}
	w, _ := New(&cfg, make(chan struct{}, 1))
	configPath := filepath.Join(t.TempDir(), "rclone.conf")

	stats, err := w.statRemoteFiles(context.Background(), rclone, configPath, root,
		[]string{"Artist/Album/song.mp3", "top.txt", "missing.mp3"})
	require.NoError(t, err)
	require.Len(t, stats, 2)
	require.Equal(t, int64(1), stats["Artist/Album/song.mp3"].Size)
	require.Equal(t, int64(2), stats["top.txt"].Size)
	require.NotNil(t, stats["top.txt"].IsDir)
	require.False(t, *stats["top.txt"].IsDir)
	require.NotNil(t, stats["top.txt"].ModTime)
	require.NotContains(t, stats, "missing.mp3", "a path absent from the listing is absent on the remote")

	single, err := w.statRemoteFiles(context.Background(), rclone, configPath, root, []string{"missing.mp3"})
	require.NoError(t, err)
	require.Empty(t, single, "one path keeps the cheaper --stat, which reports a missing file as absent")
}

func writeHistoryFile(t *testing.T, root, relative, contents string) {
	t.Helper()
	path := filepath.Join(root, filepath.FromSlash(relative))
	require.NoError(t, os.MkdirAll(filepath.Dir(path), 0o755))
	require.NoError(t, os.WriteFile(path, []byte(contents), 0o644))
}
