package omnitray

import (
	"context"
	"fmt"
	"os"
	"os/exec"
	"testing"
	"time"

	"github.com/stretchr/testify/require"
)

// The tray runs for days and opens a helper per notification action. Releasing
// the handle without waiting leaves each one a zombie until the tray exits.
func TestReleaseStartedProcessReapsTheChild(t *testing.T) {
	cmd := exec.CommandContext(context.Background(), "true")
	require.NoError(t, cmd.Start())
	pid := cmd.Process.Pid
	require.NoError(t, releaseStartedProcess(cmd))

	deadline := time.Now().Add(5 * time.Second)
	for {
		_, err := os.Stat(fmt.Sprintf("/proc/%d", pid))
		if os.IsNotExist(err) {
			return
		}
		if time.Now().After(deadline) {
			t.Fatalf("child %d was still present after release; it was not reaped", pid)
		}
		time.Sleep(10 * time.Millisecond)
	}
}
