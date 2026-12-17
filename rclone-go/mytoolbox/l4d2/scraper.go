// Package l4d2 implements the L4D2 server scraper plugin.
package l4d2

import (
	"context"
	"html"
	"log/slog"
	"maps"
	"net/http"
	"regexp"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
	toolboxconfig "github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

var (
	serverNameRE = regexp.MustCompile(`(?is)<div id=['"]servername_onl['"]>\s*(.*?)\s*</div>`)
	// The monitor renders a reachable but non-responding server with the
	// "nrs" id and no map row; that is a healthy page, not a scrape failure.
	offlineServerRE = regexp.MustCompile(`(?is)<div id=['"]servername_nrs['"]>\s*.*?\s*</div>`)
	mapNameRE       = regexp.MustCompile(`(?is)<div class=['"]details_info_ceil['"]>\s*Map:\s*</div>\s*<div class=['"]details_info_ceil['"]>\s*(.*?)\s*</div>`)
	htmlTagRE       = regexp.MustCompile(`(?s)<[^>]+>`)
)

type ScraperStatus string

const (
	scraperStatusDisabled     ScraperStatus = omnitray.PollerStatusDisabled
	scraperStatusError        ScraperStatus = "Error"
	scraperStatusInitializing ScraperStatus = omnitray.PollerStatusInitializing
	scraperStatusOK           ScraperStatus = omnitray.PollerStatusOK
	scraperStatusStale        ScraperStatus = "Stale (backed off)"
)

type Server struct {
	Name    string
	MapName string
	URL     string
	IsMatch bool
}

// Scraper monitors L4D2 server pages for custom maps.
type Scraper struct {
	urls       []string
	client     *http.Client
	markerFile string

	mu    sync.RWMutex
	state scraperState

	poller   *omnitray.Poller[map[string]Server]
	StatusCh chan struct{}

	OnNotification func(Server)

	retryBaseDelay time.Duration
}

type scraperState struct {
	matchedServers      map[string]Server
	notifiedServers     map[string]bool
	consecutiveFailures uint32
}

func NewScraper() *Scraper {
	s := &Scraper{
		urls: []string{
			"https://core-ss.org/mon/1",
			"https://core-ss.org/mon/3",
			"https://core-ss.org/mon/4",
			"https://core-ss.org/mon/5",
		},
		client: &http.Client{Timeout: 10 * time.Second},
		state: scraperState{
			matchedServers:  make(map[string]Server),
			notifiedServers: make(map[string]bool),
		},
		retryBaseDelay: time.Second,
	}
	s.markerFile = toolboxconfig.AppConfigPath("l4d2_scraper")
	s.ensurePoller()
	return s
}

func (s *Scraper) ensurePoller() *omnitray.Poller[map[string]Server] {
	if s.poller != nil {
		return s.poller
	}
	s.poller = omnitray.NewPoller(omnitray.PollerConfig[map[string]Server]{
		Name:          "L4D2 Scraper",
		GetMarkerFile: func() string { return s.markerFile },
		Interval:      600 * time.Second,
		OnCheck:       s.checkServers,
		OnDisable: func() {
			s.mu.Lock()
			s.state.matchedServers = make(map[string]Server)
			s.state.notifiedServers = make(map[string]bool)
			s.mu.Unlock()
		},
	})
	if s.StatusCh == nil {
		s.StatusCh = s.poller.StatusCh
	} else {
		s.poller.StatusCh = s.StatusCh
	}
	return s.poller
}

// Enabled returns whether the scraper is enabled (marker file exists).
func (s *Scraper) Enabled() bool {
	return s.ensurePoller().Enabled()
}

func (s *Scraper) CurrentStatus() ScraperStatus {
	return ScraperStatus(s.ensurePoller().CurrentStatus())
}

func (s *Scraper) LastCheckTime() *time.Time {
	return s.ensurePoller().LastCheckTime()
}

func (s *Scraper) Toggle(ctx context.Context) {
	s.ensurePoller().Toggle(ctx)
}

func (s *Scraper) Run(ctx context.Context) {
	s.ensurePoller().Run(ctx)
}

func (s *Scraper) emitStatus(status ScraperStatus, lastCheck *time.Time) {
	s.ensurePoller().EmitStatus(string(status), lastCheck)
}

func (s *Scraper) MatchedServers() map[string]Server {
	s.mu.RLock()
	defer s.mu.RUnlock()
	return maps.Clone(s.state.matchedServers)
}

func (s *Scraper) checkServers(ctx context.Context) {
	if !s.ensurePoller().StartCheck() {
		return
	}
	defer s.ensurePoller().FinishCheck()

	now := time.Now().UTC()
	lastCheck := &now
	s.mu.RLock()
	consec := s.state.consecutiveFailures
	s.mu.RUnlock()

	if consec > 10 {
		slog.Debug("L4D2 Scraper: Too many consecutive failures, backing off", "count", consec)
		s.emitStatus(scraperStatusStale, lastCheck)
		if !omnitray.SleepContext(ctx, 600*time.Second) {
			return
		}
		s.mu.Lock()
		s.state.consecutiveFailures = 0
		s.mu.Unlock()
		return
	}

	maxRetries := 5
	var bestMatches map[string]Server
	hadAnyResponse := false

	for attempt := 1; attempt <= maxRetries; attempt++ {
		if attempt > 1 {
			delay := omnitray.ExponentialBackoffDelay(s.retryBaseDelay, attempt-1)
			slog.Debug("L4D2 Scraper: Retrying", "attempt", attempt, "delay", delay)
			if !omnitray.SleepContext(ctx, delay) {
				return
			}
		}

		roundMatches := make(map[string]Server, len(s.urls))
		allOK := true
		anyResponded := false

		for _, url := range s.urls {
			srv, reached := s.scrapeURL(ctx, url)
			if reached {
				anyResponded = true
			} else {
				allOK = false
			}
			if srv != nil {
				if srv.IsMatch {
					roundMatches[url] = *srv
					s.mu.RLock()
					wasNotified := s.state.notifiedServers[url]
					s.mu.RUnlock()
					if !wasNotified {
						if s.OnNotification != nil {
							s.OnNotification(*srv)
						}
						s.mu.Lock()
						s.state.notifiedServers[url] = true
						s.mu.Unlock()
					}
				} else {
					s.mu.Lock()
					delete(s.state.notifiedServers, url)
					s.mu.Unlock()
				}
			}
		}

		// Update bestMatches whenever at least one URL responded so we have a
		// fresh view of whatever servers are reachable.
		if anyResponded {
			hadAnyResponse = true
			bestMatches = roundMatches
		}

		if allOK {
			s.mu.Lock()
			s.state.matchedServers = roundMatches
			s.state.consecutiveFailures = 0
			s.mu.Unlock()
			s.emitStatus(scraperStatusOK, lastCheck)
			return
		}
	}

	// All retries exhausted: commit best partial view, or preserve matches during complete outage.
	s.mu.Lock()
	if hadAnyResponse {
		s.state.matchedServers = bestMatches
	}
	s.state.consecutiveFailures++
	s.mu.Unlock()
	s.emitStatus(scraperStatusError, lastCheck)
}

// scrapeURL fetches one monitor page. reached reports that the page answered,
// which is independent of the monitored server being online: an offline server
// still has a healthy page with no map row. A nil server with reached=true
// means that server is offline.
func (s *Scraper) scrapeURL(ctx context.Context, targetURL string) (srv *Server, reached bool) {
	body, status, err := httputil.Get(ctx, s.client, targetURL, httputil.Header("User-Agent", "Mozilla/5.0"))
	if err != nil || status != http.StatusOK {
		return nil, false
	}
	bodyStr := string(body)

	name, mapName, ok := parseServerFields(bodyStr)
	if !ok {
		// The "nrs" (no response) marker is the site's offline state. Any
		// other unparseable 200 means the page shape changed, so surface it
		// as a failure instead of silently reporting an empty server list.
		return nil, offlineServerRE.MatchString(bodyStr)
	}
	return &Server{
		Name:    name,
		MapName: mapName,
		URL:     targetURL,
		IsMatch: IsCustomMap(mapName),
	}, true
}

func IsCustomMap(mapName string) bool {
	if mapName == "" {
		return false
	}
	lower := strings.ToLower(mapName)
	isAlpine := strings.Contains(lower, "c13m") || strings.Contains(lower, "southpine")
	isCustom := mapName[0] != 'c' || (len(mapName) < 2 || !isDigit(mapName[1]))
	return isAlpine || isCustom
}

func isDigit(b byte) bool {
	return b >= '0' && b <= '9'
}

func parseServerFields(body string) (string, string, bool) {
	serverMatch := serverNameRE.FindStringSubmatch(body)
	mapMatch := mapNameRE.FindStringSubmatch(body)
	if len(serverMatch) < 2 || len(mapMatch) < 2 {
		return "", "", false
	}
	return stripHTMLTags(serverMatch[1]), stripHTMLTags(mapMatch[1]), true
}

// stripHTMLTags removes HTML tags and decodes entities from a small snippet.
func stripHTMLTags(s string) string {
	withoutTags := htmlTagRE.ReplaceAllString(s, "")
	return strings.TrimSpace(html.UnescapeString(withoutTags))
}
