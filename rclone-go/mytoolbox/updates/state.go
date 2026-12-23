// Persists update notification state.

package updates

import (
	"errors"
	"os"
	"path/filepath"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

const stateFilename = "release-watcher-state.json"

// ItemState holds the persisted and runtime check state for one tracked item.
type ItemState struct {
	InstalledVersion string `json:"-"`
	LatestVersion    string `json:"-"`
	SkippedVersion   string `json:"skipped_version,omitempty"`
	ReleaseURL       string `json:"-"`
	LastError        string `json:"-"`
}

type persistedState struct {
	Items map[string]ItemState `json:"items"`
}

func defaultStatePath() string {
	return filepath.Join(config.AppDataDir(), stateFilename)
}

func loadPersistedState(path string) (map[string]ItemState, error) {
	var state persistedState
	err := omnitray.ReadJSONFile(path, &state)
	if errors.Is(err, os.ErrNotExist) {
		return make(map[string]ItemState), nil
	}
	if err != nil {
		return make(map[string]ItemState), err
	}
	if state.Items == nil {
		return make(map[string]ItemState), nil
	}
	return state.Items, nil
}

func savePersistedState(path string, items map[string]ItemState) error {
	if path == "" {
		return nil
	}
	persistedItems := make(map[string]ItemState)
	for name, item := range items {
		if item.SkippedVersion != "" {
			persistedItems[name] = ItemState{SkippedVersion: item.SkippedVersion}
		}
	}
	return omnitray.WriteJSONFile(path, persistedState{Items: persistedItems}, 0o600)
}
