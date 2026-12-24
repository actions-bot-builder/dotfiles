package watchlist

import (
	"context"
	"encoding/json/v2"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"testing"
	"time"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	relatedpkg "github.com/actions-bot-builder/dotfiles/watchlistd/watchlist/related"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

const testOMDbAPIKey = "test-only-not-a-real-key"

// stubOMDb points the OMDb client at canned payloads. It is separate from
// stubHTTPClient because the daemon-wide client answers contract fixtures.
func stubOMDb(t *testing.T, handler func(*http.Request) *http.Response) {
	t.Helper()
	t.Setenv("OMDB_API_KEY", testOMDbAPIKey)
	previous := catalogue.OmdbHTTPClient
	catalogue.OmdbHTTPClient = &http.Client{Transport: roundTripFunc(handler)}
	t.Cleanup(func() { catalogue.OmdbHTTPClient = previous })
}

func TestLookupOMDbTitleRequiresConfiguredAPIKey(t *testing.T) {
	home := t.TempDir()
	t.Setenv("HOME", home)
	configHome := filepath.Join(home, "config")
	t.Setenv("XDG_CONFIG_HOME", configHome)
	t.Setenv("OMDB_API_KEY", "")
	require.NoError(t, os.Unsetenv("OMDB_API_KEY"))
	privateRepo := t.TempDir()
	syncRepo := t.TempDir()
	t.Setenv("DOTFILES_PRIVATE_REPO", privateRepo)
	t.Setenv("DOTFILES_SYNC_REPO", syncRepo)
	require.NoError(t, os.MkdirAll(filepath.Join(configHome, "mymedia"), 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(configHome, "mymedia", core.MymediaConfigFilename),
		[]byte(`{"omdb_api_key":"sync-config-key"}`), 0o644))
	require.NoError(t, os.WriteFile(filepath.Join(syncRepo, ".env"),
		[]byte("OMDB_API_KEY=sync-env-key\n"), 0o600))
	called := false
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		called = true
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`{"Response":"True"}`))
	}))
	defer server.Close()
	t.Setenv("OMDB_API_URL", server.URL)

	_, err := catalogue.LookupOMDbTitle(context.Background(), "tt0000001")

	require.ErrorContains(t, err, "OMDb API key is not configured")
	require.False(t, called, "must not contact OMDb without a configured key")
}

func TestLookupOMDbTitleReadsPrivateEnvAndIgnoresConfigSecret(t *testing.T) {
	home := t.TempDir()
	configHome := filepath.Join(home, "config")
	privateRepo := t.TempDir()
	t.Setenv("HOME", home)
	t.Setenv("XDG_CONFIG_HOME", configHome)
	t.Setenv("DOTFILES_PRIVATE_REPO", privateRepo)
	t.Setenv("DOTFILES_SYNC_REPO", t.TempDir())
	t.Setenv("OMDB_API_KEY", "")
	require.NoError(t, os.Unsetenv("OMDB_API_KEY"))
	privateKey := "private-test-key"
	require.NoError(t, os.WriteFile(filepath.Join(privateRepo, ".env"),
		[]byte("OMDB_API_KEY=\""+privateKey+"\"\n"), 0o600))

	var gotKey string
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		gotKey = r.URL.Query().Get("apikey")
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte(`{"Response":"True","Plot":"A sample plot"}`))
	}))
	defer server.Close()
	require.NoError(t, os.MkdirAll(filepath.Join(configHome, "mymedia"), 0o755))
	require.NoError(t, os.WriteFile(filepath.Join(configHome, "mymedia", core.MymediaConfigFilename),
		[]byte(`{"omdb_api_key":"sync-config-key","omdb_api_url":"`+server.URL+`"}`), 0o644))

	_, err := catalogue.LookupOMDbTitle(context.Background(), "tt0000002")
	if err != nil {
		t.Fatal("OMDb request using the private repository key failed")
	}
	require.True(t, gotKey == privateKey, "request did not use the private repository key")
}

// writeRelatedTitlesRecord writes a sidecar as an older daemon left it, which
// is how the version migration is exercised.
func writeRelatedTitlesRecord(t *testing.T, baseDir, id string,
	related []watchlistapi.RelatedTitle, version int,
) {
	t.Helper()
	path, err := relatedpkg.RelatedTitlesPath(baseDir, id)
	require.NoError(t, err)
	require.NoError(t, os.MkdirAll(filepath.Dir(path), 0o755))
	record := relatedpkg.RelatedTitlesRecord{
		Version:   version,
		ID:        id,
		FetchedAt: time.Now().UTC(),
		Related:   related,
	}
	encoded, err := json.Marshal(record)
	require.NoError(t, err)
	require.NoError(t, os.WriteFile(path, append(encoded, '\n'), 0o644))
}

