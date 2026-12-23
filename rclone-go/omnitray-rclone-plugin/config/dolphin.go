// Dolphin root and places metadata types published by the plugin.

package config

import (
	"bytes"
	"encoding/json"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"slices"
	"strings"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-rclone-plugin/history"
	"github.com/samber/lo"
)

// PlacesBadge is the emblem hint exported for Dolphin's Places panel.
type PlacesBadge string

const (
	PlacesBadgeTracked PlacesBadge = "tracked"
	PlacesBadgePaused  PlacesBadge = "paused"
	PlacesBadgeHold    PlacesBadge = "hold"
	PlacesBadgeError   PlacesBadge = "error"
)

// DolphinRoot represents a single sync root exported for Dolphin overlay plugin consumption.
type DolphinRoot struct {
	Path             string      `json:"path"`
	ConfigIndex      int         `json:"config_index"`
	ConfigLocalPath  string      `json:"config_local_path,omitempty"`
	ConfigRemotePath string      `json:"config_remote_path,omitempty"`
	Excludes         []string    `json:"excludes"`
	CommonExcludes   []string    `json:"common_excludes,omitempty"`
	Conflicts        []string    `json:"conflicts,omitempty"`
	Pending          []string    `json:"pending,omitempty"`
	SnapshotPath     string      `json:"snapshot_path,omitempty"`
	PlacesBadge      PlacesBadge `json:"places_badge,omitempty"`
	// Share-link metadata lets the Dolphin context menu build an rclone
	// command without reading the app's YAML config.
	Remote       string               `json:"remote,omitempty"`
	RemoteRoot   string               `json:"remote_root,omitempty"`
	Backend      string               `json:"backend,omitempty"`
	WebURL       string               `json:"web_url,omitempty"`
	RcloneConfig string               `json:"rclone_config,omitempty"`
	Link         *LinkCapabilities    `json:"link,omitempty"`
	History      *HistoryCapabilities `json:"history,omitempty"`
}

// HistoryCapabilities describes locally available file history.
type HistoryCapabilities struct {
	Enabled       bool   `json:"enabled"`
	Dir           string `json:"dir"`
	RetentionNs   int64  `json:"retention_ns"`
	TimestampUnit string `json:"timestamp_unit"`
}

// DolphinRoots is the structure written to dolphin_roots.json for Dolphin overlay plugin consumption.
type DolphinRoots struct {
	ConfigPath       string        `json:"config_path,omitempty"`
	PendingStatePath string        `json:"pending_state_path,omitempty"`
	LinksDir         string        `json:"links_dir,omitempty"`
	Roots            []DolphinRoot `json:"roots"`
}

// ExtractExcludes extracts --exclude values from an argument list.
func ExtractExcludes(args []string) []string {
	var excludes []string
	for i := 0; i < len(args); i++ {
		if value, ok := strings.CutPrefix(args[i], "--exclude="); ok {
			excludes = append(excludes, value)
			continue
		}
		if args[i] == "--exclude" && i+1 < len(args) {
			excludes = append(excludes, args[i+1])
			i++
		}
	}
	return excludes
}

func BuildDolphinRoots(cfg *AppConfig) DolphinRoots {
	return BuildDolphinRootsWithState(cfg, nil, nil)
}

func BuildDolphinRootsWithState(cfg *AppConfig, conflicts map[string][]string, pending map[string][]string) DolphinRoots {
	commonExcludes := ExtractExcludes(cfg.RcloneWatcher.CommonArgs)
	hostname, _ := os.Hostname()

	var roots []DolphinRoot
	for _, remote := range cfg.RcloneWatcher.Remotes {
		if !EnabledOnHost(&remote, hostname) {
			continue
		}
		deduped := lo.Uniq(append(slices.Clone(commonExcludes), ExtractExcludes(remote.ExtraArgs)...))
		var conflictList []string
		if conflicts != nil {
			conflictList = conflicts[remote.LocalPath]
		}
		roots = append(roots, dolphinRootForRemote(remote, commonExcludes, deduped, conflictList, pending[remote.LocalPath]))
	}

	return DolphinRoots{
		ConfigPath:       cfg.ConfigPath,
		PendingStatePath: DolphinPendingStatePath(cfg.StatusDir),
		LinksDir:         cfg.LinksDir(),
		Roots:            roots,
	}
}

