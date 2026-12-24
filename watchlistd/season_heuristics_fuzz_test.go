package watchlist

import (
	"encoding/json"
	"fmt"
	"reflect"
	"strings"
	"testing"
	"time"

	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"
)

// The season number decides which watch-order rows count as watched, so the
// parser must stay total (any title, any Unicode) and deterministic. The seeds
// include varied title forms as well as the synthetic season-layout fixtures.
func FuzzParseSeasonNumber(f *testing.F) {
	seeds := []string{
		"", "Show", "Season 2", "Show 2nd Season", "Example Series O Part 4",
		"Example Franchise B Season 2", "Example Series X", "Example Series V: The Final Battle",
		"Example Series S Season 3", "Show Season 999999999999999999999999",
	}
	for _, layout := range loadWatchOrderLayoutCases(f) {
		for _, item := range layout.Items {
			seeds = append(seeds, item.TitleEnglish, item.TitleRomaji)
		}
	}
	for _, seed := range seeds {
		f.Add(seed)
	}

	f.Fuzz(func(t *testing.T, title string) {
		season := watchorder.ParseSeasonNumber(title)
		if again := watchorder.ParseSeasonNumber(title); again != season {
			t.Fatalf("parseSeasonNumber(%q) is not deterministic: %d then %d", title, season, again)
		}
		// The marker is matched case-insensitively; a client that lowercases
		// ASCII letters before asking must not get a different season (avoid
		// full Unicode mapping because non-ASCII runes like 'ſ', 'ı', or 'K'
		// fold into ASCII word characters and cross RE2's ASCII \b boundary).
		asciiLower := strings.Map(func(r rune) rune {
			if r >= 'A' && r <= 'Z' {
				return r + ('a' - 'A')
			}
			return r
		}, title)
		if lower := watchorder.ParseSeasonNumber(asciiLower); lower != season {
			t.Fatalf("parseSeasonNumber(%q)=%d but lowercased=%d", title, season, lower)
		}
		asciiUpper := strings.Map(func(r rune) rune {
			if r >= 'a' && r <= 'z' {
				return r - ('a' - 'A')
			}
			return r
		}, title)
		if upper := watchorder.ParseSeasonNumber(asciiUpper); upper != season {
			t.Fatalf("parseSeasonNumber(%q)=%d but uppercased=%d", title, season, upper)
		}
	})
}

// Every numbered spelling AniList uses has to round-trip, including the ordinal
// suffix and the roman numerals the title parser accepts. A skipped form is a
// season that silently never counts as watched.
func TestParseSeasonNumberReadsEveryNumberedSpelling(t *testing.T) {
	// Mirror of mediamatch.romanSeasonNumbers (unexported); bare I/V/X are too
	// ambiguous ("Sonic X").
	romanSeasonNumbers := map[string]uint32{
		"II": 2, "III": 3, "IV": 4, "VI": 6, "VII": 7,
		"VIII": 8, "IX": 9, "XI": 11, "XII": 12, "XIII": 13,
		"XIV": 14, "XV": 15,
	}

	ordinal := func(n int) string {
		switch {
		case n%100 == 11 || n%100 == 12 || n%100 == 13:
			return "th"
		case n%10 == 1:
			return "st"
		case n%10 == 2:
			return "nd"
		case n%10 == 3:
			return "rd"
		default:
			return "th"
		}
	}
	for n := 1; n <= 300; n++ {
		require.Equal(t, uint32(n), watchorder.ParseSeasonNumber(fmt.Sprintf("Show Season %d", n)))
		require.Equal(t, uint32(n), watchorder.ParseSeasonNumber(fmt.Sprintf("Show season %d Part 2", n)))
		require.Equal(t, uint32(n), watchorder.ParseSeasonNumber(fmt.Sprintf("Show %d%s Season", n, ordinal(n))))
	}
	for roman, expected := range romanSeasonNumbers {
		require.Equal(t, expected, watchorder.ParseSeasonNumber("Show "+roman), roman)
		require.Equal(t, expected, watchorder.ParseSeasonNumber("Show "+strings.ToLower(roman)), roman)
		require.Equal(t, expected, watchorder.ParseSeasonNumber("Show "+roman+": Subtitle"), roman)
	}
}

