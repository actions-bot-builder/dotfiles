// Stores and loads per-item SeriesGraph show overrides.

package seriesgraph

import (
	"errors"
	"strings"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
)

func SeriesGraphOverrideForItem(id string) int64 {
	state := storage.LoadLocalState(core.GetBaseDir())
	return state.SeriesGraphOverrides[core.CleanID(id)]
}

func LoadSeriesGraphOverrides() (map[string]int64, error) {
	var overrides map[string]int64
	_, err := core.WithStorageLockErr(func() (struct{}, error) {
		state := storage.LoadLocalState(core.GetBaseDir())
		overrides = make(map[string]int64, len(state.SeriesGraphOverrides))
		for id, showID := range state.SeriesGraphOverrides {
			if strings.TrimSpace(id) != "" && showID > 0 {
				overrides[id] = showID
			}
		}
		return struct{}{}, nil
	})
	return overrides, err
}

func SetSeriesGraphOverride(id string, showID int64) error {
	id = core.CleanID(id)
	if id == "" || showID <= 0 {
		return errors.New("watchlist id and positive show id are required")
	}
	_, err := core.WithStorageLockErr(func() (struct{}, error) {
		baseDir := core.GetBaseDir()
		state := storage.LoadLocalState(baseDir)
		if state.SeriesGraphOverrides == nil {
			state.SeriesGraphOverrides = make(map[string]int64)
		}
		state.SeriesGraphOverrides[id] = showID
		return struct{}{}, storage.SaveLocalState(baseDir, state)
	})
	return err
}

func ClearSeriesGraphOverride(id string) error {
	id = core.CleanID(id)
	if id == "" {
		return errors.New("watchlist id is required")
	}
	_, err := core.WithStorageLockErr(func() (struct{}, error) {
		baseDir := core.GetBaseDir()
		state := storage.LoadLocalState(baseDir)
		if _, found := state.SeriesGraphOverrides[id]; !found {
			return struct{}{}, nil
		}
		delete(state.SeriesGraphOverrides, id)
		return struct{}{}, storage.SaveLocalState(baseDir, state)
	})
	return err
}