func TestRelatedTitlesSidecarRoundTrip(t *testing.T) {
	baseDir := t.TempDir()
	fetchedAt := time.Date(2026, 11, 1, 8, 30, 0, 0, time.UTC)
	related := []watchlistapi.RelatedTitle{
		{Id: "tt9243946", Title: "El Camino", Relation: string(catalogue.WikidataRelationSequel), Year: ptr(2019),
			Type: ptr(string(catalogue.WikidataMediaTypeMovie)), PosterUrl: ptr("https://img.test/el-camino.jpg")},
	}
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt9000001", related, fetchedAt))

	path, err := relatedpkg.RelatedTitlesPath(baseDir, "tt9000001")
	require.NoError(t, err)
	require.Equal(t, filepath.Join(baseDir, relatedpkg.RelatedTitlesDirName, "tt9000001.json"), path)

	data, err := os.ReadFile(path)
	require.NoError(t, err)
	var stored relatedpkg.RelatedTitlesRecord
	require.NoError(t, json.Unmarshal(data, &stored))
	require.Equal(t, relatedpkg.RelatedTitlesRecordVersion, stored.Version)
	require.Equal(t, "tt9000001", stored.ID)
	require.True(t, stored.FetchedAt.Equal(fetchedAt))
	require.Len(t, stored.Related, 1)
	require.Equal(t, string(catalogue.WikidataMediaTypeMovie), *stored.Related[0].Type)
	require.Equal(t, "https://img.test/el-camino.jpg", *stored.Related[0].PosterUrl)

	loaded, ok := relatedpkg.LoadRelatedTitles(baseDir, "tt9000001")
	require.True(t, ok)
	require.True(t, loaded.FetchedAt.Equal(fetchedAt))
	require.Equal(t, "tt9243946", loaded.Related[0].Id)

	// An answer with no relations is still a cached answer, not a missing one.
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt0000001", nil, fetchedAt))
	empty, ok := relatedpkg.LoadRelatedTitles(baseDir, "tt0000001")
	require.True(t, ok)
	require.NotNil(t, empty.Related)
	require.Empty(t, empty.Related)

	_, ok = relatedpkg.LoadRelatedTitles(baseDir, "../escape")
	require.False(t, ok, "an unsafe id must never name a file")
}

func TestRelatedTitlesStaleness(t *testing.T) {
	now := time.Date(2026, 11, 26, 12, 0, 0, 0, time.UTC)
	current := relatedpkg.RelatedTitlesRecordVersion
	require.True(t, relatedpkg.RelatedTitlesAreStale(relatedpkg.RelatedTitlesRecord{Version: current}, now))
	require.False(t, relatedpkg.RelatedTitlesAreStale(
		relatedpkg.RelatedTitlesRecord{Version: current, FetchedAt: now.Add(-13 * 24 * time.Hour)}, now))
	require.True(t, relatedpkg.RelatedTitlesAreStale(
		relatedpkg.RelatedTitlesRecord{Version: current, FetchedAt: now.Add(-14 * 24 * time.Hour)}, now))
	require.True(t, relatedpkg.RelatedTitlesAreStale(
		relatedpkg.RelatedTitlesRecord{Version: current, FetchedAt: now.Add(-15 * 24 * time.Hour)}, now))
	// An older record version is upgraded in place by the read path, which costs
	// IMDb lookups but no Wikidata query.
	require.False(t, relatedpkg.RelatedTitlesAreStale(
		relatedpkg.RelatedTitlesRecord{Version: current - 1, FetchedAt: now.Add(-time.Hour)}, now))
}

func TestRelatedTitlesEligibility(t *testing.T) {
	tagged := []string{core.AnimeTag}
	genres := []string{"Anime"}
	fresh := core.MediaItem{ID: "tt1000001", Type: core.MediaTypeTV}
	require.True(t, relatedpkg.RelatedTitlesEligible(fresh))
	require.True(t, relatedpkg.RelatedTitlesEligible(core.MediaItem{ID: "tt1000002", Type: core.MediaTypeMovie}))
	require.False(t, relatedpkg.RelatedTitlesEligible(core.MediaItem{ID: "tt1000003", Type: core.MediaTypeTV, Tags: &tagged}))
	require.False(t, relatedpkg.RelatedTitlesEligible(core.MediaItem{ID: "tt1000004", Type: core.MediaTypeTV, Genres: &genres}))
	require.False(t, relatedpkg.RelatedTitlesEligible(core.MediaItem{ID: "tt1000005", Type: core.MediaTypeBook}))
	require.False(t, relatedpkg.RelatedTitlesEligible(core.MediaItem{ID: "igdb:100", Type: core.MediaTypeMovie}))
	require.False(t, relatedpkg.RelatedTitlesEligible(core.MediaItem{ID: "tt1000006", Type: core.MediaTypeTV, IsDeleted: ptr(true)}))
}

func refreshFixture(t *testing.T) (string, func(context.Context, core.MediaItem) ([]watchlistapi.RelatedTitle, error), *[]string) {
	t.Helper()
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	now := time.Now().UTC()
	tagged := []string{core.AnimeTag}
	items := []core.MediaItem{
		{ID: "tt1000001", Title: "Stale Show", Type: core.MediaTypeTV, AddedAt: now},
		{ID: "tt1000002", Title: "Fresh Show", Type: core.MediaTypeTV, AddedAt: now},
		{ID: "tt1000003", Title: "Anime Show", Type: core.MediaTypeTV, AddedAt: now, Tags: &tagged},
		{ID: "tt1000004", Title: "Stale Movie", Type: core.MediaTypeMovie, AddedAt: now},
		{ID: "tt1000005", Title: "A Book", Type: core.MediaTypeBook, AddedAt: now},
		{ID: "tt1000006", Title: "Deleted Show", Type: core.MediaTypeTV, AddedAt: now},
	}
	for _, item := range items {
		storage.SaveItem(item)
	}
	require.True(t, storage.DeleteItem("tt1000006"))
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt1000001", nil, now.Add(-15*24*time.Hour)))
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt1000002", nil, now.Add(-13*24*time.Hour)))

	fetched := []string{}
	fetch := func(_ context.Context, item core.MediaItem) ([]watchlistapi.RelatedTitle, error) {
		fetched = append(fetched, item.ID)
		return []watchlistapi.RelatedTitle{
			{Id: item.ID + "9", Title: item.Title + " Spin-off", Relation: string(catalogue.WikidataRelationSpinOff)},
		}, nil
	}
	return baseDir, fetch, &fetched
}

