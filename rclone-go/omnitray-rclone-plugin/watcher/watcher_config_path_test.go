package watcher

import (
	"os"
	"path/filepath"
	"testing"

	"github.com/stretchr/testify/require"
)

func TestRcloneConfigPathResolvesOncePerRemote(t *testing.T) {
	configHome := t.TempDir()
	t.Setenv("XDG_CONFIG_HOME", configHome)
	w, _, _, _ := newMarkerWatcher(t, nil)
	localPath := t.TempDir()

	path := w.rcloneConfigPath(localPath)
	require.Equal(t, filepath.Join(configHome, "rclone", "configs"), filepath.Dir(path))

	// Status emissions ask for this path constantly, so it is cached. Point the
	// config at a real file after the first lookup: an uncached lookup would
	// follow the new symlink, the cached one keeps the resolved path stable.
	realConfig := filepath.Join(t.TempDir(), "real.conf")
	require.NoError(t, os.WriteFile(realConfig, []byte("[remote]\ntype = mega\n"), 0o644))
	require.NoError(t, os.MkdirAll(filepath.Dir(path), 0o755))
	require.NoError(t, os.Symlink(realConfig, path))

	require.Equal(t, path, w.rcloneConfigPath(localPath))
}
