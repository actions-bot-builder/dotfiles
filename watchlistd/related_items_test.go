package watchlist

import (
	"context"
	"fmt"
	"net/http"
	"os"
	"strings"
	"sync/atomic"
	"testing"
	"time"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	watchlistpkg "github.com/actions-bot-builder/dotfiles/watchlistd/watchlist"
	relatedpkg "github.com/actions-bot-builder/dotfiles/watchlistd/watchlist/related"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/stretchr/testify/require"
)

func TestReleasedRelatedItemsListsOnlyRecentReleasesNewestFirst(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	now := time.Date(2026, 11, 26, 18, 0, 0, 0, time.UTC)
	items := []core.MediaItem{
		{ID: "tt1000001", Title: "Example Series B", Type: core.MediaTypeTV},
		{ID: "tt1000002", Title: "Dexter", Type: core.MediaTypeTV},
		{ID: "tt1000003", Title: "A Deleted Show", Type: core.MediaTypeTV},
		{ID: "tt1000004", Title: "A Book", Type: core.MediaTypeBook},
	}
	for _, item := range items {
		storage.SaveItem(item)
	}
	require.True(t, storage.DeleteItem("tt1000003"))
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt1000001", []watchlistapi.RelatedTitle{
		// Seventeen years old: not news, and never admitted.
		{
			Id: "tt9243946", Title: "El Camino", Relation: string(catalogue.WikidataRelationSequel), Year: ptr(2019),
			ReleaseDate: ptr("2019-10-11"),
		},
		{
			Id: "tt9000001", Title: "Upcoming Spin-off", Relation: string(catalogue.WikidataRelationSpinOff),
			ReleaseDate: ptr("2026-12-01"),
		},
		{Id: "tt9000002", Title: "Example Series B Side Story", Relation: string(catalogue.WikidataRelationSpinOff)},
	}, now.Add(-time.Hour)))
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt1000002", []watchlistapi.RelatedTitle{
		// 2025-07-13 is more than six months before 2026-11-26.
		{
			Id: "tt1000005", Title: "Dexter: Resurrection", Relation: string(catalogue.WikidataRelationSequel),
			ReleaseDate: ptr("2025-07-13"),
		},
		{
			Id: "tt1000006", Title: "Today's Premiere", Relation: string(catalogue.WikidataRelationFranchise),
			ReleaseDate: ptr("2026-11-26"),
		},
	}, now))
	// Deleted titles and malformed days never reach the list.
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt1000003", []watchlistapi.RelatedTitle{
		{
			Id: "tt1000007", Title: "Deleted Spin-off", Relation: string(catalogue.WikidataRelationSpinOff),
			ReleaseDate: ptr("2026-11-20"),
		},
	}, now))
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt1000004", []watchlistapi.RelatedTitle{
		{
			Id: "tt1000008", Title: "Broken Date", Relation: string(catalogue.WikidataRelationFranchise),
			ReleaseDate: ptr("2026-11-XX"),
		},
	}, now))

	released := relatedpkg.ReleasedRelatedItems(baseDir, storage.LoadItems(), now)

	require.Len(t, released, 1)
	require.Equal(t, "Today's Premiere", released[0].Title)
	require.Equal(t, "2026-11-26", released[0].ReleaseDate)
	require.Equal(t, "Dexter", released[0].SourceTitle)
	require.Equal(t, "tt1000002", released[0].SourceId)
}