func TestRefreshRelatedTitlesVisitsOnlyEligibleStaleTitles(t *testing.T) {
	previousSpacing := relatedpkg.RelatedTitlesRequestSpacing
	relatedpkg.RelatedTitlesRequestSpacing = 0
	t.Cleanup(func() { relatedpkg.RelatedTitlesRequestSpacing = previousSpacing })

	baseDir, fetch, fetched := refreshFixture(t)
	updated, failures := relatedpkg.RefreshRelatedTitles(context.Background(), baseDir, false, fetch)
	require.Empty(t, failures)
	require.Equal(t, 2, updated)
	require.Equal(t, []string{"tt1000001", "tt1000004"}, *fetched)

	record, ok := relatedpkg.LoadRelatedTitles(baseDir, "tt1000004")
	require.True(t, ok)
	require.Equal(t, "Stale Movie Spin-off", record.Related[0].Title)
	require.WithinDuration(t, time.Now(), record.FetchedAt, time.Minute)

	fresh, ok := relatedpkg.LoadRelatedTitles(baseDir, "tt1000002")
	require.True(t, ok)
	require.WithinDuration(t, time.Now().Add(-13*24*time.Hour), fresh.FetchedAt, time.Minute)
}

func TestRefreshRelatedTitlesRecordsFetchCompletionTime(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	storage.SaveItem(core.MediaItem{
		ID: "tt1000007", Type: core.MediaTypeTV, Title: "Timestamped Show", AddedAt: time.Now().UTC(),
	})

	var fetchCompletedAt time.Time
	updated, failures := relatedpkg.RefreshRelatedTitles(context.Background(), baseDir, false,
		func(context.Context, core.MediaItem) ([]watchlistapi.RelatedTitle, error) {
			fetchCompletedAt = time.Now().UTC()
			return []watchlistapi.RelatedTitle{}, nil
		})
	require.Empty(t, failures)
	require.Equal(t, 1, updated)

	record, ok := relatedpkg.LoadRelatedTitles(baseDir, "tt1000007")
	require.True(t, ok)
	require.False(t, record.FetchedAt.Before(fetchCompletedAt),
		"the freshness window must begin after its provider fetch completes")
}

func TestRefreshRelatedTitlesForceIgnoresTheTwoWeekLimit(t *testing.T) {
	previousSpacing := relatedpkg.RelatedTitlesRequestSpacing
	relatedpkg.RelatedTitlesRequestSpacing = 0
	t.Cleanup(func() { relatedpkg.RelatedTitlesRequestSpacing = previousSpacing })

	baseDir, fetch, fetched := refreshFixture(t)
	updated, failures := relatedpkg.RefreshRelatedTitles(context.Background(), baseDir, true, fetch)
	require.Empty(t, failures)
	require.Equal(t, 3, updated)
	require.Equal(t, []string{"tt1000001", "tt1000002", "tt1000004"}, *fetched)
}

func TestRefreshRelatedTitlesKeepsTheOldAnswerWhenAFetchFails(t *testing.T) {
	previousSpacing := relatedpkg.RelatedTitlesRequestSpacing
	relatedpkg.RelatedTitlesRequestSpacing = 0
	t.Cleanup(func() { relatedpkg.RelatedTitlesRequestSpacing = previousSpacing })

	baseDir, fetch, fetched := refreshFixture(t)
	failing := func(ctx context.Context, item core.MediaItem) ([]watchlistapi.RelatedTitle, error) {
		if item.ID == "tt1000001" {
			*fetched = append(*fetched, item.ID)
			return nil, context.DeadlineExceeded
		}
		return fetch(ctx, item)
	}
	updated, failures := relatedpkg.RefreshRelatedTitles(context.Background(), baseDir, true, failing)
	require.Len(t, failures, 1)
	require.Equal(t, 2, updated)
	require.Equal(t, []string{"tt1000001", "tt1000002", "tt1000004"}, *fetched)

	record, ok := relatedpkg.LoadRelatedTitles(baseDir, "tt1000001")
	require.True(t, ok)
	require.Empty(t, record.Related)
	require.WithinDuration(t, time.Now().Add(-15*24*time.Hour), record.FetchedAt, time.Minute)
}

func TestGetRelatedTitlesServesTheSidecarWithoutFetching(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	stubOMDb(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK,
			`{"Response":"true","imdbRating":"N/A","imdbVotes":"N/A"}`)
	})
	providerRequests := 0
	stubHTTPClient(t, func(*http.Request) *http.Response {
		providerRequests++
		return jsonResponse(http.StatusInternalServerError, `{}`)
	})
	related := []watchlistapi.RelatedTitle{
		{Id: "tt9243946", Title: "El Camino", Relation: string(catalogue.WikidataRelationSequel), Year: ptr(2019), Type: ptr(string(catalogue.WikidataMediaTypeMovie))},
	}
	// Expired sidecars are served as-is; daemon passes handle refreshes.
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt9000001", related,
		time.Now().UTC().Add(-15*24*time.Hour)))

	server := &app.WatchlistServer{}
	response, err := server.GetRelatedTitles(context.Background(),
		watchlistapi.GetRelatedTitlesRequestObject{Id: "tt9000001"})
	require.NoError(t, err)
	typed, ok := response.(watchlistapi.GetRelatedTitles200JSONResponse)
	require.True(t, ok)
	require.Len(t, typed, 1)
	require.Equal(t, "tt9243946", typed[0].Id)
	require.Equal(t, string(catalogue.WikidataMediaTypeMovie), *typed[0].Type)

	response, err = server.GetRelatedTitles(context.Background(),
		watchlistapi.GetRelatedTitlesRequestObject{Id: "tt0000001"})
	require.NoError(t, err)
	empty, ok := response.(watchlistapi.GetRelatedTitles200JSONResponse)
	require.True(t, ok)
	require.Empty(t, empty)
	require.NotNil(t, empty)
	require.Zero(t, providerRequests)
}

