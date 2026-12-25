package main

import (
	"context"
	"os"
	"path/filepath"
	"reflect"
	"strconv"
	"testing"
	"testing/synctest"
	"time"

	toolboxconfig "github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	rcloneconfig "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/history"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/rclone"
)

func TestWakeTriggersOnceAfterSuspend(t *testing.T) {
	synctest.Test(t, func(t *testing.T) {
		ctx, cancel := context.WithCancel(context.Background())
		defer cancel()
		start := time.Now()
		wakes := make(chan struct{}, 4)
		go watchForResume(ctx, func() (time.Duration, error) {
			elapsed := time.Since(start)
			if elapsed >= time.Minute+5*time.Second {
				elapsed += time.Hour
			}
			return elapsed, nil
		}, func() { wakes <- struct{}{} })
		synctest.Wait()
		time.Sleep(time.Minute)
		synctest.Wait()
		if len(wakes) != 0 {
			t.Fatalf("ordinary ticks triggered %d resumes", len(wakes))
		}
		time.Sleep(10 * time.Second)
		synctest.Wait()
		if len(wakes) != 1 {
			t.Fatalf("suspend triggered %d resumes, want 1", len(wakes))
		}
		time.Sleep(time.Minute)
		synctest.Wait()
		if len(wakes) != 1 {
			t.Fatalf("one suspend triggered %d resumes", len(wakes))
		}
	})
}

func TestHistoryRestoreCommand(t *testing.T) {
	tests := []struct {
		name             string
		prefix           []string
		current          string
		archived         string
		wantCurrent      string
		wantPendingPaths []string
		wantHandled      bool
	}{
		{
			name:             "restores and queues Box sync protection",
			current:          "current",
			archived:         "older",
			wantCurrent:      "older",
			wantPendingPaths: []string{"Artist/song.mp3"},
			wantHandled:      true,
		},
		{
			name:             "global config option before command",
			prefix:           []string{"--config", "mytoolbox-test.yaml"},
			current:          "current",
			archived:         "older",
			wantCurrent:      "older",
			wantPendingPaths: []string{"Artist/song.mp3"},
			wantHandled:      true,
		},
		{
			name:             "identical version is a no-op",
			current:          "same",
			archived:         "same",
			wantCurrent:      "same",
			wantPendingPaths: nil,
			wantHandled:      true,
		},
		{
			name:        "unrelated command is not handled",
			current:     "current",
			archived:    "older",
			wantCurrent: "current",
		},
	}

	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			tmp := t.TempDir()
			t.Setenv("TMPDIR", filepath.Join(tmp, "tmp"))
			t.Setenv("XDG_STATE_HOME", filepath.Join(tmp, "state"))
			if err := os.MkdirAll(os.Getenv("TMPDIR"), 0o700); err != nil {
				t.Fatal(err)
			}
			if err := os.MkdirAll(os.Getenv("XDG_STATE_HOME"), 0o700); err != nil {
				t.Fatal(err)
			}

			root := filepath.Join(tmp, "Music")
			relative := filepath.Join("Artist", "song.mp3")
			live := filepath.Join(root, relative)
			archiveDir := filepath.Join(root, history.DirectoryName, filepath.Dir(relative))
			if err := os.MkdirAll(filepath.Dir(live), 0o755); err != nil {
				t.Fatal(err)
			}
			if err := os.MkdirAll(archiveDir, 0o700); err != nil {
				t.Fatal(err)
			}
			if err := os.WriteFile(live, []byte(test.current), 0o644); err != nil {
				t.Fatal(err)
			}
			const epoch int64 = 1796385600123456789
			archiveName, err := history.ArchiveName(filepath.Base(relative), epoch)
			if err != nil {
				t.Fatal(err)
			}
			if err := os.WriteFile(filepath.Join(archiveDir, archiveName), []byte(test.archived), 0o600); err != nil {
				t.Fatal(err)
			}

			cfg := &toolboxconfig.AppConfig{RcloneWatcher: rcloneconfig.RcloneWatcherConfig{
				Remotes: []rcloneconfig.RcloneRemoteConfig{{
					LocalPath: root,
					FileHistory: rcloneconfig.FileHistoryConfig{
						Enabled: true,
					},
				}},
			}}
			args := append([]string(nil), test.prefix...)
			args = append(args, "history", "restore", "--root", root, "--file", filepath.ToSlash(relative), "--epoch", strconv.FormatInt(epoch, 10))
			if !test.wantHandled {
				args = []string{"status"}
			}
			commandArgs, _, _ := parseGlobalCLIArgs(args)
			if got := runHistoryCommand(commandArgs, cfg); got != test.wantHandled {
				t.Fatalf("runHistoryCommand() = %v, want %v", got, test.wantHandled)
			}
			contents, err := os.ReadFile(live)
			if err != nil {
				t.Fatal(err)
			}
			if string(contents) != test.wantCurrent {
				t.Fatalf("live contents = %q, want %q", contents, test.wantCurrent)
			}
			pending, err := history.PendingSyncPaths(root)
			if err != nil {
				t.Fatal(err)
			}
			if len(pending) != len(test.wantPendingPaths) {
				t.Fatalf("pending paths = %v, want %v", pending, test.wantPendingPaths)
			}
			for i := range pending {
				if pending[i] != test.wantPendingPaths[i] {
					t.Fatalf("pending paths = %v, want %v", pending, test.wantPendingPaths)
				}
			}
		})
	}
}

