package l4d2

import (
	"context"
	"net/http"
	"net/http/httptest"
	"path/filepath"
	"testing"
	"time"
)

func TestScraperPollingIntervalUsesConfig(t *testing.T) {
	configured := NewScraper(Config{PollingMinutes: 3})
	if got, want := configured.pollingInterval(), 3*time.Minute; got != want {
		t.Fatalf("configured polling interval = %v, want %v", got, want)
	}

	defaulted := NewScraper()
	if got, want := defaulted.pollingInterval(), time.Duration(DefaultPollingMinutes)*time.Minute; got != want {
		t.Fatalf("default polling interval = %v, want %v", got, want)
	}
}

func TestScraperPrunesNotifiedServersNoLongerPresent(t *testing.T) {
	s, servers := newTestScraper([]string{customMapPage("Server A", "tankrun_v3")})
	defer closeTestServers(servers)

	s.state.notifiedServers["http://gone.invalid/mon/1"] = true
	s.checkServers(t.Context())

	s.mu.RLock()
	_, staleKept := s.state.notifiedServers["http://gone.invalid/mon/1"]
	_, currentKept := s.state.notifiedServers[servers[0].URL]
	s.mu.RUnlock()
	if staleKept {
		t.Fatal("removed server remained in notifiedServers forever")
	}
	if !currentKept {
		t.Fatal("current matched server should remain in notifiedServers")
	}
}

func TestCleanHTML(t *testing.T) {
	cases := []struct {
		input    string
		expected string
	}{
		{"<b>hello</b>", "hello"},
		{"plain text", "plain text"},
		{"<div id='x'>Server Name</div>", "Server Name"},
		{"  <span>  trimmed  </span>  ", "trimmed"},
	}
	for _, tc := range cases {
		result := stripHTMLTags(tc.input)
		if result != tc.expected {
			t.Errorf("stripHTMLTags(%q) = %q, want %q", tc.input, result, tc.expected)
		}
	}
}

func TestIsCustomMap(t *testing.T) {
	cases := []struct {
		mapName  string
		expected bool
	}{
		{"", false},
		{"c1m1_hotel", false},
		{"c2m3_coaster", false},
		{"tankrun_v3", true},
		{"deathcraft_hag", true},
		{"l4d2_stadium5_arena", true},
		{"c13m1_southpine", true},
		{"southpine_bridge", true},
	}
	for _, tc := range cases {
		result := IsCustomMap(tc.mapName)
		if result != tc.expected {
			t.Errorf("IsCustomMap(%q) = %v, want %v", tc.mapName, result, tc.expected)
		}
	}
}

// TestScraperEmitStatusStoresLatestState verifies that rapid emitStatus calls
// store the latest status and lastCheck in state, and that the channel holds
// exactly one pending ping without overflowing.
func TestScraperEmitStatusStoresLatestState(t *testing.T) {
	s := NewScraper()

	for i := 0; i < 30; i++ {
		s.emitStatus("Stale", nil)
	}
	s.emitStatus(scraperStatusOK, nil)

	select {
	case <-s.StatusCh:
	default:
		t.Fatal("expected a pending ping in StatusCh")
	}

	if got := s.CurrentStatus(); got != scraperStatusOK {
		t.Errorf("expected latest status 'OK', got %q", got)
	}

	select {
	case <-s.StatusCh:
		t.Fatal("StatusCh should be empty after draining")
	default:
	}
}

// newTestScraper returns a Scraper wired to a set of test HTTP servers.
// Each respBody is served in order for the corresponding URL.
func newTestScraper(respBodies []string) (*Scraper, []*httptest.Server) {
	var servers []*httptest.Server
	var urls []string
	for _, body := range respBodies {
		body := body // capture
		srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
			w.WriteHeader(http.StatusOK)
			_, _ = w.Write([]byte(body))
		}))
		servers = append(servers, srv)
		urls = append(urls, srv.URL)
	}
	s := NewScraper()
	s.urls = urls
	s.client = &http.Client{Timeout: time.Second}
	s.retryBaseDelay = time.Millisecond // fast retries for tests
	return s, servers
}

func closeTestServers(servers []*httptest.Server) {
	for _, s := range servers {
		s.Close()
	}
}

