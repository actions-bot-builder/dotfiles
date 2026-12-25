// Command-line launcher for the rclone plugin's live log viewer.

package main

import (
	"flag"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"

	rcloneconfig "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/rclone"
)

func runFollowLogCommand(args []string, terminal rclone.TerminalRunner) bool {
	if len(args) == 0 || args[0] != "follow-log" {
		return false
	}
	flags := flag.NewFlagSet("follow-log", flag.ContinueOnError)
	flags.SetOutput(io.Discard)
	localPath := flags.String("local-path", "", "remote's configured local path")
	if err := flags.Parse(args[1:]); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(2)
	}
	path := strings.TrimSpace(*localPath)
	if path == "" || !filepath.IsAbs(path) {
		fmt.Fprintln(os.Stderr, "usage: mytoolbox follow-log --local-path ABSOLUTE_PATH")
		os.Exit(2)
	}
	if err := rclone.FollowLog(rcloneconfig.DefaultLogDir(), path, terminal); err != nil {
		fmt.Fprintf(os.Stderr, "follow-log failed: %v\n", err)
		os.Exit(1)
	}
	return true
}