func TestReleasedRelatedItemsAddsNewRecentReleaseAfterStaleOnlyFetch(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	previousSpacing := relatedpkg.RelatedTitlesRequestSpacing
	relatedpkg.RelatedTitlesRequestSpacing = 0
	t.Cleanup(func() { relatedpkg.RelatedTitlesRequestSpacing = previousSpacing })

	// A fixed clock makes the six-month boundary independent of when this test runs.
	now := time.Date(2026, 11, 26, 18, 0, 0, 0, time.UTC)
	source := core.MediaItem{ID: "tt1200001", Title: "Franchise Show", Type: core.MediaTypeTV}
	storage.SaveItem(source)

	old := watchlistapi.RelatedTitle{
		Id: "tt1200002", Title: "Old Spin-off", Relation: string(catalogue.WikidataRelationSpinOff),
		ReleaseDate: ptr("2025-07-13"),
	}
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, source.ID, []watchlistapi.RelatedTitle{old},
		time.Now().UTC().Add(-15*24*time.Hour)))

	firstFetch := relatedpkg.ReleasedRelatedItems(baseDir, storage.LoadItems(), now)
	require.Empty(t, firstFetch, "a title already older than the six-month window is not admitted")
	require.Empty(t, relatedpkg.LoadRelatedFeed().Entries, "the stale-only fetch leaves no related-feed row")

	newRelated := []watchlistapi.RelatedTitle{
		old,
		{
			Id: "tt1200003", Title: "New Spin-off", Relation: string(catalogue.WikidataRelationSpinOff),
			ReleaseDate: ptr("2026-10-01"),
		},
		{
			Id: "tt1200004", Title: "Upcoming Sequel", Relation: string(catalogue.WikidataRelationSequel),
			ReleaseDate: ptr("2026-12-01"),
		},
	}
	updated, failures := relatedpkg.RefreshRelatedTitles(context.Background(), baseDir, false,
		func(_ context.Context, item core.MediaItem) ([]watchlistapi.RelatedTitle, error) {
			require.Equal(t, source.ID, item.ID)
			return newRelated, nil
		})
	require.Empty(t, failures)
	require.Equal(t, 1, updated)

	secondFetch := relatedpkg.ReleasedRelatedItems(baseDir, storage.LoadItems(), now)
	require.Len(t, secondFetch, 1)
	require.Equal(t, "tt1200003", secondFetch[0].Id)
	require.Equal(t, "New Spin-off", secondFetch[0].Title)
	require.Equal(t, "2026-10-01", secondFetch[0].ReleaseDate)
	require.Equal(t, "Franchise Show", secondFetch[0].SourceTitle)

	feed := relatedpkg.LoadRelatedFeed()
	require.Len(t, feed.Entries, 1)
	require.Equal(t, "tt1200003", feed.Entries[0].ID,
		"the expired and future relations stay out of the Related items feed")

	stored, ok := relatedpkg.LoadRelatedTitles(baseDir, source.ID)
	require.True(t, ok)
	require.Len(t, stored.Related, 3)
	require.NotNil(t, stored.Related[2].ReleaseDate)
	require.Equal(t, "2026-12-01", *stored.Related[2].ReleaseDate,
		"the future release remains in the related_titles JSON for the Related button")
}

func TestReleasedRelatedItemsFallsBackToTheYear(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	now := time.Date(2026, 11, 26, 8, 0, 0, 0, time.UTC)
	storage.SaveItem(core.MediaItem{ID: "tt2500001", Title: "Year Source", Type: core.MediaTypeTV})
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt2500001", []watchlistapi.RelatedTitle{
		{Id: "tt2500002", Title: "This Year", Relation: string(catalogue.WikidataRelationFranchise), Year: ptr(2026)},
		{Id: "tt2500003", Title: "Last Year", Relation: string(catalogue.WikidataRelationSequel), Year: ptr(2025)},
		{Id: "tt2500004", Title: "Next Year", Relation: string(catalogue.WikidataRelationSequel), Year: ptr(2027)},
		{
			Id: "tt2500005", Title: "Boundary Day", Relation: string(catalogue.WikidataRelationSpinOff),
			ReleaseDate: ptr("2026-05-26"),
		},
		{
			Id: "tt2500006", Title: "One Day Earlier", Relation: string(catalogue.WikidataRelationSpinOff),
			ReleaseDate: ptr("2026-05-25"),
		},
	}, now))

	released := relatedpkg.ReleasedRelatedItems(baseDir, storage.LoadItems(), now)

	require.Len(t, released, 2)
	require.Equal(t, "Boundary Day", released[0].Title)
	require.Equal(t, "2026-05-26", released[0].ReleaseDate)
	require.Equal(t, "This Year", released[1].Title)
	require.Equal(t, "2026", released[1].ReleaseDate, "year precision is kept as the year")
}

