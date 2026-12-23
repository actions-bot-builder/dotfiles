// Command-line history browsing for mytoolbox.

package main

import (
	"context"
	"flag"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strconv"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/history"
)

func runHistoryCommand(args []string, cfg *config.AppConfig) bool {
	if len(args) == 0 || args[0] != "history" {
		return false
	}
	if len(args) < 2 || args[1] != "restore" {
		fmt.Fprintln(os.Stderr, "usage: mytoolbox history restore --root ROOT --file RELATIVE_PATH --epoch UNIX_NANOSECONDS")
		os.Exit(2)
	}
	flags := flag.NewFlagSet("history restore", flag.ContinueOnError)
	flags.SetOutput(io.Discard)
	rootArg := flags.String("root", "", "configured synchronization root")
	relativePath := flags.String("file", "", "file path relative to the synchronization root")
	epochArg := flags.String("epoch", "", "archive timestamp in Unix nanoseconds")
	if err := flags.Parse(args[2:]); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(2)
	}
	epoch, err := strconv.ParseInt(*epochArg, 10, 64)
	if err != nil || epoch <= 0 {
		fmt.Fprintln(os.Stderr, "invalid history epoch")
		os.Exit(2)
	}
	root, err := filepath.EvalSymlinks(*rootArg)
	if err != nil {
		fmt.Fprintf(os.Stderr, "invalid synchronization root: %v\n", err)
		os.Exit(2)
	}
	var selected *struct {
		path      string
		root      string
		directory string
	}
	for i := range cfg.RcloneWatcher.Remotes {
		remote := &cfg.RcloneWatcher.Remotes[i]
		canonical, err := filepath.EvalSymlinks(remote.LocalPath)
		if err == nil && canonical == root && remote.FileHistory.Enabled {
			selected = &struct {
				path      string
				root      string
				directory string
			}{path: remote.LocalPath, root: canonical, directory: remote.FileHistory.Directory}
			break
		}
	}
	if selected == nil {
		fmt.Fprintln(os.Stderr, "root is not configured with file history enabled")
		os.Exit(2)
	}
	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Minute)
	release, err := history.Lock(ctx, selected.root)
	if err != nil {
		cancel()
		fmt.Fprintf(os.Stderr, "could not acquire synchronization lock: %v\n", err)
		os.Exit(3)
	}
	noOp, err := history.NewStore(selected.root, selected.directory).Restore(*relativePath, epoch)
	release()
	cancel()
	if err != nil {
		fmt.Fprintf(os.Stderr, "history restore failed: %v\n", err)
		os.Exit(4)
	}
	if noOp {
		fmt.Println("selected version already matches the live file")
	} else {
		fmt.Println("local recovery complete; synchronization will run through the configured watcher")
	}
	return true
}
