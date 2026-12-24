package watchlist

import (
	"context"
	"encoding/json/v2"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	streaming "github.com/actions-bot-builder/dotfiles/watchlistd/streaming"
	"github.com/stretchr/testify/assert"
	"github.com/stretchr/testify/require"
)

const jackettFixture = `<?xml version="1.0" encoding="UTF-8"?>
<rss version="2.0" xmlns:torznab="http://torznab.com/schemas/2015/feed">
  <channel>
    <item>
      <title>Show.S01E01.1080p.WEB-DL [Indexer]</title>
      <guid>https://indexer.example.test/details/1</guid>
      <link>https://indexer.example.test/download/1.torrent</link>
      <size>2400000000</size>
      <torznab:attr name="seeders" value="42"/>
      <torznab:attr name="peers" value="50"/>
      <torznab:attr name="infohash" value="a9993e364706816aba3e25717850c26c9cd0d89d"/>
    </item>
    <item>
      <title>Show.S01E02.1080p [Indexer]</title>
      <comments>https://indexer.example.test/details/2</comments>
      <link>magnet:?xt=urn:btih:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb&amp;dn=Show.S01E02</link>
      <size>2300000000</size>
      <torznab:attr name="seeders" value="7"/>
      <torznab:attr name="peers" value="9"/>
    </item>
    <item>
      <title>No source release</title>
      <link>not-a-download</link>
      <size>1</size>
    </item>
  </channel>
</rss>`

const rutorFixture = `<html><body><table>
<tr class="gai"><td>01 Nov 26</td>
<td><a href="magnet:?xt=urn:btih:cccccccccccccccccccccccccccccccccccccccc&amp;dn=Show">M</a>
<a href="/torrent/123/Show.S02E03.1080p">Show.S02E03.1080p</a></td>
<td align="right">1.5&nbsp;GB</td><td align="right"><span class="green">15</span></td><td align="right"><span class="red">3</span></td></tr>
<tr class="tum"><td>02 Nov 26</td>
<td><a href="magnet:?xt=urn:btih:dddddddddddddddddddddddddddddddddddddddd&amp;dn=Show">M</a>
<a href="/torrent/124/Show.S02E04.720p">Show.S02E04.720p</a></td>
<td align="right">700&nbsp;MB</td><td align="right"><span class="green">2</span></td><td align="right"><span class="red">1</span></td></tr>
</table></body></html>`

func TestSearchJackettParsesTorznabResults(t *testing.T) {
	var gotURL string
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		gotURL = r.URL.String()
		w.Header().Set("Content-Type", "application/rss+xml")
		_, _ = w.Write([]byte(jackettFixture))
	}))
	defer server.Close()

	service := streaming.NewTorrentSearchService(streaming.TorrentSearchSettings{
		JackettURL:    server.URL,
		JackettAPIKey: "secret",
	}, server.Client(), discardLogger())

	results, err := service.SearchJackett(context.Background(), "Show S01")
	require.NoError(t, err)
	require.Len(t, results, 2)

	if !strings.Contains(gotURL, "/api/v2.0/indexers/all/results/torznab/api") ||
		!strings.Contains(gotURL, "apikey=secret") ||
		!strings.Contains(gotURL, "t=search") ||
		!strings.Contains(gotURL, "q=Show+S01") {
		t.Fatal("Jackett request did not contain the expected endpoint, key and search parameters")
	}

	first := results[0]
	assert.Equal(t, "Show.S01E01.1080p.WEB-DL [Indexer]", first.Name)
	assert.Equal(t, int64(2400000000), first.SizeBytes)
	assert.Equal(t, 42, first.Seeders)
	assert.Equal(t, 8, first.Leechers)
	assert.Equal(t, streaming.TorrentSearchEngineJackett, first.Engine)
	assert.Equal(t, "https://indexer.example.test/details/1", first.PageURL)
	assert.Contains(t, first.Source, "urn:btih:a9993e364706816aba3e25717850c26c9cd0d89d")
	assert.Contains(t, first.Source, "dn=Show.S01E01.1080p.WEB-DL+%5BIndexer%5D")

	second := results[1]
	assert.Contains(t, second.Source, "urn:btih:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb")
	assert.Equal(t, "https://indexer.example.test/details/2", second.PageURL)
}

