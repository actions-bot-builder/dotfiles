package protection

import (
	"encoding/json"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

func TestRegistryRoundTripPreservesUnknownFields(t *testing.T) {
	path := filepath.Join(t.TempDir(), RegistryFilename)
	original := `{
  "data_revision": 1,
  "future_top": {"keep": true},
  "folders": {
    "id1": {
      "id": "id1",
      "path": "/media/a",
      "canonical_path": "/media/a",
      "mount_point": "/media/a",
      "source": "mpv",
      "state": "PROTECTED",
      "future_nested": {"value": 7}
    }
  }
}`
	require.NoError(t, os.WriteFile(path, []byte(original), 0o600))
	registry := LoadRegistry(path)
	require.False(t, registry.ReadOnly)
	require.NoError(t, registry.LoadError)
	require.Equal(t, RegistryRevision, registry.DataRevision)
	require.Contains(t, registry.Unknown, "future_top")
	require.Contains(t, registry.Unknown, "future_top")
	folder := registry.Folders["id1"]
	require.Contains(t, folder.Unknown, "future_nested")

	now := time.Date(2027, 1, 1, 12, 0, 0, 0, time.UTC)
	registry.Folders["id2"] = Folder{
		ID: "id2", Path: "/media/b", CanonicalPath: "/media/b", MountPoint: "/media/b",
		Source: SourceManual, State: StateDiscovered, CreatedAt: now, UpdatedAt: now,
	}
	require.NoError(t, registry.Save(path))

	var saved map[string]json.RawMessage
	data, err := os.ReadFile(path)
	require.NoError(t, err)
	require.NoError(t, json.Unmarshal(data, &saved))
	require.JSONEq(t, `{"keep": true}`, string(saved["future_top"]))
	var folders map[string]map[string]json.RawMessage
	require.NoError(t, json.Unmarshal(saved["folders"], &folders))
	require.JSONEq(t, `{"value": 7}`, string(folders["id1"]["future_nested"]))
	require.Contains(t, folders, "id2")

	reloaded := LoadRegistry(path)
	require.False(t, reloaded.ReadOnly)
	require.Len(t, reloaded.Folders, 2)
	require.Contains(t, reloaded.Unknown, "future_top")
	require.Contains(t, reloaded.Folders["id1"].Unknown, "future_nested")
}

func TestRegistryLegacyRevisionMigratesIdempotently(t *testing.T) {
	path := filepath.Join(t.TempDir(), RegistryFilename)
	legacy := `{"folders":{"id1":{"id":"id1","path":"/media/a","canonical_path":"/media/a","mount_point":"/media/a","source":"mpv","state":"PROTECTED"}}}`
	require.NoError(t, os.WriteFile(path, []byte(legacy), 0o600))
	registry := LoadRegistry(path)
	require.False(t, registry.ReadOnly)
	require.Equal(t, RegistryRevision, registry.DataRevision)
	require.NoError(t, registry.Save(path))
	first, err := os.ReadFile(path)
	require.NoError(t, err)
	require.Contains(t, string(first), `"data_revision": 1`)

	reloaded := LoadRegistry(path)
	require.False(t, reloaded.ReadOnly)
	require.NoError(t, reloaded.Save(path))
	second, err := os.ReadFile(path)
	require.NoError(t, err)
	require.JSONEq(t, string(first), string(second))
}

func TestRegistryRefusesFutureAndCorruptRevisions(t *testing.T) {
	cases := []struct {
		name    string
		content string
	}{
		{"future revision", `{"data_revision":2,"folders":{}}`},
		{"negative revision", `{"data_revision":-1,"folders":{}}`},
		{"fractional revision", `{"data_revision":1.5,"folders":{}}`},
		{"boolean revision", `{"data_revision":true,"folders":{}}`},
		{"string revision", `{"data_revision":"1","folders":{}}`},
		{"null revision", `{"data_revision":null,"folders":{}}`},
		{"malformed JSON", `{"data_revision":1,"folders":`},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			path := filepath.Join(t.TempDir(), RegistryFilename)
			require.NoError(t, os.WriteFile(path, []byte(tc.content), 0o600))
			registry := LoadRegistry(path)
			require.True(t, registry.ReadOnly)
			require.Error(t, registry.LoadError)
			require.ErrorIs(t, registry.Save(path), registry.LoadError)
			after, err := os.ReadFile(path)
			require.NoError(t, err)
			require.Equal(t, tc.content, string(after), "refused write must preserve the original bytes")
		})
	}
}

func TestRegistryMissingFileStartsFresh(t *testing.T) {
	path := filepath.Join(t.TempDir(), RegistryFilename)
	registry := LoadRegistry(path)
	require.False(t, registry.ReadOnly)
	require.Equal(t, RegistryRevision, registry.DataRevision)
	require.Empty(t, registry.Folders)
	require.NoError(t, registry.Save(path))
	saved := LoadRegistry(path)
	require.False(t, saved.ReadOnly)
	require.Equal(t, RegistryRevision, saved.DataRevision)
}
