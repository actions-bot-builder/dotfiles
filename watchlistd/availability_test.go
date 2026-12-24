package watchlist

import (
	"context"
	"encoding/json/v2"
	"fmt"
	"os"
	"path/filepath"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	lan "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

func TestCollectLocalAvailabilityStopsWhenCanceled(t *testing.T) {
	baseDir := newTestStorage(t)
	ctx, cancel := context.WithCancel(context.Background())
	cancel()

	_, err := lan.CollectLocalAvailability(ctx, baseDir)
	require.ErrorIs(t, err, context.Canceled)
}

func TestCollectLocalAvailabilityWithHundredsOfShows(t *testing.T) {
	baseDir := newTestStorage(t)
	mediaRoot := filepath.Join(baseDir, "media")
	const showCount = 120
	for i := 0; i < showCount; i++ {
		title := fmt.Sprintf("Show %03d", i)
		showDir := filepath.Join(mediaRoot, title)
		require.NoError(t, os.MkdirAll(showDir, 0755))
		require.NoError(t, os.WriteFile(filepath.Join(showDir, "S01E01.mkv"), []byte("x"), 0644))
		storage.SaveItem(core.MediaItem{
			ID:    fmt.Sprintf("tt%07d", i),
			Type:  core.MediaTypeTV,
			Title: title,
		})
	}
	require.NoError(t, os.WriteFile(
		filepath.Join(baseDir, lan.MarkedFoldersFilename),
		[]byte(`["`+mediaRoot+`"]`),
		0644,
	))

	items, err := lan.CollectLocalAvailability(context.Background(), baseDir)
	require.NoError(t, err)
	require.Len(t, items, showCount)
	for i, item := range items {
		require.Equal(t, fmt.Sprintf("tt%07d", i), item.ID)
		require.Equal(t, fmt.Sprintf("Show %03d", i), item.Title)
		require.Equal(t, filepath.Join(mediaRoot, item.Title), item.LocalPath)
	}
}

func BenchmarkCollectLocalAvailabilityHundreds(b *testing.B) {
	baseDir := b.TempDir()
	storage.SetStorageConfig(&core.StorageConfig{BaseDir: baseDir})
	defer resetWatchlistTestState()
	mediaRoot := filepath.Join(baseDir, "media")
	const showCount = 120
	for i := 0; i < showCount; i++ {
		title := fmt.Sprintf("Show %03d", i)
		showDir := filepath.Join(mediaRoot, title)
		if err := os.MkdirAll(showDir, 0755); err != nil {
			b.Fatal(err)
		}
		if err := os.WriteFile(filepath.Join(showDir, "S01E01.mkv"), []byte("x"), 0644); err != nil {
			b.Fatal(err)
		}
		storage.SaveItem(core.MediaItem{ID: fmt.Sprintf("tt%07d", i), Type: core.MediaTypeTV, Title: title})
	}
	if err := os.WriteFile(
		filepath.Join(baseDir, lan.MarkedFoldersFilename),
		[]byte(`["`+mediaRoot+`"]`),
		0644,
	); err != nil {
		b.Fatal(err)
	}

	b.ReportAllocs()
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		if _, err := lan.CollectLocalAvailability(context.Background(), baseDir); err != nil {
			b.Fatal(err)
		}
	}
}