func TestSearchJackettFallsBackToTorrentDownloadLinks(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		_, _ = w.Write([]byte(`<?xml version="1.0"?><rss><channel><item>
          <title>Release from an indexer without magnets</title>
          <link>https://indexer.example.test/download/9.torrent</link>
          <size>1024</size>
        </item></channel></rss>`))
	}))
	defer server.Close()

	service := streaming.NewTorrentSearchService(streaming.TorrentSearchSettings{
		JackettURL:    server.URL,
		JackettAPIKey: "secret",
	}, server.Client(), discardLogger())
	results, err := service.SearchJackett(context.Background(), "release")
	require.NoError(t, err)
	require.Len(t, results, 1)
	assert.Equal(t, "https://indexer.example.test/download/9.torrent", results[0].Source)
	assert.Equal(t, -1, results[0].Seeders)
}

func TestSearchRutorParsesRows(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Header.Get("User-Agent") == "" {
			http.Error(w, "blocked", http.StatusForbidden)
			return
		}
		assert.Equal(t, "/search/0/0/000/0/Show%20S02", r.URL.EscapedPath())
		_, _ = w.Write([]byte(rutorFixture))
	}))
	defer server.Close()

	service := streaming.NewTorrentSearchService(streaming.TorrentSearchSettings{
		RutorURL: server.URL,
	}, server.Client(), discardLogger())
	results, err := service.SearchRutor(context.Background(), "Show S02")
	require.NoError(t, err)
	require.Len(t, results, 2)

	first := results[0]
	assert.Equal(t, "Show.S02E03.1080p", first.Name)
	assert.Equal(t, int64(3*512)<<20, first.SizeBytes) // 1.5 GiB
	assert.Equal(t, 15, first.Seeders)
	assert.Equal(t, 3, first.Leechers)
	assert.Equal(t, streaming.TorrentSearchEngineRutor, first.Engine)
	assert.Contains(t, first.Source, "urn:btih:cccccccccccccccccccccccccccccccccccccccc")
}

const pirateBayFixture = `[
  {"id":"12345678","name":"Example Series F 2026 S01E05 1080p WEB H264-ExampleGroup",
   "info_hash":"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA","leechers":"183",
   "seeders":"273","size":"3475799428","num_files":"0","username":"exampleuser",
   "added":"1700000000","status":"member","category":"208","imdb":"tt7000100"},
  {"id":"12345679","name":"Example Series F 2026 S01E06 720p",
   "info_hash":"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA","leechers":"4",
   "seeders":"12","size":"900000000","status":"member","category":"208"}
]`

const nyaaFixture = `<?xml version="1.0" encoding="utf-8"?>
<rss xmlns:atom="http://www.w3.org/2005/Atom" xmlns:nyaa="https://nyaa.si/xmlns/nyaa" version="2.0">
  <channel>
    <title>Nyaa - &#34;sample query&#34; - Torrent File RSS</title>
    <item>
      <title>[ExampleGroup] Example Series F - 05 (1080p) [ABCD1234].mkv</title>
      <link>https://nyaa.si/download/1234567.torrent</link>
      <guid isPermaLink="true">https://nyaa.si/view/1234567</guid>
      <nyaa:seeders>25</nyaa:seeders>
      <nyaa:leechers>2</nyaa:leechers>
      <nyaa:infoHash>BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB</nyaa:infoHash>
      <nyaa:size>1.4 GiB</nyaa:size>
    </item>
    <item>
      <title>Example Book Volume 11</title>
      <link>https://nyaa.si/download/1234568.torrent</link>
      <guid>https://nyaa.si/view/1234568</guid>
      <nyaa:seeders>3</nyaa:seeders>
      <nyaa:leechers>0</nyaa:leechers>
      <nyaa:size>12.7 MiB</nyaa:size>
    </item>
  </channel>
</rss>`

