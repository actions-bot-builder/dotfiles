// Per-title related-title sidecars.

package related

import (
	"encoding/json/v2"
	"fmt"
	"log/slog"
	"os"
	"path/filepath"
	"time"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

// Related-title provider data stays in per-title sidecars.
const (
	RelatedTitlesDirName = "related_titles"
	relatedTitlesMaxAge  = 14 * 24 * time.Hour
	// Version 5 holds no IMDb episodes; older records are checked on read.
	RelatedTitlesRecordVersion = 5
)

type RelatedTitlesRecord struct {
	Version   int                         `json:"version"`
	ID        string                      `json:"id"`
	FetchedAt time.Time                   `json:"fetched_at"`
	Related   []watchlistapi.RelatedTitle `json:"related"`
}

func relatedTitlesDir(baseDir string) string {
	if baseDir == "" {
		baseDir = core.GetBaseDir()
	}
	return filepath.Join(baseDir, RelatedTitlesDirName)
}

func RelatedTitlesPath(baseDir, id string) (string, error) {
	if !catalogue.RelatedTitlesImdbPattern.MatchString(id) {
		return "", fmt.Errorf("related titles id %q is not an IMDb title id", id)
	}
	return filepath.Join(relatedTitlesDir(baseDir), id+".json"), nil
}

func LoadRelatedTitles(baseDir, id string) (RelatedTitlesRecord, bool) {
	path, err := RelatedTitlesPath(baseDir, id)
	if err != nil {
		return RelatedTitlesRecord{}, false
	}
	data, err := os.ReadFile(path)
	if err != nil {
		if !os.IsNotExist(err) {
			slog.Warn("Watchlist: failed to read related titles", "id", id, "error", err)
		}
		return RelatedTitlesRecord{}, false
	}
	var record RelatedTitlesRecord
	if err := json.Unmarshal(data, &record); err != nil {
		slog.Warn("Watchlist: failed to decode related titles", "id", id, "error", err)
		return RelatedTitlesRecord{}, false
	}
	if record.Related == nil {
		record.Related = []watchlistapi.RelatedTitle{}
	}
	return record, true
}

func SaveRelatedTitles(baseDir, id string, related []watchlistapi.RelatedTitle, fetchedAt time.Time) error {
	path, err := RelatedTitlesPath(baseDir, id)
	if err != nil {
		return err
	}
	if related == nil {
		related = []watchlistapi.RelatedTitle{}
	}
	record := RelatedTitlesRecord{
		Version:   RelatedTitlesRecordVersion,
		ID:        id,
		FetchedAt: fetchedAt.UTC(),
		Related:   related,
	}
	if err := core.WriteJSONSidecar(path, record, json.Deterministic(true)); err != nil {
		return fmt.Errorf("write related titles: %w", err)
	}
	return nil
}

// Staleness is age alone: an older record version is upgraded in place when it
// is read, without spending a Wikidata query on every title.
func RelatedTitlesAreStale(record RelatedTitlesRecord, now time.Time) bool {
	return record.FetchedAt.IsZero() || now.Sub(record.FetchedAt) >= relatedTitlesMaxAge
}

// Anime relations come from AniList; other IMDb films and series use Wikidata.
func RelatedTitlesEligible(item core.MediaItem) bool {
	if item.IsDeleted != nil && *item.IsDeleted {
		return false
	}
	if !item.IsMovie() && !item.IsTV() {
		return false
	}
	if !catalogue.RelatedTitlesImdbPattern.MatchString(item.ID) {
		return false
	}
	return !core.IsAnimeTagged(item)
}