// An admitted row survives a year and the sidecar that produced it.
func TestReleasedRelatedItemsKeepsAdmittedTitlesForever(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	firstSeen := time.Date(2026, 6, 1, 12, 0, 0, 0, time.UTC)
	storage.SaveItem(core.MediaItem{ID: "tt2600001", Title: "Franchise Show", Type: core.MediaTypeTV})
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt2600001", []watchlistapi.RelatedTitle{
		{
			Id: "tt2600002", Title: "Just Released", Relation: string(catalogue.WikidataRelationSequel),
			ReleaseDate: ptr("2026-05-20"),
		},
		{
			Id: "tt2600003", Title: "Ancient", Relation: string(catalogue.WikidataRelationFranchise),
			ReleaseDate: ptr("2009-09-20"),
		},
	}, firstSeen))

	first := relatedpkg.ReleasedRelatedItems(baseDir, storage.LoadItems(), firstSeen)
	require.Len(t, first, 1)
	require.Equal(t, "Just Released", first[0].Title)
	require.FileExists(t, relatedpkg.RelatedFeedPath())

	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt2600001", []watchlistapi.RelatedTitle{
		{
			Id: "tt2600003", Title: "Ancient", Relation: string(catalogue.WikidataRelationFranchise),
			ReleaseDate: ptr("2009-09-20"),
		},
	}, firstSeen.AddDate(0, 6, 0)))
	later := relatedpkg.ReleasedRelatedItems(baseDir, storage.LoadItems(), firstSeen.AddDate(1, 0, 0))

	require.Len(t, later, 1)
	require.Equal(t, "Just Released", later[0].Title)
	require.Equal(t, "2026-05-20", later[0].ReleaseDate)
}

func TestReleasedRelatedItemsLeavesAnUnchangedFeedAlone(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	now := time.Date(2026, 11, 26, 8, 0, 0, 0, time.UTC)
	storage.SaveItem(core.MediaItem{ID: "tt2700001", Title: "Steady Show", Type: core.MediaTypeTV})
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt2700001", []watchlistapi.RelatedTitle{
		{
			Id: "tt2700002", Title: "Steady Relation", Relation: string(catalogue.WikidataRelationSequel),
			ReleaseDate: ptr("2026-11-02"), Type: ptr(string(catalogue.WikidataMediaTypeMovie)),
			PosterUrl: ptr("https://img.test/steady.jpg"),
		},
	}, now))

	require.Len(t, relatedpkg.ReleasedRelatedItems(baseDir, storage.LoadItems(), now), 1)
	// Pin the mtime in the past: a rewrite would then be visible even when the
	// feed comes out byte-identical.
	pinned := time.Now().Add(-time.Hour)
	require.NoError(t, os.Chtimes(relatedpkg.RelatedFeedPath(), pinned, pinned))
	info, err := os.Stat(relatedpkg.RelatedFeedPath())
	require.NoError(t, err)

	require.Len(t, relatedpkg.ReleasedRelatedItems(baseDir, storage.LoadItems(), now.Add(time.Hour)), 1)
	unchanged, err := os.Stat(relatedpkg.RelatedFeedPath())
	require.NoError(t, err)
	require.True(t, unchanged.ModTime().Equal(info.ModTime()),
		"an unchanged feed must not be rewritten on every refresh")
}

func TestReleasedRelatedItemsBreaksSameDayTiesDeterministically(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	now := time.Date(2026, 11, 26, 8, 0, 0, 0, time.UTC)
	storage.SaveItem(core.MediaItem{ID: "tt2000001", Title: "Second Source", Type: core.MediaTypeTV})
	storage.SaveItem(core.MediaItem{ID: "tt2000002", Title: "First Source", Type: core.MediaTypeTV})
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt2000001", []watchlistapi.RelatedTitle{
		{Id: "tt2000009", Title: "Zeta", Relation: string(catalogue.WikidataRelationFranchise), ReleaseDate: ptr("2026-11-01")},
		{Id: "tt2000010", Title: "alpha", Relation: string(catalogue.WikidataRelationFranchise), ReleaseDate: ptr("2026-11-01")},
	}, now))
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt2000002", []watchlistapi.RelatedTitle{
		{Id: "tt2000008", Title: "Alpha", Relation: string(catalogue.WikidataRelationFranchise), ReleaseDate: ptr("2026-11-01")},
	}, now))

	first := relatedpkg.ReleasedRelatedItems(baseDir, storage.LoadItems(), now)
	second := relatedpkg.ReleasedRelatedItems(baseDir, storage.LoadItems(), now)

	require.Equal(t, first, second)
	require.Len(t, first, 3)
	require.Equal(t, "Alpha", first[0].Title, "same-day entries sort by title")
	require.Equal(t, "First Source", first[0].SourceTitle)
	require.Equal(t, "alpha", first[1].Title)
	require.Equal(t, "Second Source", first[1].SourceTitle,
		"the source breaks a title tie so the order never swaps")
	require.Equal(t, "Zeta", first[2].Title)
}