func TestGetRelatedTitlesFetchesAndCachesAMissingSidecar(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	storage.SaveItem(core.MediaItem{ID: "tt9000001", Type: core.MediaTypeTV, Title: "Example Series B"})
	stubOMDb(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK,
			`{"Response":"true","imdbRating":"N/A","imdbVotes":"N/A"}`)
	})
	providerRequests := 0
	client := stubWikidata(t, func(request *http.Request) *http.Response {
		providerRequests++
		switch request.URL.Host {
		case "wikidata.test":
			return jsonResponse(http.StatusOK, wikidataSearchFixture)
		case "qlever.test":
			return jsonResponse(http.StatusOK, wikidataSparqlFixture)
		default:
			return jsonResponse(http.StatusNotFound, "")
		}
	})
	server := &app.WatchlistServer{WikidataClient: client}
	server.WikidataOnce.Do(func() {})

	response, err := server.GetRelatedTitles(context.Background(),
		watchlistapi.GetRelatedTitlesRequestObject{Id: "tt9000001"})
	require.NoError(t, err)
	results, ok := response.(watchlistapi.GetRelatedTitles200JSONResponse)
	require.True(t, ok)
	require.Len(t, results, 3)
	require.Equal(t, 2, providerRequests)

	stored, ok := relatedpkg.LoadRelatedTitles(baseDir, "tt9000001")
	require.True(t, ok)
	require.Len(t, stored.Related, 3)
	require.WithinDuration(t, time.Now(), stored.FetchedAt, time.Minute)

	_, err = server.GetRelatedTitles(context.Background(),
		watchlistapi.GetRelatedTitlesRequestObject{Id: "tt9000001"})
	require.NoError(t, err)
	require.Equal(t, 2, providerRequests)
}

func TestGetRelatedTitlesEnrichesIncompleteCachedMetadata(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	fetchedAt := time.Now().UTC().Add(-time.Hour)
	const relatedID = "tt1856101"
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt18224594", []watchlistapi.RelatedTitle{
		{
			Id: relatedID, Title: relatedID, Relation: string(catalogue.WikidataRelationFranchise), Year: ptr(2017),
			Type: ptr(string(catalogue.WikidataMediaTypeMovie)), PosterUrl: ptr("https://img.test/blade-runner-2049.jpg"),
		},
	}, fetchedAt))
	stubOMDb(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK,
			`{"Response":"true","imdbRating":"N/A","imdbVotes":"N/A"}`)
	})
	providerRequests := 0
	stubHTTPClient(t, func(*http.Request) *http.Response {
		providerRequests++
		return jsonResponse(http.StatusInternalServerError, `{}`)
	})
	artworkLookups := 0
	client := catalogue.NewWikidataClient(nil)
	client.ResolveArtwork = func(_ context.Context, imdbID, _ string) (catalogue.ImdbArtwork, error) {
		artworkLookups++
		require.Equal(t, relatedID, imdbID)
		return catalogue.ImdbArtwork{
			Title: "Blade Runner 2049", Year: 2017, Type: catalogue.ImdbResultKindMovie,
			PosterURL: "https://img.test/blade-runner-2049.jpg",
		}, nil
	}
	server := &app.WatchlistServer{WikidataClient: client}
	server.WikidataOnce.Do(func() {})

	response, err := server.GetRelatedTitles(context.Background(),
		watchlistapi.GetRelatedTitlesRequestObject{Id: "tt18224594"})
	require.NoError(t, err)
	results, ok := response.(watchlistapi.GetRelatedTitles200JSONResponse)
	require.True(t, ok)
	require.Len(t, results, 1)
	require.Equal(t, "Blade Runner 2049", results[0].Title)
	require.Equal(t, 2017, *results[0].Year)
	require.Equal(t, string(catalogue.WikidataMediaTypeMovie), *results[0].Type)
	require.Equal(t, 1, artworkLookups)
	require.Zero(t, providerRequests)

	stored, ok := relatedpkg.LoadRelatedTitles(baseDir, "tt18224594")
	require.True(t, ok)
	require.Equal(t, "Blade Runner 2049", stored.Related[0].Title)
	require.True(t, stored.FetchedAt.Equal(fetchedAt), "metadata repair must not reset the cache age")
}

