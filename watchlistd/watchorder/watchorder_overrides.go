// Per-entry overrides stored on a watch-order record.

package watchorder

import (
	"strconv"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

type WatchOrderOverrideField = watchlistapi.WatchOrderPatchInputField

const (
	WatchOrderOverrideFieldFormat            WatchOrderOverrideField = watchlistapi.WatchOrderPatchInputFieldFormat
	WatchOrderOverrideFieldSection           WatchOrderOverrideField = watchlistapi.WatchOrderPatchInputFieldSection
	WatchOrderOverrideFieldSeason            WatchOrderOverrideField = watchlistapi.WatchOrderPatchInputFieldSeason
	WatchOrderOverrideFieldIgnored           WatchOrderOverrideField = watchlistapi.WatchOrderPatchInputFieldIgnored
	WatchOrderOverrideFieldLinkedWatchlistID WatchOrderOverrideField = watchlistapi.WatchOrderPatchInputFieldLinkedWatchlistId
	WatchOrderOverrideFieldSeen              WatchOrderOverrideField = watchlistapi.WatchOrderPatchInputFieldSeen
)

func (record WatchOrderRecord) entryOverride(entryID uint64, field WatchOrderOverrideField) (string, bool) {
	override := record.Overrides[strconv.FormatUint(entryID, 10)]
	value, ok := override[field]
	return value, ok
}

func WatchOrderOverridesToAPI(overrides map[string]map[WatchOrderOverrideField]string) map[string]map[string]string {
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

func WatchOrderOverridesFromAPI(overrides map[string]map[string]string) map[string]map[WatchOrderOverrideField]string {
	if overrides == nil {
		return nil
	}
	converted := make(map[string]map[WatchOrderOverrideField]string, len(overrides))
	for entryID, fields := range overrides {
		var convertedFields map[WatchOrderOverrideField]string
		if fields != nil {
			convertedFields = make(map[WatchOrderOverrideField]string, len(fields))
			for field, value := range fields {
				convertedFields[WatchOrderOverrideField(field)] = value
			}
		}
		converted[entryID] = convertedFields
	}
	return converted
}