// relatedItemsServer answers the handler's artwork lookups from a stub: the
// daemon resolves poster URLs itself, so no test may reach IMDb.
func relatedItemsServer(t *testing.T, suggest func(imdbID string) string) *app.WatchlistServer {
	t.Helper()
	client := stubImdb(t, func(request *http.Request) *http.Response {
		id := strings.TrimSuffix(strings.TrimPrefix(request.URL.Path, "/suggestion/t/"), ".json")
		url := suggest(id)
		if url == "" {
			return jsonResponse(http.StatusOK, `{"d":[]}`)
		}
		return jsonResponse(http.StatusOK,
			fmt.Sprintf(`{"d":[{"id":%q,"l":"Artwork","i":{"imageUrl":%q}}]}`, id, url))
	})
	server := &app.WatchlistServer{}
	server.ImdbOnce.Do(func() { server.ImdbClient = client })
	return server
}

func listRelatedItems(t *testing.T, server *app.WatchlistServer) watchlistapi.ListRelatedItems200JSONResponse {
	t.Helper()
	response, err := server.ListRelatedItems(context.Background(),
		watchlistapi.ListRelatedItemsRequestObject{})
	require.NoError(t, err)
	typed, ok := response.(watchlistapi.ListRelatedItems200JSONResponse)
	require.True(t, ok)
	return typed
}

func TestListRelatedItemsServesTheCachedSidecars(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	storage.SaveItem(core.MediaItem{ID: "tt3000001", Title: "Cached Show", Type: core.MediaTypeTV})
	released := time.Now().UTC().AddDate(0, 0, -1).Format(time.DateOnly)
	upcoming := time.Now().UTC().AddDate(1, 0, 0).Format(time.DateOnly)
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt3000001", []watchlistapi.RelatedTitle{
		{
			Id: "tt3000002", Title: "Fresh Spin-off", Relation: string(catalogue.WikidataRelationSpinOff), Type: ptr(string(catalogue.WikidataMediaTypeTV)),
			PosterUrl: ptr("https://img.test/fresh.jpg"), ReleaseDate: &released,
		},
		{Id: "tt3000003", Title: "Next Year", Relation: string(catalogue.WikidataRelationSequel), ReleaseDate: &upcoming},
	}, time.Now().UTC()))

	server := relatedItemsServer(t, func(id string) string {
		if id == "tt3000001" {
			return "https://img.test/cached-show.jpg"
		}
		return ""
	})
	typed := listRelatedItems(t, server)

	require.Len(t, typed, 1)
	require.Equal(t, "tt3000002", typed[0].Id)
	require.Equal(t, "Fresh Spin-off", typed[0].Title)
	require.Equal(t, "Cached Show", typed[0].SourceTitle)
	require.Equal(t, released, typed[0].ReleaseDate)
	require.Equal(t, "https://img.test/fresh.jpg", *typed[0].PosterUrl)
	require.Equal(t, "https://img.test/cached-show.jpg", *typed[0].SourcePosterUrl,
		"the tracked title's own poster is resolved by the daemon")
}

func TestListRelatedItemsLooksUpEachMissingPosterOnce(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	storage.SaveItem(core.MediaItem{ID: "tt3200001", Title: "Franchise Source", Type: core.MediaTypeTV})
	released := time.Now().UTC().AddDate(0, 0, -1).Format(time.DateOnly)
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt3200001", []watchlistapi.RelatedTitle{
		{
			Id: "tt3200002", Title: "Has Artwork", Relation: string(catalogue.WikidataRelationSequel),
			PosterUrl: ptr("https://img.test/known.jpg"), ReleaseDate: &released,
		},
		{Id: "tt3200003", Title: "Needs Artwork", Relation: string(catalogue.WikidataRelationSpinOff), ReleaseDate: &released},
		{
			Id: "tt3200004", Title: "Also Needs Artwork", Relation: string(catalogue.WikidataRelationFranchise),
			ReleaseDate: &released,
		},
	}, time.Now().UTC()))

	var lookups atomic.Int32
	server := relatedItemsServer(t, func(id string) string {
		lookups.Add(1)
		return "https://img.test/" + id + ".jpg"
	})

	first := listRelatedItems(t, server)
	require.Len(t, first, 3)
	require.Equal(t, int32(3), lookups.Load(),
		"one lookup for the shared source plus one per row without artwork")
	for _, item := range first {
		require.NotNil(t, item.SourcePosterUrl)
		require.Equal(t, "https://img.test/tt3200001.jpg", *item.SourcePosterUrl)
		require.NotNil(t, item.PosterUrl)
	}

	lookups.Store(0)
	second := listRelatedItems(t, server)
	require.Zero(t, lookups.Load(), "a remembered poster is never looked up again")
	require.Equal(t, first, second)
}