// A sidecar written before episodes were filtered is cleaned when it is read,
// so the bad row never reaches the client.
func TestGetRelatedTitlesDropsEpisodesFromAnOlderSidecar(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	const episodeID = "tt0982037"
	writeRelatedTitlesRecord(t, baseDir, "tt0182576", []watchlistapi.RelatedTitle{
		{Id: episodeID, Title: "Stewie Kills Lois and Lois Kills Stewie", Relation: string(catalogue.WikidataRelationFranchise),
			Year: ptr(2007), Type: ptr(string(catalogue.WikidataMediaTypeTV)), ReleaseDate: ptr("2007-11-04")},
		{Id: "tt0397306", Title: "American Dad!", Relation: string(catalogue.WikidataRelationSpinOff),
			Year: ptr(2005), Type: ptr(string(catalogue.WikidataMediaTypeTV))},
	}, relatedpkg.RelatedTitlesRecordVersion-1)
	stubOMDb(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK,
			`{"Response":"true","imdbRating":"N/A","imdbVotes":"N/A"}`)
	})
	client := catalogue.NewWikidataClient(nil)
	client.ResolveArtwork = func(_ context.Context, imdbID, _ string) (catalogue.ImdbArtwork, error) {
		if imdbID == episodeID {
			return catalogue.ImdbArtwork{Title: "Stewie Kills Lois", Kind: "TV episode", Type: catalogue.ImdbResultKindTV, Year: 2007}, nil
		}
		return catalogue.ImdbArtwork{Title: "American Dad!", Kind: "TV series", Type: catalogue.ImdbResultKindTV, Year: 2005}, nil
	}
	server := &app.WatchlistServer{WikidataClient: client}
	server.WikidataOnce.Do(func() {})

	response, err := server.GetRelatedTitles(context.Background(),
		watchlistapi.GetRelatedTitlesRequestObject{Id: "tt0182576"})
	require.NoError(t, err)
	results, ok := response.(watchlistapi.GetRelatedTitles200JSONResponse)
	require.True(t, ok)
	require.Len(t, results, 1)
	require.Equal(t, "tt0397306", results[0].Id)

	stored, ok := relatedpkg.LoadRelatedTitles(baseDir, "tt0182576")
	require.True(t, ok)
	require.Equal(t, relatedpkg.RelatedTitlesRecordVersion, stored.Version,
		"the cleaned record records that no episode is left")
	require.Len(t, stored.Related, 1)
	require.Equal(t, "tt0397306", stored.Related[0].Id)
}

// Opening the dialog must serve the sidecar even while a fetch for that title
// holds its lock: the fetch takes as long as the Wikidata query.
func TestGetRelatedTitlesDoesNotWaitForAnInFlightFetch(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt4200001", []watchlistapi.RelatedTitle{
		{Id: "tt4200002", Title: "tt4200002", Relation: string(catalogue.WikidataRelationSpinOff), Year: ptr(2026),
			Type: ptr(string(catalogue.WikidataMediaTypeTV)), PosterUrl: ptr("https://img.test/cached.jpg")},
	}, time.Now().UTC()))
	stubOMDb(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK,
			`{"Response":"true","imdbRating":"N/A","imdbVotes":"N/A"}`)
	})
	providerRequests := 0
	client := stubWikidata(t, func(*http.Request) *http.Response {
		providerRequests++
		return jsonResponse(http.StatusInternalServerError, "")
	})
	client.ResolveArtwork = func(context.Context, string, string) (catalogue.ImdbArtwork, error) {
		providerRequests++
		return catalogue.ImdbArtwork{}, nil
	}
	server := &app.WatchlistServer{WikidataClient: client}
	server.WikidataOnce.Do(func() {})

	lock := relatedpkg.RelatedTitleLock("tt4200001")
	lock.Lock()
	t.Cleanup(lock.Unlock)

	type answer struct {
		response watchlistapi.GetRelatedTitlesResponseObject
		err      error
	}
	done := make(chan answer, 1)
	go func() {
		response, err := server.GetRelatedTitles(context.Background(),
			watchlistapi.GetRelatedTitlesRequestObject{Id: "tt4200001"})
		done <- answer{response: response, err: err}
	}()

	select {
	case result := <-done:
		require.NoError(t, result.err)
		results, ok := result.response.(watchlistapi.GetRelatedTitles200JSONResponse)
		require.True(t, ok)
		require.Len(t, results, 1)
		require.Equal(t, "tt4200002", results[0].Id)
	case <-time.After(2 * time.Second):
		t.Fatal("the dialog waited for the in-flight fetch instead of serving the sidecar")
	}
	require.Zero(t, providerRequests)
}

func TestCreateShowFetchesRelatedTitlesInBackground(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	core.ResetWatchlistBackgroundJobTracking()
	t.Cleanup(core.WaitForWatchlistBackgroundJobs)
	client := stubWikidata(t, func(request *http.Request) *http.Response {
		switch request.URL.Host {
		case "wikidata.test":
			return jsonResponse(http.StatusOK, wikidataSearchFixture)
		case "qlever.test":
			return jsonResponse(http.StatusOK, wikidataSparqlFixture)
		default:
			return jsonResponse(http.StatusNotFound, "")
		}
	})
	server := &app.WatchlistServer{
		DaemonCtx: context.Background(), RepoPath: t.TempDir(), WikidataClient: client,
		ItemRatings: newTestItemRatingsCache(t),
	}
	server.WikidataOnce.Do(func() {})
	title := "New Show"
	response, err := server.CreateItem(context.Background(), watchlistapi.CreateItemRequestObject{
		Body: &watchlistapi.CreateItemInput{
			Id: "tt7000011", Type: watchlistapi.CreateItemInputTypeTv, Title: &title,
		},
	})
	require.NoError(t, err)
	_, ok := response.(watchlistapi.CreateItem201Response)
	require.True(t, ok)
	core.WaitForWatchlistBackgroundJobs()

	stored, ok := relatedpkg.LoadRelatedTitles(baseDir, "tt7000011")
	require.True(t, ok)
	require.Len(t, stored.Related, 4)
}

