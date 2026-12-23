package watchlist

import (
	"os"
	"path/filepath"
	"sync"
	"testing"

	"github.com/stretchr/testify/require"
)

func TestHiddenFileConcurrentEditsAndExternalReplacement(t *testing.T) {
	dir := t.TempDir()
	useTestStorage(t, dir)
	path := filepath.Join(dir, hiddenFilename)
	require.NoError(t, setHidden("tt1000001", false))
	require.NoFileExists(t, path)

	var edits sync.WaitGroup
	errors := make(chan error, 2)
	edits.Go(func() { errors <- setHidden("tt1000002", true) })
	edits.Go(func() { errors <- setHidden("tt1000001", true) })
	edits.Wait()
	close(errors)
	for err := range errors {
		require.NoError(t, err)
	}
	data, err := os.ReadFile(path)
	require.NoError(t, err)
	require.JSONEq(t, `["tt1000001","tt1000002"]`, string(data))

	require.NoError(t, os.WriteFile(path, []byte(`["tt1000003"]`), 0o644))
	ids, err := loadHidden()
	require.NoError(t, err)
	require.Equal(t, []string{"tt1000003"}, ids)

	require.NoError(t, setHidden("tt1000003", false))
	ids, err = loadHidden()
	require.NoError(t, err)
	require.Equal(t, []string{}, ids)
}