// customMapPage returns a minimal HTML page whose server name and map name
// match what parseServerFields expects.
func customMapPage(name, mapName string) string {
	return `<html><body>` +
		`<div id="servername_onl">` + name + `</div>` +
		`<div class="details_info_ceil">Map: </div>` +
		`<div class="details_info_ceil">` + mapName + `</div>` +
		`<div class="details_info_ceil">Players:</div>` +
		`<div class="details_info_ceil">18 / 24</div>` +
		`</body></html>`
}

// officialMapPage returns a page with an official valve map.
func officialMapPage(name string) string {
	return customMapPage(name, "c1m1_hotel")
}

func TestParseExtremeStatus(t *testing.T) {
	body := []byte(`{
		"ok": true,
		"generated_at": 1797618220,
		"stale": false,
		"servers": [
			{"id": 3, "hostname": "Example 12vs12 | PerkMod | Shop", "ip": "192.0.2.10", "port": 27015, "map": "c2m4_barns", "online_players": 18},
			{"id": 4, "hostname": "Example 8vs8 | PerkMod | Shop", "ip": "192.0.2.11", "port": 27015, "map": "custom_campaign", "online_players": 20}
		]
	}`)

	servers, ok := parseExtremeStatus(body)
	if !ok {
		t.Fatal("expected the eXtreme status response to parse")
	}
	if len(servers) != 2 {
		t.Fatalf("got %d servers, want 2", len(servers))
	}
	if got := servers[0]; got.Name != "Example 12vs12" || got.MapName != "Dark Carnival (Barns)" || got.PlayerCount != 18 || got.IP != "192.0.2.10" || got.Port != 27015 || got.IsMatch {
		t.Errorf("unexpected parsed server: %+v", got)
	}
	if got := servers[1]; got.Name != "Example 8vs8" || got.MapName != "custom_campaign" || got.PlayerCount != 20 || got.IP != "192.0.2.11" || got.Port != 27015 || !got.IsMatch {
		t.Errorf("unexpected parsed server: %+v", got)
	}
}

func TestParseServerAddressFromMonitorPage(t *testing.T) {
	body := `<html><body>` +
		`<div class="details_info_ceil">Address:</div>` +
		`<div class="details_info_ceil">164.132.201.202</div>` +
		`<div class="details_info_ceil">Connection Port:</div>` +
		`<div class="details_info_ceil">27017</div>` +
		`<a id="gamelink" href="steam://connect/164.132.201.202:27017">GAME LINK</a>` +
		`</body></html>`
	ip, port := parseServerAddress(body)
	if ip != "164.132.201.202" || port != 27017 {
		t.Fatalf("parseServerAddress() = %q, %d, want 164.132.201.202, 27017", ip, port)
	}

	fallback := `<html><body>` +
		`<div class="details_info_ceil">Address:</div>` +
		`<div class="details_info_ceil">192.0.2.20</div>` +
		`<div class="details_info_ceil">Connection Port:</div>` +
		`<div class="details_info_ceil">27016</div>` +
		`</body></html>`
	ip, port = parseServerAddress(fallback)
	if ip != "192.0.2.20" || port != 27016 {
		t.Fatalf("parseServerAddress(fallback) = %q, %d, want 192.0.2.20, 27016", ip, port)
	}
}

func TestScraperPublishesOfficialAndCustomMaps(t *testing.T) {
	t.Parallel()

	jsonPage := `{"ok":true,"servers":[{"hostname":"Example | Shop","ip":"192.0.2.10","port":27015,"map":"c2m4_barns","online_players":18}]}`
	s, servers := newTestScraper([]string{
		customMapPage("Custom Server", "uf1_rooftops"),
		officialMapPage("Official Server"),
		customMapPage("Cold Stream Server", "c13m1_alpinecreek"),
		jsonPage,
	})
	defer closeTestServers(servers)

	s.checkServers(t.Context())

	all := s.Servers()
	if len(all) != 4 {
		t.Fatalf("got %d online servers, want all 4 feeds", len(all))
	}
	if got := all[servers[0].URL]; got.MapName != "uf1_rooftops" || got.PlayerCount != 18 || !got.IsMatch {
		t.Errorf("custom map server missing expected fields: %+v", got)
	}
	if got := all[servers[1].URL]; got.MapName != "Dead Center (Hotel)" || got.PlayerCount != 18 || got.IsMatch {
		t.Errorf("official map server missing mapped data: %+v", got)
	}
	if got := all[servers[2].URL]; got.MapName != "Cold Stream (Alpine Creek)" || got.PlayerCount != 18 || !got.IsMatch {
		t.Errorf("Cold Stream server should map display name while matching custom filter: %+v", got)
	}
	if got := all["steam://connect/192.0.2.10:27015"]; got.Name != "Example" || got.MapName != "Dark Carnival (Barns)" || got.PlayerCount != 18 || got.IsMatch {
		t.Errorf("eXtreme JSON server missing normalized data: %+v", got)
	}
	if len(s.MatchedServers()) != 2 {
		t.Errorf("custom-map matching should include custom campaign and Cold Stream, got %d", len(s.MatchedServers()))
	}
}

