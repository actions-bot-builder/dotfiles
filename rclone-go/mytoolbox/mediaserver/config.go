// Configuration types for the LAN media server.

package mediaserver

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

const (
	defaultPort        = 18090
	markedFoldersFile  = "marked_folders.json"
	mymediaConfigDir   = "mymedia"
	mediaServerDirName = "media-server"
	configFileName     = "config.json"
)

type ServerConfig struct {
	Port         int      `json:"port,omitempty"`
	ExtraFolders []string `json:"extra_folders"`
}

type MediaRoot struct {
	Index int    `json:"index"`
	Name  string `json:"name"`
	Path  string `json:"path"`
	Extra bool   `json:"extra"`
}

func configFilePath() string {
	dataHome := strings.TrimSpace(os.Getenv("XDG_DATA_HOME"))
	if dataHome == "" || !filepath.IsAbs(dataHome) {
		home, err := os.UserHomeDir()
		if err != nil || home == "" {
			home = os.Getenv("HOME")
		}
		dataHome = filepath.Join(home, ".local", "share")
	}
	return filepath.Join(dataHome, mediaServerDirName, configFileName)
}

func markedFoldersPath() string {
	cfgHome := strings.TrimSpace(os.Getenv("XDG_CONFIG_HOME"))
	if cfgHome == "" || !filepath.IsAbs(cfgHome) {
		home, err := os.UserHomeDir()
		if err != nil || home == "" {
			home = os.Getenv("HOME")
		}
		cfgHome = filepath.Join(home, ".config")
	}
	return filepath.Join(cfgHome, mymediaConfigDir, markedFoldersFile)
}

func LoadServerConfig() (ServerConfig, error) {
	cfg := ServerConfig{Port: defaultPort, ExtraFolders: []string{}}
	data, err := os.ReadFile(configFilePath())
	if errors.Is(err, os.ErrNotExist) {
		return cfg, nil
	}
	if err != nil {
		return cfg, fmt.Errorf("read media-server config: %w", err)
	}
	if err := json.Unmarshal(data, &cfg); err != nil {
		return ServerConfig{Port: defaultPort, ExtraFolders: []string{}}, fmt.Errorf("decode media-server config: %w", err)
	}
	if cfg.Port <= 0 || cfg.Port >= 65536 {
		cfg.Port = defaultPort
	}
	cfg.ExtraFolders = normalizeFolderList(cfg.ExtraFolders)
	return cfg, nil
}

func SaveServerConfig(cfg ServerConfig) error {
	if cfg.Port <= 0 || cfg.Port >= 65536 {
		cfg.Port = defaultPort
	}
	cfg.ExtraFolders = normalizeFolderList(cfg.ExtraFolders)
	data, err := json.MarshalIndent(cfg, "", "  ")
	if err != nil {
		return fmt.Errorf("encode media-server config: %w", err)
	}
	return omnitray.WriteFileAtomic(configFilePath(), append(data, '\n'), 0o644)
}

func AddExtraFolder(dir string) (ServerConfig, bool, error) {
	clean := cleanFolderPath(dir)
	if clean == "" {
		return ServerConfig{}, false, errors.New("folder path is empty")
	}
	info, err := os.Stat(clean)
	if err != nil {
		return ServerConfig{}, false, fmt.Errorf("inspect folder %q: %w", clean, err)
	}
	if !info.IsDir() {
		return ServerConfig{}, false, fmt.Errorf("%q is not a directory", clean)
	}
	cfg, err := LoadServerConfig()
	if err != nil {
		return ServerConfig{}, false, err
	}
	if slices.Contains(cfg.ExtraFolders, clean) {
		return cfg, false, nil
	}
	cfg.ExtraFolders = append(cfg.ExtraFolders, clean)
	if err := SaveServerConfig(cfg); err != nil {
		return ServerConfig{}, false, err
	}
	return cfg, true, nil
}

func RemoveExtraFolder(dir string) (ServerConfig, bool, error) {
	clean := cleanFolderPath(dir)
	cfg, err := LoadServerConfig()
	if err != nil {
		return ServerConfig{}, false, err
	}
	before := len(cfg.ExtraFolders)
	cfg.ExtraFolders = slices.DeleteFunc(cfg.ExtraFolders, func(candidate string) bool {
		return candidate == clean
	})
	if len(cfg.ExtraFolders) == before {
		return cfg, false, nil
	}
	if err := SaveServerConfig(cfg); err != nil {
		return ServerConfig{}, false, err
	}
	return cfg, true, nil
}

func loadMarkedFolders() []string {
	data, err := os.ReadFile(markedFoldersPath())
	if err != nil {
		return nil
	}
	var folders []string
	if err := json.Unmarshal(data, &folders); err != nil {
		return nil
	}
	return normalizeFolderList(folders)
}

func LoadAllMediaRoots() []MediaRoot {
	marked := loadMarkedFolders()
	cfg, _ := LoadServerConfig()
	roots := make([]MediaRoot, 0, len(marked)+len(cfg.ExtraFolders))
	seen := make(map[string]struct{}, len(marked)+len(cfg.ExtraFolders))

	appendRoot := func(path string, extra bool) {
		if _, dup := seen[path]; dup {
			return
		}
		info, err := os.Stat(path)
		if err != nil || !info.IsDir() {
			return
		}
		seen[path] = struct{}{}
		roots = append(roots, MediaRoot{
			Index: len(roots),
			Name:  filepath.Base(path),
			Path:  path,
			Extra: extra,
		})
	}
	for _, path := range marked {
		appendRoot(path, false)
	}
	for _, path := range cfg.ExtraFolders {
		appendRoot(path, true)
	}
	return roots
}

func cleanFolderPath(raw string) string {
	trimmed := strings.TrimSpace(raw)
	if trimmed == "" {
		return ""
	}
	expanded := omnitray.ExpandPath(trimmed)
	if expanded == "" {
		return ""
	}
	return filepath.Clean(expanded)
}

func normalizeFolderList(folders []string) []string {
	cleaned := make([]string, 0, len(folders))
	for _, folder := range folders {
		clean := cleanFolderPath(folder)
		if clean == "" || slices.Contains(cleaned, clean) {
			continue
		}
		cleaned = append(cleaned, clean)
	}
	return cleaned
}
