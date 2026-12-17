package watchlist

import (
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	"github.com/stretchr/testify/require"
)

func newBadgeProbeRecord() WatchOrderRecord {
	return WatchOrderRecord{
		AniListID: 80, WatchlistID: "tt992301", Title: "Badge Owner",
		Items: []WatchOrderStoredEntry{
			{ID: 80, TitleEnglish: "Badge Owner", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: WatchOrderSectionMain},
			{ID: 81, TitleEnglish: "Probe Manga", Format: anilist.MediaFormatManga, Section: WatchOrderSectionReading},
		},
	}
}

func writeTrackedMangaConfig(t *testing.T, ids ...string) {
	t.Helper()
	body := `{"watch_order_track_manga":[`
	for i, id := range ids {
		if i > 0 {
			body += ","
		}
		body += `"` + id + `"`
	}
	body += `]}`
	require.NoError(t, os.WriteFile(filepath.Join(getBaseDir(), mymediaConfigFilename), []byte(body), 0o644))
}

func badgeForEntry(t *testing.T, record WatchOrderRecord, id int64) bool {
	t.Helper()
	view := apiWatchOrderView(record)
	for _, entry := range *view.Items {
		if entry.Id == id {
			return *entry.IsNewBadge
		}
	}
	require.FailNowf(t, "missing entry", "no entry %d", id)
	return false
}

func TestFinishedOwnerSurfacesItsUntrackedMangaSide(t *testing.T) {
	setupEventStoreTest(t)
	progress, total := uint32(2), uint32(2)
	SaveItem(MediaItem{ID: "tt992301", Type: MediaTypeTV, Title: "Badge Owner",
		Progress: &progress, TotalUnits: &total})
	require.NoError(t, SaveWatchOrderRecord(getBaseDir(), newBadgeProbeRecord()))

	writeTrackedMangaConfig(t)
	require.False(t, badgeForEntry(t, newBadgeProbeRecord(), 81),
		"the manga side is not tracked yet")

	writeTrackedMangaConfig(t, "tt992301")
	require.True(t, badgeForEntry(t, newBadgeProbeRecord(), 81),
		"a finished anime keeps surfacing its ongoing manga side")
}

func TestTrackedMangaBadgeNeedsAFinishedOwnerAndAnUnaddedSide(t *testing.T) {
	setupEventStoreTest(t)
	progress, total := uint32(1), uint32(2)
	SaveItem(MediaItem{ID: "tt992301", Type: MediaTypeTV, Title: "Badge Owner",
		Progress: &progress, TotalUnits: &total})
	require.NoError(t, SaveWatchOrderRecord(getBaseDir(), newBadgeProbeRecord()))
	writeTrackedMangaConfig(t, "tt992301")
	require.False(t, badgeForEntry(t, newBadgeProbeRecord(), 81),
		"an unfinished owner has no side to surface yet")

	progress = 2
	SaveItem(MediaItem{ID: "tt992301", Type: MediaTypeTV, Title: "Badge Owner",
		Progress: &progress, TotalUnits: &total})
	SaveItem(MediaItem{ID: "tt992301m", Type: MediaTypeManga, Title: "Probe Manga"})
	require.False(t, badgeForEntry(t, newBadgeProbeRecord(), 81),
		"an already added manga row is not a new discovery")
}

func TestFinishedOwnerBadgesOnlyTheTrackedOtherSide(t *testing.T) {
	setupEventStoreTest(t)
	progress, total := uint32(2), uint32(2)
	SaveItem(MediaItem{ID: "tt992302", Type: MediaTypeTV, Title: "Badge Owner",
		Progress: &progress, TotalUnits: &total})
	record := WatchOrderRecord{
		AniListID: 90, WatchlistID: "tt992302", Title: "Badge Owner",
		Items: []WatchOrderStoredEntry{
			{ID: 90, TitleEnglish: "Badge Owner", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: WatchOrderSectionMain},
			{ID: 91, TitleEnglish: "Badge Owner OVA", Format: anilist.MediaFormatOva, StartDate: "2011-01-01", Section: WatchOrderSectionSideStory},
			{ID: 92, TitleEnglish: "Badge Owner Recap", Format: anilist.MediaFormatMovie, StartDate: "2013-01-01", Section: WatchOrderSectionMain},
			{ID: 93, TitleEnglish: "Badge Owner Manga", Format: anilist.MediaFormatManga, StartDate: "2009-01-01", Section: WatchOrderSectionAlternative},
			{ID: 94, TitleEnglish: "Badge Owner Reading", Format: anilist.MediaFormatManga, StartDate: "2008-01-01", Section: WatchOrderSectionReading},
		},
	}
	require.NoError(t, SaveWatchOrderRecord(getBaseDir(), record))

	writeTrackedMangaConfig(t)
	for _, id := range []int64{91, 92, 93, 94} {
		require.False(t, badgeForEntry(t, record, id),
			"without the manga opt-in the other side stays quiet (row %d)", id)
	}

	writeTrackedMangaConfig(t, "tt992302")
	require.False(t, badgeForEntry(t, record, 91),
		"the owner's own old OVA is not a new discovery")
	require.False(t, badgeForEntry(t, record, 92),
		"a recap movie of the owner's own side is not a new discovery")
	require.False(t, badgeForEntry(t, record, 93),
		"an alternative telling belongs to the anime side, not the opted-in reading side")
	require.True(t, badgeForEntry(t, record, 94),
		"the opted-in manga side still surfaces its unlinked rows")
}

func TestNewMainSeasonAfterTheMarkKeepsItsBadge(t *testing.T) {
	setupEventStoreTest(t)
	marked := time.Date(2026, 1, 1, 0, 0, 0, 0, time.UTC)
	progress, total := uint32(1), uint32(1)
	SaveItem(MediaItem{ID: "tt992301", Type: MediaTypeTV, Title: "Badge Owner",
		Progress: &progress, TotalUnits: &total, ProgressUpdatedAt: &marked})
	record := WatchOrderRecord{
		AniListID: 80, WatchlistID: "tt992301", Title: "Badge Owner",
		Items: []WatchOrderStoredEntry{
			{ID: 80, TitleEnglish: "Badge Owner", Format: anilist.MediaFormatTv, StartDate: "2020-01-01", Section: WatchOrderSectionMain},
			{ID: 82, TitleEnglish: "Badge Owner Season 2", Format: anilist.MediaFormatTv, StartDate: "2026-02-01", Section: WatchOrderSectionMain, IsNew: true},
		},
	}
	require.NoError(t, SaveWatchOrderRecord(getBaseDir(), record))
	require.True(t, badgeForEntry(t, record, 82))
}
