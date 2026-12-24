// Parallel tracker search: Pirate Bay, Nyaa, Jackett and Rutor.

package streaming

import (
	"context"
	"errors"
	"fmt"
	"html"
	"io"
	"log/slog"
	"net/http"
	"net/url"
	"os"
	"regexp"
	"sort"
	"strconv"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/privateenv"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

const (
	defaultJackettURL = "http://127.0.0.1:9117"
	DefaultRutorURL   = "https://rutor.info"
	// Public engines that need no account and stay reachable when a tracker
	// mirror is blocked by the ISP.
	DefaultNyaaURL         = "https://nyaa.si"
	DefaultPirateBayURL    = "https://apibay.org"
	publicEngineTimeout    = 10 * time.Second
	torrentSearchBodyLimit = 8 << 20
	// INDEXERS can take a while, but a search the user is waiting on should
	// not hang the dialog.
	torrentSearchTimeout = 20 * time.Second
	// Sorting happens in the dialog, so keep every release an engine returns
	// instead of pre-truncating to the healthiest few.
	maxTorrentResults      = 2000
	jackettResultLimit     = 1000
	torrentSearchUserAgent = "Mozilla/5.0 (X11; Linux x86_64; rv:125.0) Gecko/20100101 Firefox/125.0"
)

type torrentSearchEngine string

const (
	TorrentSearchEngineAll       torrentSearchEngine = "all"
	TorrentSearchEngineJackett   torrentSearchEngine = "jackett"
	TorrentSearchEngineRutor     torrentSearchEngine = "rutor"
	TorrentSearchEnginePirateBay torrentSearchEngine = "thepiratebay"
	TorrentSearchEngineNyaa      torrentSearchEngine = "nyaa"
)

var torrentSearchEngines = [...]torrentSearchEngine{
	TorrentSearchEngineJackett,
	TorrentSearchEngineRutor,
	TorrentSearchEnginePirateBay,
	TorrentSearchEngineNyaa,
}

var (
	errTorrentSearchEmptyQuery    = errors.New("the search query is empty")
	torrentSizePattern            = regexp.MustCompile(`(?i)^([\d]+(?:[.,]\d+)?)\s*(B|KB|MB|GB|TB|PB|KIB|MIB|GIB|TIB|PIB)$`)
	rutorRowPattern               = regexp.MustCompile(`(?s)<tr[^>]*class="(?:gai|tum)"[^>]*>.*?</tr>`)
	rutorMagnetPattern            = regexp.MustCompile(`href="(magnet:\?[^"]+)"`)
	rutorNamePattern              = regexp.MustCompile(`(?s)<a href="/torrent/\d+/[^"]*">(.+?)</a>`)
	rutorSizePattern              = regexp.MustCompile(`(?i)([\d]+(?:[.,]\d+)?\s*(?:&nbsp;|\s)\s*(?:B|KB|MB|GB|TB))</td>`)
	rutorSeederPattern            = regexp.MustCompile(`(?s)<span class="green">(\d+)</span>`)
	rutorLeecherPattern           = regexp.MustCompile(`(?s)<span class="red">(\d+)</span>`)
	htmlTagPattern                = regexp.MustCompile(`(?s)<[^>]+>`)
	infoHashFromMagnetPattern     = regexp.MustCompile(`(?i)urn:btih:([0-9a-z]+)`)
	ErrTorrentSearchNotConfigured = errors.New("that search engine is not configured")
)

// torrentSearchSettings reads nonsecret URLs from environment/config and the
// Jackett API key from the private secrets store.
type TorrentSearchSettings struct {
	JackettURL    string
	JackettAPIKey string
	RutorURL      string
	// Public engines; environment only, they are always on.
	NyaaURL      string
	PirateBayURL string
}

func LoadTorrentSearchSettings() TorrentSearchSettings {
	rutorURL, rutorURLSet := os.LookupEnv("WATCHLISTD_RUTOR_URL")
	jackettAPIKey, _ := privateenv.Lookup("WATCHLISTD_JACKETT_API_KEY")
	settings := TorrentSearchSettings{
		JackettURL:    strings.TrimSpace(os.Getenv("WATCHLISTD_JACKETT_URL")),
		JackettAPIKey: strings.TrimSpace(jackettAPIKey),
		RutorURL:      strings.TrimSpace(rutorURL),
		NyaaURL:       strings.TrimSpace(os.Getenv("WATCHLISTD_NYAA_URL")),
		PirateBayURL:  strings.TrimSpace(os.Getenv("WATCHLISTD_PIRATEBAY_URL")),
	}
	config, _ := core.ReadMymediaConfigIfPresent(core.GetBaseDir())
	if settings.JackettURL == "" {
		settings.JackettURL = strings.TrimSpace(config.JackettURL)
	}
	if !rutorURLSet && settings.RutorURL == "" {
		settings.RutorURL = strings.TrimSpace(config.RutorURL)
	}
	if settings.JackettURL == "" {
		settings.JackettURL = defaultJackettURL
	}
	if !rutorURLSet && settings.RutorURL == "" {
		settings.RutorURL = DefaultRutorURL
	}
	if settings.NyaaURL == "" {
		settings.NyaaURL = DefaultNyaaURL
	}
	if settings.PirateBayURL == "" {
		settings.PirateBayURL = DefaultPirateBayURL
	}
	settings.JackettURL = strings.TrimRight(settings.JackettURL, "/")
	settings.RutorURL = strings.TrimRight(settings.RutorURL, "/")
	settings.NyaaURL = strings.TrimRight(settings.NyaaURL, "/")
	settings.PirateBayURL = strings.TrimRight(settings.PirateBayURL, "/")
	return settings
}

// torrentSearchResult is one release the client can hand straight to
// POST /api/torrents. Source is a magnet, an infohash or a .torrent URL.
type TorrentSearchResult struct {
	Name      string              `json:"name"`
	SizeBytes int64               `json:"size_bytes"`
	Seeders   int                 `json:"seeders"`
	Leechers  int                 `json:"leechers"`
	Source    string              `json:"source"`
	Engine    torrentSearchEngine `json:"engine"`
	PageURL   string              `json:"page_url,omitempty"`
}

type TorrentSearchResponse struct {
	Results  []TorrentSearchResult `json:"results"`
	Warnings []string              `json:"warnings"`
}

type TorrentSearchService struct {
	settings     TorrentSearchSettings
	loadSettings func() TorrentSearchSettings
	client       *http.Client
	logger       *slog.Logger
}

func NewTorrentSearchService(
	settings TorrentSearchSettings,
	client *http.Client,
	logger *slog.Logger,
) *TorrentSearchService {
	if client == nil {
		client = &http.Client{Timeout: torrentSearchTimeout}
	}
	if logger == nil {
		logger = slog.Default()
	}
	return &TorrentSearchService{settings: settings, client: client, logger: logger}
}

// newLiveTorrentSearchService rereads mymedia's config.json for every search,
// so an API key typed into the settings window works without restarting the
// daemon.
func NewLiveTorrentSearchService(client *http.Client, logger *slog.Logger) *TorrentSearchService {
	service := NewTorrentSearchService(TorrentSearchSettings{}, client, logger)
	service.loadSettings = LoadTorrentSearchSettings
	return service
}

func (s *TorrentSearchService) currentSettings() TorrentSearchSettings {
	if s.loadSettings != nil {
		return s.loadSettings()
	}
	return s.settings
}

func (s *TorrentSearchService) Engines(requested string) []torrentSearchEngine {
	settings := s.currentSettings()
	available := make([]torrentSearchEngine, 0, len(torrentSearchEngines))
	if settings.JackettAPIKey != "" {
		available = append(available, TorrentSearchEngineJackett)
	}
	if settings.RutorURL != "" {
		available = append(available, TorrentSearchEngineRutor)
	}
	if settings.PirateBayURL != "" {
		available = append(available, TorrentSearchEnginePirateBay)
	}
	if settings.NyaaURL != "" {
		available = append(available, TorrentSearchEngineNyaa)
	}
	requestedEngine := torrentSearchEngine(strings.ToLower(strings.TrimSpace(requested)))
	if requestedEngine == "" || requestedEngine == TorrentSearchEngineAll {
		return available
	}
	for _, engine := range available {
		if engine == requestedEngine {
			return []torrentSearchEngine{requestedEngine}
		}
	}
	for _, engine := range torrentSearchEngines {
		if engine == requestedEngine {
			return nil
		}
	}
	return nil
}

func (s *TorrentSearchService) Search(
	ctx context.Context,
	query string,
	engine string,
) ([]TorrentSearchResult, []string, error) {
	query = strings.TrimSpace(query)
	if query == "" {
		return nil, nil, errTorrentSearchEmptyQuery
	}
	engines := s.Engines(engine)
	if len(engines) == 0 {
		requested := strings.ToLower(strings.TrimSpace(engine))
		if requested == "" || torrentSearchEngine(requested) == TorrentSearchEngineAll {
			return nil, nil, fmt.Errorf("%w: no torrent search engine is configured",
				ErrTorrentSearchNotConfigured)
		}
		return nil, nil, fmt.Errorf("%w: %s", ErrTorrentSearchNotConfigured, requested)
	}

	var (
		mu       core.WatchlistMutex
		wg       sync.WaitGroup
		results  []TorrentSearchResult
		warnings []string
	)
	for _, name := range engines {
		wg.Add(1)
		go func() {
			defer wg.Done()
			var (
				found []TorrentSearchResult
				err   error
			)
			switch name {
			case TorrentSearchEngineJackett:
				found, err = s.SearchJackett(ctx, query)
			case TorrentSearchEngineRutor:
				found, err = s.SearchRutor(ctx, query)
			case TorrentSearchEnginePirateBay:
				found, err = s.SearchPirateBay(ctx, query)
			case TorrentSearchEngineNyaa:
				found, err = s.SearchNyaa(ctx, query)
			}
			mu.Lock()
			defer mu.Unlock()
			if err != nil {
				s.logger.Debug("torrent search: engine failed", "engine", string(name), "error", err)
				warnings = append(warnings, searchWarning(name, err))
				return
			}
			results = append(results, found...)
		}()
	}
	wg.Wait()

	return RankTorrentResults(results), warnings, nil
}

// searchWarning keeps the daemon's log detailed but the dialog's status line
// short: the last error segment is the useful one ("connection reset by
// peer", "HTTP 502") and the full error is already in the journal.
func searchWarning(engine torrentSearchEngine, err error) string {
	message := err.Error()
	if index := strings.LastIndex(message, ": "); index >= 0 {
		message = message[index+2:]
	}
	return string(engine) + ": " + message
}

func RankTorrentResults(results []TorrentSearchResult) []TorrentSearchResult {
	seen := make(map[string]bool)
	unique := make([]TorrentSearchResult, 0, len(results))
	for _, result := range results {
		result.Name = strings.TrimSpace(result.Name)
		result.Source = strings.TrimSpace(result.Source)
		if result.Name == "" || result.Source == "" {
			continue
		}
		key := strings.ToLower(result.Source)
		if match := infoHashFromMagnetPattern.FindStringSubmatch(result.Source); match != nil {
			key = "hash:" + strings.ToLower(match[1])
		}
		if seen[key] {
			continue
		}
		seen[key] = true
		unique = append(unique, result)
	}
	sort.SliceStable(unique, func(i, j int) bool {
		if unique[i].Seeders != unique[j].Seeders {
			return unique[i].Seeders > unique[j].Seeders
		}
		return unique[i].Name < unique[j].Name
	})
	if len(unique) > maxTorrentResults {
		unique = unique[:maxTorrentResults]
	}
	return unique
}

// parseTorrentSize converts "1.09 GB", "1,09 GB" or "500 MB" to bytes.
func ParseTorrentSize(text string) int64 {
	text = strings.ReplaceAll(text, "&nbsp;", " ")
	text = strings.ReplaceAll(text, "\u00a0", " ")
	text = strings.Join(strings.Fields(cleanHTMLText(text)), " ")
	match := torrentSizePattern.FindStringSubmatch(text)
	if match == nil {
		return 0
	}
	value, err := strconv.ParseFloat(strings.ReplaceAll(match[1], ",", "."), 64)
	if err != nil {
		return 0
	}
	var multiplier float64
	switch strings.ToUpper(match[2]) {
	case "B":
		multiplier = 1
	case "KB", "KIB":
		multiplier = 1 << 10
	case "MB", "MIB":
		multiplier = 1 << 20
	case "GB", "GIB":
		multiplier = 1 << 30
	case "TB", "TIB":
		multiplier = 1 << 40
	case "PB", "PIB":
		multiplier = 1 << 50
	}
	return int64(value * multiplier)
}

func readLimitedBody(response *http.Response) ([]byte, error) {
	body, err := io.ReadAll(io.LimitReader(response.Body, torrentSearchBodyLimit+1))
	if err != nil {
		return nil, err
	}
	if len(body) > torrentSearchBodyLimit {
		return nil, fmt.Errorf("torrent search response exceeds %d bytes", torrentSearchBodyLimit)
	}
	return body, nil
}

// fetchTorrentSearchBody is the plain GET every public engine issues: a browser
// user agent (Nyaa and Rutor serve a challenge page without one), a timeout the
// user waits on, and a non-200 as an error named after the engine.
func (s *TorrentSearchService) fetchTorrentSearchBody(
	ctx context.Context,
	engine torrentSearchEngine,
	endpoint string,
) ([]byte, error) {
	ctx, cancel := context.WithTimeout(ctx, publicEngineTimeout)
	defer cancel()
	request, err := http.NewRequestWithContext(ctx, http.MethodGet, endpoint, nil)
	if err != nil {
		return nil, fmt.Errorf("build %s request: %w", engine, err)
	}
	request.Header.Set("User-Agent", torrentSearchUserAgent)
	response, err := s.client.Do(request)
	if err != nil {
		return nil, fmt.Errorf("query %s: %w", engine, err)
	}
	defer func() { _ = response.Body.Close() }()
	if response.StatusCode != http.StatusOK {
		return nil, fmt.Errorf("query %s: HTTP %d", engine, response.StatusCode)
	}
	body, err := readLimitedBody(response)
	if err != nil {
		return nil, fmt.Errorf("read %s response: %w", engine, err)
	}
	return body, nil
}

func cleanHTMLText(text string) string {
	return strings.TrimSpace(html.UnescapeString(htmlTagPattern.ReplaceAllString(text, "")))
}

func magnetFromInfoHash(hash, name string) string {
	hash = strings.TrimSpace(hash)
	if hash == "" {
		return ""
	}
	magnet := "magnet:?xt=urn:btih:" + url.QueryEscape(hash)
	if name != "" {
		magnet += "&dn=" + url.QueryEscape(name)
	}
	return magnet
}

func atoiOr(text string, fallback int) int {
	text = strings.TrimSpace(strings.ReplaceAll(text, ",", ""))
	if text == "" {
		return fallback
	}
	value, err := strconv.Atoi(text)
	if err != nil {
		return fallback
	}
	return value
}

func firstNonEmptyString(values ...string) string {
	for _, value := range values {
		if value = strings.TrimSpace(value); value != "" {
			return value
		}
	}
	return ""
}
