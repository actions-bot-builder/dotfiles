package watcher

import (
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/links"
	"github.com/stretchr/testify/require"
)

func writeLinkRecord(t *testing.T, dir, name, remoteRoot, shareURL string) string {
	t.Helper()
	require.NoError(t, os.MkdirAll(dir, 0o755))
	data, err := json.Marshal(links.Record{
		Remote:     "dropbox",
		RemoteRoot: remoteRoot,
		Target:     remoteRoot + name,
		URL:        shareURL,
	})
	require.NoError(t, err)
	path := filepath.Join(dir, name)
	require.NoError(t, os.WriteFile(path, data, 0o644))
	return path
}

// A link removed in the provider's web UI only shows up as a 404 on its share
// URL, so the record has to be reconciled after a sync; otherwise the record
// and its Dolphin emblem survive forever.
func TestSuccessfulSyncPrunesShareLinksRevokedOutsideThePlugin(t *testing.T) {
	isolateXDGDirs(t)
	tmp := t.TempDir()
	cfg := makeCfgWithRemote(t, tmp, filepath.Join(t.TempDir(), "status"), nil)
	cfg.DotfilesRepoPath = t.TempDir()

	mux := http.NewServeMux()
	mux.HandleFunc("/gone", func(w http.ResponseWriter, _ *http.Request) {
		http.NotFound(w, nil)
	})
	mux.HandleFunc("/alive", func(w http.ResponseWriter, _ *http.Request) {
		w.WriteHeader(http.StatusOK)
	})
	server := httptest.NewServer(mux)
	t.Cleanup(server.Close)

	dir := cfg.LinksDir()
	gone := writeLinkRecord(t, dir, "gone.json", "test:sync/", server.URL+"/gone")
	alive := writeLinkRecord(t, dir, "alive.json", "test:sync/", server.URL+"/alive")
	otherRemote := writeLinkRecord(t, dir, "other.json", "other:sync/", server.URL+"/gone")

	w, _ := New(cfg, make(chan struct{}, 10))
	w.onSyncFinished(
		syncDone{localPath: tmp, rootRemote: "test", exitCode: 0, output: "synced"},
		make(chan syncDone, 1), make(chan aboutDone, 1), make(chan lsjsonDone, 1),
	)

	require.Eventually(t, func() bool {
		_, err := os.Stat(gone)
		return os.IsNotExist(err)
	}, 5*time.Second, 20*time.Millisecond, "a revoked share must not keep its record after a successful sync")
	require.FileExists(t, alive)
	require.FileExists(t, otherRemote, "a sync of one remote must not prune another remote's links")
}
