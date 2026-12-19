// MyToolbox — system tray app for rclone bisync, dotfiles, and Twitch notifications.
package main

import (
	"context"
	"fmt"
	"log/slog"
	"net/http"
	"os"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/backup"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/dimmer"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/dotfiles"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/l4d2"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/lansync"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/mediaserver"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/notifications"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/telegramfilter"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/twitch"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/updates"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/utilities"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/version"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/versioncheck"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	rcloneconfig "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/rclone"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/watcher"

	_ "net/http/pprof" // #nosec G108 -- pprof is an intentional, menu-accessible feature
)

const (
	requiredConfigVersion = 1
	appDisplayName        = "MyToolbox"
)

func main() {
	args, configPath, debugMode := parseGlobalCLIArgs(os.Args[1:])

	level := slog.LevelInfo
	if debugMode {
		level = slog.LevelDebug
	}
	slog.SetDefault(slog.New(slog.NewTextHandler(os.Stderr, &slog.HandlerOptions{Level: level})))

	var cfg *config.AppConfig
	var err error
	if configPath != "" {
		cfg, err = config.Load(configPath)
	} else {
		cfg, err = config.Load("")
	}
	if err != nil {
		slog.Error("Failed to load configuration", "error", err)
		os.Exit(1)
	}

	if cfg.App.ConfigVersion != requiredConfigVersion {
		if cfg.App.ConfigVersion < requiredConfigVersion {
			fmt.Fprintf(os.Stderr, "Config Mismatch: Binary requires v%d, found v%d. Please update config.yaml.\n",
				requiredConfigVersion, cfg.App.ConfigVersion)
		} else {
			fmt.Fprintf(os.Stderr, "Binary Mismatch: Config is v%d, binary expects v%d. Please update the binary.\n",
				cfg.App.ConfigVersion, requiredConfigVersion)
		}
		os.Exit(1)
	}

	if runHistoryCommand(args, cfg) {
		return
	}
	if runTelegramFilterCommand(args, cfg) {
		return
	}

	omnitray.SetDefaultNotificationAppName(appDisplayName)

	switch {
	case strings.HasSuffix(version.GitCommit, versioncheck.DirtySuffix):
		slog.Warn("MyToolbox running from a dirty git tree. Skipping remote version check.")
		omnitray.SendNotificationCustom("MyToolbox (Development)", "Using development build of mytoolbox (dirty git tree).\nRemote version checks are bypassed.", 2, 0)
	case version.GitBranch != "" && version.GitBranch != versioncheck.ReleaseBranch:
		slog.Warn("MyToolbox running from non-main branch. Skipping remote version check.", "branch", version.GitBranch)
		omnitray.SendNotificationCustom("MyToolbox (Development)", fmt.Sprintf("Using development build of mytoolbox (branch %s).\nRemote version checks are bypassed.", version.GitBranch), 2, 0)
	default:
		vcClient := versioncheck.NewClient(nil)
		repoPath := omnitray.ExpandPath(cfg.DotfilesWatcher.RepoPath)
		verdict := vcClient.VerifyStartup(context.Background(), repoPath, versioncheck.Build{
			Commit: version.GitCommit,
			Branch: version.GitBranch,
		})

		if !verdict.Run {
			slog.Error("Version mismatch detected! Halting plugin initialization.",
				"local", verdict.LocalCommit, "remote", verdict.RemoteCommit,
				"relation", verdict.Order, "reason", verdict.Reason)
			omnitray.SendNotificationCustom(appDisplayName, "Version mismatch! Local build is out of date.\nPlease pull latest dotfiles commit and rebuild mytoolbox.", 2, 0)

			mismatchPlugin := versioncheck.NewMismatchPlugin(verdict.LocalCommit, verdict.RemoteCommit)
			mismatchPlugin.SetReason(verdict.Reason)
			builder := omnitray.NewAppBuilder(appDisplayName).
				WithPlugin(mismatchPlugin)
			builder.Run()
			os.Exit(1)
		}
		if verdict.Notice != "" {
			slog.Debug("VersionCheck: remote checks skipped", "reason", verdict.Notice)
		}
	}

	rcloneCfg, err := config.InitRcloneConfig(cfg)
	if err != nil {
		slog.Error("Failed to initialize rclone configuration", "error", err)
		os.Exit(1)
	}

	dotfilesPlugin := dotfiles.NewDotfilesPlugin(cfg)
	// A failed or timed-out dotfiles-sync update must never fall through to
	// normal startup: all apps share this checkout across machines.
	if cfg.DotfilesWatcher.Enabled && cfg.DotfilesWatcher.RepoPath != "" {
		ctx, cancel := context.WithTimeout(context.Background(), 120*time.Second)
		slog.Info("Synchronizing dotfiles-sync before starting MyToolbox...", "repo", cfg.DotfilesWatcher.RepoPath)
		syncErr := dotfilesPlugin.GetWatcher().SyncRequired(ctx)
		cancel()
		if syncErr != nil {
			slog.Error("Required dotfiles-sync synchronization failed; refusing to start", "error", syncErr)
			omnitray.SendNotificationCustom(appDisplayName, fmt.Sprintf("dotfiles-sync synchronization failed: %v\nFix the sync and restart MyToolbox.", syncErr), 2, 0)
			os.Exit(1)
		}
		slog.Info("dotfiles-sync synchronization completed successfully")
	}

	if err := rcloneconfig.ExportDolphinRoots(rcloneCfg); err != nil {
		slog.Error("Failed to export dolphin roots", "error", err)
	}

	slog.Info("MyToolbox starting")

	rclonePlugin := rclone.NewRclonePlugin(rcloneCfg)
	w := rclonePlugin.GetWatcher()

	lanManager, err := lansync.NewManager(18080, func(remotePath string) {
		for _, remote := range w.Cfg.RcloneWatcher.Remotes {
			if strings.TrimRight(remote.RemotePath, "/") == strings.TrimRight(remotePath, "/") {
				slog.Debug("Triggering peer sync for remote", "local_path", remote.LocalPath)
				w.TriggerPeerSync(remote.LocalPath)
			}
		}
	})
	if err != nil {
		slog.Error("Failed to initialize LAN sync manager; refusing to start without lock coordination", "error", err)
		omnitray.SendNotificationCustom(appDisplayName, "Failed to bind LAN sync coordinator on port 18080. Exiting to prevent concurrent uncoordinated syncs.", 2, 0)
		os.Exit(1)
	}

	go lanManager.Run(context.Background())
	w.SetOnSyncSuccess(func(_ string, remotePath string) {
		slog.Debug("Sync succeeded locally, broadcasting to peers", "remote_path", remotePath)
		lanManager.TriggerSync(remotePath)
	})
	w.SetSyncLocker(lanManager)

	builder := omnitray.NewAppBuilder(appDisplayName).
		WithIconTheme(omnitray.IconTheme{
			Normal:  cfg.Icons.Default,
			Paused:  cfg.Icons.Paused,
			Warning: "dialog-warning",
			Error:   cfg.Icons.Fail,
		}).
		// Status JSON is regenerated on every tray refresh: use RAM to avoid
		// NVMe/SSD churn. Falls back to os.TempDir() on non-Linux.
		WidgetStatusPath(rcloneconfig.DefaultShmPath("mytoolbox-status.json"))

	dotfilesPlugin.GetWatcher().SetOnSyncSuccess(func() {
		ctx, cancel := context.WithTimeout(context.Background(), 3*time.Second)
		defer cancel()
		req, err := http.NewRequestWithContext(ctx, http.MethodPost, "http://127.0.0.1:8787/internal/dotfiles-synced", nil)
		if err != nil {
			return
		}
		client := http.Client{Transport: &http.Transport{DisableKeepAlives: true}}
		if resp, err := client.Do(req); err == nil {
			httputil.Close(resp.Body, "mytoolbox: failed to close dotfiles-synced response body")
		}
	})
	go runSleepResumeDetector(context.Background(), w, dotfilesPlugin)

	go func() {
		// Bound the profiler with a header timeout: it is reachable from the tray
		// menu and must not be able to hold a connection open indefinitely.
		pprofServer := &http.Server{
			Addr:              "localhost:6060",
			ReadHeaderTimeout: 5 * time.Second,
		}
		slog.Info("Starting pprof server", "error", pprofServer.ListenAndServe())
	}()

	builder = builder.WithPlugin(rclonePlugin)
	builder = builder.WithPlugin(twitch.NewTwitchPlugin(cfg))
	builder = builder.WithPlugin(telegramfilter.NewPlugin(cfg))
	builder = builder.WithPlugin(l4d2.NewL4D2Plugin())
	builder = builder.WithPlugin(dotfilesPlugin)
	builder = builder.WithPlugin(backup.NewBackupPlugin(cfg))
	builder = builder.WithPlugin(updates.NewUpdatesPlugin(cfg))
	builder = builder.WithPlugin(dimmer.NewDimmerPlugin())
	builder = builder.WithPlugin(notifications.NewPlugin(cfg))
	builder = builder.WithPlugin(mediaserver.NewPlugin())
	builder = builder.WithPlugin(utilities.NewUtilitiesPlugin(cfg))

	builder.Run()
}

