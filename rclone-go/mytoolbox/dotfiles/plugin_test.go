package dotfiles

import (
	"context"
	"errors"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
	"github.com/stretchr/testify/require"
)

// TestDotfilesPluginRunFlushesBeforeReturning covers a restart during a pending
// edit: returning before the watcher's shutdown flush lets the process die
// mid-commit and strand .git/index.lock.
func TestDotfilesPluginRunFlushesBeforeReturning(t *testing.T) {
	fixture := newSyncFixture(t, map[string]string{"config.txt": "initial\n"})
	fixture.write(t, fixture.repoPath, "config.txt", "changed before restart\n")

	t.Setenv("XDG_DATA_HOME", t.TempDir())
	cfg := &config.AppConfig{}
	cfg.DotfilesWatcher.Enabled = true
	cfg.DotfilesWatcher.RepoPath = fixture.repoPath
	p := NewDotfilesPlugin(cfg)

	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() {
		defer close(done)
		p.Run(ctx, func() {})
	}()
	// Wait for the watcher's first status instead of sleeping: cancelling before
	// Run passed its startup checks makes it skip flushOnShutdown entirely.
	require.Eventually(t, func() bool {
		return p.watcher.CurrentStatus() == dotfilesStatusWatching
	}, 10*time.Second, 20*time.Millisecond, "the watcher never reached its watching state")
	cancel()

	select {
	case <-done:
	case <-time.After(35 * time.Second):
		t.Fatal("plugin did not wait for the watcher's shutdown flush")
	}

	require.Empty(t, strings.TrimSpace(fixture.git(fixture.repoPath, "status", "--porcelain=v2")),
		"the edit pending at shutdown was not flushed")
	_, err := os.Stat(filepath.Join(fixture.repoPath, gitDirName, dotfilesSyncLock))
	require.NoError(t, err, "the sync never ran, so the shutdown flush was skipped")
}

func TestDotfilesPluginPersistentPausedIcon(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())
	cfg := &config.AppConfig{}
	cfg.DotfilesWatcher.Enabled = true
	cfg.DotfilesWatcher.RepoPath = t.TempDir()
	ctx := context.Background()

	p := NewDotfilesPlugin(cfg)
	require.Equal(t, pluginapi.IconNormal, p.IconContribution())

	p.HandleAction(ctx, actionPause, "")
	require.True(t, p.watcher.IsPaused())
	require.Equal(t, pluginapi.IconPaused, p.IconContribution())
	require.FileExists(t, defaultPauseStatePath())

	// The paused icon and menu state must be restored before Run starts.
	restarted := NewDotfilesPlugin(cfg)
	require.True(t, restarted.watcher.IsPaused())
	require.True(t, restarted.state.paused)
	require.Equal(t, dotfilesStatusPaused, restarted.state.status)
	require.Equal(t, pluginapi.IconPaused, restarted.IconContribution())

	restarted.HandleAction(ctx, actionForceSync, "")
	require.Empty(t, restarted.watcher.syncRequests)

	restarted.HandleAction(ctx, actionResume, "")
	require.False(t, restarted.watcher.IsPaused())
	require.Equal(t, pluginapi.IconNormal, restarted.IconContribution())

	resumed := NewDotfilesPlugin(cfg)
	require.False(t, resumed.watcher.IsPaused())
	require.False(t, resumed.state.paused)
	require.Equal(t, pluginapi.IconNormal, resumed.IconContribution())
}

func TestDotfilesPluginPausedIconPreservesErrorPrecedence(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())
	cfg := &config.AppConfig{}
	cfg.DotfilesWatcher.Enabled = true
	cfg.DotfilesWatcher.RepoPath = t.TempDir()
	p := NewDotfilesPlugin(cfg)
	p.HandleAction(context.Background(), actionPause, "")

	p.mu.Lock()
	p.state.lastError = "rebase failed: merge conflict"
	p.mu.Unlock()

	contribution := p.IconContribution()
	require.True(t, contribution.Has(pluginapi.IconPaused))
	require.True(t, contribution.Has(pluginapi.IconError))
	require.Equal(t, pluginapi.IconError, contribution.HighestSeverity())

	p.mu.Lock()
	p.state.lastError = ""
	p.mu.Unlock()
	require.Equal(t, pluginapi.IconPaused, p.IconContribution())
}

func TestDisabledDotfilesPluginDoesNotContributePausedIcon(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())
	require.NoError(t, savePauseState(defaultPauseStatePath(), true))

	cfg := &config.AppConfig{}
	cfg.DotfilesWatcher.Enabled = false
	p := NewDotfilesPlugin(cfg)
	require.True(t, p.watcher.IsPaused())
	require.Equal(t, pluginapi.IconNormal, p.IconContribution())

	cfg.DotfilesWatcher.Enabled = true
	restarted := NewDotfilesPlugin(cfg)
	require.Equal(t, pluginapi.IconPaused, restarted.IconContribution())
}

