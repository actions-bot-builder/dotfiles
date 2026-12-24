// The related-items feed: what each title surfaced, and its hidden set.

package related

import (
	"encoding/json/v2"
	"log/slog"
	"os"
	"slices"
	"strconv"
	"strings"
	"time"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

const (
	relatedFeedFileName      = "related_feed.json"
	relatedFeedRecordVersion = 1
	relatedFeedWindowMonths  = 6
)

type relatedFeedEntry struct {
	SourceID        string                     `json:"source_id"`
	SourceTitle     string                     `json:"source_title"`
	ID              string                     `json:"id"`
	Title           string                     `json:"title"`
	Relation        catalogue.WikidataRelation `json:"relation"`
	Type            *catalogue.ImdbResultKind  `json:"type,omitempty"`
	PosterURL       *string                    `json:"poster_url,omitempty"`
	SourcePosterURL *string                    `json:"source_poster_url,omitempty"`
	// YYYY-MM-DD, or YYYY when only the year is known.
	ReleaseDate string `json:"release_date"`
}

type relatedFeedRecord struct {
	Version int                `json:"version"`
	Entries []relatedFeedEntry `json:"entries"`
}

// Serializes the read-admit-write cycle of every panel open.
var relatedFeedMu core.WatchlistMutex

// Machine-local: the feed is what this install has seen, so it is a cache.
func RelatedFeedPath() string {
	return core.GetProviderCheckCachePath(relatedFeedFileName)
}

func LoadRelatedFeed() relatedFeedRecord {
	record := relatedFeedRecord{Version: relatedFeedRecordVersion, Entries: []relatedFeedEntry{}}
	data, err := os.ReadFile(RelatedFeedPath())
	if err != nil {
		if !os.IsNotExist(err) {
			slog.Warn("Watchlist: failed to read related feed", "error", err)
		}
		return record
	}
	if err := json.Unmarshal(data, &record); err != nil {
		slog.Warn("Watchlist: failed to decode related feed", "error", err)
		return relatedFeedRecord{Version: relatedFeedRecordVersion, Entries: []relatedFeedEntry{}}
	}
	if record.Version != relatedFeedRecordVersion {
		return relatedFeedRecord{Version: relatedFeedRecordVersion, Entries: []relatedFeedEntry{}}
	}
	if record.Entries == nil {
		record.Entries = []relatedFeedEntry{}
	}
	return record
}

func saveRelatedFeed(record relatedFeedRecord) error {
	slices.SortStableFunc(record.Entries, func(left, right relatedFeedEntry) int {
		if order := strings.Compare(left.SourceID, right.SourceID); order != 0 {
			return order
		}
		return strings.Compare(left.ID, right.ID)
	})
	record.Version = relatedFeedRecordVersion
	return core.WriteJSONSidecar(RelatedFeedPath(), record, json.Deterministic(true))
}

func relatedFeedKey(sourceID, relatedID string) string {
	return sourceID + "|" + relatedID
}

// relatedTitleFreshness measures the year when no day is known: providers often
// answer only a year.
func relatedTitleFreshness(title watchlistapi.RelatedTitle, today, cutoff time.Time) (recent, released bool) {
	if date, ok := parseReleaseDate(title.ReleaseDate); ok {
		if date.After(today) {
			return false, false
		}
		return !date.Before(cutoff), true
	}
	if title.Year == nil || *title.Year <= 0 {
		return false, false
	}
	year := *title.Year
	if year > today.Year() {
		return false, false
	}
	return year >= cutoff.Year(), true
}

// relatedFeedReleaseDate keeps year precision instead of inventing a day.
func relatedFeedReleaseDate(title watchlistapi.RelatedTitle) string {
	if date, ok := parseReleaseDate(title.ReleaseDate); ok {
		return date.Format(time.DateOnly)
	}
	if title.Year != nil && *title.Year > 0 {
		return strconv.Itoa(*title.Year)
	}
	return ""
}

// relatedFeedSortKey orders mixed day/year precision (a year is its January 1st).
func relatedFeedSortKey(releaseDate string) string {
	if len(releaseDate) == 4 {
		return releaseDate + "-01-01"
	}
	return releaseDate
}

// sameRelatedFeedEntry compares values: fresh pointers from a repeat scan must
// not rewrite the file.
func sameRelatedFeedEntry(left, right relatedFeedEntry) bool {
	sameOptional := func(a, b *string) bool {
		if a == nil || b == nil {
			return a == nil && b == nil
		}
		return *a == *b
	}
	sameOptionalType := func(a, b *catalogue.ImdbResultKind) bool {
		if a == nil || b == nil {
			return a == nil && b == nil
		}
		return *a == *b
	}
	return left.SourceID == right.SourceID &&
		left.SourceTitle == right.SourceTitle &&
		left.ID == right.ID &&
		left.Title == right.Title &&
		left.Relation == right.Relation &&
		left.ReleaseDate == right.ReleaseDate &&
		sameOptionalType(left.Type, right.Type) &&
		sameOptional(left.PosterURL, right.PosterURL) &&
		sameOptional(left.SourcePosterURL, right.SourcePosterURL)
}

func relatedFeedItem(entry relatedFeedEntry) watchlistapi.RelatedItem {
	var mediaType *string
	if entry.Type != nil {
		mediaType = lo.ToPtr(string(*entry.Type))
	}
	return watchlistapi.RelatedItem{
		SourceId:        entry.SourceID,
		SourceTitle:     entry.SourceTitle,
		Id:              entry.ID,
		Title:           entry.Title,
		Relation:        string(entry.Relation),
		Type:            mediaType,
		PosterUrl:       core.ClonePointer(entry.PosterURL),
		SourcePosterUrl: core.ClonePointer(entry.SourcePosterURL),
		ReleaseDate:     entry.ReleaseDate,
	}
}
