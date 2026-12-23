// Persists the Telegram filter monitor state.

package telegramfilter

import (
	"log/slog"
	"os"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

type persistedState struct {
	LastPostIDs map[string]int `json:"last_post_ids"`
}

func loadPersistedState(path string) persistedState {
	var state persistedState
	if err := omnitray.ReadJSONFile(path, &state); err != nil {
		if !os.IsNotExist(err) {
			slog.Warn("Telegram Filter: failed to load state; starting from a fresh baseline", "path", path, "error", err)
		}
	}
	if state.LastPostIDs == nil {
		state.LastPostIDs = make(map[string]int)
	}
	return state
}

func savePersistedState(path string, state persistedState) error {
	return omnitray.WriteJSONFile(path, state, 0o644)
}
