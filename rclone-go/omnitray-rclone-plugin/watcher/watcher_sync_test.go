package watcher

import (
	"context"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/internal/testutil"
	"github.com/stretchr/testify/require"
)

func historyLogPath(localPath string) string {
	return filepath.Join(config.HistoryDir(), config.GetPathID(localPath)+".log")
}

func TestOnSyncFinishedPopulatesHistoryCache(t *testing.T) {
	isolateXDGDirs(t)
	tmp := t.TempDir()
	statusDir := filepath.Join(tmp, "status")
	cfg := makeCfgWithRemote(t, tmp, statusDir, nil)

	w, _ := New(cfg, make(chan struct{}, 10))
	syncDoneCh := make(chan syncDone, 1)
	aboutDoneCh := make(chan aboutDone, 1)
	lsjsonDoneCh := make(chan lsjsonDone, 1)

	w.onSyncFinished(syncDone{
		localPath: tmp, rootRemote: "test", exitCode: 0, output: "synced",
	}, syncDoneCh, aboutDoneCh, lsjsonDoneCh)

	w.mu.RLock()
	cached := w.state.getRemoteState(tmp).SyncHistory
	w.mu.RUnlock()
	require.NotEmpty(t, cached, "onSyncFinished must leave the in-memory history populated")

	require.NoError(t, os.RemoveAll(filepath.Dir(historyLogPath(tmp))))

	history := w.GetSyncHistory(tmp)
	require.NotEmpty(t, history,
		"GetSyncHistory must serve from the in-memory snapshot; with the journal deleted, an empty result means it fell back to reparsing disk on every tray render")
	require.Equal(t, SyncSuccess, history[0].Result)
}

func TestExitCode9SkipsSnapshotBuildWhenUnchanged(t *testing.T) {
	isolateXDGDirs(t)
	tmp := t.TempDir()
	statusDir := filepath.Join(tmp, "status")
	cfg := makeCfgWithRemote(t, tmp, statusDir, nil)

	w, _ := New(cfg, make(chan struct{}, 10))

	snapshotPath := config.DolphinSnapshotPath(tmp)
	testutil.MustMkdirAll(t, filepath.Dir(snapshotPath))
	testutil.MustWriteFile(t, snapshotPath, []byte("existing snapshot"))

	syncDoneCh := make(chan syncDone, 1)
	aboutDoneCh := make(chan aboutDone, 1)
	lsjsonDoneCh := make(chan lsjsonDone, 1)

	w.onSyncFinished(syncDone{
		localPath: tmp, rootRemote: "test", exitCode: 9, output: "no files transferred",
	}, syncDoneCh, aboutDoneCh, lsjsonDoneCh)

	select {
	case res := <-w.snapshotDoneCh:
		t.Fatalf("exit 9 with no pending paths must not rebuild the snapshot, got build: %+v", res)
	case <-time.After(200 * time.Millisecond):
	}

	data, err := os.ReadFile(snapshotPath)
	require.NoError(t, err)
	require.Equal(t, "existing snapshot", string(data),
		"an unchanged no-op sync must not rewrite the snapshot")
}

func TestExitCode9BuildsSnapshotWhenMissingOrInFlight(t *testing.T) {
	isolateXDGDirs(t)

	newTestWatcher := func(t *testing.T) (*Watcher, string) {
		t.Helper()
		tmp := t.TempDir()
		cfg := makeCfgWithRemote(t, tmp, filepath.Join(t.TempDir(), "status"), nil)
		w, _ := New(cfg, make(chan struct{}, 10))
		return w, tmp
	}

	t.Run("missing snapshot", func(t *testing.T) {
		w, tmp := newTestWatcher(t)
		require.False(t, fileExists(config.DolphinSnapshotPath(tmp)))

		w.onSyncFinished(syncDone{
			localPath: tmp, rootRemote: "test", exitCode: 9, output: "no files transferred",
		}, make(chan syncDone, 1), make(chan aboutDone, 1), make(chan lsjsonDone, 1))

		select {
		case res := <-w.snapshotDoneCh:
			require.Equal(t, tmp, res.localPath)
			require.NoError(t, res.err)
		case <-time.After(2 * time.Second):
			t.Fatal("exit 9 must still build the snapshot when none exists yet")
		}
	})

	t.Run("in-flight pending paths", func(t *testing.T) {
		w, tmp := newTestWatcher(t)
		snapshotPath := config.DolphinSnapshotPath(tmp)
		testutil.MustMkdirAll(t, filepath.Dir(snapshotPath))
		testutil.MustWriteFile(t, snapshotPath, []byte("stale snapshot"))

		w.mu.Lock()
		w.state.getRemoteState(tmp).PendingPaths = map[string]uint64{"changed.txt": 1}
		w.beginPendingSyncLocked(tmp)
		w.mu.Unlock()

		w.onSyncFinished(syncDone{
			localPath: tmp, rootRemote: "test", exitCode: 9, output: "no files transferred",
		}, make(chan syncDone, 1), make(chan aboutDone, 1), make(chan lsjsonDone, 1))

		select {
		case res := <-w.snapshotDoneCh:
			require.Equal(t, tmp, res.localPath)
			require.NoError(t, res.err)
		case <-time.After(2 * time.Second):
			t.Fatal("exit 9 must still build the snapshot when pending paths need acknowledging")
		}
	})
}

func TestCommanderPreservesDeadline(t *testing.T) {
	ctx, cancel := context.WithTimeout(context.Background(), 100*time.Millisecond)
	defer cancel()
	commander := defaultCommander{w: &Watcher{}}
	_, _, err := commander.RunRclone(ctx, "sleep", []string{"5"}, ExecutionOptions{MaxOutputBuffer: 1024})
	require.ErrorIs(t, err, context.DeadlineExceeded)
}
