// Persists the dotfiles watcher's paused state.

package dotfiles

import (
	"encoding/json"
	"errors"
	"fmt"
	"os"
	"path/filepath"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

const pauseStateFilename = "dotfiles-sync-state.json"

type persistedPauseState struct {
	Paused *bool `json:"paused"`
}

func defaultPauseStatePath() string {
	return filepath.Join(config.AppDataDir(), pauseStateFilename)
}

func loadPauseState(path string) (bool, error) {
	data, err := os.ReadFile(path)
	if errors.Is(err, os.ErrNotExist) {
		return false, nil
	}
	if err != nil {
		return false, fmt.Errorf("read dotfiles pause state: %w", err)
	}

	var state persistedPauseState
	if err := json.Unmarshal(data, &state); err != nil {
		return false, fmt.Errorf("decode dotfiles pause state: %w", err)
	}
	if state.Paused == nil {
		return false, errors.New("dotfiles pause state is missing the paused field")
	}
	return *state.Paused, nil
}

func savePauseState(path string, paused bool) error {
	data, err := json.Marshal(persistedPauseState{Paused: &paused})
	if err != nil {
		return fmt.Errorf("encode dotfiles pause state: %w", err)
	}
	return omnitray.WriteFileAtomic(path, append(data, '\n'), 0o600)
}