// offlineServerPage returns the monitor page for a server that did not answer.
// It has no map row, and the site marks it with the "nrs" server-name id.
func offlineServerPage(name string) string {
	return `<html><body>` +
		`<div id="servername_nrs">` + name + `</div>` +
		`<div class="details_info_ceil">Status:</div>` +
		`<div class="details_info_ceil">NO RESPONSE</div>` +
		`</body></html>`
}

// TestScraperPreservesMatchesOnNetworkFailure verifies that when all URLs are
// unreachable (network error), the previously matched servers are kept in
// matchedServers so the menu does not flash blank during outages.
func TestScraperPreservesMatchesOnNetworkFailure(t *testing.T) {
	t.Parallel()

	// Start with one real server that returns a custom map.
	s, srvs := newTestScraper([]string{customMapPage("Server A", "tankrun_v3")})
	defer closeTestServers(srvs)

	ctx := t.Context()

	s.checkServers(ctx)
	if s.CurrentStatus() != scraperStatusOK {
		t.Fatalf("expected OK after successful check, got %q", s.CurrentStatus())
	}
	matches := s.MatchedServers()
	if len(matches) != 1 {
		t.Fatalf("expected 1 matched server, got %d", len(matches))
	}

	srvs[0].Close()

	s.checkServers(ctx)
	if s.CurrentStatus() != scraperStatusError {
		t.Errorf("expected Error status after network failure, got %q", s.CurrentStatus())
	}
	if got := s.MatchedServers(); len(got) != 1 {
		t.Errorf("expected old matches preserved on failure, got %d matches", len(got))
	}
}

// TestScraperResetsMatchesPerRetryAttempt verifies that a URL returning a match
// in one retry attempt but a non-match in the next is not included in the final
// result (i.e. newMatches is not accumulated across attempts).
func TestScraperResetsMatchesPerRetryAttempt(t *testing.T) {
	t.Parallel()

	// Two servers: the first alternates custom→official across requests.
	call := 0
	alternating := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		call++
		if call == 1 {
			// First call: custom map — but the overall round will fail (srv2 down)
			w.WriteHeader(http.StatusOK)
			_, _ = w.Write([]byte(customMapPage("Server A", "tankrun_v3")))
		} else {
			w.WriteHeader(http.StatusOK)
			_, _ = w.Write([]byte(officialMapPage("Server A")))
		}
	}))
	defer alternating.Close()

	deadServer := httptest.NewServer(http.HandlerFunc(func(_ http.ResponseWriter, _ *http.Request) {}))
	deadURL := deadServer.URL
	deadServer.Close()

	s := NewScraper()
	s.urls = []string{alternating.URL, deadURL}
	s.client = &http.Client{Timeout: 100 * time.Millisecond}
	s.retryBaseDelay = time.Millisecond

	ctx := t.Context()
	s.checkServers(ctx)

	// alternating served custom on attempt 1 and official on attempt 2+.
	// Because deadURL is always unreachable, allOK is never true.
	// The final bestMatches should reflect the LAST round: alternating returned
	// official (no match) and deadURL returned nil — so no custom matches.
	// The key invariant: the custom match from attempt 1 must not survive.
	matches := s.MatchedServers()
	if _, ok := matches[alternating.URL]; ok {
		t.Errorf("stale match from attempt 1 must not survive when the URL later returns non-match")
	}
}

