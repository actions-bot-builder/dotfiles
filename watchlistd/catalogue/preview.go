// Provider metadata preview for an item that is not saved yet.

package catalogue

import (
	"context"
	"errors"
	"net/http"
	"strconv"
	"strings"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

// providerPreview is provider metadata for an item that is not in the
// watchlist yet (bookmark import and the add dialog preview it first).
type providerPreview struct {
	Synopsis   *string
	Genres     []string
	PosterURL  *string
	Status     *string
	TotalUnits *uint32
}

// metadataPreview fetches provider metadata for an IMDb ID. Missing provider
// results return an empty preview; TV items fall back from TVMaze to OMDb.
func MetadataPreview(ctx context.Context, imdbID string, mediaType core.MediaType) (providerPreview, error) {
	cid := core.CleanID(imdbID)
	var providerErr error

	if mediaType != core.MediaTypeMovie {
		preview, found, err := TvmazePreview(ctx, cid)
		switch {
		case err != nil:
			providerErr = err
		case found:
			return preview, nil
		}
	}

	preview, found, err := omdbPreview(ctx, cid)
	switch {
	case err != nil:
		if providerErr == nil {
			providerErr = err
		}
	case found:
		return preview, nil
	}
	return providerPreview{}, providerErr
}

func TvmazePreview(ctx context.Context, imdbID string) (providerPreview, bool, error) {
	client := defaultTVMazeClient()
	show, code, err := client.LookupShow(ctx, imdbID)
	if err != nil {
		if code == http.StatusNotFound {
			return providerPreview{}, false, nil
		}
		return providerPreview{}, false, err
	}

	var preview providerPreview
	applyShow := func(s *core.TvmazeShow) {
		if s.Summary != nil {
			if cleaned := core.CleanHTMLSummary(*s.Summary); cleaned != "" {
				preview.Synopsis = &cleaned
			}
		}
		if s.Status != nil {
			if status := strings.TrimSpace(*s.Status); status != "" {
				preview.Status = &status
			}
		}
		if len(s.Genres) > 0 {
			preview.Genres = s.Genres
		}
		if s.Image != nil {
			if url := firstNonEmpty(s.Image.Original, s.Image.Medium); url != "" {
				preview.PosterURL = &url
			}
		}
	}
	applyShow(show)

	// The details endpoint carries the full metadata (genres, image, seasons);
	// a failed request must not throw away what the lookup already returned.
	details, _, detailsErr := client.GetShowDetails(ctx, show.ID)
	if detailsErr != nil {
		return preview, true, nil
	}
	applyShow(details)
	// Only a season that has started airing raises the count. TVMaze lists an
	// announced season with no premiere date and no episodes yet; counting it
	// makes a new title open with a phantom season the user has not reached.
	today := time.Now().UTC().Format(time.DateOnly)
	var latest uint32
	if details.Embedded != nil {
		for _, season := range details.Embedded.Seasons {
			if season.PremiereDate == nil || strings.TrimSpace(*season.PremiereDate) == "" {
				continue
			}
			if *season.PremiereDate > today {
				continue
			}
			if season.Number > latest {
				latest = season.Number
			}
		}
	}
	if latest > 0 {
		preview.TotalUnits = &latest
	}
	return preview, true, nil
}

func omdbPreview(ctx context.Context, imdbID string) (providerPreview, bool, error) {
	title, err := LookupOMDbTitle(ctx, imdbID)
	if err != nil {
		if errors.Is(err, ErrOmdbTitleMissing) {
			return providerPreview{}, false, nil
		}
		return providerPreview{}, false, err
	}

	preview := providerPreview{Genres: splitOMDbList(title.Genre)}
	if plot := strings.TrimSpace(title.Plot); plot != "" && !strings.EqualFold(plot, "N/A") {
		preview.Synopsis = &plot
	}
	if poster := strings.TrimSpace(title.Poster); poster != "" && !strings.EqualFold(poster, "N/A") {
		preview.PosterURL = &poster
	}
	if seasons, err := strconv.ParseUint(strings.TrimSpace(title.TotalSeasons), 10, 32); err == nil && seasons > 0 {
		total := uint32(seasons)
		preview.TotalUnits = &total
	}
	return preview, true, nil
}

func splitOMDbList(value string) []string {
	var items []string
	for _, part := range strings.Split(value, ",") {
		part = strings.TrimSpace(part)
		if part != "" && !strings.EqualFold(part, "N/A") {
			items = append(items, part)
		}
	}
	return items
}

func firstNonEmpty(values ...*string) string {
	for _, value := range values {
		if value != nil && strings.TrimSpace(*value) != "" {
			return strings.TrimSpace(*value)
		}
	}
	return ""
}
