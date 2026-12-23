// Package l4d2 implements the L4D2 server scraper plugin.
package l4d2

import (
	"context"
	"encoding/json"
	"fmt"
	"html"
	"log/slog"
	"maps"
	"net"
	"net/http"
	"regexp"
	"strconv"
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
	playerCountRE   = regexp.MustCompile(`(?is)<div class=['"]details_info_ceil['"]>\s*Players?:\s*</div>\s*<div class=['"]details_info_ceil['"]>\s*(\d+)(?:\s*/\s*\d+)?\s*</div>`)
	gameLinkRE      = regexp.MustCompile(`(?is)href=['"]steam://connect/([^'"]+)['"]`)
	addressRE       = regexp.MustCompile(`(?is)<div class=['"]details_info_ceil['"]>\s*Address:\s*</div>\s*<div class=['"]details_info_ceil['"]>\s*(.*?)\s*</div>`)
	portRE          = regexp.MustCompile(`(?is)<div class=['"]details_info_ceil['"]>\s*Connection Port:\s*</div>\s*<div class=['"]details_info_ceil['"]>\s*(\d+)\s*</div>`)
	htmlTagRE       = regexp.MustCompile(`(?s)<[^>]+>`)
)

const extremeStatusURL = "https://execlub.biz/stats/ajax/server_status.php"

type ScraperStatus string

const (
	scraperStatusDisabled     ScraperStatus = omnitray.PollerStatusDisabled
	scraperStatusError        ScraperStatus = "Error"
	scraperStatusInitializing ScraperStatus = omnitray.PollerStatusInitializing
	scraperStatusOK           ScraperStatus = omnitray.PollerStatusOK
	scraperStatusStale        ScraperStatus = "Stale (backed off)"
)

type Server struct {
	Name        string
	MapName     string
	PlayerCount int
	IP          string
	Port        int
	URL         string
	IsMatch     bool
	Highlight   bool
}

func newServerWithAddress(name, rawMapName string, playerCount int, serverURL, ip string, port int) Server {
	coldStreamCore := isColdStreamCoreServer(name, MapDisplayName(rawMapName))
	return Server{
		Name:        name,
		MapName:     MapDisplayName(rawMapName),
		PlayerCount: playerCount,
		IP:          ip,
		Port:        port,
		URL:         serverURL,
		IsMatch:     IsCustomMap(rawMapName),
		Highlight:   !IsMappedMap(rawMapName) || coldStreamCore,
	}
}

func isColdStreamCoreServer(name, mapName string) bool {
	return strings.HasPrefix(strings.ToUpper(strings.TrimSpace(name)), "CORE-SS") &&
		strings.HasPrefix(strings.ToLower(strings.TrimSpace(mapName)), "cold stream")
}

// Scraper monitors online L4D2 servers and keeps a separate custom-map match list.
type Scraper struct {
	urls           []string
	client         *http.Client
	markerFile     string
	pollingMinutes int

	mu    sync.RWMutex
	state scraperState

	poller   *omnitray.Poller[map[string]Server]
	StatusCh chan struct{}

	OnNotification func(Server)

	retryBaseDelay time.Duration
}

type scraperState struct {
	matchedServers      map[string]Server
	servers             map[string]Server
	notifiedServers     map[string]bool
	consecutiveFailures uint32
}

func NewScraper(configs ...Config) *Scraper {
	pollingMinutes := DefaultPollingMinutes
	if len(configs) > 0 && configs[0].PollingMinutes > 0 {
		pollingMinutes = configs[0].PollingMinutes
	}
	s := &Scraper{
		urls: []string{
			"https://core-ss.org/mon/3",
			"https://core-ss.org/mon/7",
			"https://core-ss.org/mon/5",
			"https://core-ss.org/mon/6",
			extremeStatusURL,
		},
		client: &http.Client{Timeout: 10 * time.Second},
		state: scraperState{
			matchedServers:  make(map[string]Server),
			servers:         make(map[string]Server),
			notifiedServers: make(map[string]bool),
		},
		retryBaseDelay: time.Second,
		pollingMinutes: pollingMinutes,
	}
	s.markerFile = toolboxconfig.AppConfigPath("l4d2_scraper")
	s.ensurePoller()
	return s
}