func parseGlobalCLIArgs(args []string) ([]string, string, bool) {
	commandArgs := make([]string, 0, len(args))
	var configPath string
	debugMode := false
	for index := 0; index < len(args); index++ {
		switch args[index] {
		case "--debug":
			debugMode = true
		case "--config":
			if index+1 < len(args) {
				configPath = args[index+1]
				index++
			} else {
				commandArgs = append(commandArgs, args[index])
			}
		case "--root", "--file", "--epoch":
			commandArgs = append(commandArgs, args[index])
			if index+1 < len(args) {
				index++
				commandArgs = append(commandArgs, args[index])
			}
		default:
			commandArgs = append(commandArgs, args[index])
		}
	}
	return commandArgs, configPath, debugMode
}

func runSleepResumeDetector(ctx context.Context, w *watcher.Watcher, dfPlugin *dotfiles.DotfilesPlugin) {
	watchForResume(ctx, bootTime, func() {
		// Cloud listen sockets usually die during suspend without the child
		// exiting, so restart the listeners rather than waiting out the backoff.
		w.RestartRemoteChangeListeners()
		for _, remote := range w.Cfg.RcloneWatcher.Remotes {
			if watcher.IsRemoteEnabled(&remote) {
				w.TriggerSync(remote.LocalPath)
			}
		}
		if dfPlugin != nil && dfPlugin.GetWatcher() != nil {
			dfPlugin.GetWatcher().ForceSync()
		}
	})
}

// Compare a suspend-aware clock with Go's monotonic elapsed time. A busy
// process may miss ticks while awake, which should not restart listeners.
func watchForResume(ctx context.Context, bootNow func() (time.Duration, error), onResume func()) {
	previousBoot, err := bootNow()
	haveSample := err == nil
	previousTick := time.Now()
	omnitray.Every(ctx, 5*time.Second, func() {
		boot, err := bootNow()
		if err != nil {
			return
		}
		now := time.Now()
		suspended := boot - previousBoot - now.Sub(previousTick)
		previousBoot, previousTick = boot, now
		if !haveSample {
			haveSample = true
			return
		}
		if suspended >= time.Second {
			slog.Info("System resumed, triggering synchronization", "suspended", suspended)
			if omnitray.SleepContext(ctx, 3*time.Second) {
				onResume()
			}
		}
	})
}
