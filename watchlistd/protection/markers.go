// Reads and watches MyMedia's MPV marked-folder files.
package protection

import (
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"slices"
	"strings"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

// DefaultMarkerFiles returns the same marked_folders.json locations the
// Dolphin overlay plugin reads.
func DefaultMarkerFiles() []string {
	configDir, err := os.UserConfigDir()
	if err != nil || configDir == "" {
		configDir = filepath.Join(os.Getenv("HOME"), ".config")
	}
	dataHome := strings.TrimSpace(os.Getenv("XDG_DATA_HOME"))
	if dataHome == "" || !filepath.IsAbs(dataHome) {
		home, err := os.UserHomeDir()
		if err != nil {
			home = os.Getenv("HOME")
		}
		dataHome = filepath.Join(home, ".local", "share")
	}
	return []string{
		filepath.Join(configDir, "mymedia", "marked_folders.json"),
		filepath.Join(dataHome, "mpv-browser", "marked_folders.json"),
		filepath.Join(dataHome, "mymedia", "marked_folders.json"),
	}
}

func readMarkerFile(path string) []string {
	data, err := os.ReadFile(path)
	if err != nil {
		if !errors.Is(err, os.ErrNotExist) {
			return nil
		}
		return nil
	}
	var entries []string
	if err := json.Unmarshal(data, &entries); err != nil {
		return nil
	}
	var folders []string
	for _, entry := range entries {
		entry = strings.TrimSpace(entry)
		if entry == "" {
			continue
		}
		expanded := omnitray.ExpandPath(entry)
		if expanded == "" || !filepath.IsAbs(expanded) {
			continue
		}
		clean := filepath.Clean(expanded)
		if !slices.Contains(folders, clean) {
			folders = append(folders, clean)
		}
	}
	return folders
}

// LoadMarkers combines all marker sources, deduplicating by cleaned path.
func LoadMarkers(files []string) []string {
	var folders []string
	for _, file := range files {
		for _, folder := range readMarkerFile(file) {
			if !slices.Contains(folders, folder) {
				folders = append(folders, folder)
			}
		}
	}
	return folders
}
