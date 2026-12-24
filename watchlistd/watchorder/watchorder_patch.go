// Applies a watch-order patch to the stored record.

package watchorder

import (
	"errors"
	"math"
	"strconv"
	"strings"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

var ErrWatchOrderEntryNotFound = errors.New("watch order entry was not found")

// applyWatchOrderPatch validates and applies the field mutation and the manual
// ordering a client sent for one record. Errors are the API's own wording, so
// the handler only has to choose between 400 and the entry-not-found 404.
func ApplyWatchOrderPatch(record *WatchOrderRecord, input *watchlistapi.PatchWatchOrderJSONRequestBody) error {
	if input.Field != nil {
		if err := applyWatchOrderFieldPatch(record, input); err != nil {
			return err
		}
	}
	if input.Order != nil {
		return applyWatchOrderOrder(record, *input.Order)
	}
	return nil
}

func applyWatchOrderFieldPatch(record *WatchOrderRecord, input *watchlistapi.PatchWatchOrderJSONRequestBody) error {
	if input.EntryId == nil || *input.EntryId <= 0 {
		return errors.New("entry_id is required for an entry mutation")
	}
	field := *input.Field
	switch field {
	case WatchOrderOverrideFieldFormat,
		WatchOrderOverrideFieldSection,
		WatchOrderOverrideFieldSeason,
		WatchOrderOverrideFieldIgnored,
		WatchOrderOverrideFieldLinkedWatchlistID,
		WatchOrderOverrideFieldSeen:
	default:
		return errors.New("unknown watch-order field")
	}
	entryIndex, found := record.WatchOrderEntryIndex(uint64(*input.EntryId))
	if !found {
		return ErrWatchOrderEntryNotFound
	}
	entry := &record.Items[entryIndex]
	value := lo.FromPtr(input.Value)
	clear := lo.FromPtr(input.Clear)
	if field == WatchOrderOverrideFieldSeen {
		if clear || input.Value == nil || (value != "true" && value != "false") {
			return errors.New("seen requires value true or false")
		}
		entry.Seen = value == "true"
		return nil
	}

	id := strconv.FormatUint(uint64(*input.EntryId), 10)
	if record.Overrides == nil {
		record.Overrides = make(map[string]map[WatchOrderOverrideField]string)
	}
	override := record.Overrides[id]
	if override == nil {
		override = make(map[WatchOrderOverrideField]string)
	}
	if clear {
		delete(override, field)
	} else {
		if input.Value == nil {
			return errors.New("value is required")
		}
		if field == WatchOrderOverrideFieldSeason {
			n, parseErr := strconv.Atoi(value)
			if parseErr != nil || n < 0 || uint64(n) > math.MaxUint32 {
				return errors.New("season must be between 0 and 4294967295")
			}
		}
		if field == WatchOrderOverrideFieldIgnored && value != "true" {
			return errors.New("ignored can only be set to true; use clear to un-ignore")
		}
		if field == WatchOrderOverrideFieldFormat {
			format := anilist.MediaFormat(strings.ToUpper(strings.TrimSpace(value)))
			switch format {
			case anilist.MediaFormatTv, anilist.MediaFormatTvShort, anilist.MediaFormatMovie,
				anilist.MediaFormatSpecial, anilist.MediaFormatOva, anilist.MediaFormatOna,
				anilist.MediaFormatMusic, anilist.MediaFormatManga, anilist.MediaFormatNovel,
				anilist.MediaFormatOneShot:
				value = string(format)
			default:
				return errors.New("unknown watch-order format")
			}
		}
		if field == WatchOrderOverrideFieldLinkedWatchlistID {
			linkedID, valid := core.CleanMediaID(value)
			if !valid {
				return errors.New("linked_watchlist_id must be a valid media id")
			}
			value = linkedID
		}
		if field == WatchOrderOverrideFieldSection && !validWatchOrderSection(value) {
			return errors.New("unknown watch-order section")
		}
		override[field] = value
	}
	if len(override) == 0 {
		delete(record.Overrides, id)
	} else {
		record.Overrides[id] = override
	}
	return nil
}

// applyWatchOrderOrder rewrites the row order, refusing an answer that is not a
// permutation: a partial list would silently drop rows the client never saw.
func applyWatchOrderOrder(record *WatchOrderRecord, order []int64) error {
	if len(order) != len(record.Items) {
		return errors.New("order must contain every entry exactly once")
	}
	byID := make(map[int64]WatchOrderStoredEntry, len(record.Items))
	for _, entry := range record.Items {
		byID[int64(entry.ID)] = entry
	}
	ordered := make([]WatchOrderStoredEntry, 0, len(record.Items))
	for _, id := range order {
		entry, ok := byID[id]
		if !ok {
			return errors.New("order contains an unknown or duplicate entry")
		}
		ordered = append(ordered, entry)
		delete(byID, id)
	}
	if len(byID) != 0 {
		return errors.New("order omits an entry")
	}
	record.Items = ordered
	record.ManualOrder = true
	return nil
}