func TestSearchPirateBayParsesJSON(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		assert.Equal(t, "/q.php", r.URL.Path)
		assert.Equal(t, "sample query", r.URL.Query().Get("q"))
		_, _ = w.Write([]byte(pirateBayFixture))
	}))
	defer server.Close()

	service := streaming.NewTorrentSearchService(streaming.TorrentSearchSettings{PirateBayURL: server.URL},
		server.Client(), discardLogger())
	results, err := service.SearchPirateBay(context.Background(), "sample query")
	require.NoError(t, err)
	require.Len(t, results, 2)

	first := results[0]
	assert.Equal(t, "Example Series F 2026 S01E05 1080p WEB H264-ExampleGroup", first.Name)
	assert.Equal(t, int64(3475799428), first.SizeBytes)
	assert.Equal(t, 273, first.Seeders)
	assert.Equal(t, 183, first.Leechers)
	assert.Equal(t, streaming.TorrentSearchEnginePirateBay, first.Engine)
	assert.Contains(t, first.Source, "urn:btih:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA")
	assert.Contains(t, first.Source, "dn=Example+Series+F+2026+S01E05+1080p+WEB+H264-ExampleGroup")
	assert.Equal(t, "https://thepiratebay.org/description.php?id=12345678", first.PageURL)
}

func TestSearchPirateBayHandlesTheEmptyResultSentinel(t *testing.T) {
	results, err := streaming.ParsePirateBayResults([]byte(
		`[{"id":"0","name":"No results returned","info_hash":"0000000000000000000000000000000000000000"}]`))
	require.NoError(t, err)
	assert.Empty(t, results)
}

func TestSearchNyaaParsesRSS(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		assert.Equal(t, "rss", r.URL.Query().Get("page"))
		assert.Equal(t, "sample query", r.URL.Query().Get("q"))
		_, _ = w.Write([]byte(nyaaFixture))
	}))
	defer server.Close()

	service := streaming.NewTorrentSearchService(streaming.TorrentSearchSettings{NyaaURL: server.URL},
		server.Client(), discardLogger())
	results, err := service.SearchNyaa(context.Background(), "sample query")
	require.NoError(t, err)
	require.Len(t, results, 2)

	first := results[0]
	assert.Equal(t, "[ExampleGroup] Example Series F - 05 (1080p) [ABCD1234].mkv", first.Name)
	assert.Equal(t, int64(1503238553), first.SizeBytes)
	assert.Equal(t, 25, first.Seeders)
	assert.Equal(t, 2, first.Leechers)
	assert.Equal(t, streaming.TorrentSearchEngineNyaa, first.Engine)
	assert.Equal(t, "https://nyaa.si/view/1234567", first.PageURL)
	assert.Contains(t, first.Source, "urn:btih:BBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBBB")

	// Without an infohash the RSS download link is used and the daemon fetches
	// the .torrent on add.
	assert.Equal(t, "https://nyaa.si/download/1234568.torrent", results[1].Source)
	assert.Equal(t, int64(13316915), results[1].SizeBytes)
}

func TestPublicEnginesAreAvailableWithoutConfiguration(t *testing.T) {
	settings := streaming.TorrentSearchSettings{}
	settings.NyaaURL = streaming.DefaultNyaaURL
	settings.PirateBayURL = streaming.DefaultPirateBayURL
	settings.RutorURL = streaming.DefaultRutorURL
	service := streaming.NewTorrentSearchService(settings, nil, discardLogger())
	engines := service.Engines(string(streaming.TorrentSearchEngineAll))
	assert.Contains(t, engines, streaming.TorrentSearchEnginePirateBay)
	assert.Contains(t, engines, streaming.TorrentSearchEngineNyaa)
	assert.Contains(t, engines, streaming.TorrentSearchEngineRutor)
	assert.NotContains(t, engines, streaming.TorrentSearchEngineJackett)
}

