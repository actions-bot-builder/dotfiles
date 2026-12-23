package dotfiles

import (
	"context"
	"encoding/json"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

func readinessTestBootID(t *testing.T) string {
	t.Helper()
	if data, err := os.ReadFile("/proc/sys/kernel/random/boot_id"); err == nil {
		if value := strings.TrimSpace(string(data)); value != "" {
			return value
		}
	}
	t.Setenv("DOTFILES_SYNC_BOOT_ID", "synthetic-boot")
	return "synthetic-boot"
}

func readinessTestPayload(repo, bootID string) map[string]any {
	now := time.Now().UnixNano()
	return map[string]any{
		"schema_version":     1,
		"repo":               repo,
		"boot_id":            bootID,
		"session_id":         "synthetic-session",
		"app":                "gate-test",
		"attempt_started_ns": now,
		"completed_ns":       now + 1,
		"result":             "success",
		"revision":           strings.Repeat("a", 40),
		"branch":             "main",
		"error":              nil,
		"retry_command":      "dotfiles-sync-gate --app gate-test",
	}
}

func writeReadinessTestMarker(t *testing.T, path string, payload any) {
	t.Helper()
	require.NoError(t, os.MkdirAll(filepath.Dir(path), 0o700))
	encoded, err := json.Marshal(payload)
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(path, encoded, 0o600))
}

func TestReadinessConfirmedForBootValidatesMarker(t *testing.T) {
	stateHome := t.TempDir()
	t.Setenv("XDG_STATE_HOME", stateHome)
	repo := t.TempDir()
	canonicalRepo := readinessCanonicalRepo(repo)
	require.NotEmpty(t, canonicalRepo)
	bootID := readinessTestBootID(t)
	markerPath := readinessMarkerPath()
	require.NotEmpty(t, markerPath)

	valid := readinessTestPayload(canonicalRepo, bootID)
	writeReadinessTestMarker(t, markerPath, valid)
	require.True(t, readinessConfirmedForBoot(repo))

	invalidPayloads := map[string]func(map[string]any){
		"stale boot":        func(doc map[string]any) { doc["boot_id"] = "old-boot" },
		"other repo":        func(doc map[string]any) { doc["repo"] = filepath.Join(canonicalRepo, "other") },
		"future schema":     func(doc map[string]any) { doc["schema_version"] = 2 },
		"missing schema":    func(doc map[string]any) { delete(doc, "schema_version") },
		"string schema":     func(doc map[string]any) { doc["schema_version"] = "1" },
		"boolean schema":    func(doc map[string]any) { doc["schema_version"] = true },
		"failure":           func(doc map[string]any) { doc["result"] = "failure" },
		"running":           func(doc map[string]any) { doc["result"] = "running" },
		"bad revision":      func(doc map[string]any) { doc["revision"] = "not-a-revision" },
		"empty branch":      func(doc map[string]any) { doc["branch"] = "  " },
		"missing completed": func(doc map[string]any) { delete(doc, "completed_ns") },
		"negative started":  func(doc map[string]any) { doc["attempt_started_ns"] = -1 },
		"fractional time":   func(doc map[string]any) { doc["completed_ns"] = 1.5 },
		"string time":       func(doc map[string]any) { doc["completed_ns"] = "1" },
		"boolean time":      func(doc map[string]any) { doc["completed_ns"] = true },
		"backwards time": func(doc map[string]any) {
			doc["attempt_started_ns"] = 200
			doc["completed_ns"] = 100
		},
	}
	for name, mutate := range invalidPayloads {
		t.Run(name, func(t *testing.T) {
			payload := readinessTestPayload(canonicalRepo, bootID)
			mutate(payload)
			writeReadinessTestMarker(t, markerPath, payload)
			require.False(t, readinessConfirmedForBoot(repo))
		})
	}

	t.Run("invalid json", func(t *testing.T) {
		require.NoError(t, os.WriteFile(markerPath, []byte("{not json"), 0o600))
		require.False(t, readinessConfirmedForBoot(repo))
	})
	t.Run("trailing json", func(t *testing.T) {
		writeReadinessTestMarker(t, markerPath, valid)
		data, err := os.ReadFile(markerPath)
		require.NoError(t, err)
		require.NoError(t, os.WriteFile(markerPath, append(data, []byte(" {}")...), 0o600))
		require.False(t, readinessConfirmedForBoot(repo))
	})
	t.Run("symlink marker", func(t *testing.T) {
		target := filepath.Join(t.TempDir(), "target.json")
		writeReadinessTestMarker(t, target, valid)
		require.NoError(t, os.Remove(markerPath))
		require.NoError(t, os.Symlink(target, markerPath))
		require.False(t, readinessConfirmedForBoot(repo))
	})
	t.Run("missing marker", func(t *testing.T) {
		require.NoError(t, os.Remove(markerPath))
		require.False(t, readinessConfirmedForBoot(repo))
	})
}

func TestSyncRequiredSkipsNetworkWhenBootReadinessRecorded(t *testing.T) {
	stateHome := t.TempDir()
	t.Setenv("XDG_STATE_HOME", stateHome)
	repo := t.TempDir()
	canonicalRepo := readinessCanonicalRepo(repo)
	require.NotEmpty(t, canonicalRepo)
	bootID := readinessTestBootID(t)
	markerPath := readinessMarkerPath()
	writeReadinessTestMarker(
		t,
		markerPath,
		readinessTestPayload(canonicalRepo, bootID),
	)

	w := NewWatcher(repo)
	require.NoError(t, w.SyncRequired(context.Background()))
}