// A dialog closed mid-load still leaves the sidecar for the next open.
func TestGetRelatedTitlesFillsTheSidecarAfterTheRequestIsCancelled(t *testing.T) {
	setupEventStoreTest(t)
	baseDir := core.GetBaseDir()
	storage.SaveItem(core.MediaItem{ID: "tt7000031", Title: "New Show", Type: core.MediaTypeTV})
	cancelledProviderCall := false
	client := stubWikidata(t, func(request *http.Request) *http.Response {
		if request.Context().Err() != nil {
			cancelledProviderCall = true
		}
		switch request.URL.Host {
		case "wikidata.test":
			return jsonResponse(http.StatusOK, wikidataSearchFixture)
		case "qlever.test":
			return jsonResponse(http.StatusOK, wikidataSparqlFixture)
		default:
			return jsonResponse(http.StatusNotFound, "")
		}
	})
	client.ResolveArtwork = func(context.Context, string, string) (catalogue.ImdbArtwork, error) {
		return catalogue.ImdbArtwork{PosterURL: "https://img.test/poster.jpg"}, nil
	}
	server := &app.WatchlistServer{WikidataClient: client}
	server.WikidataOnce.Do(func() {})

	cancelled, cancel := context.WithCancel(context.Background())
	cancel()
	response, err := server.GetRelatedTitles(cancelled,
		watchlistapi.GetRelatedTitlesRequestObject{Id: "tt7000031"})
	require.NoError(t, err)
	_, ok := response.(watchlistapi.GetRelatedTitles200JSONResponse)
	require.True(t, ok)

	require.False(t, cancelledProviderCall,
		"provider requests must run on the daemon's context, not the closed dialog's")
	stored, ok := relatedpkg.LoadRelatedTitles(baseDir, "tt7000031")
	require.True(t, ok, "a dialog closed mid-load must still leave the cache written")
	require.Len(t, stored.Related, 4)
}

// Reopening the dialog asks no provider: sidecar and scores are cached.
func TestGetRelatedTitlesAnswersFromTheSidecarWithoutProviderCalls(t *testing.T) {
	setupEventStoreTest(t)
	baseDir := core.GetBaseDir()
	storage.SaveItem(core.MediaItem{ID: "tt4000001", Title: "Cached Show", Type: core.MediaTypeTV})
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt4000001", []watchlistapi.RelatedTitle{
		{Id: "tt4000002", Title: "Fresh Spin-off", Relation: string(catalogue.WikidataRelationSpinOff), Year: ptr(2026),
			Type: ptr(string(catalogue.WikidataMediaTypeTV)), PosterUrl: ptr("https://img.test/fresh.jpg"),
			ReleaseDate: ptr("2026-11-01")},
	}, time.Now().UTC()))
	ratings := relatedpkg.NewIMDbRatingsCacheAt(relatedpkg.RelatedRatingsPath())
	ratings.Mu.Lock()
	ratings.Entries["tt4000002"] = relatedpkg.ImdbRatingEntry{
		Score: catalogue.ImdbRating{Rating: 8.1, Votes: 1234}, Fetched: time.Now().UTC(),
	}
	ratings.PersistLocked()
	ratings.Mu.Unlock()

	wikidataCalls := 0
	client := stubWikidata(t, func(*http.Request) *http.Response {
		wikidataCalls++
		return jsonResponse(http.StatusInternalServerError, "")
	})
	client.ResolveArtwork = func(context.Context, string, string) (catalogue.ImdbArtwork, error) {
		wikidataCalls++
		return catalogue.ImdbArtwork{}, nil
	}
	omdbCalls := 0
	stubOMDb(t, func(*http.Request) *http.Response {
		omdbCalls++
		return jsonResponse(http.StatusInternalServerError, "")
	})
	server := &app.WatchlistServer{WikidataClient: client}
	server.WikidataOnce.Do(func() {})

	for attempt := 0; attempt < 2; attempt++ {
		response, err := server.GetRelatedTitles(context.Background(),
			watchlistapi.GetRelatedTitlesRequestObject{Id: "tt4000001"})
		require.NoError(t, err)
		results, ok := response.(watchlistapi.GetRelatedTitles200JSONResponse)
		require.True(t, ok)
		require.Len(t, results, 1)
		require.Equal(t, "Fresh Spin-off", results[0].Title)
		require.NotNil(t, results[0].ImdbRating)
		require.InDelta(t, 8.1, float64(*results[0].ImdbRating), 0.001)
	}
	require.Zero(t, wikidataCalls, "a fresh sidecar must not be fetched again")
	require.Zero(t, omdbCalls, "the stored scores cover the two-week window")
}

