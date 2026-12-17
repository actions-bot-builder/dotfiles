// Per-entry overrides stored on a watch-order record.

package watchlist

import (
	"strconv"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

type watchOrderOverrideField = watchlistapi.WatchOrderPatchInputField

const (
	watchOrderOverrideFieldFormat            watchOrderOverrideField = watchlistapi.WatchOrderPatchInputFieldFormat
	watchOrderOverrideFieldSection           watchOrderOverrideField = watchlistapi.WatchOrderPatchInputFieldSection
	watchOrderOverrideFieldSeason            watchOrderOverrideField = watchlistapi.WatchOrderPatchInputFieldSeason
	watchOrderOverrideFieldIgnored           watchOrderOverrideField = watchlistapi.WatchOrderPatchInputFieldIgnored
	watchOrderOverrideFieldLinkedWatchlistID watchOrderOverrideField = watchlistapi.WatchOrderPatchInputFieldLinkedWatchlistId
	watchOrderOverrideFieldSeen              watchOrderOverrideField = watchlistapi.WatchOrderPatchInputFieldSeen
)

func (record WatchOrderRecord) entryOverride(entryID uint64, field watchOrderOverrideField) (string, bool) {
	override := record.Overrides[strconv.FormatUint(entryID, 10)]
	value, ok := override[field]
	return value, ok
}

func watchOrderOverridesToAPI(overrides map[string]map[watchOrderOverrideField]string) map[string]map[string]string {
	if overrides == nil {
		return nil
	}
	converted := make(map[string]map[string]string, len(overrides))
	for entryID, fields := range overrides {
		var convertedFields map[string]string
		if fields != nil {
			convertedFields = make(map[string]string, len(fields))
			for field, value := range fields {
				convertedFields[string(field)] = value
			}
		}
		converted[entryID] = convertedFields
	}
	return converted
}

func watchOrderOverridesFromAPI(overrides map[string]map[string]string) map[string]map[watchOrderOverrideField]string {
	if overrides == nil {
		return nil
	}
	converted := make(map[string]map[watchOrderOverrideField]string, len(overrides))
	for entryID, fields := range overrides {
		var convertedFields map[watchOrderOverrideField]string
		if fields != nil {
			convertedFields = make(map[watchOrderOverrideField]string, len(fields))
			for field, value := range fields {
				convertedFields[watchOrderOverrideField(field)] = value
			}
		}
		converted[entryID] = convertedFields
	}
	return converted
}
