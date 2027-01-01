// Tests for the protected-folder local HTTP control surface.
package protection

import (
	"bytes"
	"context"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"syscall"
	"testing"

	"github.com/stretchr/testify/require"
)

func httpJSONRequest(t *testing.T, client *http.Client, method, url, body string, headers map[string]string) (int, []byte) {
	t.Helper()
	req, err := http.NewRequestWithContext(context.Background(), method, url, bytes.NewBufferString(body))
	require.NoError(t, err)
	if body != "" {
		req.Header.Set("Content-Type", "application/json")
	}
	for key, value := range headers {
		req.Header.Set(key, value)
	}
	resp, err := client.Do(req)
	require.NoError(t, err)
	defer func() { _ = resp.Body.Close() }()
	var payload json.RawMessage
	require.NoError(t, json.NewDecoder(resp.Body).Decode(&payload))
	encoded, err := json.Marshal(payload)
	require.NoError(t, err)
	return resp.StatusCode, encoded
}

func TestProtectionHTTPControl(t *testing.T) {
	root, folder := createMediaFolders(t)
	marker := filepath.Join(root, "marked_folders.json")
	writeMarkers(t, marker, []string{})
	manager := newTestManager(t, marker, filepath.Join(root, "state"))
	server := httptest.NewServer(NewHTTPHandler(manager))
	defer server.Close()
	client := server.Client()

	// Browser-originated mutations are rejected before reaching the manager.
	statusCode, _ := httpJSONRequest(t, client, http.MethodPost, server.URL+"/api/protection/protect",
		`{"path":`+mustJSON(t, folder)+`}`, map[string]string{"Origin": "https://example.test"})
	require.Equal(t, http.StatusForbidden, statusCode)
	require.Empty(t, manager.List())

	statusCode, body := httpJSONRequest(t, client, http.MethodGet, server.URL+"/api/protection/status", "", nil)
	require.Equal(t, http.StatusOK, statusCode)
	var status Status
	require.NoError(t, json.Unmarshal(body, &status))
	require.True(t, status.Available)
	require.Equal(t, ".!qB", status.TempSuffix)
	require.Empty(t, status.Folders)

	statusCode, body = httpJSONRequest(t, client, http.MethodPost, server.URL+"/api/protection/protect",
		`{"path":`+mustJSON(t, folder)+`}`, nil)
	require.Equal(t, http.StatusOK, statusCode)
	require.NoError(t, json.Unmarshal(body, &status))
	require.Len(t, status.Folders, 1)
	require.True(t, status.Folders[0].Protected)

	statusCode, body = httpJSONRequest(t, client, http.MethodGet,
		server.URL+"/api/protection/check?path="+filepath.Join(folder, "Movie.mkv"), "", nil)
	require.Equal(t, http.StatusOK, statusCode)
	var check struct {
		Protected bool        `json:"protected"`
		Folder    *FolderView `json:"folder"`
	}
	require.NoError(t, json.Unmarshal(body, &check))
	require.True(t, check.Protected)
	require.NotNil(t, check.Folder)
	require.Equal(t, folder, check.Folder.CanonicalPath)

	movie := filepath.Join(folder, "Movie.mkv")
	statusCode, _ = httpJSONRequest(t, client, http.MethodPost, server.URL+"/api/protection/delete",
		`{"paths":[`+mustJSON(t, movie)+`],"confirm":false}`, nil)
	require.Equal(t, http.StatusBadRequest, statusCode)
	require.FileExists(t, movie)

	statusCode, body = httpJSONRequest(t, client, http.MethodPost, server.URL+"/api/protection/delete",
		`{"paths":[`+mustJSON(t, movie)+`],"confirm":true}`, nil)
	require.Equal(t, http.StatusOK, statusCode)
	require.Contains(t, string(body), `"deleted":1`)
	require.NoFileExists(t, movie)
	require.ErrorIs(t, os.Remove(filepath.Join(folder, "Movie.srt")), syscall.EPERM)

	statusCode, body = httpJSONRequest(t, client, http.MethodPost, server.URL+"/api/protection/unprotect",
		`{"path":`+mustJSON(t, folder)+`}`, nil)
	require.Equal(t, http.StatusOK, statusCode)
	require.NoError(t, json.Unmarshal(body, &status))
	require.Empty(t, status.Folders)
	require.FileExists(t, filepath.Join(folder, "Movie.srt"))

	statusCode, body = httpJSONRequest(t, client, http.MethodPost, server.URL+"/api/protection/recover", `{}`, nil)
	require.Equal(t, http.StatusOK, statusCode)
	require.Contains(t, string(body), `"available":true`)
}

func mustJSON(t *testing.T, value any) string {
	t.Helper()
	data, err := json.Marshal(value)
	require.NoError(t, err)
	return strings.TrimSpace(string(data))
}
