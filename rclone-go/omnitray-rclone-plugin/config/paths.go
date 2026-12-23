// Default configuration, cache, log and shared-memory paths.

package config

import (
	"context"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"time"
)

// DefaultLogDir prefers /dev/shm (RAM-backed, cleared on reboot), else the temp dir.
func DefaultLogDir() string {
	if info, err := os.Stat("/dev/shm"); err == nil && info.IsDir() {
		return "/dev/shm"
	}
	return os.TempDir()
}

// DefaultShmPath joins subpath under /dev/shm when available, else temp dir.
func DefaultShmPath(subpath string) string {
	if info, err := os.Stat("/dev/shm"); err == nil && info.IsDir() {
		return filepath.Join("/dev/shm", subpath)
	}
	return filepath.Join(os.TempDir(), subpath)
}

// XDGCacheDir is os.UserCacheDir ($XDG_CACHE_HOME on Linux), falling back to temp dir.
func XDGCacheDir() string {
	if dir, err := os.UserCacheDir(); err == nil {
		return dir
	}
	return os.TempDir()
}

// XDGConfigDir is os.UserConfigDir ($XDG_CONFIG_HOME on Linux), falling back to temp dir.
func XDGConfigDir() string {
	if dir, err := os.UserConfigDir(); err == nil {
		return dir
	}
	return os.TempDir()
}

// XDGDataDir is $XDG_DATA_HOME, or ~/.local/share.
func XDGDataDir() string {
	if v := os.Getenv("XDG_DATA_HOME"); v != "" {
		return v
	}
	home, _ := os.UserHomeDir()
	return filepath.Join(home, ".local", "share")
}

// PluginCacheDir returns a path under $XDG_CACHE_HOME/omnitray-rclone-plugin.
func PluginCacheDir(elem ...string) string {
	parts := append([]string{XDGCacheDir(), PluginDirName}, elem...)
	return filepath.Join(parts...)
}

// PluginDataDir returns a path under $XDG_DATA_HOME/omnitray-rclone-plugin.
func PluginDataDir(elem ...string) string {
	parts := append([]string{XDGDataDir(), PluginDirName}, elem...)
	return filepath.Join(parts...)
}

// HistoryDir returns the directory holding per-remote sync and deletion logs.
func HistoryDir() string {
	return PluginDataDir("history")
}

// RcloneLogPath returns the live rclone log file path for a remote inside logDir.
func RcloneLogPath(logDir, localPath string) string {
	return filepath.Join(logDir, fmt.Sprintf("omnitray-rclone-%s.log", GetPathID(localPath)))
}

// GetPathID builds a filename-safe ID: separators → _, ":" dropped, home prefix → "~".
func GetPathID(localPath string) string {
	home, _ := os.UserHomeDir()
	pathID := localPath
	if home != "" && (pathID == home || strings.HasPrefix(pathID, home+string(os.PathSeparator))) {
		pathID = "~" + pathID[len(home):]
	}
	pathID = strings.ReplaceAll(pathID, "/", "_")
	pathID = strings.ReplaceAll(pathID, "\\", "_")
	pathID = strings.ReplaceAll(pathID, ":", "")
	return pathID
}

// GetDisplayName strips the home prefix from a path for display.
func GetDisplayName(localPath string) string {
	home, _ := os.UserHomeDir()
	sep := string(os.PathSeparator)
	homePrefix := home + sep
	if home != "" && strings.HasPrefix(localPath, homePrefix) {
		return localPath[len(homePrefix):]
	}
	return localPath
}

// GetRcloneConfigPath is the per-remote rclone config path, with symlinks resolved.
func GetRcloneConfigPath(localPath string) string {
	name := GetPathID(localPath)
	path := filepath.Join(XDGConfigDir(), "rclone", "configs", name+".conf")
	if resolved, err := filepath.EvalSymlinks(path); err == nil {
		return resolved
	}
	// File may not exist yet (pre-connect), so resolve its parent directory instead.
	dir := filepath.Dir(path)
	if resolvedDir, err := filepath.EvalSymlinks(dir); err == nil {
		return filepath.Join(resolvedDir, name+".conf")
	}
	return path
}

// GetRootRemote returns the remote name before ":", e.g. "example-remote:sync/" → "example-remote".
func GetRootRemote(fullRemote string) string {
	if idx := strings.Index(fullRemote, ":"); idx >= 0 {
		return fullRemote[:idx]
	}
	return fullRemote
}

// DefaultMarkerFileName is identical on every remote and machine, so mount paths stay interchangeable.
const DefaultMarkerFileName = ".omnitray-bisync-marker"

// MarkerFileName ignores localPath: one shared marker keeps every mount in agreement.
func MarkerFileName(_ string) string {
	return DefaultMarkerFileName
}

// RemoteMarkerPath preserves rclone's distinction between "server:" (home)
// and "server:/" (filesystem root), as well as absolute local disk paths.
func RemoteMarkerPath(root, marker string) string {
	remote, subpath, hasColon := strings.Cut(strings.TrimPrefix(root, ":"), ":")
	bareRemote := hasColon && subpath == "" && !strings.ContainsAny(remote, `/\`)
	if bareRemote || strings.HasSuffix(root, "/") {
		return root + marker
	}
	return root + "/" + marker
}

// InitMarkerFile writes the marker locally and remotely (rclone touch); idempotent.
// rcloneConfigPath is that remote's own rclone config file.
func InitMarkerFile(localPath, remotePath, rcloneConfigPath, markerName string) (string, error) {
	if err := os.MkdirAll(localPath, 0o750); err != nil {
		return "", fmt.Errorf("failed to create local directory %s: %w", localPath, err)
	}
	localMarker := filepath.Join(localPath, markerName)

	if _, err := os.Stat(localMarker); os.IsNotExist(err) {
		if err := os.WriteFile(localMarker, []byte{}, 0o600); err != nil {
			return "", fmt.Errorf("failed to create local marker %s: %w", localMarker, err)
		}
	}

	remoteTarget := RemoteMarkerPath(remotePath, markerName)
	ctx, cancel := context.WithTimeout(context.Background(), 15*time.Second)
	defer cancel()
	cmd := exec.CommandContext(ctx, "rclone", "--config", rcloneConfigPath, "touch", remoteTarget)
	out, err := cmd.CombinedOutput()
	if err != nil {
		return "", fmt.Errorf("rclone touch %s failed: %s", remoteTarget, string(out))
	}

	return markerName, nil
}