func TestParseTorrentSize(t *testing.T) {
	tests := map[string]int64{
		"1.5 GB":      int64(1.5 * (1 << 30)),
		"1,5&nbsp;GB": int64(1.5 * (1 << 30)),
		"700 MB":      700 << 20,
		"512B":        512,
		"12.7 MiB":    int64(13316915),
		"1.4 GiB":     int64(1503238553),
		"2 TiB":       int64(2199023255552),
		"":            0,
	}
	for input, want := range tests {
		assert.Equal(t, want, streaming.ParseTorrentSize(input), input)
	}
}

func TestTorrentSearchHandlerMergesEnginesAndWarns(t *testing.T) {
	rutor := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		_, _ = w.Write([]byte(rutorFixture))
	}))
	defer rutor.Close()
	jackett := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		http.Error(w, "indexer down", http.StatusBadGateway)
	}))
	defer jackett.Close()

	service := streaming.NewTorrentSearchService(streaming.TorrentSearchSettings{
		JackettURL:    jackett.URL,
		JackettAPIKey: "secret",
		RutorURL:      rutor.URL,
	}, jackett.Client(), discardLogger())
	mux := newTorrentTestHandler(t, nil, service)

	recorder := httptest.NewRecorder()
	mux.ServeHTTP(recorder, httptest.NewRequest(http.MethodGet, "/api/torrents/search?q=Show", nil))
	require.Equal(t, http.StatusOK, recorder.Code, recorder.Body.String())

	var payload struct {
		Results  []streaming.TorrentSearchResult `json:"results"`
		Warnings []string                        `json:"warnings"`
	}
	require.NoError(t, json.Unmarshal(recorder.Body.Bytes(), &payload))
	require.Len(t, payload.Results, 2)
	assert.Equal(t, 15, payload.Results[0].Seeders)
	require.Len(t, payload.Warnings, 1)
	assert.Contains(t, payload.Warnings[0], "jackett")

	empty := httptest.NewRecorder()
	mux.ServeHTTP(empty, httptest.NewRequest(http.MethodGet, "/api/torrents/search?q=", nil))
	assert.Equal(t, http.StatusBadRequest, empty.Code)
}

func TestTorrentSearchRouteWinsOverTheHashRoute(t *testing.T) {
	rutor := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		_, _ = w.Write([]byte(rutorFixture))
	}))
	defer rutor.Close()

	streams := newTestTorrentService(t, 1<<20)
	search := streaming.NewTorrentSearchService(streaming.TorrentSearchSettings{RutorURL: rutor.URL},
		rutor.Client(), discardLogger())
	mux := newTorrentTestHandler(t, streams, search)

	recorder := httptest.NewRecorder()
	mux.ServeHTTP(recorder, httptest.NewRequest(http.MethodGet, "/api/torrents/search?q=Show", nil))
	require.Equal(t, http.StatusOK, recorder.Code, recorder.Body.String())
	assert.Contains(t, recorder.Body.String(), "Show.S02E03.1080p")
}

func TestTorrentSearchRequiresJackettKey(t *testing.T) {
	service := streaming.NewTorrentSearchService(streaming.TorrentSearchSettings{
		JackettURL: "http://127.0.0.1:9117",
	}, nil, discardLogger())

	_, _, err := service.Search(context.Background(), "Show", "jackett")
	require.ErrorIs(t, err, streaming.ErrTorrentSearchNotConfigured)
}