func (s *Scraper) pollingInterval() time.Duration {
	return Config{PollingMinutes: s.pollingMinutes}.PollingInterval()
}

func (s *Scraper) ensurePoller() *omnitray.Poller[map[string]Server] {
	if s.poller != nil {
		return s.poller
	}
	s.poller = omnitray.NewPoller(omnitray.PollerConfig[map[string]Server]{
		Name:          "L4D2 Scraper",
		GetMarkerFile: func() string { return s.markerFile },
		GetInterval:   s.pollingInterval,
		OnCheck:       s.checkServers,
		OnDisable: func() {
			s.mu.Lock()
			s.state.matchedServers = make(map[string]Server)
			s.state.servers = make(map[string]Server)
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

func (s *Scraper) Servers() map[string]Server {
	s.mu.RLock()
	defer s.mu.RUnlock()
	return maps.Clone(s.state.servers)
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
		if !omnitray.SleepContext(ctx, s.pollingInterval()) {
			return
		}
		s.mu.Lock()
		s.state.consecutiveFailures = 0
		s.mu.Unlock()
		return
	}

	maxRetries := 5
	var bestMatches map[string]Server
	var bestServers map[string]Server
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
		roundServers := make(map[string]Server, len(s.urls))
		allOK := true
		anyResponded := false

		for _, url := range s.urls {
			srv, reached := s.scrapeURL(ctx, url)
			if reached {
				anyResponded = true
			} else {
				allOK = false
			}
			for _, current := range srv {
				key := current.URL
				roundServers[key] = current
				if current.IsMatch {
					roundMatches[key] = current
					s.mu.RLock()
					wasNotified := s.state.notifiedServers[key]
					s.mu.RUnlock()
					if !wasNotified {
						if s.OnNotification != nil {
							s.OnNotification(current)
						}
						s.mu.Lock()
						s.state.notifiedServers[key] = true
						s.mu.Unlock()
					}
				} else {
					s.mu.Lock()
					delete(s.state.notifiedServers, key)
					s.mu.Unlock()
				}
			}
		}

		// Keep the best partial view of all online servers as well as custom-map
		// matches whenever at least one source responds.
		if anyResponded {
			hadAnyResponse = true
			bestMatches = roundMatches
			bestServers = roundServers
		}

		if allOK {
			s.mu.Lock()
			s.state.matchedServers = roundMatches
			s.state.servers = roundServers
			pruneNotifiedServers(s.state.notifiedServers, roundMatches)
			s.state.consecutiveFailures = 0
			s.mu.Unlock()
			s.emitStatus(scraperStatusOK, lastCheck)
			return
		}
	}

	// All retries exhausted: commit the best partial view, or preserve both views during an outage.
	s.mu.Lock()
	if hadAnyResponse {
		s.state.matchedServers = bestMatches
		s.state.servers = bestServers
		pruneNotifiedServers(s.state.notifiedServers, bestMatches)
	}
	s.state.consecutiveFailures++
	s.mu.Unlock()
	s.emitStatus(scraperStatusError, lastCheck)
}

// pruneNotifiedServers drops notification state for servers that are no longer
// present in the current match set, so the tracking map cannot grow forever.
func pruneNotifiedServers(notified map[string]bool, current map[string]Server) {
	for key := range notified {
		if _, ok := current[key]; !ok {
			delete(notified, key)
		}
	}
}

// scrapeURL fetches one monitor source. reached reports whether the source
// answered with a recognized payload, independently of server availability.
// An empty result with reached=true means the source has no online servers.
func (s *Scraper) scrapeURL(ctx context.Context, targetURL string) (servers []Server, reached bool) {
	headers := []httputil.Option{
		httputil.Header("User-Agent", "Mozilla/5.0"),
	}
	if targetURL == extremeStatusURL {
		headers = append(
			headers,
			httputil.Header("User-Agent", "Mozilla/5.0 (X11; Linux x86_64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/158.0.0.0 Safari/537.36"),
			httputil.Header("Accept", "application/json"),
		)
	}
	body, status, err := httputil.Get(ctx, s.client, targetURL, headers...)
	if err != nil || status != http.StatusOK {
		return nil, false
	}
	bodyStr := string(body)
	if strings.HasPrefix(strings.TrimSpace(bodyStr), "{") {
		servers, ok := parseExtremeStatus(body)
		return servers, ok
	}

	name, mapName, playerCount, ok := parseServerFields(bodyStr)
	if !ok {
		// The "nrs" (no response) marker is the site's offline state. Any
		// other unparseable 200 means the page shape changed, so surface it
		// as a failure instead of silently reporting an empty server list.
		return nil, offlineServerRE.MatchString(bodyStr)
	}
	ip, port := parseServerAddress(bodyStr)
	return []Server{newServerWithAddress(name, mapName, playerCount, targetURL, ip, port)}, true
}

// parseServerAddress extracts the joinable IP and port from a monitor page.
// The game link is authoritative; the address/port rows are a fallback for
// pages that omit the link.
func parseServerAddress(body string) (string, int) {
	if match := gameLinkRE.FindStringSubmatch(body); len(match) >= 2 {
		if ip, port, ok := splitHostPort(match[1]); ok {
			return ip, port
		}
	}
	addressMatch := addressRE.FindStringSubmatch(body)
	portMatch := portRE.FindStringSubmatch(body)
	if len(addressMatch) < 2 || len(portMatch) < 2 {
		return "", 0
	}
	address := stripHTMLTags(addressMatch[1])
	if ip, port, ok := splitHostPort(address); ok {
		return ip, port
	}
	port, err := strconv.Atoi(strings.TrimSpace(portMatch[1]))
	if err != nil || !validPort(port) {
		return "", 0
	}
	if ip := strings.TrimSpace(address); ip != "" {
		return ip, port
	}
	return "", 0
}

func splitHostPort(value string) (string, int, bool) {
	host, portText, err := net.SplitHostPort(strings.TrimSpace(html.UnescapeString(value)))
	if err != nil {
		return "", 0, false
	}
	port, err := strconv.Atoi(portText)
	if err != nil || !validPort(port) {
		return "", 0, false
	}
	host = strings.TrimSpace(host)
	if host == "" {
		return "", 0, false
	}
	return host, port, true
}

func validPort(port int) bool {
	return port > 0 && port <= 65535
}

func parseServerFields(body string) (string, string, int, bool) {
	serverMatch := serverNameRE.FindStringSubmatch(body)
	mapMatch := mapNameRE.FindStringSubmatch(body)
	playersMatch := playerCountRE.FindStringSubmatch(body)
	if len(serverMatch) < 2 || len(mapMatch) < 2 || len(playersMatch) < 2 {
		return "", "", 0, false
	}
	playerCount, err := strconv.Atoi(playersMatch[1])
	if err != nil {
		return "", "", 0, false
	}
	return stripHTMLTags(serverMatch[1]), stripHTMLTags(mapMatch[1]), playerCount, true
}

type extremeStatusResponse struct {
	OK      bool `json:"ok"`
	Servers []struct {
		Hostname      string `json:"hostname"`
		IP            string `json:"ip"`
		Port          int    `json:"port"`
		Map           string `json:"map"`
		OnlinePlayers int    `json:"online_players"`
	} `json:"servers"`
}

func parseExtremeStatus(body []byte) ([]Server, bool) {
	var response extremeStatusResponse
	if err := json.Unmarshal(body, &response); err != nil || !response.OK {
		return nil, false
	}
	servers := make([]Server, 0, len(response.Servers))
	for _, entry := range response.Servers {
		name := strings.TrimSpace(strings.SplitN(entry.Hostname, "|", 2)[0])
		mapName := strings.TrimSpace(entry.Map)
		ip := strings.TrimSpace(entry.IP)
		if name == "" || mapName == "" || ip == "" || entry.Port <= 0 || entry.Port > 65535 || entry.OnlinePlayers < 0 {
			continue
		}
		address := net.JoinHostPort(ip, strconv.Itoa(entry.Port))
		servers = append(servers, newServerWithAddress(
			name,
			mapName,
			entry.OnlinePlayers,
			fmt.Sprintf("steam://connect/%s", address),
			ip,
			entry.Port,
		))
	}
	return servers, true
}

// stripHTMLTags removes HTML tags and decodes entities from a small snippet.
func stripHTMLTags(s string) string {
	withoutTags := htmlTagRE.ReplaceAllString(s, "")
	return strings.TrimSpace(html.UnescapeString(withoutTags))
}