// The two-week limit belongs to the background pass, not to the dialog open.
func TestGetRelatedTitlesServesAStaleSidecarWithoutRefetching(t *testing.T) {
	setupEventStoreTest(t)
	baseDir := core.GetBaseDir()
	storage.SaveItem(core.MediaItem{ID: "tt4100001", Title: "Old Cache Show", Type: core.MediaTypeTV})
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt4100001", []watchlistapi.RelatedTitle{
		{Id: "tt4100002", Title: "Dormant Relation", Relation: string(catalogue.WikidataRelationSequel), Year: ptr(2019),
			Type: ptr(string(catalogue.WikidataMediaTypeMovie)), ReleaseDate: ptr("2019-10-11")},
	}, time.Now().UTC().AddDate(0, 0, -40)))
	stubOMDb(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK,
			`{"Response":"true","imdbRating":"N/A","imdbVotes":"N/A"}`)
	})
	fetches := 0
	client := stubWikidata(t, func(*http.Request) *http.Response {
		fetches++
		return jsonResponse(http.StatusInternalServerError, "")
	})
	client.ResolveArtwork = func(context.Context, string, string) (catalogue.ImdbArtwork, error) {
		fetches++
		return catalogue.ImdbArtwork{}, nil
	}
	server := &app.WatchlistServer{WikidataClient: client}
	server.WikidataOnce.Do(func() {})

	response, err := server.GetRelatedTitles(context.Background(),
		watchlistapi.GetRelatedTitlesRequestObject{Id: "tt4100001"})

	require.NoError(t, err)
	results, ok := response.(watchlistapi.GetRelatedTitles200JSONResponse)
	require.True(t, ok)
	require.Len(t, results, 1)
	require.Equal(t, "Dormant Relation", results[0].Title)
	require.Zero(t, fetches, "an older sidecar is served from disk; the background pass refreshes it")
}

func TestGeneratedClientReadsCachedRelatedTitles(t *testing.T) {
	handler, baseDir, _ := setupTestApp(t)
	server := httptest.NewServer(handler)
	t.Cleanup(server.Close)
	stubOMDb(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK,
			`{"Response":"true","imdbRating":"N/A","imdbVotes":"N/A"}`)
	})
	client, err := watchlistapi.NewClientWithResponses(server.URL)
	require.NoError(t, err)

	related := []watchlistapi.RelatedTitle{
		{Id: "tt9243946", Title: "El Camino", Relation: string(catalogue.WikidataRelationSequel), Year: ptr(2019)},
	}
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt9000001", related, time.Now().UTC()))

	response, err := client.GetRelatedTitlesWithResponse(context.Background(), "tt9000001", nil)
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, response.StatusCode())
	require.NotNil(t, response.JSON200)
	require.Len(t, *response.JSON200, 1)
	require.Equal(t, "tt9243946", (*response.JSON200)[0].Id)
	require.Equal(t, string(catalogue.WikidataRelationSequel), (*response.JSON200)[0].Relation)
	require.Equal(t, 2019, *(*response.JSON200)[0].Year)
}

func TestGeneratedClientRequestsCacheOnlyRelatedTitles(t *testing.T) {
	var rawQuery string
	upstream := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		rawQuery = r.URL.RawQuery
		w.Header().Set("Content-Type", "application/json")
		_, _ = w.Write([]byte("[]"))
	}))
	defer upstream.Close()
	client, err := watchlistapi.NewClientWithResponses(upstream.URL)
	require.NoError(t, err)

	cacheOnly := true
	response, err := client.GetRelatedTitlesWithResponse(context.Background(), "tt9000001",
		&watchlistapi.GetRelatedTitlesParams{CacheOnly: &cacheOnly})
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, response.StatusCode())
	require.Equal(t, "cache_only=true", rawQuery)
}

func TestGetRelatedTitlesCacheOnlySkipsProviderFetches(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	storage.SaveItem(core.MediaItem{ID: "tt9000001", Type: core.MediaTypeTV, Title: "Example Series B"})
	storage.SaveItem(core.MediaItem{ID: "tt9000002", Type: core.MediaTypeTV, Title: "Missing Sidecar"})
	// Incomplete metadata would make the live route refine the sidecar.
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt9000001", []watchlistapi.RelatedTitle{
		{Id: "tt9243946", Title: "tt9243946", Relation: string(catalogue.WikidataRelationSequel)},
	}, time.Now().UTC().Add(-30*24*time.Hour)))

	omdbCalls := 0
	stubOMDb(t, func(*http.Request) *http.Response {
		omdbCalls++
		return jsonResponse(http.StatusOK,
			`{"Response":"true","imdbRating":"7.3","imdbVotes":"315,000"}`)
	})
	wikidataCalls := 0
	client := stubWikidata(t, func(*http.Request) *http.Response {
		wikidataCalls++
		return jsonResponse(http.StatusInternalServerError, "")
	})
	client.ResolveArtwork = func(context.Context, string, string) (catalogue.ImdbArtwork, error) {
		wikidataCalls++
		return catalogue.ImdbArtwork{}, nil
	}
	ratings := relatedpkg.NewIMDbRatingsCache()
	ratings.Mu.Lock()
	ratings.Entries["tt9243946"] = relatedpkg.ImdbRatingEntry{
		Score: catalogue.ImdbRating{Rating: 8.1, Votes: 1234}, Fetched: time.Now().UTC(),
	}
	ratings.Mu.Unlock()
	server := &app.WatchlistServer{WikidataClient: client, RelatedRatingsCache: ratings}
	server.WikidataOnce.Do(func() {})
	server.RelatedRatingsOnce.Do(func() {})

	cacheOnly := true
	request := watchlistapi.GetRelatedTitlesRequestObject{
		Id:     "tt9000001",
		Params: watchlistapi.GetRelatedTitlesParams{CacheOnly: &cacheOnly},
	}
	response, err := server.GetRelatedTitles(context.Background(), request)
	require.NoError(t, err)
	results, ok := response.(watchlistapi.GetRelatedTitles200JSONResponse)
	require.True(t, ok)
	require.Len(t, results, 1)
	require.Equal(t, "tt9243946", results[0].Id)
	require.Equal(t, "tt9243946", results[0].Title, "cache-only must not refine the sidecar")
	require.NotNil(t, results[0].ImdbRating, "stored scores are still served")
	require.InDelta(t, 8.1, float64(*results[0].ImdbRating), 0.001)
	require.Equal(t, 1234, *results[0].ImdbVotes)
	require.Zero(t, omdbCalls)
	require.Zero(t, wikidataCalls)

	stored, ok := relatedpkg.LoadRelatedTitles(baseDir, "tt9000001")
	require.True(t, ok)
	require.Equal(t, "tt9243946", stored.Related[0].Title,
		"cache-only must not rewrite the sidecar")

	// A missing sidecar answers [] without starting a fetch.
	response, err = server.GetRelatedTitles(context.Background(),
		watchlistapi.GetRelatedTitlesRequestObject{
			Id:     "tt9000002",
			Params: watchlistapi.GetRelatedTitlesParams{CacheOnly: &cacheOnly},
		})
	require.NoError(t, err)
	empty, ok := response.(watchlistapi.GetRelatedTitles200JSONResponse)
	require.True(t, ok)
	require.NotNil(t, empty)
	require.Empty(t, empty)
	require.Zero(t, omdbCalls)
	require.Zero(t, wikidataCalls)
}

