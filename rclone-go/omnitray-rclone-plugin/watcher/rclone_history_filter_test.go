package watcher

import (
	"context"
	"errors"
	"os"
	"os/exec"
	"path/filepath"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/history"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/internal/testenv"
)

func TestRcloneBisyncExcludesHistoryFilesAndEmptyDirectories(t *testing.T) {
	rclone, err := exec.LookPath("rclone")
	if err != nil {
		t.Skip("rclone is not installed")
	}

	tests := []struct {
		name           string
		directory      string
		absoluteInRoot bool
	}{
		{name: "default directory"},
		{name: "custom relative directory", directory: "HistoryStore"},
		{name: "custom absolute directory inside root", absoluteInRoot: true},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			root, err := os.MkdirTemp(testenv.RAMRoot(), "rclone-history-")
			if err != nil {
				t.Fatal(err)
			}
			t.Cleanup(func() { _ = os.RemoveAll(root) })
			local := filepath.Join(root, "local")
			remote := filepath.Join(root, "remote")
			workdir := filepath.Join(root, "bisync-state")
			configPath := filepath.Join(root, "rclone.conf")
			if err := os.MkdirAll(local, 0o755); err != nil {
				t.Fatal(err)
			}
			historyDirectory := test.directory
			if test.absoluteInRoot {
				historyDirectory = filepath.Join(local, "Music.history")
			}
			store := history.NewStore(local, historyDirectory)
			historyRoot, err := store.DirectoryPath()
			if err != nil {
				t.Fatal(err)
			}
			if err := os.MkdirAll(filepath.Join(historyRoot, "Artist", "Empty"), 0o700); err != nil {
				t.Fatal(err)
			}
			if err := os.MkdirAll(filepath.Join(local, "Artist", "Empty"), 0o755); err != nil {
				t.Fatal(err)
			}
			for path, contents := range map[string]string{
				filepath.Join(local, "song.mp3"):                   "version",
				filepath.Join(local, "keep.txt"):                   "unchanged",
				filepath.Join(historyRoot, "Artist", "song.mp3.1"): "old version",
			} {
				if err := os.WriteFile(path, []byte(contents), 0o600); err != nil {
					t.Fatal(err)
				}
			}
			if err := os.WriteFile(configPath, nil, 0o600); err != nil {
				t.Fatal(err)
			}
			if err := os.MkdirAll(workdir, 0o700); err != nil {
				t.Fatal(err)
			}
			if err := os.MkdirAll(remote, 0o755); err != nil {
				t.Fatal(err)
			}

			ctx, cancel := context.WithTimeout(context.Background(), 30*time.Second)
			defer cancel()
			args := []string{
				"--config", configPath,
				"bisync", local, remote,
				"--workdir", workdir,
				"--resync", "--resync-mode", "newer",
				"--create-empty-src-dirs",
			}
			patterns, err := store.ExcludePatterns()
			if err != nil {
				t.Fatal(err)
			}
			for _, pattern := range patterns {
				args = append(args, "--exclude", pattern)
			}
			output, err := exec.CommandContext(ctx, rclone, args...).CombinedOutput()
			if err != nil {
				t.Fatalf("rclone bisync failed: %v\n%s", err, output)
			}

			relativeHistory, err := filepath.Rel(local, historyRoot)
			if err != nil {
				t.Fatal(err)
			}
			if _, err := os.Stat(filepath.Join(remote, relativeHistory)); !errors.Is(err, os.ErrNotExist) {
				t.Fatalf("remote history tree exists or could not be checked: %v", err)
			}
			if info, err := os.Stat(filepath.Join(remote, "Artist", "Empty")); err != nil || !info.IsDir() {
				t.Fatalf("normal empty directory was not replicated: info=%v err=%v", info, err)
			}
		})
	}
}