// Whatever the input, season grouping must be total and repeatable, every
// countable row must get a season, and the aired count must agree with it.
func FuzzBuildWatchOrderSeasons(f *testing.F) {
	for _, layout := range loadWatchOrderLayoutCases(f) {
		if encoded, err := json.Marshal(layoutRecord(layout)); err == nil {
			f.Add(encoded)
		}
	}
	// A hand-built seed covers overrides and ignored rows the fixture lacks.
	f.Add([]byte(`{"anilist_id":1,"watchlist_id":"tt_fuzz","title":"Fuzz Show","overrides":{"2":{"season":"3"},"3":{"ignored":"true"}},"items":[{"id":1,"title_english":"Fuzz Show","format":"TV","section":"main","start_date":"2020-01-01"},{"id":2,"title_english":"Fuzz Show Season 2","format":"TV","section":"main","start_date":"2021-01-01"},{"id":3,"title_english":"Fuzz Show OVA","format":"TV","section":"main","start_date":"2021-06-01"}]}`))

	const today = "2026-11-18"
	f.Fuzz(func(t *testing.T, data []byte) {
		var record watchorder.WatchOrderRecord
		if err := json.Unmarshal(data, &record); err != nil {
			return
		}
		first := watchorder.BuildWatchOrderSeasonsForDate(record, today)
		if !reflect.DeepEqual(first, watchorder.BuildWatchOrderSeasonsForDate(record, today)) {
			t.Fatal("buildWatchOrderSeasons is not deterministic")
		}

		// The map is keyed by AniList id, so two rows with the same id cannot be
		// told apart here. Real records have unique ids; a fuzz input that does
		// not is skipped for the per-row assertions instead of reporting a
		// numbering disagreement the map cannot express.
		ids := make(map[uint64]bool, len(record.Items))
		duplicateIDs := false
		for _, entry := range record.Items {
			if watchorder.WatchOrderEntryIgnored(record, entry) ||
				entry.Section != watchorder.WatchOrderSectionMain || !watchorder.IsSeriesSeasonFormat(entry.Format) {
				continue
			}
			if ids[uint64(entry.ID)] {
				duplicateIDs = true
			}
			ids[uint64(entry.ID)] = true
		}

		newestAired := 0
		seenIDs := make(map[uint64]bool, len(record.Items))
		for _, entry := range record.Items {
			if watchorder.WatchOrderEntryIgnored(record, entry) ||
				entry.Section != watchorder.WatchOrderSectionMain || !watchorder.IsSeriesSeasonFormat(entry.Format) {
				continue
			}
			if pinned, ok := watchorder.WatchOrderSeasonOverride(record, entry); ok && pinned == 0 {
				continue
			}
			if seenIDs[uint64(entry.ID)] {
				continue
			}
			seenIDs[uint64(entry.ID)] = true
			season, numbered := first.NumberByEntry[uint64(entry.ID)]
			if !numbered {
				t.Fatalf("series row %d (%q) was left out of the numbering", entry.ID,
					entry.ToNode().DisplayTitle())
			}
			if season < 1 {
				t.Fatalf("series row %d got season %d", entry.ID, season)
			}
			if watchorder.WatchOrderEntryAired(entry, today) && season > newestAired {
				newestAired = season
			}
		}
		if !duplicateIDs && first.Count != newestAired {
			t.Fatalf("Count=%d but the newest aired season is %d", first.Count, newestAired)
		}
		if first.AiredUnits() < first.Count {
			t.Fatalf("AiredUnits=%d is below Count=%d", first.AiredUnits(), first.Count)
		}
		for season, start := range first.Continuation {
			if _, err := time.Parse(time.DateOnly, start); err != nil {
				t.Fatalf("continuation of season %d has start %q: %v", season, start, err)
			}
			if owner := first.StartBySeason[season]; start <= owner {
				t.Fatalf("continuation %q of season %d does not follow its start %q",
					start, season, owner)
			}
		}
	})
}
