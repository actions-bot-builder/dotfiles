package rclone

import (
	"context"
	"os"
	"path/filepath"
	"testing"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/stretchr/testify/require"
)

func TestFollowLogPreparesLogAndRunsTailInTerminal(t *testing.T) {
	logDir := t.TempDir()
	localPath := filepath.Join(t.TempDir(), "sync's folder")
	logFile := config.RcloneLogPath(logDir, localPath)
	require.NoError(t, os.MkdirAll(filepath.Dir(logFile), 0o750))
	require.NoError(t, os.WriteFile(logFile, []byte("existing log"), 0o600))

	var got string
	err := FollowLog(logDir, localPath, TerminalRunnerFunc(func(cmd string) error {
		got = cmd
		return nil
	}))
	require.NoError(t, err)
	require.Equal(t, "tail -n 50 -F "+omnitray.ShellQuote(logFile), got)
	require.Contains(t, got, "'\\''", "log paths with quotes must be shell quoted")
	contents, err := os.ReadFile(logFile)
	require.NoError(t, err)
	require.Equal(t, "existing log", string(contents))
}

func TestFollowLogCreatesMissingLogFile(t *testing.T) {
	logDir := t.TempDir()
	localPath := filepath.Join(t.TempDir(), "sync")
	logFile := config.RcloneLogPath(logDir, localPath)

	err := FollowLog(logDir, localPath, TerminalRunnerFunc(func(string) error { return nil }))
	require.NoError(t, err)
	info, err := os.Stat(logFile)
	require.NoError(t, err)
	require.Equal(t, os.FileMode(0o600), info.Mode().Perm())
}

func TestHandleActionFollowLogUsesPluginTerminal(t *testing.T) {
	p := newTestPlugin(nil)
	p.cfg.LogDir = t.TempDir()
	var got string
	p.terminal = TerminalRunnerFunc(func(cmd string) error {
		got = cmd
		return nil
	})
	localPath := filepath.Join(t.TempDir(), "sync")

	p.HandleAction(context.Background(), ActionFollowLog, localPath)

	logFile := config.RcloneLogPath(p.cfg.LogDir, localPath)
	require.Equal(t, "tail -n 50 -F "+omnitray.ShellQuote(logFile), got)
	_, err := os.Stat(logFile)
	require.NoError(t, err)
}