func TestDotfilesPluginNotifiesOnSyncError(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())
	p := NewDotfilesPlugin(&config.AppConfig{})
	var notifiedTitle, notifiedBody string
	p.SetNotifyFunc(func(title, body string) {
		notifiedTitle = title
		notifiedBody = body
	})

	if p.watcher.OnSyncError == nil {
		t.Fatal("watcher OnSyncError handler is not wired")
	}
	p.watcher.OnSyncError(errors.New("rebase failed: merge conflict"))

	if notifiedTitle != notifyTitleSyncError {
		t.Fatalf("notified title = %q, want %q", notifiedTitle, notifyTitleSyncError)
	}
	if notifiedBody != "rebase failed: merge conflict" {
		t.Fatalf("notified body = %q, want 'rebase failed: merge conflict'", notifiedBody)
	}
}

func TestDotfilesPluginDoesNotNotifyOnIndexLockError(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())
	p := NewDotfilesPlugin(&config.AppConfig{})
	var notified bool
	p.SetNotifyFunc(func(_, _ string) {
		notified = true
	})

	lockErrors := []string{
		"rebase failed: git rebase --autostash: fatal: Unable to create '/home/testuser/src/dotfiles-sync/.git/index.lock': File exists.",
		"git status: fatal: Unable to create '/tmp/repo/.git/index.lock': File exists.",
		gitIndexLockedMsg,
	}

	if p.watcher.OnSyncError == nil {
		t.Fatal("watcher OnSyncError handler is not wired")
	}
	for _, errMsg := range lockErrors {
		notified = false
		p.watcher.OnSyncError(errors.New(errMsg))
		if notified {
			t.Fatalf("expected no notification for transient index lock error %q", errMsg)
		}
	}
}

func TestDotfilesPluginDoesNotNotifyOnTransientNetworkError(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())
	p := NewDotfilesPlugin(&config.AppConfig{})
	var notified bool
	p.SetNotifyFunc(func(_, _ string) {
		notified = true
	})

	transientErrors := []string{
		"fetch failed: git fetch: fatal: unable to access: Could not resolve host: github.com",
		"push failed: git push: fatal: connection timed out",
		"git fetch: fatal: Could not read from remote repository",
		"fetch failed: network is unreachable",
	}

	if p.watcher.OnSyncError == nil {
		t.Fatal("watcher OnSyncError handler is not wired")
	}
	for _, errMsg := range transientErrors {
		notified = false
		p.watcher.OnSyncError(errors.New(errMsg))
		if notified {
			t.Fatalf("expected no notification for transient network error %q", errMsg)
		}
	}
}

func TestWidgetDataExportsStatusAndLastSync(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())
	cfg := &config.AppConfig{}
	cfg.DotfilesWatcher.Enabled = true
	cfg.DotfilesWatcher.RepoPath = t.TempDir()
	p := NewDotfilesPlugin(cfg)

	syncedAt := time.Date(2026, 12, 8, 10, 30, 0, 0, time.UTC)
	p.mu.Lock()
	p.state.status = dotfilesStatusSynced
	p.state.lastSync = &syncedAt
	p.mu.Unlock()

	data := p.WidgetData()
	require.Equal(t, string(dotfilesStatusSynced), data[widgetKeyDotfilesStatus])
	require.Equal(t, syncedAt.Local().Format(time.RFC3339), data[widgetKeyDotfilesLastSync])
	require.False(t, data[widgetKeyDotfilesPaused].(bool))
	_, hasError := data[widgetKeyDotfilesError]
	require.False(t, hasError)
}

func TestWidgetDataIncludesPausedStateAndDefinitiveError(t *testing.T) {
	t.Setenv("XDG_DATA_HOME", t.TempDir())
	cfg := &config.AppConfig{}
	cfg.DotfilesWatcher.Enabled = true
	cfg.DotfilesWatcher.RepoPath = t.TempDir()
	p := NewDotfilesPlugin(cfg)

	p.mu.Lock()
	p.state.status = dotfilesStatusPaused
	p.state.paused = true
	p.state.lastError = "rebase failed: merge conflict"
	p.mu.Unlock()

	data := p.WidgetData()
	require.Equal(t, string(dotfilesStatusPaused), data[widgetKeyDotfilesStatus])
	require.True(t, data[widgetKeyDotfilesPaused].(bool))
	require.Equal(t, "rebase failed: merge conflict", data[widgetKeyDotfilesError])
	// Never-synced stays an empty string so the widget never parses a zero date.
	require.Equal(t, "", data[widgetKeyDotfilesLastSync])
}

func TestDisabledDotfilesPluginHasNoWidgetData(t *testing.T) {
	p := NewDotfilesPlugin(&config.AppConfig{})
	require.Nil(t, p.WidgetData())
}