func TestExportLocalAvailabilityWritesSnapshotAndEnforces24hInterval(t *testing.T) {
	baseDir := newTestStorage(t)

	mediaDir := filepath.Join(baseDir, "media_root")
	showDir := filepath.Join(mediaDir, "Example Series A", "Season 01")
	require.NoError(t, os.MkdirAll(showDir, 0755))
	require.NoError(t, os.WriteFile(filepath.Join(showDir, "ep1.mkv"), []byte("dummy"), 0644))
	require.NoError(t, os.WriteFile(
		filepath.Join(baseDir, lan.MarkedFoldersFilename),
		[]byte(`["`+mediaDir+`"]`),
		0644,
	))

	storage.SaveItem(core.MediaItem{ID: "tt7000001", Type: core.MediaTypeTV, Title: "Example Series A"})
	storage.SaveItem(core.MediaItem{ID: "tt9999999", Type: core.MediaTypeTV, Title: "Missing Show"})

	ctx := context.Background()
	exported, err := lan.ExportLocalAvailability(ctx, baseDir, "test-host", false)
	require.NoError(t, err)
	require.True(t, exported)

	snapshotFile := lan.GetAvailabilityFilePath(baseDir, "test-host")
	require.FileExists(t, snapshotFile)

	data, err := os.ReadFile(snapshotFile)
	require.NoError(t, err)
	var snapshot lan.LocalAvailabilitySnapshot
	require.NoError(t, json.Unmarshal(data, &snapshot))
	require.Equal(t, "test-host", snapshot.Hostname)
	require.False(t, snapshot.ExportedAt.IsZero())
	require.Len(t, snapshot.Shows, 1)
	require.Equal(t, "tt7000001", snapshot.Shows[0].ID)
	require.Equal(t, "Example Series A", snapshot.Shows[0].Title)
	require.Equal(t, filepath.Join(mediaDir, "Example Series A"), snapshot.Shows[0].LocalPath)

	exportedAgain, err := lan.ExportLocalAvailability(ctx, baseDir, "test-host", false)
	require.NoError(t, err)
	require.False(t, exportedAgain, "export should be throttled within 24 hours")

	exportedForced, err := lan.ExportLocalAvailability(ctx, baseDir, "test-host", true)
	require.NoError(t, err)
	require.True(t, exportedForced, "force should bypass the 24-hour throttle")

	// An unchanged inventory must not rewrite the snapshot just for exported_at.
	before, err := os.ReadFile(snapshotFile)
	require.NoError(t, err)
	_, err = lan.ExportLocalAvailability(ctx, baseDir, "test-host", true)
	require.NoError(t, err)
	after, err := os.ReadFile(snapshotFile)
	require.NoError(t, err)
	require.Equal(t, string(before), string(after))
}

// A marked folder that cannot be listed is not an empty library. Publishing that
// as this host's snapshot erases its local rows on every machine that reads the
// shared inventory, and the daemon exports at startup before a data drive is up.
func TestExportLocalAvailabilityKeepsSnapshotWhenAMarkedFolderIsUnreadable(t *testing.T) {
	baseDir := newTestStorage(t)
	mediaDir := filepath.Join(baseDir, "media_root")
	showDir := filepath.Join(mediaDir, "Example Series A", "Season 01")
	require.NoError(t, os.MkdirAll(showDir, 0755))
	require.NoError(t, os.WriteFile(filepath.Join(showDir, "ep1.mkv"), []byte("dummy"), 0644))
	require.NoError(t, os.WriteFile(
		filepath.Join(baseDir, lan.MarkedFoldersFilename),
		[]byte(`["`+mediaDir+`"]`),
		0644,
	))
	storage.SaveItem(core.MediaItem{ID: "tt7000001", Type: core.MediaTypeTV, Title: "Example Series A"})

	exported, err := lan.ExportLocalAvailability(context.Background(), baseDir, "test-host", true)
	require.NoError(t, err)
	require.True(t, exported)
	snapshotFile := lan.GetAvailabilityFilePath(baseDir, "test-host")
	populated, err := os.ReadFile(snapshotFile)
	require.NoError(t, err)
	require.Contains(t, string(populated), "tt7000001")

	// The drive holding the marked folder is not mounted yet.
	require.NoError(t, os.RemoveAll(mediaDir))
	_, err = lan.ExportLocalAvailability(context.Background(), baseDir, "test-host", true)
	require.Error(t, err, "an unreadable marked folder must fail the export")

	after, err := os.ReadFile(snapshotFile)
	require.NoError(t, err)
	require.Equal(t, string(populated), string(after),
		"the previous availability snapshot must survive a failed scan")
}

