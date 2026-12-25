// Terminal and file-manager launch helpers by platform.

package omnitray

import (
	"context"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
)

const (
	termFoot          = "foot"
	termFootclient    = "footclient"
	termKitty         = "kitty"
	termAlacritty     = "alacritty"
	termKonsole       = "konsole"
	termGnomeTerminal = "gnome-terminal"
	termXfce4Terminal = "xfce4-terminal"
	termXterm         = "xterm"
)

func bashCommandArgs(command string) []string {
	return []string{"-c", command}
}

func CopyToClipboard(ctx context.Context, text string) error {
	if _, err := exec.LookPath("wl-copy"); err == nil {
		cmd := exec.CommandContext(ctx, "wl-copy")
		cmd.Stdin = strings.NewReader(text)
		return cmd.Run()
	}
	if _, err := exec.LookPath("xclip"); err == nil {
		cmd := exec.CommandContext(ctx, "xclip", "-selection", "clipboard")
		cmd.Stdin = strings.NewReader(text)
		return cmd.Run()
	}
	if _, err := exec.LookPath("xsel"); err == nil {
		cmd := exec.CommandContext(ctx, "xsel", "--clipboard", "--input")
		cmd.Stdin = strings.NewReader(text)
		return cmd.Run()
	}
	return fmt.Errorf("no clipboard utility found (install wl-clipboard, xclip, or xsel)")
}

func RunSystemCommand(ctx context.Context, command string) error {
	cmd := exec.CommandContext(ctx, "bash", bashCommandArgs(command)...)
	if err := cmd.Start(); err != nil {
		return err
	}
	return releaseStartedProcess(cmd)
}

// terminalArgShapes returns the argument shapes that ask `name` to run
// `bash -c <command>`. Terminals disagree on how they take a command: foot and
// kitty run it directly, alacritty/konsole/xterm accept -e, gnome-terminal only
// takes it after --, and xfce4-terminal wants -x.
func terminalArgShapes(name string, bashInvocation []string) [][]string {
	switch filepath.Base(name) {
	case termFoot, termFootclient, termKitty:
		return [][]string{bashInvocation}
	case termAlacritty, termKonsole, termXterm:
		return [][]string{append([]string{"-e"}, bashInvocation...)}
	case termGnomeTerminal:
		return [][]string{append([]string{"--"}, bashInvocation...)}
	case termXfce4Terminal:
		return [][]string{append([]string{"-x"}, bashInvocation...)}
	default:
		// Unknown terminal: try the common shapes in turn.
		return [][]string{
			append([]string{"-e"}, bashInvocation...),
			append([]string{"--"}, bashInvocation...),
			bashInvocation,
		}
	}
}

func RunTerminal(bashCmd string) error {
	type terminalArgs struct {
		name string
		args []string
	}

	bashInvocation := append([]string{"bash"}, bashCommandArgs(bashCmd)...)

	var terminals []terminalArgs
	addTerminal := func(name string) {
		if name == "" {
			return
		}
		for _, args := range terminalArgShapes(name, bashInvocation) {
			terminals = append(terminals, terminalArgs{name, args})
		}
	}

	if pref := getPreferredTerminal(); pref != "" {
		addTerminal(pref)
	}

	// Foot is the desktop's default terminal; prefer it over a generic TERMINAL
	// environment override (which may point at an editor's terminal such as
	// wezterm). The rest are fallbacks for machines without foot.
	addTerminal(termFoot)
	if envTerminal := os.Getenv("TERMINAL"); envTerminal != "" {
		addTerminal(envTerminal)
	}
	for _, name := range []string{
		termKitty,
		termAlacritty,
		termKonsole,
		termGnomeTerminal,
		termXfce4Terminal,
		termXterm,
	} {
		addTerminal(name)
	}

	for _, terminal := range terminals {
		if _, err := exec.LookPath(terminal.name); err != nil {
			continue
		}
		cmd := exec.CommandContext(context.Background(), terminal.name, terminal.args...)
		if err := cmd.Start(); err == nil {
			return releaseStartedProcess(cmd)
		}
	}
	return ErrNoTerminalFound
}

func OpenURL(url string) error {
	return openWithDefault(url)
}

func OpenPath(path string) error {
	return openWithDefault(path)
}

func OpenInFileManager(path string) {
	if _, err := exec.LookPath("dolphin"); err == nil {
		cmd := exec.CommandContext(context.Background(), "dolphin", "--select", path)
		if err := cmd.Start(); err == nil {
			_ = releaseStartedProcess(cmd)
			return
		}
	}

	parent := filepath.Dir(path)
	if parent == "" {
		parent = "."
	}
	_ = openWithDefault(parent)
}

func openWithDefault(target string) error {
	cmd := exec.CommandContext(context.Background(), "xdg-open", target)
	if err := cmd.Start(); err != nil {
		return err
	}
	return releaseStartedProcess(cmd)
}
