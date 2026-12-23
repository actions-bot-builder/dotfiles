package testenv

import (
	"os"
	"os/exec"
	"path/filepath"
	"testing"
)

func TestExecutableTempDirRunsCommandShims(t *testing.T) {
	binDir := ExecutableTempDir(t)
	shim := filepath.Join(binDir, "rclone")
	if err := os.WriteFile(shim, []byte("#!/bin/sh\nprintf 'shim ran\\n'\n"), 0o700); err != nil {
		t.Fatal(err)
	}

	output, err := exec.Command(shim).Output()
	if err != nil {
		t.Fatal(err)
	}
	if string(output) != "shim ran\n" {
		t.Fatalf("unexpected shim output %q", output)
	}
}