func TestExportLocalAvailabilityIncludesLocalBooks(t *testing.T) {
	baseDir := newTestStorage(t)

	booksDir := filepath.Join(baseDir, "Books")
	require.NoError(t, os.MkdirAll(booksDir, 0755))
	require.NoError(t, os.WriteFile(
		filepath.Join(booksDir, "Example Author A - Example Novel C.epub"),
		[]byte("dummy"),
		0644,
	))
	t.Setenv("MYMEDIA_BOOKS_DIR", booksDir)

	storage.SaveItem(core.MediaItem{ID: "ol:ol0000001w", Type: core.MediaTypeBook, Title: "Example Novel C"})
	storage.SaveItem(core.MediaItem{ID: "ol:ol0000002w", Type: core.MediaTypeBook, Title: "Children of Example Novel C"})

	exported, err := lan.ExportLocalAvailability(context.Background(), baseDir, "book-host", false)
	require.NoError(t, err)
	require.True(t, exported)

	data, err := os.ReadFile(lan.GetAvailabilityFilePath(baseDir, "book-host"))
	require.NoError(t, err)
	var snapshot lan.LocalAvailabilitySnapshot
	require.NoError(t, json.Unmarshal(data, &snapshot))
	require.Len(t, snapshot.Shows, 1)
	require.Equal(t, "ol:ol0000001w", snapshot.Shows[0].ID)
	require.Equal(t, core.MediaTypeBook, snapshot.Shows[0].Type)
}

// The same rule holds for the books directory: it usually lives on a synced
// mount, and a scan that silently finds nothing there would republish this host's
// snapshot without a single book.
func TestExportLocalAvailabilityKeepsSnapshotWhenTheBooksDirectoryIsMissing(t *testing.T) {
	baseDir := newTestStorage(t)
	booksDir := filepath.Join(baseDir, "Books")
	require.NoError(t, os.MkdirAll(booksDir, 0755))
	require.NoError(t, os.WriteFile(
		filepath.Join(booksDir, "Example Author A - Example Novel C.epub"),
		[]byte("dummy"),
		0644,
	))
	t.Setenv("MYMEDIA_BOOKS_DIR", booksDir)
	storage.SaveItem(core.MediaItem{ID: "ol:ol0000001w", Type: core.MediaTypeBook, Title: "Example Novel C"})

	exported, err := lan.ExportLocalAvailability(context.Background(), baseDir, "book-host", true)
	require.NoError(t, err)
	require.True(t, exported)
	snapshotFile := lan.GetAvailabilityFilePath(baseDir, "book-host")
	populated, err := os.ReadFile(snapshotFile)
	require.NoError(t, err)
	require.Contains(t, string(populated), "ol:ol0000001w")

	// The OneDrive mount holding the books is offline.
	require.NoError(t, os.RemoveAll(booksDir))
	_, err = lan.ExportLocalAvailability(context.Background(), baseDir, "book-host", true)
	require.Error(t, err, "an unreadable books directory must fail the export")

	after, err := os.ReadFile(snapshotFile)
	require.NoError(t, err)
	require.Equal(t, string(populated), string(after),
		"the previous availability snapshot must survive a failed scan")
}

// The marked folders and the books directory can be shared through a
// user-configured repository, so a path from another machine is normal: only a folder this host
// published rows from is a library that went away.
func TestExportLocalAvailabilitySkipsAFolderThatIsNotOnThisHost(t *testing.T) {
	baseDir := newTestStorage(t)
	mediaDir := filepath.Join(baseDir, "media_root")
	showDir := filepath.Join(mediaDir, "Example Series A", "Season 01")
	require.NoError(t, os.MkdirAll(showDir, 0755))
	require.NoError(t, os.WriteFile(filepath.Join(showDir, "ep1.mkv"), []byte("dummy"), 0644))
	// The laptop's drive, listed in the shared file but never mounted here.
	otherHostDir := filepath.Join(baseDir, "other_host_root")
	require.NoError(t, os.WriteFile(
		filepath.Join(baseDir, lan.MarkedFoldersFilename),
		[]byte(`["`+otherHostDir+`","`+mediaDir+`"]`),
		0644,
	))
	storage.SaveItem(core.MediaItem{ID: "tt7000001", Type: core.MediaTypeTV, Title: "Example Series A"})

	exported, err := lan.ExportLocalAvailability(context.Background(), baseDir, "test-host", true)
	require.NoError(t, err)
	require.True(t, exported)

	data, err := os.ReadFile(lan.GetAvailabilityFilePath(baseDir, "test-host"))
	require.NoError(t, err)
	require.Contains(t, string(data), "tt7000001")
}

