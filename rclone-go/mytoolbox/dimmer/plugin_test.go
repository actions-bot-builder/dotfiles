package dimmer

import (
	"net"
	"os"
	"path/filepath"
	"testing"

	"github.com/stretchr/testify/require"
)

// trapWlDim installs a wl-dim stub on PATH that records every invocation via
// sentinel, so tests can prove whether queryState forked.
func trapWlDim(t *testing.T) string {
	t.Helper()

	sentinel := filepath.Join(t.TempDir(), "wl-dim-invoked")
	binDir := t.TempDir()
	// PATH holds only binDir, so the stub must not rely on external binaries
	// like touch; ": >" creates the sentinel with a shell builtin.
	script := "#!/bin/sh\n: > '" + sentinel + "'\nexit 99\n"
	require.NoError(t, os.WriteFile(filepath.Join(binDir, "wl-dim"), []byte(script), 0o755))

	t.Setenv("PATH", binDir)
	return sentinel
}

func TestQueryStateDoesNotForkWhenSocketAbsent(t *testing.T) {
	t.Setenv("XDG_RUNTIME_DIR", t.TempDir())
	sentinel := trapWlDim(t)

	p := NewDimmerPlugin()
	running, alpha := p.queryState(t.Context())

	require.False(t, running, "no wl-dimmer.sock means the dimmer is off")
	require.Equal(t, 0.5, alpha)
	require.NoFileExists(t, sentinel,
		"queryState must not fork wl-dim while the dimmer is off; this ran every 3s for 321MB of churn per 12h")
}

func TestQueryStateForksWhenSocketPresent(t *testing.T) {
	runtimeDir := t.TempDir()
	t.Setenv("XDG_RUNTIME_DIR", runtimeDir)
	sentinel := trapWlDim(t)

	listenConfig := net.ListenConfig{}
	listener, err := listenConfig.Listen(t.Context(), "unix", filepath.Join(runtimeDir, "wl-dimmer.sock"))
	require.NoError(t, err)
	t.Cleanup(func() { _ = listener.Close() })

	p := NewDimmerPlugin()
	running, alpha := p.queryState(t.Context())

	require.True(t, running)
	require.Equal(t, 0.5, alpha, "the stub emits no Alpha line, so the default must hold")
	require.FileExists(t, sentinel, "queryState must still query wl-dim while the dimmer is running")
}
