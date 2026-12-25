package omnitray

import (
	"os"
	"path/filepath"
	"reflect"
	"testing"
	"time"
)

func TestTerminalArgShapes(t *testing.T) {
	bashInvocation := []string{"bash", "-c", "echo hi"}

	tests := []struct {
		name string
		want [][]string
	}{
		{termFoot, [][]string{bashInvocation}},
		{termFootclient, [][]string{bashInvocation}},
		{termKitty, [][]string{bashInvocation}},
		{termAlacritty, [][]string{{"-e", "bash", "-c", "echo hi"}}},
		{termKonsole, [][]string{{"-e", "bash", "-c", "echo hi"}}},
		{termGnomeTerminal, [][]string{{"--", "bash", "-c", "echo hi"}}},
		{termXfce4Terminal, [][]string{{"-x", "bash", "-c", "echo hi"}}},
		{"some-terminal", [][]string{
			{"-e", "bash", "-c", "echo hi"},
			{"--", "bash", "-c", "echo hi"},
			{"bash", "-c", "echo hi"},
		}},
	}

	for _, tc := range tests {
		t.Run(tc.name, func(t *testing.T) {
			got := terminalArgShapes(tc.name, bashInvocation)
			if !reflect.DeepEqual(got, tc.want) {
				t.Fatalf("terminalArgShapes(%q) = %q, want %q", tc.name, got, tc.want)
			}
		})
	}
}

// RunTerminal has to launch foot with the bare command, not another terminal and
// not the xterm-style -e flag foot only tolerates for compatibility.
func TestRunTerminalUsesFoot(t *testing.T) {
	binDir := t.TempDir()
	argsPath := filepath.Join(t.TempDir(), "foot-args")
	footPath := filepath.Join(binDir, "foot")
	script := "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$FOOT_ARGS_PATH\" && : > \"${FOOT_ARGS_PATH}.done\"\n"
	if err := os.WriteFile(footPath, []byte(script), 0o755); err != nil {
		t.Fatalf("write fake foot: %v", err)
	}
	t.Setenv("PATH", binDir)
	t.Setenv("TERMINAL", "")
	t.Setenv("FOOT_ARGS_PATH", argsPath)
	SetPreferredTerminal("")
	t.Cleanup(func() { SetPreferredTerminal("") })

	if err := RunTerminal("echo hi"); err != nil {
		t.Fatalf("RunTerminal: %v", err)
	}

	deadline := time.Now().Add(time.Second)
	for {
		if _, err := os.Stat(argsPath + ".done"); err == nil {
			data, err := os.ReadFile(argsPath)
			if err != nil {
				t.Fatalf("read foot arguments: %v", err)
			}
			if got, want := string(data), "bash\n-c\necho hi\n"; got != want {
				t.Fatalf("foot arguments = %q, want %q", got, want)
			}
			return
		}
		if time.Now().After(deadline) {
			t.Fatalf("fake foot was not invoked")
		}
		time.Sleep(time.Millisecond)
	}
}

func TestRunTerminalPrefersFootOverTerminalEnv(t *testing.T) {
	binDir := t.TempDir()
	footMarker := filepath.Join(t.TempDir(), "foot-marker")
	weztermMarker := filepath.Join(t.TempDir(), "wezterm-marker")
	for name, markerVar := range map[string]string{"foot": "FOOT_MARKER", "wezterm": "WEZTERM_MARKER"} {
		script := "#!/bin/sh\n: > \"$" + markerVar + "\"\n"
		if err := os.WriteFile(filepath.Join(binDir, name), []byte(script), 0o755); err != nil {
			t.Fatalf("write fake %s: %v", name, err)
		}
	}
	t.Setenv("PATH", binDir)
	t.Setenv("TERMINAL", "wezterm")
	t.Setenv("FOOT_MARKER", footMarker)
	t.Setenv("WEZTERM_MARKER", weztermMarker)
	SetPreferredTerminal("")
	t.Cleanup(func() { SetPreferredTerminal("") })

	if err := RunTerminal("echo hi"); err != nil {
		t.Fatalf("RunTerminal: %v", err)
	}

	deadline := time.Now().Add(time.Second)
	for {
		if _, err := os.Stat(footMarker); err == nil {
			break
		}
		if time.Now().After(deadline) {
			t.Fatalf("fake foot was not invoked")
		}
		time.Sleep(time.Millisecond)
	}
	if _, err := os.Stat(weztermMarker); err == nil {
		t.Fatalf("RunTerminal used TERMINAL=wezterm instead of foot")
	}
}

func TestOpenInFileManagerSelectsExactPathInDolphin(t *testing.T) {
	binDir := t.TempDir()
	argsPath := filepath.Join(t.TempDir(), "dolphin-args")
	dolphinPath := filepath.Join(binDir, "dolphin")
	script := "#!/bin/sh\nprintf '%s\\n' \"$@\" > \"$DOLPHIN_ARGS_PATH\" && : > \"${DOLPHIN_ARGS_PATH}.done\"\n"
	if err := os.WriteFile(dolphinPath, []byte(script), 0o755); err != nil {
		t.Fatalf("write fake Dolphin: %v", err)
	}
	t.Setenv("PATH", binDir)
	t.Setenv("DOLPHIN_ARGS_PATH", argsPath)

	wantPath := "/home/testuser/sync-root/shared-config/.machine-specific/host-a/.config/rclone/configs/~_Dropbox_sync.conf"
	OpenInFileManager(wantPath)

	deadline := time.Now().Add(time.Second)
	for {
		if _, err := os.Stat(argsPath + ".done"); err == nil {
			data, err := os.ReadFile(argsPath)
			if err != nil {
				t.Fatalf("read Dolphin arguments: %v", err)
			}
			if got, want := string(data), "--select\n"+wantPath+"\n"; got != want {
				t.Fatalf("Dolphin arguments = %q, want %q", got, want)
			}
			return
		}
		if time.Now().After(deadline) {
			t.Fatalf("fake Dolphin was not invoked")
		}
		time.Sleep(time.Millisecond)
	}
}