// A file deleted inside a folder that is still mounted is a real removal: the
// export must follow the disk instead of freezing the snapshot.
func TestExportLocalAvailabilityDropsAFileDeletedInsideAMountedFolder(t *testing.T) {
	baseDir := newTestStorage(t)
	mediaDir := filepath.Join(baseDir, "media_root")
	showDir := filepath.Join(mediaDir, "Example Series A", "Season 01")
	require.NoError(t, os.MkdirAll(showDir, 0755))
	episode := filepath.Join(showDir, "ep1.mkv")
	require.NoError(t, os.WriteFile(episode, []byte("dummy"), 0644))
	require.NoError(t, os.WriteFile(
		filepath.Join(baseDir, lan.MarkedFoldersFilename),
		[]byte(`["`+mediaDir+`"]`),
		0644,
	))
	storage.SaveItem(core.MediaItem{ID: "tt7000001", Type: core.MediaTypeTV, Title: "Example Series A"})

	exported, err := lan.ExportLocalAvailability(context.Background(), baseDir, "test-host", true)
	require.NoError(t, err)
	require.True(t, exported)

	require.NoError(t, os.RemoveAll(showDir))
	exported, err = lan.ExportLocalAvailability(context.Background(), baseDir, "test-host", true)
	require.NoError(t, err)
	require.True(t, exported)

	data, err := os.ReadFile(lan.GetAvailabilityFilePath(baseDir, "test-host"))
	require.NoError(t, err)
	require.NotContains(t, string(data), "tt7000001")
}

// A machine that never had a books directory is not broken: only a configured
// one that vanished fails the scan.
func TestCollectLocalAvailabilityIgnoresAnUnconfiguredDefaultBooksDirectory(t *testing.T) {
	baseDir := newTestStorage(t)
	t.Setenv("MYMEDIA_BOOKS_DIR", "")
	home := t.TempDir()
	t.Setenv("HOME", home)

	shows, err := lan.CollectLocalAvailability(context.Background(), baseDir)
	require.NoError(t, err)
	require.Empty(t, shows)
}

func TestShouldExportLocalAvailabilityUsesExportedAt(t *testing.T) {
	baseDir := t.TempDir()
	require.NoError(t, os.MkdirAll(lan.GetAvailabilityDir(baseDir), 0755))
	path := lan.GetAvailabilityFilePath(baseDir, "host-a")

	write := func(exportedAt time.Time) {
		snapshot := lan.LocalAvailabilitySnapshot{Hostname: "host-a", ExportedAt: exportedAt}
		data, err := core.MarshalIndent(snapshot, json.Deterministic(true))
		require.NoError(t, err)
		require.NoError(t, os.WriteFile(path, data, 0644))
	}

	now := time.Now().UTC()
	require.True(t, lan.ShouldExportLocalAvailability(baseDir, "missing-host", now))
	require.True(t, lan.ShouldExportLocalAvailability(baseDir, "host-a", now), "no snapshot yet")

	write(now.Add(-25 * time.Hour))
	require.True(t, lan.ShouldExportLocalAvailability(baseDir, "host-a", now), "older than 24h")

	write(now.Add(-23 * time.Hour))
	require.False(t, lan.ShouldExportLocalAvailability(baseDir, "host-a", now), "younger than 24h")
}

