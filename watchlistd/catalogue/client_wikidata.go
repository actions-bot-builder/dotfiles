// Wikidata/SPARQL client: related titles, artwork and ratings.

package catalogue

import (
	"context"
	"encoding/json/v2"
	"errors"
	"fmt"
	"io"
	"log/slog"
	"net/http"
	"net/url"
	"regexp"
	"slices"
	"strings"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

var RelatedTitlesImdbPattern = regexp.MustCompile(`^tt[0-9]+$`)

// Wikidata requires a descriptive User-Agent and blocks anonymous clients.
const WikidataUserAgent = "mymedia/2.0 (https://github.com/actions-bot-builder/dotfiles)"

var (
	defaultWikidataAPIURL     = "https://www.wikidata.org/w/api.php"
	defaultWikidataSparqlURLs = []string{
		"https://query.wikidata.org/sparql",
		"https://qlever.dev/api/wikidata",
	}

	// The queries take ~20s and the shared httpClient's 15s TVMaze budget kills
	// them.
	WikidataHTTPClient = &http.Client{Timeout: 60 * time.Second}
)

type wikidataQID string

type wikidataMediaType string

const (
	wikidataQIDFilm               wikidataQID       = "Q11424"
	wikidataQIDAnimatedFilm       wikidataQID       = "Q506240"
	wikidataQIDShortFilm          wikidataQID       = "Q202866"
	wikidataQIDTelevisionSeries   wikidataQID       = "Q5398426"
	wikidataQIDTelevisionFilm     wikidataQID       = "Q1259759"
	wikidataQIDAnimatedTelevision wikidataQID       = "Q581714"
	WikidataMediaTypeMovie        wikidataMediaType = "movie"
	WikidataMediaTypeTV           wikidataMediaType = "tv"
)

type wikidataInstanceClass struct {
	qid       wikidataQID
	mediaType wikidataMediaType
}

var wikidataInstanceClasses = [...]wikidataInstanceClass{
	{qid: wikidataQIDFilm, mediaType: WikidataMediaTypeMovie},
	{qid: wikidataQIDAnimatedFilm, mediaType: WikidataMediaTypeMovie},
	{qid: wikidataQIDShortFilm, mediaType: WikidataMediaTypeMovie},
	{qid: wikidataQIDTelevisionSeries, mediaType: WikidataMediaTypeTV},
	{qid: wikidataQIDTelevisionFilm, mediaType: WikidataMediaTypeTV},
	{qid: wikidataQIDAnimatedTelevision, mediaType: WikidataMediaTypeTV},
}

var (
	wikidataInstanceTypes = func() map[wikidataQID]wikidataMediaType {
		instanceTypes := make(map[wikidataQID]wikidataMediaType, len(wikidataInstanceClasses))
		for _, instance := range wikidataInstanceClasses {
			instanceTypes[instance.qid] = instance.mediaType
		}
		return instanceTypes
	}()
	wikidataInstanceFilter = func() string {
		values := make([]string, len(wikidataInstanceClasses))
		for index, instance := range wikidataInstanceClasses {
			values[index] = "wd:" + string(instance.qid)
		}
		return strings.Join(values, ", ")
	}()
)

type WikidataRelation string

const (
	WikidataRelationSequel    WikidataRelation = "sequel"
	WikidataRelationPrequel   WikidataRelation = "prequel"
	WikidataRelationSpinOff   WikidataRelation = "spinoff"
	wikidataRelationParent    WikidataRelation = "parent"
	WikidataRelationFranchise WikidataRelation = "franchise"
)

var wikidataRelationPriority = map[WikidataRelation]int{
	WikidataRelationSequel:    5,
	WikidataRelationPrequel:   4,
	WikidataRelationSpinOff:   3,
	wikidataRelationParent:    2,
	WikidataRelationFranchise: 1,
}

// The QID is interpolated into SPARQL, so only the shape Wikidata can return is
// accepted.
var wikidataQIDPattern = regexp.MustCompile(`^Q[0-9]+$`)

type artworkResolver func(ctx context.Context, imdbID, title string) (ImdbArtwork, error)

type sparqlValue struct {
	Type  string `json:"type"`
	Value string `json:"value"`
}

// These JSON names are the SPARQL SELECT variables below; a struct keeps the
// response shape explicit while the query itself remains the provider contract.
type sparqlBinding struct {
	Relation     sparqlValue `json:"relation"`
	IMDbID       sparqlValue `json:"imdbId"`
	RelatedLabel sparqlValue `json:"relatedLabel"`
	Publication  sparqlValue `json:"pubDate"`
	Instance     sparqlValue `json:"inst"`
}

type sparqlResponse struct {
	Results struct {
		Bindings []sparqlBinding `json:"bindings"`
	} `json:"results"`
}

type wikidataSearchPayload struct {
	Query struct {
		Search []struct {
			Title string `json:"title"`
		} `json:"search"`
	} `json:"query"`
}

type wikidataStatusError struct {
	status int
	body   string
}

func (e wikidataStatusError) Error() string {
	if e.body == "" {
		return fmt.Sprintf("wikidata returned HTTP %d", e.status)
	}
	return fmt.Sprintf("wikidata returned HTTP %d: %s", e.status, e.body)
}

// wikidataClient serializes provider calls to respect rate limits.
type WikidataClient struct {
	ApiURL         string
	SparqlURLs     []string
	ResolveArtwork artworkResolver
	Attempts       int
	BaseDelay      time.Duration

	fetchMu core.WatchlistMutex
}

func NewWikidataClient(artwork artworkResolver) *WikidataClient {
	return &WikidataClient{
		ApiURL:         defaultWikidataAPIURL,
		SparqlURLs:     slices.Clone(defaultWikidataSparqlURLs),
		ResolveArtwork: artwork,
		Attempts:       2,
		BaseDelay:      500 * time.Millisecond,
	}
}

func (client *WikidataClient) FetchRelatedTitles(ctx context.Context, item core.MediaItem) ([]watchlistapi.RelatedTitle, error) {
	if !RelatedTitlesImdbPattern.MatchString(item.ID) {
		return nil, fmt.Errorf("related titles id %q is not an IMDb title id", item.ID)
	}

	client.fetchMu.Lock()
	defer client.fetchMu.Unlock()

	qid, err := client.ResolveQID(ctx, item.ID)
	if err != nil {
		return nil, err
	}
	// Cache empty results too, so unknown titles aren't retried every pass.
	if qid == "" {
		return []watchlistapi.RelatedTitle{}, nil
	}

	bindings, err := client.querySparql(ctx, qid)
	if err != nil {
		return nil, err
	}
	results := processWikidataBindings(bindings, item.ID)
	// Every row is checked: IMDb is the only source that tells an episode from
	// a title of the same franchise, and Wikidata files some episodes as series.
	results, _ = client.RefineRelatedTitles(ctx, results, true)
	return results, nil
}

// resolveQID uses the Action API before issuing the SPARQL query.
func (client *WikidataClient) ResolveQID(ctx context.Context, imdbID string) (wikidataQID, error) {
	params := url.Values{
		"action":      {"query"},
		"list":        {"search"},
		"srsearch":    {"haswbstatement:P345=" + imdbID},
		"srnamespace": {"0"},
		"format":      {"json"},
	}
	var payload wikidataSearchPayload
	if err := client.getJSON(ctx, client.ApiURL, params, "", &payload); err != nil {
		return "", err
	}
	if len(payload.Query.Search) == 0 {
		return "", nil
	}
	qid := strings.TrimSpace(payload.Query.Search[0].Title)
	if !wikidataQIDPattern.MatchString(qid) {
		return "", fmt.Errorf("wikidata returned an unexpected entity id %q", qid)
	}
	return wikidataQID(qid), nil
}

func (client *WikidataClient) querySparql(ctx context.Context, qid wikidataQID) ([]sparqlBinding, error) {
	query := fmt.Sprintf(`
PREFIX wd: <http://www.wikidata.org/entity/>
PREFIX wdt: <http://www.wikidata.org/prop/direct/>
PREFIX rdfs: <http://www.w3.org/2000/01/rdf-schema#>

SELECT DISTINCT ?relation ?imdbId ?relatedLabel ?pubDate ?inst WHERE {
  {
    SELECT DISTINCT ?relation ?related WHERE {
      VALUES ?item { wd:%s }
      {
        ?item wdt:P155 ?related . BIND("prequel" AS ?relation)
      } UNION {
        ?related wdt:P156 ?item . BIND("prequel" AS ?relation)
      } UNION {
        ?item wdt:P156 ?related . BIND("sequel" AS ?relation)
      } UNION {
        ?related wdt:P155 ?item . BIND("sequel" AS ?relation)
      } UNION {
        ?item wdt:P2512 ?related . BIND("spinoff" AS ?relation)
      } UNION {
        ?related wdt:P2512 ?item . BIND("parent" AS ?relation)
      } UNION {
        ?item wdt:P179 ?series . ?related wdt:P179 ?series . BIND("franchise" AS ?relation)
      } UNION {
        ?item wdt:P179 ?series . ?series wdt:P527 ?related . BIND("franchise" AS ?relation)
      } UNION {
        ?item wdt:P8345 ?franchise . ?related wdt:P8345 ?franchise . BIND("franchise" AS ?relation)
      } UNION {
        ?item wdt:P8345 ?franchise . ?franchise wdt:P527 ?related . BIND("franchise" AS ?relation)
      }
      FILTER(?related != ?item)
      # Episodes are parts of the series and would crowd out the LIMIT.
      FILTER NOT EXISTS { ?related wdt:P31/wdt:P279* wd:Q21191270 }
    }
    LIMIT 60
  }
  ?related wdt:P345 ?imdbId .
  OPTIONAL {
    ?related rdfs:label ?relatedLabel .
    FILTER(LANG(?relatedLabel) = "en")
  }
  OPTIONAL { ?related wdt:P577 ?pubDate . }
  OPTIONAL {
    ?related wdt:P31 ?inst .
    FILTER(?inst IN (%s))
  }
}
`, string(qid), wikidataInstanceFilter)
	params := url.Values{"query": {query}}
	var failures []error
	for _, endpoint := range client.SparqlURLs {
		var payload sparqlResponse
		err := client.getJSON(ctx, endpoint, params, "application/sparql-results+json", &payload)
		if err == nil {
			return payload.Results.Bindings, nil
		}
		failures = append(failures, fmt.Errorf("%s: %w", endpoint, err))
		if ctx.Err() != nil {
			break
		}
	}
	return nil, errors.Join(failures...)
}

// refineRelatedTitles resolves each row's IMDb kind, dropping the episodes: an
// episode is a part of a series, not a related title. verifyAll re-checks rows
// whose Wikidata fields are already complete, which cleans older sidecars.
func (client *WikidataClient) RefineRelatedTitles(ctx context.Context,
	results []watchlistapi.RelatedTitle, verifyAll bool,
) ([]watchlistapi.RelatedTitle, bool) {
	if client.ResolveArtwork == nil {
		return results, false
	}
	kept := make([]watchlistapi.RelatedTitle, 0, len(results))
	changed := false
	for _, title := range results {
		if !verifyAll && !RelatedTitleNeedsArtwork(title) {
			kept = append(kept, title)
			continue
		}
		enriched, episode := client.resolveTitleArtwork(ctx, &title)
		if episode {
			changed = true
			continue
		}
		changed = changed || enriched
		kept = append(kept, title)
	}
	return kept, changed
}

// resolveTitleArtwork fills what Wikidata left out and reports whether IMDb
// files the title as an episode.
func (client *WikidataClient) resolveTitleArtwork(ctx context.Context,
	title *watchlistapi.RelatedTitle,
) (changed, episode bool) {
	if ctx.Err() != nil || !RelatedTitlesImdbPattern.MatchString(title.Id) ||
		client.ResolveArtwork == nil {
		return false, false
	}
	artwork, err := client.ResolveArtwork(ctx, title.Id, title.Title)
	if err != nil {
		slog.Debug("Watchlist: related title artwork lookup failed",
			"id", title.Id, "error", err)
		return false, false
	}
	if imdbKindIsEpisode(artwork.Kind) {
		return false, true
	}
	if artwork.PosterURL != "" && (title.PosterUrl == nil || *title.PosterUrl != artwork.PosterURL) {
		title.PosterUrl = &artwork.PosterURL
		changed = true
	}
	if artwork.Title != "" && (strings.TrimSpace(title.Title) == "" ||
		strings.EqualFold(title.Title, title.Id)) && title.Title != artwork.Title {
		title.Title = artwork.Title
		changed = true
	}
	if artwork.Year > 0 && (title.Year == nil || *title.Year <= 0) {
		title.Year = &artwork.Year
		changed = true
	}
	if artwork.Type != "" && (title.Type == nil || *title.Type != string(artwork.Type)) {
		title.Type = lo.ToPtr(string(artwork.Type))
		changed = true
	}
	return changed, false
}

func RelatedTitleNeedsArtwork(title watchlistapi.RelatedTitle) bool {
	return strings.TrimSpace(title.Title) == "" ||
		strings.EqualFold(strings.TrimSpace(title.Title), title.Id) ||
		title.Year == nil || *title.Year <= 0 ||
		title.Type == nil || strings.TrimSpace(*title.Type) == ""
}

func (client *WikidataClient) getJSON(ctx context.Context, target string, params url.Values,
	accept string, out any,
) error {
	if len(params) > 0 {
		target += "?" + params.Encode()
	}
	// A rate limit is the endpoint's, not the query's: stop instead of sending
	// the same load again.
	return core.RetryProviderErr(ctx, client.Attempts, client.BaseDelay,
		func(err error) bool { return isTransientWikidataError(err) && !isRateLimited(err) },
		func() error { return client.getJSONOnce(ctx, target, accept, out) })
}

func (client *WikidataClient) getJSONOnce(ctx context.Context, target, accept string, out any) error {
	request, err := http.NewRequestWithContext(ctx, http.MethodGet, target, nil)
	if err != nil {
		return err
	}
	request.Header.Set("User-Agent", WikidataUserAgent)
	if accept != "" {
		request.Header.Set("Accept", accept)
	}
	response, err := WikidataHTTPClient.Do(request)
	if err != nil {
		return err
	}
	defer func() { _ = response.Body.Close() }()
	if response.StatusCode < 200 || response.StatusCode >= 300 {
		body, _ := io.ReadAll(io.LimitReader(response.Body, 160))
		return wikidataStatusError{status: response.StatusCode, body: strings.TrimSpace(string(body))}
	}
	data, err := io.ReadAll(response.Body)
	if err != nil {
		return err
	}
	if err := json.Unmarshal(data, out); err != nil {
		return fmt.Errorf("decode wikidata response: %w", err)
	}
	return nil
}

func isRateLimited(err error) bool {
	var statusErr wikidataStatusError
	return errors.As(err, &statusErr) && statusErr.status == http.StatusTooManyRequests
}

func isTransientWikidataError(err error) bool {
	var statusErr wikidataStatusError
	if errors.As(err, &statusErr) {
		return core.IsRetryableProviderStatus(statusErr.status)
	}
	return true
}

// Keep the strongest relation for each IMDb id.
func processWikidataBindings(bindings []sparqlBinding, rootImdb string) []watchlistapi.RelatedTitle {
	root := strings.ToLower(strings.TrimSpace(rootImdb))
	deduped := make(map[string]watchlistapi.RelatedTitle)
	for _, binding := range bindings {
		imdbID := strings.ToLower(strings.TrimSpace(binding.IMDbID.Value))
		if imdbID == "" || imdbID == root {
			continue
		}
		relation := WikidataRelation(strings.TrimSpace(binding.Relation.Value))
		if _, known := wikidataRelationPriority[relation]; !known {
			relation = WikidataRelationFranchise
		}
		title := strings.TrimSpace(binding.RelatedLabel.Value)
		if title == "" {
			title = imdbID
		}
		year := parseWikidataYear(binding.Publication.Value)
		// The day rides along with the relation; no extra request.
		releaseDate := ParseWikidataDate(binding.Publication.Value)
		detectedType := wikidataDetectedType(binding.Instance.Value)

		existing, seen := deduped[imdbID]
		if !seen {
			entry := watchlistapi.RelatedTitle{Id: imdbID, Title: title, Relation: string(relation)}
			if year > 0 {
				entry.Year = &year
			}
			if releaseDate != "" {
				entry.ReleaseDate = &releaseDate
			}
			if detectedType != "" {
				mediaType := string(detectedType)
				entry.Type = &mediaType
			}
			deduped[imdbID] = entry
			continue
		}
		if wikidataRelationPriority[relation] > wikidataRelationPriority[WikidataRelation(existing.Relation)] {
			existing.Relation = string(relation)
		}
		if year > 0 && (existing.Year == nil || year < *existing.Year) {
			existing.Year = &year
		}
		if releaseDate != "" && (existing.ReleaseDate == nil || releaseDate < *existing.ReleaseDate) {
			existing.ReleaseDate = &releaseDate
		}
		if detectedType != "" && existing.Type == nil {
			mediaType := string(detectedType)
			existing.Type = &mediaType
		}
		if existing.Title == existing.Id && title != imdbID {
			existing.Title = title
		}
		deduped[imdbID] = existing
	}

	results := make([]watchlistapi.RelatedTitle, 0, len(deduped))
	for _, entry := range deduped {
		results = append(results, entry)
	}
	// Strongest relation first, then oldest title; the id keeps the order
	// deterministic when two titles share a relation and year.
	slices.SortStableFunc(results, func(left, right watchlistapi.RelatedTitle) int {
		if leftPriority, rightPriority := wikidataRelationPriority[WikidataRelation(left.Relation)], wikidataRelationPriority[WikidataRelation(right.Relation)]; leftPriority != rightPriority {
			return rightPriority - leftPriority
		}
		leftYear, rightYear := wikidataSortYear(left.Year), wikidataSortYear(right.Year)
		if leftYear != rightYear {
			return leftYear - rightYear
		}
		return strings.Compare(left.Id, right.Id)
	})
	return results
}

func wikidataSortYear(year *int) int {
	if year == nil || *year <= 0 {
		return 9999
	}
	return *year
}

// parseWikidataDate keeps the day of a SPARQL time value; year-only statements
// arrive as a January 1st placeholder, which is the best this path can tell.
func ParseWikidataDate(value string) string {
	trimmed := strings.TrimLeft(strings.TrimSpace(value), "+-")
	if len(trimmed) < 10 || trimmed[4] != '-' || trimmed[7] != '-' {
		return ""
	}
	date, err := time.Parse(time.DateOnly, trimmed[:10])
	if err != nil {
		return ""
	}
	return date.Format(time.DateOnly)
}

func parseWikidataYear(value string) int {
	trimmed := strings.TrimLeft(strings.TrimSpace(value), "+-")
	if len(trimmed) < 4 {
		return 0
	}
	year := 0
	for _, digit := range trimmed[:4] {
		if digit < '0' || digit > '9' {
			return 0
		}
		year = year*10 + int(digit-'0')
	}
	return year
}

func wikidataDetectedType(instanceURI string) wikidataMediaType {
	return wikidataInstanceTypes[wikidataInstanceQID(instanceURI)]
}

func wikidataInstanceQID(instanceURI string) wikidataQID {
	qid := instanceURI
	if index := strings.LastIndexByte(qid, '/'); index >= 0 {
		qid = qid[index+1:]
	}
	return wikidataQID(qid)
}