func TestListRelatedItemsRetriesAPosterTheProviderDidNotAnswer(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	storage.SaveItem(core.MediaItem{ID: "tt3300001", Title: "Retry Source", Type: core.MediaTypeTV})
	released := time.Now().UTC().AddDate(0, 0, -1).Format(time.DateOnly)
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt3300001", []watchlistapi.RelatedTitle{
		{Id: "tt3300002", Title: "Late Artwork", Relation: string(catalogue.WikidataRelationSequel), ReleaseDate: &released},
	}, time.Now().UTC()))

	var rowLookups atomic.Int32
	suggest := func(id string) string {
		if id == "tt3300002" && rowLookups.Add(1) == 1 {
			return ""
		}
		return "https://img.test/" + id + ".jpg"
	}

	first := listRelatedItems(t, relatedItemsServer(t, suggest))
	require.Len(t, first, 1)
	require.Equal(t, "https://img.test/tt3300001.jpg", *first[0].SourcePosterUrl)
	require.Nil(t, first[0].PosterUrl, "an unanswered lookup leaves the field empty")

	// The client remembers the provider's empty answer for a few minutes, so a
	// later open with a fresh client is what retries the row.
	second := listRelatedItems(t, relatedItemsServer(t, suggest))
	require.Equal(t, "https://img.test/tt3300002.jpg", *second[0].PosterUrl,
		"the next open retries what the provider could not resolve")
	require.Equal(t, int32(2), rowLookups.Load())
}

func TestOMDbReleaseDateKeepsOnlyARealDay(t *testing.T) {
	require.Equal(t, "2019-10-11", catalogue.OmdbTitle{Released: "11 Oct 2019"}.ReleaseDate())
	require.Equal(t, "", catalogue.OmdbTitle{Released: "N/A"}.ReleaseDate())
	require.Equal(t, "", catalogue.OmdbTitle{}.ReleaseDate())
}

func TestFillReleaseDatesAsksOnlyForTitlesThatMayStillBeNews(t *testing.T) {
	var queried []string
	stubOMDb(t, func(request *http.Request) *http.Response {
		queried = append(queried, request.URL.Query().Get("i"))
		return jsonResponse(http.StatusOK,
			`{"Response":"true","Released":"18 Jul 2026","imdbRating":"N/A","imdbVotes":"N/A"}`)
	})
	now := time.Date(2026, 11, 26, 12, 0, 0, 0, time.UTC)
	alreadyDated := ptr("2026-01-01")
	related := []watchlistapi.RelatedTitle{
		{Id: "tt7000001", Title: "Old", Relation: string(catalogue.WikidataRelationSequel), Year: ptr(2019)},
		{Id: "tt7000002", Title: "This Year", Relation: string(catalogue.WikidataRelationSequel), Year: ptr(2026)},
		{
			Id: "tt7000003", Title: "Already Dated", Relation: string(catalogue.WikidataRelationSequel), Year: ptr(2026),
			ReleaseDate: alreadyDated,
		},
		{Id: "tt7000004", Title: "No Year", Relation: string(catalogue.WikidataRelationSequel)},
	}

	relatedpkg.FillReleaseDates(context.Background(), related, now)

	require.Equal(t, []string{"tt7000002"}, queried,
		"a past year has long been out and an unknown year is not worth the quota")
	require.Nil(t, related[0].ReleaseDate)
	require.Equal(t, "2026-07-18", *related[1].ReleaseDate)
	require.Equal(t, "2026-01-01", *related[2].ReleaseDate)
	require.Nil(t, related[3].ReleaseDate)
}