func TestLoadTorrentSearchSettingsReadsNonsecretConfigAndPrivateKey(t *testing.T) {
	baseDir := newTestStorage(t)
	require.NoError(t, os.WriteFile(filepath.Join(baseDir, core.MymediaConfigFilename), []byte(`{
      "jackett_url": "http://127.0.0.1:9117/",
      "jackett_api_key": "from-config",
      "rutor_url": "https://rutor.example.test/"
    }`), 0o644))
	privateRepo := t.TempDir()
	syncRepo := t.TempDir()
	t.Setenv("DOTFILES_PRIVATE_REPO", privateRepo)
	t.Setenv("DOTFILES_SYNC_REPO", syncRepo)
	require.NoError(t, os.WriteFile(filepath.Join(syncRepo, ".env"),
		[]byte("WATCHLISTD_JACKETT_API_KEY=from-sync-env\n"), 0o600))
	t.Setenv("WATCHLISTD_JACKETT_URL", "")
	t.Setenv("WATCHLISTD_JACKETT_API_KEY", "")
	require.NoError(t, os.Unsetenv("WATCHLISTD_JACKETT_API_KEY"))
	previousRutor, rutorWasSet := os.LookupEnv("WATCHLISTD_RUTOR_URL")
	require.NoError(t, os.Unsetenv("WATCHLISTD_RUTOR_URL"))
	t.Cleanup(func() {
		if rutorWasSet {
			_ = os.Setenv("WATCHLISTD_RUTOR_URL", previousRutor)
		} else {
			_ = os.Unsetenv("WATCHLISTD_RUTOR_URL")
		}
	})

	settings := streaming.LoadTorrentSearchSettings()
	assert.Equal(t, "http://127.0.0.1:9117", settings.JackettURL)
	if settings.JackettAPIKey != "" {
		t.Fatal("synced config or .env supplied a Jackett API key")
	}
	assert.Equal(t, "https://rutor.example.test", settings.RutorURL)
	assert.Equal(t, streaming.DefaultNyaaURL, settings.NyaaURL)
	assert.Equal(t, streaming.DefaultPirateBayURL, settings.PirateBayURL)

	require.NoError(t, os.WriteFile(filepath.Join(privateRepo, ".env"),
		[]byte("WATCHLISTD_JACKETT_API_KEY=from-private-env\n"), 0o600))
	if streaming.LoadTorrentSearchSettings().JackettAPIKey != "from-private-env" {
		t.Fatal("private repository .env key was not loaded")
	}

	t.Setenv("WATCHLISTD_JACKETT_API_KEY", "from-env")
	if streaming.LoadTorrentSearchSettings().JackettAPIKey != "from-env" {
		t.Fatal("environment key did not override the private repository value")
	}
}

func TestLoadTorrentSearchSettingsAllowsDisablingRutor(t *testing.T) {
	baseDir := newTestStorage(t)
	require.NoError(t, os.WriteFile(filepath.Join(baseDir, core.MymediaConfigFilename), []byte(`{
      "rutor_url": "https://rutor.example.test/"
    }`), 0o644))
	t.Setenv("WATCHLISTD_RUTOR_URL", "")
	assert.Empty(t, streaming.LoadTorrentSearchSettings().RutorURL)
}

func TestRankTorrentResultsDedupesAndSorts(t *testing.T) {
	results := streaming.RankTorrentResults([]streaming.TorrentSearchResult{
		{Name: "B", Source: "magnet:?xt=urn:btih:bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb", Seeders: 2},
		{Name: "A", Source: "magnet:?xt=urn:btih:AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA", Seeders: 9},
		{Name: "A again", Source: "magnet:?xt=urn:btih:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa&dn=A", Seeders: 1},
		{Name: "", Source: "magnet:?xt=urn:btih:cccccccccccccccccccccccccccccccccccccccc", Seeders: 9},
		{Name: "D", Source: strings.Repeat("d", 40), Seeders: 4},
	})
	require.Len(t, results, 3)
	assert.Equal(t, "A", results[0].Name)
	assert.Equal(t, "D", results[1].Name)
	assert.Equal(t, "B", results[2].Name)
}
