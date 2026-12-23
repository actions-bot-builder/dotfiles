package watcher

import (
	"context"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/history"
	"github.com/stretchr/testify/require"
)

type historyCaptureCommander struct {
	remoteRoot string
	statError  bool
	calls      []string
}

func TestRemotePathForFilePreservesRcloneRootSemantics(t *testing.T) {
	tests := []struct {
		root string
		file string
		want string
	}{
		{root: "example-remote:media/", file: "Artist/song.mp3", want: "example-remote:media/Artist/song.mp3"},
		{root: "onedrive:", file: "Artist/song.mp3", want: "onedrive:Artist/song.mp3"},
		{root: "sftp:/", file: "Artist/song.mp3", want: "sftp:/Artist/song.mp3"},
		{root: "/mount/Music", file: "Artist/song.mp3", want: "/mount/Music/Artist/song.mp3"},
	}
	for _, test := range tests {
		t.Run(test.root, func(t *testing.T) {
			require.Equal(t, test.want, remotePathForFile(test.root, test.file))
		})
	}
}

func (c *historyCaptureCommander) RunRclone(_ context.Context, _ string, args []string, _ ExecutionOptions) (string, int, error) {
	if len(args) < 3 {
		return "", 1, fmt.Errorf("short rclone arguments")
	}
	command := args[2]
	c.calls = append(c.calls, command)
	switch command {
	case rcloneCmdLsjson:
		if c.statError {
			return "Box unavailable", 5, fmt.Errorf("remote unavailable")
		}
		remotePath := strings.TrimPrefix(args[4], "test:sync/")
		local := filepath.Join(c.remoteRoot, filepath.FromSlash(remotePath))
		info, err := os.Stat(local)
		if os.IsNotExist(err) {
			return "null", 3, nil
		}
		if err != nil {
			return "", 1, err
		}
		isDir := info.IsDir()
		stat := struct {
			IsDir   bool      `json:"IsDir"`
			Size    int64     `json:"Size"`
			ModTime time.Time `json:"ModTime"`
		}{IsDir: isDir, Size: info.Size(), ModTime: info.ModTime()}
		data, err := json.Marshal(stat)
		return string(data), 0, err
	case "copyto":
		remotePath := strings.TrimPrefix(args[3], "test:sync/")
		source := filepath.Join(c.remoteRoot, filepath.FromSlash(remotePath))
		if err := os.WriteFile(args[4], []byte(""), 0o600); err != nil {
			return "", 1, err
		}
		data, err := os.ReadFile(source)
		if err != nil {
			return "", 1, err
		}
		return "", 0, os.WriteFile(args[4], data, 0o640)
	default:
		return "", 1, fmt.Errorf("unexpected rclone command %q", command)
	}
}

