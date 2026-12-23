// watchlistd serves the watchlist API without a desktop or tray session.
package main

import (
	"context"
	"errors"
	"flag"
	"fmt"
	"log/slog"
	"os"
	"os/signal"
	"path/filepath"
	runtimedebug "runtime/debug"
	"syscall"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/desktopnotify"
	"github.com/actions-bot-builder/dotfiles/libs/go-common/versioncheck"
	watchlist "github.com/actions-bot-builder/dotfiles/watchlistd"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/config"
	"github.com/actions-bot-builder/dotfiles/watchlistd/internal/version"
)

const pruneJournalCommand = "prune-journal"

func main() {
	os.Exit(run())
}

// run returns the exit code instead of calling os.Exit so deferred cleanup (the
// signal context) always runs.
func run() int {
	if len(os.Args) > 1 && os.Args[1] == pruneJournalCommand {
		if err := runPruneJournal(os.Args[2:]); err != nil {
			fmt.Fprintln(os.Stderr, err)
			return 1
		}
		return 0
	}
	configPath := flag.String("config", "", "mytoolbox YAML config (defaults to the user config)")
	debug := flag.Bool("debug", false, "enable debug logging")
	flag.Parse()
	if *debug {
		slog.SetLogLoggerLevel(slog.LevelDebug)
	}
	// Keep idle Go heap overhead tight; torrent streaming raises the soft memory
	// limit for its piece cache.
	if os.Getenv("GOGC") == "" {
		runtimedebug.SetGCPercent(25)
	}
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()

	cfg, err := config.Load(*configPath)
	if err == nil {
		err = version.VerifyWatchlistContract(ctx, cfg.DotfilesWatcher.RepoPath, cfg.Watchlist.ContractRepoURL)
	}
	if err == nil && ctx.Err() == nil {
		if err := desktopnotify.NotifyDevStartup(ctx, "watchlistd", desktopnotify.DevNotifyIDWatchlistd); err != nil {
			slog.Warn("watchlistd development notification failed", "error", err)
		}
		versioncheck.StartStartup(ctx, versioncheck.StartupOptions{
			AppName: "watchlistd",
			Build: versioncheck.Build{
				Component: "watchlistd",
				Version:   version.Version,
				Commit:    version.GitCommit,
				Branch:    version.GitBranch,
				Channel:   version.BuildChannel,
			},
		})
		watchlist.ConfigureTorrentHeapLimit()
		err = watchlist.NewDaemon(cfg).Run(ctx)
	}
	if err != nil {
		slog.Error("watchlistd failed", "error", err)
		return 1
	}
	return 0
}

func runPruneJournal(args []string) error {
	flags := flag.NewFlagSet(pruneJournalCommand, flag.ContinueOnError)
	nodeID := flags.String("node", "", "orphaned journal node id")
	rootDir := flags.String("root", "", "watchlist storage directory (defaults to ~/.config/mymedia)")
	configPath := flags.String("config", "", "mytoolbox YAML config (defaults to the user config)")
	retired := flags.Bool("retired", false, "confirm the node is retired when its lease file is missing")
	if err := flags.Parse(args); err != nil {
		return err
	}
	if *nodeID == "" {
		return errors.New("prune-journal requires --node")
	}
	if *rootDir == "" {
		configDir, err := os.UserConfigDir()
		if err != nil {
			return fmt.Errorf("resolve config directory: %w", err)
		}
		*rootDir = filepath.Join(configDir, "mymedia")
	}
	cfg, err := config.Load(*configPath)
	if err != nil {
		return fmt.Errorf("load lease repository configuration: %w", err)
	}
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	if err := watchlist.PruneJournal(ctx, *rootDir, *nodeID, cfg.Watchlist.LeaseRepoPath, *retired); err != nil {
		return err
	}
	fmt.Printf("Pruned compacted journal for %s.\n", *nodeID)
	return nil
}