func dolphinRootForRemote(remote RcloneRemoteConfig, commonExcludes, excludes, conflicts, pending []string) DolphinRoot {
	remoteName := GetRootRemote(remote.RemotePath)
	rcloneConfig := GetRcloneConfigPath(remote.LocalPath)
	root := DolphinRoot{
		Path:             remote.LocalPath,
		ConfigIndex:      remote.ConfigIndex,
		ConfigLocalPath:  remote.ConfigLocalPath,
		ConfigRemotePath: remote.ConfigRemotePath,
		Excludes:         excludes,
		CommonExcludes:   slices.Clone(commonExcludes),
		Conflicts:        conflicts,
		Pending:          pending,
		SnapshotPath:     DolphinSnapshotPath(remote.LocalPath),
		Remote:           remoteName,
		RemoteRoot:       remote.RemotePath,
		Backend:          RcloneBackendType(rcloneConfig, remoteName),
		WebURL:           remote.URL,
		RcloneConfig:     rcloneConfig,
	}
	if remote.FileHistory.Enabled {
		store := history.NewStore(remote.LocalPath, remote.FileHistory.Directory)
		patterns, err := store.ExcludePatterns()
		if err != nil {
			slog.Warn("Could not resolve file history exclusions for Dolphin", "root", remote.LocalPath, "error", err)
			patterns = []string{"/.history/**"}
		}
		root.Excludes = lo.Uniq(append(root.Excludes, patterns...))
		if directory, err := store.DirectoryForExport(); err != nil {
			slog.Warn("Could not resolve file history directory for Dolphin", "root", remote.LocalPath, "error", err)
		} else {
			root.History = &HistoryCapabilities{Enabled: true, Dir: directory, RetentionNs: int64(remote.FileHistory.Retention), TimestampUnit: "nanoseconds"}
		}
	}
	if capabilities, ok := LinkCapabilitiesForBackend(root.Backend); ok {
		root.Link = &capabilities
	}
	return root
}

// DolphinSnapshotPath returns the snapshot cache path for one sync root.
func DolphinSnapshotPath(localPath string) string {
	return PluginCacheDir("snapshots", GetPathID(localPath)+".txt")
}

// DolphinPendingStatePath returns the RAM-backed path for hot pending state.
func DolphinPendingStatePath(statusDir string) string {
	return filepath.Join(statusDir, "dolphin_pending_state.json")
}

func DolphinRootsPath() string {
	return PluginCacheDir("dolphin_roots.json")
}

func ExportDolphinRoots(cfg *AppConfig) error {
	return ExportDolphinRootsWithConflicts(cfg, LoadDolphinConflicts())
}

func ExportDolphinRootsWithConflicts(cfg *AppConfig, conflicts map[string][]string) error {
	return ExportDolphinRootsWithState(cfg, conflicts, nil)
}

func ExportDolphinRootsWithState(cfg *AppConfig, conflicts map[string][]string, pending map[string][]string) error {
	roots := BuildDolphinRootsWithState(cfg, conflicts, pending)
	return WriteDolphinRoots(roots)
}

func WriteDolphinRoots(roots DolphinRoots) error {
	path := DolphinRootsPath()

	data, err := json.MarshalIndent(roots, "", "  ")
	if err != nil {
		return fmt.Errorf("failed to serialize dolphin roots: %w", err)
	}

	// Dolphin watches this file; skip the write when nothing changed so its
	// mtime stays a reliable "did anything move?" signal.
	if existing, err := os.ReadFile(path); err == nil && bytes.Equal(existing, data) {
		return nil
	}

	if err := omnitray.WriteFileAtomic(path, data, 0o644); err != nil {
		return fmt.Errorf("failed to atomically write %s: %w", path, err)
	}
	return nil
}

func loadDolphinRoots() *DolphinRoots {
	path := DolphinRootsPath()
	var roots DolphinRoots
	if err := omnitray.ReadJSONFile(path, &roots); err != nil {
		if !os.IsNotExist(err) {
			slog.Warn("Failed to decode dolphin roots cache", "path", path, "error", err)
		}
		return nil
	}
	return &roots
}

// LoadDolphinState reads the persisted dolphin_roots.json and returns
// local_path → conflicts and pending maps.
func LoadDolphinState() (map[string][]string, map[string][]string) {
	roots := loadDolphinRoots()
	if roots == nil {
		return nil, nil
	}

	conflicts := make(map[string][]string)
	pending := make(map[string][]string)
	for _, r := range roots.Roots {
		if len(r.Conflicts) > 0 {
			conflicts[r.Path] = append([]string(nil), r.Conflicts...)
		}
		if len(r.Pending) > 0 {
			pending[r.Path] = append([]string(nil), r.Pending...)
		}
	}
	if len(conflicts) == 0 {
		conflicts = nil
	}
	if len(pending) == 0 {
		pending = nil
	}
	return conflicts, pending
}

// LoadDolphinConflicts reads the persisted dolphin_roots.json and returns a
// local_path → conflicts map.
func LoadDolphinConflicts() map[string][]string {
	conflicts, _ := LoadDolphinState()
	return conflicts
}