func TestBookMatchesTitle(t *testing.T) {
	cases := []struct {
		file    string
		title   string
		creator string
		want    bool
	}{
		{"Example Author A - Example Novel C.epub", "Example Novel C", "", true},
		{"Example Author A - Example Novel C -- 1969 -- Ace.epub", "Example Novel C", "", true},
		{"example author a - example novel c.epub", "Example Novel C", "", true},
		// The creator fallback matches a subtitle the file name truncates.
		{"Example Author A - Children of Example Novel C.epub", "Children of Example Novel C: Book Two", "Example Author A", true},
		// A shared author is not enough on its own.
		{"Example Author A - Unrelated Novel X.epub", "Example Novel C", "Example Author A", false},
		{"Example Author B - Example Novel Y.epub", "Example Novel C", "", false},
		{"Example Novel C.epub", "", "", false},
	}
	for _, tc := range cases {
		t.Run(tc.file, func(t *testing.T) {
			require.Equal(t, tc.want, core.BookMatchesTitle(tc.file, tc.title, tc.creator))
		})
	}
}

// collectLocalAvailability prepares each book file once and matches every title
// against those keys; the prepared path must return the same file.
func TestFindMatchingBookUsesPreparedFiles(t *testing.T) {
	booksDir := t.TempDir()
	paths := []string{
		filepath.Join(booksDir, "Example Author A - Example Novel C.epub"),
		filepath.Join(booksDir, "Example Author A - Example Novel D.epub"),
	}
	for _, path := range paths {
		require.NoError(t, os.WriteFile(path, []byte("x"), 0644))
	}

	files := core.PrepareBookFiles(booksDir)
	require.Len(t, files, 2)
	require.Equal(t, paths[0], core.FindMatchingBook(core.PrepareBookTitle("Example Novel C", ""), files))
	require.Empty(t, core.FindMatchingBook(core.PrepareBookTitle("Unrelated Novel X", "Example Author A"), files))
	require.Empty(t, core.FindMatchingBook(core.PrepareBookTitle("Example Novel C", ""), nil))
}

func TestNameMatchesTitle(t *testing.T) {
	cases := []struct {
		candidate string
		title     string
		want      bool
	}{
		{"[Group] Example Series F - 01 [1080p].mkv", "Example Series F", true},
		{"Example Series F (2013) S01E01.mkv", "Example Series F", true},
		{"Example Series F (Localized Series Name) S01E01.mkv", "Localized Series Name", true},
		{"Q - Example Title S01E01.mkv", "Q", true},
		{"Example Series K S02E15.mkv", "Q", false},
		{"Example Series J Ep01.mp4", "Unrelated Series", false},
		{"Example Series J Ep01.mp4", "Example Series J", true},
		{"Example Fantasy Film: The Long Journey (2001)", "Example Fantasy Film: The Long Journey", true},
		{"", "Test", false},
		{"Test", "", false},
		{"Example Series D (1999)", "[Subbed] Example Series D", true},
		{"Totally Unrelated Show S01E01.mkv", "Example Series F", false},
		{"サンプルシリーズ", "サンプルシリーズ", true},
		{"[Group] サンプルシリーズ - 01 [1080p].mkv", "サンプルシリーズ", true},
		{"別のシリーズ", "サンプルシリーズ", false},
	}

	for _, tc := range cases {
		require.Equal(t, tc.want, core.NameMatchesTitle(tc.candidate, tc.title),
			"nameMatchesTitle(candidate=%q, title=%q)", tc.candidate, tc.title)
		require.Equal(t, tc.want, core.PrepareName(tc.candidate).Matches(core.PrepareTitle(tc.title)),
			"prepared matching diverged from nameMatchesTitle for candidate=%q title=%q", tc.candidate, tc.title)
	}
}

