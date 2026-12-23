// Capabilities for rclone public-link sharing.

package config

import (
	"bufio"
	"os"
	"path/filepath"
	"strings"
)

// LinksDir is the dotfiles-sync directory that records public links, or ""
// when the host app was not given a dotfiles checkout.
func (cfg AppConfig) LinksDir() string {
	if strings.TrimSpace(cfg.DotfilesRepoPath) == "" {
		return ""
	}
	return filepath.Join(cfg.DotfilesRepoPath, "rclone-links")
}

// LinkCapabilities describes what "rclone link" can do for a sync root.
// Supported mirrors rclone's PublicLink feature; Expire and Unlink are only set
// for backends whose implementation honours those flags.
type LinkCapabilities struct {
	Supported bool `json:"supported"`
	Expire    bool `json:"expire,omitempty"`
	Unlink    bool `json:"unlink,omitempty"`
}

// rcloneLinkCapabilities maps an rclone backend type to its "rclone link"
// behaviour, checked against rclone v1.73. A backend missing from the map does
// not implement PublicLink, so the Dolphin share action stays hidden instead of
// offering an action that only fails when clicked.
var rcloneLinkCapabilities = map[string]LinkCapabilities{
	"box":        {Supported: true},
	"dropbox":    {Supported: true, Expire: true},
	"jottacloud": {Supported: true, Unlink: true},
	"mega":       {Supported: true},
	"onedrive":   {Supported: true, Expire: true},
	"pcloud":     {Supported: true},
}

// LinkCapabilitiesForBackend reports the link behaviour of an rclone backend
// type. ok is false when the backend has no public-link support.
func LinkCapabilitiesForBackend(backend string) (capabilities LinkCapabilities, ok bool) {
	capabilities, ok = rcloneLinkCapabilities[strings.ToLower(strings.TrimSpace(backend))]
	return capabilities, ok
}

// RcloneBackendType reads "type" from remoteName's section of an rclone config
// file. It returns "" when the file or section is missing: an unconfigured
// remote cannot create links.
func RcloneBackendType(configPath, remoteName string) string {
	remoteName = strings.TrimSpace(remoteName)
	if configPath == "" || remoteName == "" {
		return ""
	}
	file, err := os.Open(configPath)
	if err != nil {
		return ""
	}
	defer func() { _ = file.Close() }()

	scanner := bufio.NewScanner(file)
	inSection := false
	for scanner.Scan() {
		line := strings.TrimSpace(scanner.Text())
		if line == "" || strings.HasPrefix(line, "#") || strings.HasPrefix(line, ";") {
			continue
		}
		if strings.HasPrefix(line, "[") && strings.HasSuffix(line, "]") {
			inSection = strings.TrimSpace(line[1:len(line)-1]) == remoteName
			continue
		}
		key, value, found := strings.Cut(line, "=")
		if !found || !inSection || strings.TrimSpace(key) != "type" {
			continue
		}
		return strings.TrimSpace(value)
	}
	return ""
}