func TestRefreshRelatedTitlesStoresReleaseDatesFromTheLookup(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	now := time.Now().UTC()
	currentYear := now.Year()
	storage.SaveItem(core.MediaItem{ID: "tt7100001", Title: "Current Show", Type: core.MediaTypeTV, AddedAt: now})
	stubOMDb(t, func(*http.Request) *http.Response {
		return jsonResponse(http.StatusOK,
			fmt.Sprintf(`{"Response":"true","Released":"18 Jul %d","imdbRating":"N/A","imdbVotes":"N/A"}`, currentYear))
	})

	updated, failures := relatedpkg.RefreshRelatedTitles(context.Background(), baseDir, false,
		func(context.Context, core.MediaItem) ([]watchlistapi.RelatedTitle, error) {
			return []watchlistapi.RelatedTitle{
				{Id: "tt7100002", Title: "A Premiere", Relation: string(catalogue.WikidataRelationSpinOff), Year: ptr(currentYear)},
			}, nil
		})
	require.Empty(t, failures)
	require.Equal(t, 1, updated)

	stored, ok := relatedpkg.LoadRelatedTitles(baseDir, "tt7100001")
	require.True(t, ok)
	require.Len(t, stored.Related, 1)
	require.NotNil(t, stored.Related[0].ReleaseDate)
	require.Equal(t, fmt.Sprintf("%d-07-18", currentYear), *stored.Related[0].ReleaseDate)
}

// A hidden relation is filtered from every answer, including rows already
// admitted to the feed, and comes back when it is shown again.
func TestReleasedRelatedItemsSkipsHiddenTitles(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	now := time.Date(2026, 11, 26, 12, 0, 0, 0, time.UTC)
	storage.SaveItem(core.MediaItem{ID: "tt3400001", Title: "Hidden Source", Type: core.MediaTypeTV})
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt3400001", []watchlistapi.RelatedTitle{
		{Id: "tt3400002", Title: "Keep Me", Relation: string(catalogue.WikidataRelationSequel), ReleaseDate: ptr("2026-11-02")},
		{Id: "tt3400003", Title: "Hide Me", Relation: string(catalogue.WikidataRelationSpinOff), ReleaseDate: ptr("2026-11-03")},
	}, now))
	require.Len(t, relatedpkg.ReleasedRelatedItems(baseDir, storage.LoadItems(), now), 2)

	require.NoError(t, watchlistpkg.SetHiddenRelated("tt3400003", true))

	visible := relatedpkg.ReleasedRelatedItems(baseDir, storage.LoadItems(), now)
	require.Len(t, visible, 1)
	require.Equal(t, "tt3400002", visible[0].Id)

	// The feed still carries the row: hiding filters the answer, it does not
	// forget what the daemon already admitted.
	require.Len(t, relatedpkg.LoadRelatedFeed().Entries, 2)

	require.NoError(t, watchlistpkg.SetHiddenRelated("tt3400003", false))
	require.Len(t, relatedpkg.ReleasedRelatedItems(baseDir, storage.LoadItems(), now), 2)
}

func TestHideRelatedItemEndpointFiltersTheFeed(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	storage.SaveItem(core.MediaItem{ID: "tt3500001", Title: "Endpoint Source", Type: core.MediaTypeTV})
	released := time.Now().UTC().AddDate(0, 0, -1).Format(time.DateOnly)
	require.NoError(t, relatedpkg.SaveRelatedTitles(baseDir, "tt3500001", []watchlistapi.RelatedTitle{
		{Id: "tt3500002", Title: "Endpoint Relation", Relation: string(catalogue.WikidataRelationSequel), ReleaseDate: &released},
	}, time.Now().UTC()))
	server := relatedItemsServer(t, func(id string) string {
		return "https://img.test/" + id + ".jpg"
	})

	hidden, err := server.HideRelatedItem(context.Background(),
		watchlistapi.HideRelatedItemRequestObject{Id: "tt3500002"})
	require.NoError(t, err)
	_, ok := hidden.(watchlistapi.HideRelatedItem200Response)
	require.True(t, ok)
	require.Empty(t, listRelatedItems(t, server),
		"a hidden title must not be served by the release feed")

	shown, err := server.UnhideRelatedItem(context.Background(),
		watchlistapi.UnhideRelatedItemRequestObject{Id: "tt3500002"})
	require.NoError(t, err)
	_, ok = shown.(watchlistapi.UnhideRelatedItem204Response)
	require.True(t, ok)
	require.Len(t, listRelatedItems(t, server), 1)
}

func TestHideRelatedItemRejectsAnEmptyID(t *testing.T) {
	baseDir := t.TempDir()
	useTestStorage(t, baseDir)
	server := &app.WatchlistServer{}

	response, err := server.HideRelatedItem(context.Background(),
		watchlistapi.HideRelatedItemRequestObject{Id: "  "})
	require.NoError(t, err)
	badRequest, ok := response.(watchlistapi.HideRelatedItem400JSONResponse)
	require.True(t, ok)
	require.Equal(t, string(core.ApiErrorInvalidMediaID), badRequest.Code)
}