func TestMovieNameMatchesTitle(t *testing.T) {
	cases := []struct {
		candidate string
		title     string
		want      bool
	}{
		{"Example Novel C (2021) [2160p] [4K] [WEB]", "Example Novel C", true},
		{"Example Novel C.2021.2160p.4K.WEB.x265.10bit.HDR.mkv", "Example Novel C", true},
		{"Example Novel C Part Two (2024) [2160p] [4K] [WEB]", "Example Novel C", false},
		{"Example Novel C.Part.Two.2024.2160p.4K.WEB.x265.10bit.mkv", "Example Novel C", false},
		{"Example Novel C.Part.Two.2024.2160p.4K.WEB.x265.10bit.mkv", "Example Novel C: Part Two", true},
		{"Example Novel C.Part.2.2160p.mkv", "Example Novel C: Part Two", true},
		{"Example Novel C 2 (2024) [2160p]", "Example Novel C: Part Two", true},
		{"Example Novel C (2021) [2160p]", "Example Novel C: Part Two", false},
		{"Example Novel C.Part.Two.2024.mkv", "Example Novel C: Part Three", false},
		{"Example Series F S04E28.mkv", "Example Series F", true},
	}

	for _, tc := range cases {
		require.Equal(t, tc.want, core.PrepareName(tc.candidate).MatchesMovie(core.PrepareTitle(tc.title)),
			"matchesMovie(candidate=%q, title=%q)", tc.candidate, tc.title)
	}

	// The series matcher stays lenient: it still finds the show behind an episode
	// file, including a numbered cour.
	require.True(t, core.NameMatchesTitle("Example Series K Part 2 - 01.mkv", "Example Series K"))
}

func TestFindMatchingMovieKeepsNumberedFilmsApart(t *testing.T) {
	root := t.TempDir()
	firstDir := filepath.Join(root, "Example Novel C (2021) [2160p] [4K] [WEB]")
	sequelDir := filepath.Join(root, "Example Novel C Part Two (2024) [2160p] [4K] [WEB]")
	require.NoError(t, os.MkdirAll(firstDir, 0755))
	require.NoError(t, os.MkdirAll(sequelDir, 0755))
	require.NoError(t, os.WriteFile(filepath.Join(firstDir, "Example Novel C.2021.2160p.4K.WEB.x265.mkv"),
		[]byte("x"), 0644))
	require.NoError(t, os.WriteFile(filepath.Join(sequelDir, "Example Novel C.Part.Two.2024.2160p.4K.WEB.x265.mkv"),
		[]byte("x"), 0644))

	indexed, err := core.IndexMediaDir(context.Background(), root, 0)
	require.NoError(t, err)
	require.True(t, indexed.ContainsMedia)
	roots := []core.IndexedMediaDir{indexed}

	// The sequel release is not the 2021 film, and the base film is not the sequel.
	require.Equal(t, firstDir, core.FindMatchingMovie("Example Novel C", roots))
	require.Equal(t, sequelDir, core.FindMatchingMovie("Example Novel C: Part Two", roots))
	require.Empty(t, core.FindMatchingMovie("Example Novel C: Part Three", roots))

	// The series scan still matches the first root it sees for a base title.
	require.Equal(t, firstDir, core.FindMatchingMedia("Example Novel C", roots))
}

func TestPreparedMatchesAllocateNothing(t *testing.T) {
	pt := core.PrepareTitle("Example Series F")
	candidates := []core.PreparedName{
		core.PrepareName("[ExampleGroup] Example Series F - 85 (1080p) [B765103E].mkv"),
		core.PrepareName("Example Series F (Localized Series Name) - S04E28.mkv"),
		core.PrepareName("Totally Unrelated Show S01E01.mkv"),
		core.PrepareName("Example Series F Final Season Part 2.mkv"),
	}

	var matched int
	allocs := testing.AllocsPerRun(100, func() {
		for _, cand := range candidates {
			if cand.Matches(pt) {
				matched++
			}
		}
	})

	require.Positive(t, matched)
	require.Zero(t, allocs,
		"matching precomputed tokens must not allocate; a regex or string build reintroduced here multiplied by every (log line x candidate x item) pair brought the GC to 98%% CPU")
}

func BenchmarkMatchesOverPrecomputedTitle(b *testing.B) {
	pt := core.PrepareTitle("Example Series F")
	candidates := []core.PreparedName{
		core.PrepareName("[ExampleGroup] Example Series F - 85 (1080p) [B765103E].mkv"),
		core.PrepareName("Example Series F (Localized Series Name) - S04E28.mkv"),
		core.PrepareName("Totally Unrelated Show S01E01.mkv"),
		core.PrepareName("Example Series F Final Season Part 2.mkv"),
	}

	b.ReportAllocs()
	b.ResetTimer()
	for i := 0; i < b.N; i++ {
		for _, cand := range candidates {
			_ = cand.Matches(pt)
		}
	}
}