func TestCaptureHistoryBeforeSyncTable(t *testing.T) {
	tests := []struct {
		name              string
		localContents     string
		remoteContents    string
		localPending      bool
		remoteChanged     bool
		recoveryIntent    bool
		remoteIntent      bool
		customHistoryDir  bool
		equalRemoteMtime  bool
		remoteStatFailure bool
		wantHistory       []string
		wantError         bool
	}{
		{
			name:           "local replacement preserves both local and Box contents",
			localContents:  "new local",
			remoteContents: "old Box",
			localPending:   true,
			wantHistory:    []string{"new local", "old Box"},
		},
		{
			name:           "remote replacement preserves the local file that may be displaced",
			localContents:  "old local",
			remoteContents: "new Box",
			remoteChanged:  true,
			wantHistory:    []string{"old local"},
		},
		{
			name:           "tray stopped recovery preserves the Box version before upload",
			localContents:  "recovered local",
			remoteContents: "current Box",
			recoveryIntent: true,
			wantHistory:    []string{"recovered local", "current Box"},
		},
		{
			name:             "custom external history preserves local and Box contents",
			localContents:    "new local",
			remoteContents:   "old Box",
			localPending:     true,
			customHistoryDir: true,
			wantHistory:      []string{"new local", "old Box"},
		},
		{
			name:           "persisted Box notification preserves local file only",
			localContents:  "old local",
			remoteContents: "new Box",
			remoteIntent:   true,
			wantHistory:    []string{"old local"},
		},
		{
			name:          "remote deletion preserves local contents",
			localContents: "old local",
			remoteChanged: true,
			wantHistory:   []string{"old local"},
		},
		{
			name:          "new local file has no previous Box version",
			localContents: "new local",
			localPending:  true,
		},
		{
			name:             "self notification with matching metadata does not duplicate history",
			localContents:    "same contents",
			remoteContents:   "same contents",
			remoteChanged:    true,
			equalRemoteMtime: true,
		},
		{
			name:              "remote stat failure stops sync history preparation",
			localContents:     "new local",
			remoteContents:    "old Box",
			localPending:      true,
			remoteStatFailure: true,
			wantError:         true,
		},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			root := t.TempDir()
			remoteRoot := t.TempDir()
			relative := "Artist/Album/song.mp3"
			localFile := filepath.Join(root, filepath.FromSlash(relative))
			remoteFile := filepath.Join(remoteRoot, filepath.FromSlash(relative))
			if test.localContents != "" {
				require.NoError(t, os.MkdirAll(filepath.Dir(localFile), 0o755))
				require.NoError(t, os.WriteFile(localFile, []byte(test.localContents), 0o644))
			}
			if test.remoteContents != "" {
				require.NoError(t, os.MkdirAll(filepath.Dir(remoteFile), 0o755))
				require.NoError(t, os.WriteFile(remoteFile, []byte(test.remoteContents), 0o644))
			}
			now := time.Now().Truncate(time.Second)
			if test.localContents != "" {
				require.NoError(t, os.Chtimes(localFile, now, now))
			}
			remoteTime := now.Add(-time.Minute)
			if test.equalRemoteMtime {
				remoteTime = now
			}
			if test.remoteContents != "" {
				require.NoError(t, os.Chtimes(remoteFile, remoteTime, remoteTime))
			}

			cfg := config.DefaultAppConfig()
			historyDirectory := ""
			if test.customHistoryDir {
				historyDirectory = filepath.Join(t.TempDir(), "Music.history")
			}
			cfg.RcloneWatcher.Remotes = []config.RcloneRemoteConfig{{
				LocalPath: root, RemotePath: "test:sync/",
				FileHistory: config.FileHistoryConfig{Enabled: true, Retention: 7 * 24 * time.Hour, Directory: historyDirectory},
			}}
			store := history.NewStore(root, historyDirectory)
			w, _ := New(&cfg, make(chan struct{}, 1))
			commander := &historyCaptureCommander{remoteRoot: remoteRoot, statError: test.remoteStatFailure}
			w.commander = commander
			w.mu.Lock()
			rs := w.state.getRemoteState(root)
			if test.localPending {
				rs.InFlightPendingPaths = map[string]uint64{relative: 1}
			}
			if test.remoteChanged {
				rs.InFlightRemoteHistoryPaths = map[string]uint64{relative: 1}
			}
			w.mu.Unlock()
			if test.recoveryIntent {
				require.NoError(t, store.MarkPendingSync(relative))
			}
			if test.remoteIntent {
				require.NoError(t, store.MarkPendingRemoteChange(relative))
			}

			capturedRecovery, capturedRemote, err := w.captureHistoryBeforeSync(context.Background(), &cfg.RcloneWatcher.Remotes[0], "config", "rclone")
			if test.wantError {
				require.Error(t, err)
				require.NotContains(t, commander.calls, "copyto", "a failed remote stat must stop before publishing history")
				return
			}
			require.NoError(t, err)
			if test.recoveryIntent {
				require.Equal(t, []string{relative}, capturedRecovery)
			}
			if test.remoteIntent {
				require.Equal(t, map[string]uint64{relative: 1}, capturedRemote)
			}
			versions, err := store.ListVersions(relative)
			require.NoError(t, err)
			got := make([]string, 0, len(versions))
			for _, version := range versions {
				data, err := os.ReadFile(version.Path)
				require.NoError(t, err)
				got = append(got, string(data))
			}
			require.ElementsMatch(t, test.wantHistory, got)
			if test.customHistoryDir {
				require.Empty(t, mustHistoryVersions(t, root, relative), "custom history must not be written into the sync root")
			}
		})
	}
}

func TestCaptureHistoryFailsWhenConfiguredDirectoryCannotBeCreated(t *testing.T) {
	root := t.TempDir()
	remoteRoot := t.TempDir()
	blockingFile := filepath.Join(t.TempDir(), "not-a-directory")
	require.NoError(t, os.WriteFile(blockingFile, []byte("block"), 0o600))
	cfg := config.DefaultAppConfig()
	remote := config.RcloneRemoteConfig{
		LocalPath: root, RemotePath: "test:sync/",
		FileHistory: config.FileHistoryConfig{Enabled: true, Directory: filepath.Join(blockingFile, "Music.history")},
	}
	cfg.RcloneWatcher.Remotes = []config.RcloneRemoteConfig{remote}
	w, _ := New(&cfg, make(chan struct{}, 1))
	commander := &historyCaptureCommander{remoteRoot: remoteRoot}
	w.commander = commander

	_, _, err := w.captureHistoryBeforeSync(context.Background(), &remote, "config", "rclone")
	require.ErrorContains(t, err, "prepare configured history directory")
	require.Empty(t, commander.calls, "bisync preparation must fail closed before rclone is called")
}

func mustHistoryVersions(t *testing.T, root, relative string) []history.Version {
	t.Helper()
	versions, err := history.ListVersions(root, relative)
	require.NoError(t, err)
	return versions
}