func TestFollowLogCommand(t *testing.T) {
	localPath := filepath.Join(t.TempDir(), "sync")
	logFile := rcloneconfig.RcloneLogPath(rcloneconfig.DefaultLogDir(), localPath)
	t.Cleanup(func() { _ = os.Remove(logFile) })
	var got string
	terminal := rclone.TerminalRunnerFunc(func(cmd string) error {
		got = cmd
		return nil
	})

	commandArgs, _, _ := parseGlobalCLIArgs([]string{"--debug", "follow-log", "--local-path", localPath})
	if !runFollowLogCommand(commandArgs, terminal) {
		t.Fatalf("runFollowLogCommand() did not handle follow-log")
	}
	want := "tail -n 50 -F " + omnitray.ShellQuote(logFile)
	if got != want {
		t.Fatalf("terminal command = %q, want %q", got, want)
	}
	if _, err := os.Stat(logFile); err != nil {
		t.Fatalf("live log file was not prepared: %v", err)
	}
	if runFollowLogCommand([]string{"status"}, terminal) {
		t.Fatalf("runFollowLogCommand() handled unrelated commands")
	}
}

func TestParseGlobalCLIArgsPreservesHistoryOptionValues(t *testing.T) {
	tests := []struct {
		name       string
		args       []string
		wantArgs   []string
		wantConfig string
		wantDebug  bool
	}{
		{
			name:       "config and debug before command",
			args:       []string{"--config", "settings.yaml", "--debug", "history", "restore", "--file", "song.mp3"},
			wantArgs:   []string{"history", "restore", "--file", "song.mp3"},
			wantConfig: "settings.yaml",
			wantDebug:  true,
		},
		{
			name:     "global option spelling can be a file value",
			args:     []string{"history", "restore", "--file", "--debug"},
			wantArgs: []string{"history", "restore", "--file", "--debug"},
		},
		{
			name:     "global option spelling can be a follow-log value",
			args:     []string{"follow-log", "--local-path", "--debug"},
			wantArgs: []string{"follow-log", "--local-path", "--debug"},
		},
	}
	for _, test := range tests {
		t.Run(test.name, func(t *testing.T) {
			gotArgs, gotConfig, gotDebug := parseGlobalCLIArgs(test.args)
			if !reflect.DeepEqual(gotArgs, test.wantArgs) || gotConfig != test.wantConfig || gotDebug != test.wantDebug {
				t.Fatalf("parseGlobalCLIArgs() = (%q, %q, %v), want (%q, %q, %v)", gotArgs, gotConfig, gotDebug, test.wantArgs, test.wantConfig, test.wantDebug)
			}
		})
	}
}
