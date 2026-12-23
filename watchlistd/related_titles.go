// Per-title related-title sidecars.

package watchlist

import (
	"encoding/json/v2"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"regexp"
	"time"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

// Related-title provider data stays in per-title sidecars.
const (
	relatedTitlesDirName = "related_titles"
	relatedTitlesMaxAge  = 14 * 24 * time.Hour
	// Version 5 holds no IMDb episodes; older records are checked on read.
	relatedTitlesRecordVersion = 5
)

var relatedTitlesImdbPattern = regexp.MustCompile(`^tt[0-9]+$`)

type relatedTitlesRecord struct {
	Version   int                         `json:"version"`
	ID        string                      `json:"id"`
	FetchedAt time.Time                   `json:"fetched_at"`
	Related   []watchlistapi.RelatedTitle `json:"related"`
}

func relatedTitlesDir(baseDir string) string {
	if baseDir == "" {
		baseDir = getBaseDir()
	}
	return filepath.Join(baseDir, relatedTitlesDirName)
}

func relatedTitlesPath(baseDir, id string) (string, error) {
	if !relatedTitlesImdbPattern.MatchString(id) {
		return "", fmt.Errorf("related titles id %q is not an IMDb title id", id)
	}
	return filepath.Join(relatedTitlesDir(baseDir), id+".json"), nil
}

func loadRelatedTitles(baseDir, id string) (relatedTitlesRecord, bool) {
	path, err := relatedTitlesPath(baseDir, id)
	if err != nil {
		return relatedTitlesRecord{}, false
	}
	data, err := os.ReadFile(path)
	if err != nil {
		if !os.IsNotExist(err) {
			slog.Warn("Watchlist: failed to read related titles", "id", id, "error", err)
		}
		return relatedTitlesRecord{}, false
	}
	var record relatedTitlesRecord
	if err := json.Unmarshal(data, &record); err != nil {
		slog.Warn("Watchlist: failed to decode related titles", "id", id, "error", err)
		return relatedTitlesRecord{}, false
	}
	if record.Related == nil {
		record.Related = []watchlistapi.RelatedTitle{}
	}
	return record, true
}

func saveRelatedTitles(baseDir, id string, related []watchlistapi.RelatedTitle, fetchedAt time.Time) error {
	path, err := relatedTitlesPath(baseDir, id)
	if err != nil {
		return err
	}
	if related == nil {
		related = []watchlistapi.RelatedTitle{}
	}
	record := relatedTitlesRecord{
		Version:   relatedTitlesRecordVersion,
		ID:        id,
		FetchedAt: fetchedAt.UTC(),
		Related:   related,
	}
	if err := writeJSONSidecar(path, record, json.Deterministic(true)); err != nil {
		return fmt.Errorf("write related titles: %w", err)
	}
	return nil
}

// Staleness is age alone: an older record version is upgraded in place when it
// is read, without spending a Wikidata query on every title.
func relatedTitlesAreStale(record relatedTitlesRecord, now time.Time) bool {
	return record.FetchedAt.IsZero() || now.Sub(record.FetchedAt) >= relatedTitlesMaxAge
}

// Anime relations come from AniList; other IMDb films and series use Wikidata.
func relatedTitlesEligible(item MediaItem) bool {
	if item.IsDeleted != nil && *item.IsDeleted {
		return false
	}
	if !item.IsMovie() && !item.IsTV() {
		return false
	}
	if !relatedTitlesImdbPattern.MatchString(item.ID) {
		return false
	}
	return !isAnimeTagged(item)
}