// TestScraperStatusUpdatesAfterRecovery verifies that once all servers come
// back online the status returns to OK and matches are restored.
func TestScraperStatusUpdatesAfterRecovery(t *testing.T) {
	t.Parallel()

	requestCount := 0
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		requestCount++
		if requestCount <= 5 {
			w.WriteHeader(http.StatusInternalServerError)
			return
		}
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write([]byte(customMapPage("Server A", "tankrun_v3")))
	}))
	defer srv.Close()

	s := NewScraper()
	s.urls = []string{srv.URL}
	s.client = &http.Client{Timeout: time.Second}
	s.retryBaseDelay = time.Millisecond

	ctx := t.Context()

	s.checkServers(ctx)
	if s.CurrentStatus() != scraperStatusError {
		t.Errorf("expected Error during downtime, got %q", s.CurrentStatus())
	}

	s.checkServers(ctx)
	if s.CurrentStatus() != scraperStatusOK {
		t.Errorf("expected OK after recovery, got %q", s.CurrentStatus())
	}
	if got := s.MatchedServers(); len(got) != 1 {
		t.Errorf("expected 1 matched server after recovery, got %d", len(got))
	}
}

// An offline monitored server still has a healthy monitor page. It must not
// turn the whole scrape into an error when another server matched.
func TestScraperTreatsAnOfflineServerPageAsReachable(t *testing.T) {
	t.Parallel()

	s, srvs := newTestScraper([]string{
		customMapPage("Server A", "tankrun_v3"),
		offlineServerPage("Server B"),
	})
	defer closeTestServers(srvs)

	s.checkServers(t.Context())

	if got := s.CurrentStatus(); got != scraperStatusOK {
		t.Fatalf("expected OK when only a monitored server is offline, got %q", got)
	}
	matches := s.MatchedServers()
	if len(matches) != 1 {
		t.Fatalf("expected the online custom-map server to match, got %d matches", len(matches))
	}
	if _, ok := matches[srvs[0].URL]; !ok {
		t.Fatalf("expected %s in matches, got %v", srvs[0].URL, matches)
	}
}

// A 200 response without either server-name marker means the page shape
// changed; report Error so a silent parser break stays visible.
func TestScraperUnrecognizedPageIsAnError(t *testing.T) {
	t.Parallel()

	s, srvs := newTestScraper([]string{`<html><body>maintenance</body></html>`})
	defer closeTestServers(srvs)

	s.checkServers(t.Context())

	if got := s.CurrentStatus(); got != scraperStatusError {
		t.Fatalf("expected Error for an unparseable monitor page, got %q", got)
	}
}

// newBlockingScraper creates a scraper backed by an HTTP server that blocks
// until unblockCh is closed. The caller can use this to observe intermediate
// scraper state while a check is in progress.
func newBlockingScraper(t *testing.T, unblockCh <-chan struct{}) *Scraper {
	t.Helper()
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		select {
		case <-unblockCh:
		case <-r.Context().Done():
			return
		}
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write([]byte(officialMapPage("Server")))
	}))
	t.Cleanup(srv.Close)

	s := NewScraper()
	s.markerFile = filepath.Join(t.TempDir(), "l4d2_marker")
	s.urls = []string{srv.URL}
	s.client = &http.Client{Timeout: 5 * time.Second}
	s.retryBaseDelay = time.Millisecond
	return s
}

// TestScraperToggleEnableEmitsInitializingBeforeCheckResult verifies that
// Toggle(enable) emits scraperStatusInitializing on StatusCh before the HTTP
// check result arrives, matching the behaviour of Scraper.Run. Without this
// the plugin state stays at "Disabled" until the full check completes, making
// the menu appear out of date immediately after the user enables the scraper.
func TestScraperToggleEnableEmitsInitializingBeforeCheckResult(t *testing.T) {
	t.Parallel()

	unblock := make(chan struct{})
	s := newBlockingScraper(t, unblock)

	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()

	go s.Toggle(ctx)

	select {
	case <-s.StatusCh:
	case <-ctx.Done():
		t.Fatal("timed out: no status emitted before checkServers started; Toggle must emit Initializing upfront")
	}

	firstStatus := s.CurrentStatus()
	if firstStatus != scraperStatusInitializing {
		t.Errorf("expected first status to be %q, got %q", scraperStatusInitializing, firstStatus)
	}

	close(unblock)

	select {
	case <-s.StatusCh:
	case <-ctx.Done():
	}
}
