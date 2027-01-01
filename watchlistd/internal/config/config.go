// Package config reads the watchlist settings from the shared services YAML.
package config

import (
	"errors"
	"fmt"
	"net/url"
	"os"
	"path/filepath"
	"strings"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"gopkg.in/yaml.v3"
)

const defaultLeaseRepo = "~/.local/share/watchlistd/leases"

// Settings is the daemon's view of config.yaml. Toolbox-only keys are ignored,
// so the daemon can start without configuring or validating any tray plugins.
type Settings struct {
	DotfilesWatcher struct {
		RepoPath string `yaml:"repo_path"`
	} `yaml:"dotfiles_watcher"`
	Watchlist struct {
		LeaseRepoPath   string `yaml:"lease_repo_path"`
		ContractRepoURL string `yaml:"contract_repo_url"`
	} `yaml:"watchlist"`
	TwitchNotifier struct {
		ClientID     string `yaml:"client_id"`
		ClientSecret string `yaml:"client_secret"`
	} `yaml:"twitch_notifier"`
	Protection struct {
		// TempSuffix is the case-sensitive suffix of qBittorrent incomplete files.
		TempSuffix string `yaml:"temp_suffix"`
	} `yaml:"protection"`
}

func Load(path string) (*Settings, error) {
	if path == "" {
		if syncRoot := omnitray.ExpandPath(strings.TrimSpace(os.Getenv("DOTFILES_SYNC_REPO"))); syncRoot != "" {
			syncConfig := filepath.Join(syncRoot, "config.yaml")
			if info, err := os.Stat(syncConfig); err == nil && info.Mode().IsRegular() {
				if file, err := os.Open(syncConfig); err == nil {
					_ = file.Close()
					path = syncConfig
				}
			}
		}
		if path == "" {
			dir, err := os.UserConfigDir()
			if err != nil {
				return nil, fmt.Errorf("locate user config: %w", err)
			}
			path = filepath.Join(dir, "mytoolbox", "config.yaml")
		}
	}
	data, err := os.ReadFile(path)
	if err != nil && !errors.Is(err, os.ErrNotExist) {
		return nil, fmt.Errorf("read %s: %w", path, err)
	}

	cfg := &Settings{}
	cfg.Watchlist.LeaseRepoPath = defaultLeaseRepo
	if err == nil {
		if err := yaml.Unmarshal(data, cfg); err != nil {
			return nil, fmt.Errorf("parse %s: %w", path, err)
		}
	}
	cfg.DotfilesWatcher.RepoPath = omnitray.ExpandPath(strings.TrimSpace(cfg.DotfilesWatcher.RepoPath))
	cfg.Watchlist.LeaseRepoPath = omnitray.ExpandPath(strings.TrimSpace(cfg.Watchlist.LeaseRepoPath))
	if cfg.Watchlist.LeaseRepoPath == "" {
		return nil, fmt.Errorf("watchlist.lease_repo_path must not be empty")
	}
	cfg.Watchlist.ContractRepoURL = strings.TrimSpace(cfg.Watchlist.ContractRepoURL)
	if cfg.Watchlist.ContractRepoURL != "" {
		parsed, parseErr := url.Parse(cfg.Watchlist.ContractRepoURL)
		if parseErr != nil || (parsed.Scheme != "http" && parsed.Scheme != "https") || parsed.Host == "" {
			return nil, fmt.Errorf("watchlist.contract_repo_url must be an HTTP(S) URL")
		}
	}
	return cfg, nil
}
