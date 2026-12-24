package watchlist

import (
	"encoding/json"
	"os"
	"path/filepath"
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/version"
	"github.com/stretchr/testify/require"
)

// The linker writes version.ContractRevision, so a test has to restore it.
func withContractRevision(t *testing.T, revision string) {
	t.Helper()
	previous := version.ContractRevision
	previousCommit := version.GitCommit
	version.ContractRevision = revision
	version.GitCommit = "test-commit"
	t.Cleanup(func() {
		version.ContractRevision = previous
		version.GitCommit = previousCommit
	})
}

func TestRecordContractRevisionPublishesTheStampedRevision(t *testing.T) {
	cache := t.TempDir()
	t.Setenv("XDG_CACHE_HOME", cache)
	withContractRevision(t, "sha256:built-for-this")

	require.NoError(t, core.RecordContractRevision())

	path := filepath.Join(cache, "mymedia", "contract.json")
	payload, err := os.ReadFile(path)
	require.NoError(t, err)

	var marker struct {
		Revision    string `json:"revision"`
		BuildCommit string `json:"build_commit"`
		WrittenAt   string `json:"written_at"`
	}
	require.NoError(t, json.Unmarshal(payload, &marker))
	require.Equal(t, "sha256:built-for-this", marker.Revision)
	require.Equal(t, "test-commit", marker.BuildCommit)
	require.NotEmpty(t, marker.WrittenAt)

	info, err := os.Stat(path)
	require.NoError(t, err)
	require.Equal(t, os.FileMode(0o644), info.Mode().Perm())
}

func TestRecordContractRevisionReplacesAPreviousMarker(t *testing.T) {
	cache := t.TempDir()
	t.Setenv("XDG_CACHE_HOME", cache)
	withContractRevision(t, "sha256:old")
	require.NoError(t, core.RecordContractRevision())

	withContractRevision(t, "sha256:new")
	require.NoError(t, core.RecordContractRevision())

	payload, err := os.ReadFile(filepath.Join(cache, "mymedia", "contract.json"))
	require.NoError(t, err)
	require.Contains(t, string(payload), `"sha256:new"`)
	require.NotContains(t, string(payload), `"sha256:old"`)

	entries, err := os.ReadDir(filepath.Join(cache, "mymedia"))
	require.NoError(t, err)
	require.Len(t, entries, 1)
}

func TestRecordContractRevisionWritesNothingWithoutAStampedBuild(t *testing.T) {
	for _, revision := range []string{"", "unknown"} {
		cache := t.TempDir()
		t.Setenv("XDG_CACHE_HOME", cache)
		withContractRevision(t, revision)

		require.NoError(t, core.RecordContractRevision())

		// Publishing an empty revision would block every client.
		_, err := os.Stat(filepath.Join(cache, "mymedia", "contract.json"))
		require.ErrorIs(t, err, os.ErrNotExist)
	}
}