func TestAttachIMDbRatingsFillsScoreAndVotes(t *testing.T) {
	var queried []string
	stubOMDb(t, func(request *http.Request) *http.Response {
		queried = append(queried, request.URL.Query().Get("i"))
		return jsonResponse(http.StatusOK,
			`{"Response":"true","imdbRating":"9.3","imdbVotes":"13,011"}`)
	})

	titles := []watchlistapi.RelatedTitle{
		{Id: "tt9243946", Title: "El Camino"},
		{Id: "tt9000002", Title: "Example Series B Side Story"},
	}
	enriched := relatedpkg.AttachIMDbRatings(context.Background(), relatedpkg.NewIMDbRatingsCache(), titles)

	require.Equal(t, []string{"tt9243946", "tt9000002"}, queried)
	require.InDelta(t, 9.3, float64(*enriched[0].ImdbRating), 0.001)
	require.Equal(t, 13011, *enriched[0].ImdbVotes)
	// The cached answer is Wikidata's, so enriching a response must not write
	// provider scores back into it.
	require.Nil(t, titles[0].ImdbRating)
}

func TestIMDbRatingsCacheSkipsRepeatedLookups(t *testing.T) {
	calls := 0
	stubOMDb(t, func(*http.Request) *http.Response {
		calls++
		return jsonResponse(http.StatusOK,
			`{"Response":"true","imdbRating":"7.1","imdbVotes":"945"}`)
	})
	cache := relatedpkg.NewIMDbRatingsCache()

	first, ok := cache.Get(context.Background(), "tt9000001")
	require.True(t, ok)
	require.InDelta(t, 7.1, float64(first.Rating), 0.001)
	require.Equal(t, 945, first.Votes)

	_, ok = cache.Get(context.Background(), "TT9000001")
	require.True(t, ok)
	require.Equal(t, 1, calls, "the dialog asks again on every open")
}

func TestIMDbRatingsLeaveUnratedTitlesWithoutAScore(t *testing.T) {
	stubOMDb(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK, `{"Response":"true","imdbRating":"N/A","imdbVotes":"N/A"}`)
	})

	_, ok := relatedpkg.NewIMDbRatingsCache().Get(context.Background(), "tt0000001")
	require.False(t, ok)

	titles := []watchlistapi.RelatedTitle{{Id: "tt0000001", Title: "Unrated"}}
	enriched := relatedpkg.AttachIMDbRatings(context.Background(), relatedpkg.NewIMDbRatingsCache(), titles)
	require.Nil(t, enriched[0].ImdbRating)
	require.Nil(t, enriched[0].ImdbVotes)
}

func TestGetRelatedTitlesAddsIMDbScores(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	related := []watchlistapi.RelatedTitle{
		{Id: "tt9243946", Title: "El Camino", Relation: string(catalogue.WikidataRelationSequel)},
	}
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt9000001", related, time.Now().UTC()))
	stubOMDb(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK,
			`{"Response":"true","imdbRating":"7.3","imdbVotes":"315,000"}`)
	})

	server := &app.WatchlistServer{}
	response, err := server.GetRelatedTitles(context.Background(),
		watchlistapi.GetRelatedTitlesRequestObject{Id: "tt9000001"})
	require.NoError(t, err)
	typed, ok := response.(watchlistapi.GetRelatedTitles200JSONResponse)
	require.True(t, ok)
	require.Len(t, typed, 1)
	require.InDelta(t, 7.3, float64(*typed[0].ImdbRating), 0.001)
	require.Equal(t, 315000, *typed[0].ImdbVotes)

	// The sidecar keeps the Wikidata answer, so a later open reuses it.
	stored, ok := relatedpkg.LoadRelatedTitles(baseDir, "tt9000001")
	require.True(t, ok)
	require.Nil(t, stored.Related[0].ImdbRating)
}

func TestGetRelatedTitlesRejectsANonImdbId(t *testing.T) {
	server := &app.WatchlistServer{}
	response, err := server.GetRelatedTitles(context.Background(),
		watchlistapi.GetRelatedTitlesRequestObject{Id: "igdb:1234"})
	require.NoError(t, err)
	_, ok := response.(watchlistapi.GetRelatedTitles400JSONResponse)
	require.True(t, ok)
}
