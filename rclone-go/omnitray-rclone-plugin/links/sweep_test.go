package links

import (
	"context"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"testing"

	"github.com/stretchr/testify/require"
)

func writeRecord(t *testing.T, dir, name, remoteRoot, shareURL string) string {
	t.Helper()
	data, err := json.Marshal(Record{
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

func shareServer(t *testing.T) *httptest.Server {
	t.Helper()
	mux := http.NewServeMux()
	mux.HandleFunc("/alive", func(_ http.ResponseWriter, _ *http.Request) {})
	mux.HandleFunc("/gone", func(w http.ResponseWriter, _ *http.Request) {
		http.Error(w, "not found", http.StatusNotFound)
	})
	mux.HandleFunc("/gone410", func(w http.ResponseWriter, _ *http.Request) {
		http.Error(w, "gone", http.StatusGone)
	})
	mux.HandleFunc("/forbidden", func(w http.ResponseWriter, _ *http.Request) {
		http.Error(w, "forbidden", http.StatusForbidden)
	})
	mux.HandleFunc("/broken", func(w http.ResponseWriter, _ *http.Request) {
		http.Error(w, "boom", http.StatusInternalServerError)
	})
	mux.HandleFunc("/head-rejected", func(w http.ResponseWriter, r *http.Request) {
		if r.Method == http.MethodHead {
			w.WriteHeader(http.StatusMethodNotAllowed)
			return
		}
		http.Error(w, "not found", http.StatusNotFound)
	})
	mux.HandleFunc("/head-rejected-alive", func(w http.ResponseWriter, r *http.Request) {
		if r.Method == http.MethodHead {
			w.WriteHeader(http.StatusMethodNotAllowed)
			return
		}
		w.WriteHeader(http.StatusOK)
	})
	server := httptest.NewServer(mux)
	t.Cleanup(server.Close)
	return server
}

func TestSweepRemovesOnlyRevokedSharesOfTheSyncedRemote(t *testing.T) {
	server := shareServer(t)
	dir := t.TempDir()

	gone := writeRecord(t, dir, "gone.json", "dropbox:sync/", server.URL+"/gone")
	gone410 := writeRecord(t, dir, "gone410.json", "dropbox:sync", server.URL+"/gone410")
	alive := writeRecord(t, dir, "alive.json", "dropbox:sync/", server.URL+"/alive")
	otherRoot := writeRecord(t, dir, "other.json", "dropbox:other/", server.URL+"/gone")
	malformed := filepath.Join(dir, "malformed.json")
	require.NoError(t, os.WriteFile(malformed, []byte("{not json"), 0o644))

	removed, err := Sweep(context.Background(), dir, "dropbox:sync/", server.Client())
	require.NoError(t, err)
	require.ElementsMatch(t, []string{"gone.json", "gone410.json"}, removed)

	require.NoFileExists(t, gone)
	require.NoFileExists(t, gone410)
	require.FileExists(t, alive)
	require.FileExists(t, otherRoot, "another remote's records must not be probed away")
	require.FileExists(t, malformed, "an unreadable record must not be deleted")
}

func TestSweepKeepsSharesItCannotVerify(t *testing.T) {
	server := shareServer(t)
	dir := t.TempDir()

	paths := []string{
		writeRecord(t, dir, "forbidden.json", "example-remote:sync/", server.URL+"/forbidden"),
		writeRecord(t, dir, "broken.json", "example-remote:sync/", server.URL+"/broken"),
		writeRecord(t, dir, "unreachable.json", "example-remote:sync/", "http://127.0.0.1:1/share"),
		writeRecord(t, dir, "not-http.json", "example-remote:sync/", "ftp://example.invalid/share"),
	}

	removed, err := Sweep(context.Background(), dir, "example-remote:sync/", server.Client())
	require.NoError(t, err)
	require.Empty(t, removed, "only a definitive 404/410 may delete a record")
	for _, path := range paths {
		require.FileExists(t, path)
	}
}

func TestSweepFallsBackToGetWhenHeadIsRejected(t *testing.T) {
	server := shareServer(t)
	dir := t.TempDir()

	gone := writeRecord(t, dir, "gone.json", "pcloud:sync/", server.URL+"/head-rejected")
	alive := writeRecord(t, dir, "alive.json", "pcloud:sync/", server.URL+"/head-rejected-alive")

	removed, err := Sweep(context.Background(), dir, "pcloud:sync/", server.Client())
	require.NoError(t, err)
	require.Equal(t, []string{"gone.json"}, removed)
	require.NoFileExists(t, gone)
	require.FileExists(t, alive)
}

func TestSweepKeepsARecordRecreatedDuringTheProbe(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "replaced.json")
	var serverURL string

	mux := http.NewServeMux()
	mux.HandleFunc("/old", func(w http.ResponseWriter, r *http.Request) {
		replacement, err := json.Marshal(Record{
			RemoteRoot: "box:sync/",
			Target:     "box:sync/report.pdf",
			URL:        serverURL + "/new",
		})
		if err != nil {
			t.Errorf("marshal replacement record: %v", err)
		}
		// A new share for the same target lands while the old URL is probed.
		if err := os.WriteFile(path, replacement, 0o644); err != nil {
			t.Errorf("replace record: %v", err)
		}
		http.NotFound(w, r)
	})
	server := httptest.NewServer(mux)
	t.Cleanup(server.Close)
	serverURL = server.URL

	writeRecord(t, dir, "replaced.json", "box:sync/", server.URL+"/old")

	removed, err := Sweep(context.Background(), dir, "box:sync/", server.Client())
	require.NoError(t, err)
	require.Empty(t, removed)

	kept, ok := readEntry(dir, "replaced.json")
	require.True(t, ok)
	require.Equal(t, server.URL+"/new", kept.URL, "the record must not be deleted after it was recreated")
}

func TestSweepWithoutStoreOrRootIsANoop(t *testing.T) {
	removed, err := Sweep(context.Background(), "", "dropbox:sync/", nil)
	require.NoError(t, err)
	require.Empty(t, removed)

	removed, err = Sweep(context.Background(), t.TempDir(), "", nil)
	require.NoError(t, err)
	require.Empty(t, removed)
}
