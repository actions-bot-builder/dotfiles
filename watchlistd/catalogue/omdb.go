// OMDb client for synopses and ratings, plus the shared score cache.

package catalogue

import (
	"context"
	"errors"
	"fmt"
	"net/http"
	"net/url"
	"os"
	"slices"
	"strconv"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
	"github.com/actions-bot-builder/dotfiles/libs/go-common/privateenv"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

type MovieMetadata struct {
	Synopsis string
	Genres   []string
}

// Var so tests can answer a refresh without OMDb.
var MovieMetadataLookup = lookupOMDbMovieMetadata

// errOmdbTitleMissing is the provider saying it knows no such title. That is an
// answer, not a failure: plenty of watched films are absent from OMDb, and a
// refresh reported as a provider error makes the client toast something the user
// cannot act on. A rejected key or a rate limit stays a real error.
var ErrOmdbTitleMissing = errors.New("OMDb knows no such title")

func omdbTitleMissing(message string) bool {
	message = strings.ToLower(strings.TrimSpace(message))
	return strings.Contains(message, "not found") || strings.Contains(message, "incorrect imdb id")
}

// OMDb keeps its own client. The contract tests point OMDB_API_URL at a real
// httptest server while the daemon-wide client is stubbed, so sharing it would
// answer those requests with the stub's canned body.
var OmdbHTTPClient = &http.Client{Timeout: 10 * time.Second}

const omdbReleaseDateLayout = "2 Jan 2006"

type OmdbTitle struct {
	Plot         string `json:"Plot"`
	Genre        string `json:"Genre"`
	Released     string `json:"Released"`
	Poster       string `json:"Poster"`
	TotalSeasons string `json:"totalSeasons"`
	IMDBRating   string `json:"imdbRating"`
	IMDBVotes    string `json:"imdbVotes"`
	Response     string `json:"Response"`
	Error        string `json:"Error"`
}

// releaseDate reads the provider's "11 Oct 2019" release field as the
// YYYY-MM-DD shape the related-title sidecars store. OMDb answers "N/A" for
// titles it only knows by year.
func (title OmdbTitle) ReleaseDate() string {
	released := strings.TrimSpace(title.Released)
	if released == "" {
		return ""
	}
	date, err := time.Parse(omdbReleaseDateLayout, released)
	if err != nil {
		return ""
	}
	return date.Format(time.DateOnly)
}

// imdbScore reads the provider's formatted score fields. OMDb answers "N/A"
// for titles nobody has voted on yet, which is not an error.
func (title OmdbTitle) ImdbScore() (ImdbRating, bool) {
	rating, err := strconv.ParseFloat(strings.TrimSpace(title.IMDBRating), 32)
	if err != nil || rating <= 0 {
		return ImdbRating{}, false
	}
	score := ImdbRating{Rating: float32(rating)}
	votes := strings.ReplaceAll(strings.TrimSpace(title.IMDBVotes), ",", "")
	if parsed, err := strconv.Atoi(votes); err == nil && parsed > 0 {
		score.Votes = parsed
	}
	return score, true
}

func lookupOMDbMovieMetadata(ctx context.Context, imdbID string) (MovieMetadata, error) {
	title, err := LookupOMDbTitle(ctx, imdbID)
	if err != nil {
		return MovieMetadata{}, err
	}
	return MovieMetadata{Synopsis: strings.TrimSpace(title.Plot), Genres: splitOMDbList(title.Genre)}, nil
}

// Blank provider fields never clear stored values.
func ApplyMovieMetadata(item *core.MediaItem, metadata MovieMetadata) bool {
	changed := false
	if synopsis := strings.TrimSpace(metadata.Synopsis); synopsis != "" &&
		(item.Synopsis == nil || *item.Synopsis != synopsis) {
		item.Synopsis = &synopsis
		changed = true
	}
	if len(metadata.Genres) > 0 && (item.Genres == nil || !slices.Equal(*item.Genres, metadata.Genres)) {
		genres := slices.Clone(metadata.Genres)
		item.Genres = &genres
		changed = true
	}
	return changed
}

func LookupOMDbTitle(ctx context.Context, imdbID string) (OmdbTitle, error) {
	apiKey, _ := privateenv.Lookup("OMDB_API_KEY")
	apiKey = strings.TrimSpace(apiKey)
	endpoint := strings.TrimSpace(os.Getenv("OMDB_API_URL"))
	// Nonsecret endpoint settings can continue to come from MyMedia config.
	config, _ := core.ReadMymediaConfigIfPresent(core.GetBaseDir())
	if apiKey == "" {
		return OmdbTitle{}, errors.New("OMDb API key is not configured")
	}
	if endpoint == "" {
		endpoint = strings.TrimSpace(config.OMDbAPIURL)
	}
	if endpoint == "" {
		endpoint = "https://www.omdbapi.com/"
	}
	parsed, err := url.Parse(endpoint)
	if err != nil {
		return OmdbTitle{}, fmt.Errorf("parse OMDb endpoint: %w", err)
	}
	query := parsed.Query()
	query.Set("apikey", apiKey)
	query.Set("i", core.CleanID(imdbID))
	query.Set("plot", "short")
	parsed.RawQuery = query.Encode()
	var result OmdbTitle
	if _, err := httputil.GetJSON(ctx, OmdbHTTPClient, parsed.String(), &result); err != nil {
		return OmdbTitle{}, fmt.Errorf("OMDb lookup: %w", err)
	}
	if !strings.EqualFold(result.Response, "true") {
		if omdbTitleMissing(result.Error) {
			return OmdbTitle{}, fmt.Errorf("%w: %s", ErrOmdbTitleMissing, result.Error)
		}
		return OmdbTitle{}, fmt.Errorf("OMDb lookup failed: %s", result.Error)
	}
	return result, nil
}
