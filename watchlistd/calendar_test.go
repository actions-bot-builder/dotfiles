package watchlist

import (
	"bytes"
	"context"
	"fmt"
	"io"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync"
	"testing"
	"time"
	"unicode/utf8"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

func disableCalendarGistForTest(t *testing.T) {
	t.Helper()
	t.Setenv("GH_TOKEN", "")
	t.Setenv("GITHUB_TOKEN", "")
}

func runCalendarGit(t *testing.T, dir string, args ...string) string {
	t.Helper()
	command := exec.Command("git", args...)
	command.Dir = dir
	output, err := command.CombinedOutput()
	if err != nil {
		t.Fatalf("git %s failed: %v\n%s", strings.Join(args, " "), err, output)
	}
	return strings.TrimSpace(string(output))
}

func newSyncedCalendarRepo(t *testing.T) (string, string) {
	t.Helper()
	root := t.TempDir()
	repoPath := filepath.Join(root, "repo")
	remotePath := filepath.Join(root, "remote.git")
	require.NoError(t, os.MkdirAll(repoPath, 0755))
	runCalendarGit(t, root, "init", "--bare", "--initial-branch=main", remotePath)
	runCalendarGit(t, repoPath, "init", "--initial-branch=main")
	runCalendarGit(t, repoPath, "config", "user.name", "Calendar Test")
	runCalendarGit(t, repoPath, "config", "user.email", "calendar-test@example.com")
	mediaDir := filepath.Join(repoPath, ".config", "mymedia")
	require.NoError(t, os.MkdirAll(mediaDir, 0755))
	require.NoError(t, os.WriteFile(filepath.Join(mediaDir, ".keep"), []byte("tracked\n"), 0644))
	runCalendarGit(t, repoPath, "add", ".config/mymedia/.keep")
	runCalendarGit(t, repoPath, "commit", "-m", "initial media config")
	runCalendarGit(t, repoPath, "remote", "add", "origin", remotePath)
	runCalendarGit(t, repoPath, "push", "-u", "origin", "main")
	return repoPath, remotePath
}

func commitCalendarSource(t *testing.T, repoPath string) {
	t.Helper()
	runCalendarGit(t, repoPath, "add", ".config/mymedia/events")
	runCalendarGit(t, repoPath, "commit", "-m", "update watchlist source")
	runCalendarGit(t, repoPath, "push")
}

func setupPublishableCalendar(t *testing.T) (string, string) {
	t.Helper()
	repoPath, remotePath := newSyncedCalendarRepo(t)
	t.Setenv("GH_TOKEN", "test-token")
	useTestStorage(t, filepath.Join(repoPath, ".config", "mymedia"))
	return repoPath, remotePath
}

func commitCalendarItems(t *testing.T, repoPath string, items ...core.MediaItem) {
	t.Helper()
	for _, item := range items {
		storage.SaveItem(item)
	}
	commitCalendarSource(t, repoPath)
}

// cloneCalendarRepo simulates a second machine pushing to the shared remote.
func cloneCalendarRepo(t *testing.T, remotePath string) string {
	t.Helper()
	clonePath := filepath.Join(t.TempDir(), "other-machine")
	runCalendarGit(t, filepath.Dir(clonePath), "clone", remotePath, clonePath)
	runCalendarGit(t, clonePath, "config", "user.name", "Other Machine")
	runCalendarGit(t, clonePath, "config", "user.email", "other-machine@example.com")
	return clonePath
}

func commitRemoteWatchlistEvent(t *testing.T, clonePath, filename string) {
	t.Helper()
	relativePath := filepath.Join(".config", "mymedia", "events", filename)
	path := filepath.Join(clonePath, relativePath)
	require.NoError(t, os.MkdirAll(filepath.Dir(path), 0755))
	require.NoError(t, os.WriteFile(path, []byte("{}\n"), 0644))
	runCalendarGit(t, clonePath, "add", relativePath)
	runCalendarGit(t, clonePath, "commit", "-m", "remote watchlist update")
	runCalendarGit(t, clonePath, "push")
}

// gistStub fakes the GitHub Gist API used for calendar publication.
type gistStub struct {
	gets        int
	patches     int
	etag        string
	getBody     string
	patchStatus int
	onGet       func()
	checkPatch  func(*http.Request)
}

func stubGistServer(t *testing.T, stub *gistStub) {
	t.Helper()
	if stub.etag == "" {
		stub.etag = `"revision-1"`
	}
	if stub.getBody == "" {
		stub.getBody = `{}`
	}
	if stub.patchStatus == 0 {
		stub.patchStatus = http.StatusOK
	}
	stubHTTPClient(t, func(req *http.Request) *http.Response {
		header := make(http.Header)
		if req.Method == http.MethodGet {
			stub.gets++
			if stub.onGet != nil {
				stub.onGet()
			}
			header.Set("ETag", stub.etag)
			return &http.Response{StatusCode: http.StatusOK, Header: header, Body: io.NopCloser(strings.NewReader(stub.getBody))}
		}
		stub.patches++
		if stub.checkPatch != nil {
			stub.checkPatch(req)
		}
		return &http.Response{StatusCode: stub.patchStatus, Header: header, Body: io.NopCloser(strings.NewReader(`{}`))}
	})
}

func newCalendarStorage(t *testing.T) {
	t.Helper()
	disableCalendarGistForTest(t)
	newTestStorage(t)
}

func generateCalendar(t *testing.T, items ...core.MediaItem) string {
	t.Helper()
	for _, item := range items {
		storage.SaveItem(item)
	}
	require.NoError(t, catalogue.SyncCalendar(context.Background(), t.TempDir(), true))
	return readCalendarFile(t)
}

func readCalendarFile(t *testing.T) string {
	t.Helper()
	data, err := os.ReadFile(catalogue.GetICSPath())
	require.NoError(t, err)
	return string(data)
}

func TestSyncCalendarContent(t *testing.T) {
	for _, tc := range []struct {
		name     string
		ignored  []string
		items    []core.MediaItem
		contains []string
		absent   []string
	}{
		{
			name:    "renders releases with seasons and skips ignored shows",
			ignored: []string{"tt2000009"},
			items: []core.MediaItem{
				{ID: "tt2000005", Title: "Short Title", NextReleaseDate: ptr("2026-10-31"), NextReleaseUnit: ptr(uint32(3))},
				{ID: "tt2000006", Title: "Very Long Title That Needs Truncating", NextReleaseDate: ptr("2026-11-01"), TotalUnits: ptr(uint32(1))},
				{ID: "tt2000008", Title: "No Premiere"},
				{ID: "tt2000009", Title: "Ignored Premiere", NextReleaseDate: ptr("2026-10-31"), NextReleaseUnit: ptr(uint32(1))},
				{ID: "tt1000055", Title: "Ignored Via Field", NextReleaseDate: ptr("2026-11-01"), IsIgnored: ptr(true)},
				{ID: "tt1000074", Title: "Continuing Series", NextReleaseDate: ptr("2026-11-20"), TotalUnits: ptr(uint32(4))},
			},
			contains: []string{
				"BEGIN:VCALENDAR\r\n",
				"SUMMARY:🎬 Short Title S03\r\n",
				"DTSTART;VALUE=DATE:20261031\r\n",
				"DTEND;VALUE=DATE:20261101\r\n",
				"SUMMARY:🎬 Very Long Title Tha… S02\r\n",
				"SUMMARY:🎬 Continuing Series S05\r\n",
			},
			absent: []string{"No Premiere", "Ignored Premiere", "Ignored Via Field"},
		},
		{
			name: "escapes reserved characters",
			items: []core.MediaItem{
				{ID: "tt2000007", Title: "A;B,C\\D", NextReleaseDate: ptr("2026-12-25"), NextReleaseUnit: ptr(uint32(1))},
				{ID: "tt1000072", Title: "A,B; C\\D\nE", NextReleaseDate: ptr("2026-11-20"), NextReleaseUnit: ptr(uint32(1))},
			},
			contains: []string{`SUMMARY:🎬 A\;B\,C\\D S01` + "\r\n", `A\,B\; C\\D\nE`},
		},
		{
			name: "skips empty and invalid release dates",
			items: []core.MediaItem{
				{ID: "tt1000058", Title: "Blank Date", NextReleaseDate: ptr("")},
				{ID: "tt1000059", Title: "Space Date", NextReleaseDate: ptr("   ")},
				{ID: "tt1000060", Title: "Bad Date", NextReleaseDate: ptr("not-a-date")},
				{ID: "tt1000061", Title: "Good Date", NextReleaseDate: ptr("2026-11-15")},
			},
			contains: []string{"Good Date"},
			absent:   []string{"Blank Date", "Space Date", "Bad Date", "DTSTART;VALUE=DATE:\r\n"},
		},
		{
			name:     "empty calendar when nothing is upcoming",
			items:    []core.MediaItem{{ID: "tt1000076", Title: "No Date MediaItem"}},
			contains: []string{"BEGIN:VCALENDAR\r\n", "END:VCALENDAR\r\n"},
			absent:   []string{"BEGIN:VEVENT"},
		},
	} {
		t.Run(tc.name, func(t *testing.T) {
			newCalendarStorage(t)
			for _, id := range tc.ignored {
				storage.AddIgnored(id)
			}
			content := generateCalendar(t, tc.items...)
			for _, want := range tc.contains {
				require.Contains(t, content, want)
			}
			for _, unwanted := range tc.absent {
				require.NotContains(t, content, unwanted)
			}
		})
	}
}

func TestSyncCalendarRateLimiting(t *testing.T) {
	newCalendarStorage(t)
	content := generateCalendar(t, core.MediaItem{
		ID: "tt2000005", Title: "Test", NextReleaseDate: ptr("2026-10-31"), NextReleaseUnit: ptr(uint32(3))})
	require.Contains(t, content, "Test")
	icsPath := catalogue.GetICSPath()
	// Pin the mtime in the past: a rewrite inside the rate-limit window would
	// then show up as a changed time instead of hiding behind a clock tick.
	pinned := time.Now().Add(-time.Hour)
	require.NoError(t, os.Chtimes(icsPath, pinned, pinned))
	info1, err := os.Stat(icsPath)
	require.NoError(t, err)

	require.NoError(t, catalogue.SyncCalendar(context.Background(), t.TempDir(), false))
	info2, err := os.Stat(icsPath)
	require.NoError(t, err)
	require.Equal(t, info1.ModTime(), info2.ModTime())

	require.NoError(t, catalogue.SyncCalendar(context.Background(), t.TempDir(), true))
	info3, err := os.Stat(icsPath)
	require.NoError(t, err)
	require.NotEqual(t, info1.ModTime(), info3.ModTime())
}

func TestSyncCalendarRefreshesChangedDataWithinRateLimitWindow(t *testing.T) {
	repoPath, _ := setupPublishableCalendar(t)
	commitCalendarItems(t, repoPath, core.MediaItem{
		ID:              "tt1000062",
		Title:           "Calendar Changed MediaItem",
		NextReleaseDate: ptr("2026-11-01"),
	})

	var gistPushes int
	stubGistServer(t, &gistStub{
		checkPatch: func(req *http.Request) {
			gistPushes++
			require.Equal(t, `"revision-1"`, req.Header.Get("If-Match"))
		},
	})
	require.NoError(t, catalogue.SyncCalendar(context.Background(), repoPath, true))
	calendarPath := catalogue.GetICSPath()
	first, err := os.ReadFile(calendarPath)
	require.NoError(t, err)
	require.Contains(t, string(first), "DTSTART;VALUE=DATE:20261101")

	show := storage.GetItem("tt1000062")
	require.NotNil(t, show)
	show.NextReleaseDate = ptr("2026-11-08")
	storage.SaveItem(*show)
	commitCalendarSource(t, repoPath)
	info, err := os.Stat(calendarPath)
	require.NoError(t, err)
	require.NoError(t, os.Chtimes(calendarPath, time.Now(), info.ModTime()))

	require.NoError(t, catalogue.SyncCalendar(context.Background(), repoPath, false))
	updated, err := os.ReadFile(calendarPath)
	require.NoError(t, err)
	require.Contains(t, string(updated), "DTSTART;VALUE=DATE:20261108")
	require.NotContains(t, string(updated), "DTSTART;VALUE=DATE:20261101")
	require.Equal(t, 2, gistPushes, "changed calendar content should publish even when local output is fresh")
}

func TestSyncCalendarGistConflictKeepsLocalCalendarRetryable(t *testing.T) {
	repoPath, _ := setupPublishableCalendar(t)
	commitCalendarItems(t, repoPath, core.MediaItem{
		ID:              "tt1000063",
		Title:           "Calendar Retry MediaItem",
		NextReleaseDate: ptr("2026-11-01"),
	})

	stub := &gistStub{checkPatch: func(req *http.Request) {
		require.Equal(t, `"revision-1"`, req.Header.Get("If-Match"))
	}}
	stubGistServer(t, stub)
	require.NoError(t, catalogue.SyncCalendar(context.Background(), repoPath, true))
	calendarPath := catalogue.GetICSPath()
	previous, err := os.ReadFile(calendarPath)
	require.NoError(t, err)

	show := storage.GetItem("tt1000063")
	require.NotNil(t, show)
	show.NextReleaseDate = ptr("2026-11-08")
	storage.SaveItem(*show)
	commitCalendarSource(t, repoPath)
	stub.patchStatus = http.StatusPreconditionFailed
	require.Error(t, catalogue.SyncCalendar(context.Background(), repoPath, false))
	updatedLocal, err := os.ReadFile(calendarPath)
	require.NoError(t, err)
	require.NotEqual(t, previous, updatedLocal, "local calendar should update even when Gist publication conflicts")
	require.Contains(t, string(updatedLocal), "DTSTART;VALUE=DATE:20261108")

	stub.patchStatus = http.StatusOK
	require.NoError(t, catalogue.SyncCalendar(context.Background(), repoPath, false))
	updated, err := os.ReadFile(calendarPath)
	require.NoError(t, err)
	require.Contains(t, string(updated), "DTSTART;VALUE=DATE:20261108")
}

func TestSyncCalendarDefersDirtySourceButWritesLocalFile(t *testing.T) {
	repoPath, _ := setupPublishableCalendar(t)
	storage.SaveItem(core.MediaItem{ID: "tt1000064", Title: "Dirty Source", NextReleaseDate: ptr("2026-11-01")})
	stub := &gistStub{}
	stubGistServer(t, stub)

	catalogue.ScheduleCalendarSyncAfterMutation(repoPath)
	require.ErrorIs(t, catalogue.SyncCalendar(context.Background(), repoPath, true), core.ErrCalendarPublishDeferred)
	require.Contains(t, readCalendarFile(t), "Dirty Source")
	require.Zero(t, stub.patches)

	catalogue.CalendarSourceStateMu.Lock()
	delete(catalogue.CalendarSourceDirty, filepath.Clean(repoPath))
	catalogue.CalendarSourceStateMu.Unlock()
	require.NoError(t, catalogue.SyncCalendar(context.Background(), repoPath, true))
	require.Equal(t, 1, stub.patches)
}

func TestSyncCalendarRefusesEmptyReplacementOfPopulatedCalendar(t *testing.T) {
	newCalendarStorage(t)
	before := generateCalendar(t, core.MediaItem{ID: "tt1000065", Title: "Keep This Event", NextReleaseDate: ptr("2026-11-01")})
	require.Contains(t, before, "Keep This Event")

	show := storage.GetItem("tt1000065")
	require.NotNil(t, show)
	show.NextReleaseDate = nil
	storage.SaveItem(*show)
	require.NoError(t, catalogue.SyncCalendar(context.Background(), "", true))
	require.Equal(t, before, readCalendarFile(t))
}

func TestSyncCalendarDefersWhenPublishedCalendarCannotBeTrusted(t *testing.T) {
	for _, tc := range []struct {
		name    string
		getBody string
	}{
		{
			name: "populated published calendar",
			// A fresh machine may have an empty events/ directory before the
			// first pull: the empty local result must not erase the Gist.
			getBody: `{"files":{"media.ics":{"content":"BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nEND:VEVENT\r\nEND:VCALENDAR\r\n"}}}`,
		},
		{
			name: "undecodable published calendar",
			// The current content is unknown, so publishing is deferred until
			// the next read succeeds.
			getBody: `{not json`,
		},
	} {
		t.Run(tc.name, func(t *testing.T) {
			newTestStorage(t)
			t.Setenv("GH_TOKEN", "test-token")
			t.Setenv("GITHUB_TOKEN", "")
			stub := &gistStub{getBody: tc.getBody}
			stubGistServer(t, stub)

			err := catalogue.SyncCalendar(context.Background(), t.TempDir(), true)
			require.ErrorIs(t, err, core.ErrCalendarPublishDeferred)
			require.Equal(t, 1, stub.gets)
			require.Zero(t, stub.patches, "an untrusted published calendar must not be overwritten")
		})
	}
}

func TestCalendarPublishWaitsForSuccessfulDotfilesSync(t *testing.T) {
	repoPath, remotePath := setupPublishableCalendar(t)
	storage.SaveItem(core.MediaItem{
		ID:              "tt1000066",
		Title:           "Source Policy",
		NextReleaseDate: ptr("2026-11-01"),
	})

	stub := &gistStub{}
	stubGistServer(t, stub)
	catalogue.ScheduleCalendarSyncAfterMutation(repoPath)
	require.ErrorIs(t, catalogue.SyncCalendar(context.Background(), repoPath, true), core.ErrCalendarPublishDeferred)
	require.Zero(t, stub.patches, "dirty local watchlist data must not be published")
	catalogue.CalendarSourceStateMu.Lock()
	delete(catalogue.CalendarSourceDirty, filepath.Clean(repoPath))
	catalogue.CalendarSourceStateMu.Unlock()

	commitCalendarSource(t, repoPath)
	require.NoError(t, catalogue.SyncCalendar(context.Background(), repoPath, true))
	require.Equal(t, 1, stub.patches)

	commitRemoteWatchlistEvent(t, cloneCalendarRepo(t, remotePath), "remote-node.jsonl")
	require.NoError(t, catalogue.SyncCalendar(context.Background(), repoPath, true))
	require.Equal(t, 2, stub.patches, "calendar publishing no longer performs Git fetch/rev-list checks")
}

func TestCalendarPublishDoesNotRequireGitAncestry(t *testing.T) {
	repoPath, _ := newSyncedCalendarRepo(t)
	olderRevision := runCalendarGit(t, repoPath, "rev-parse", "HEAD")
	runCalendarGit(t, repoPath, "checkout", "-b", "newer-source")
	newerPath := filepath.Join(repoPath, ".config", "mymedia", "events", "newer.jsonl")
	require.NoError(t, os.MkdirAll(filepath.Dir(newerPath), 0755))
	require.NoError(t, os.WriteFile(newerPath, []byte("{}\n"), 0644))
	runCalendarGit(t, repoPath, "add", ".config/mymedia/events/newer.jsonl")
	runCalendarGit(t, repoPath, "commit", "-m", "newer published source")
	newerRevision := runCalendarGit(t, repoPath, "rev-parse", "HEAD")
	runCalendarGit(t, repoPath, "checkout", "main")

	stub := &gistStub{getBody: fmt.Sprintf(
		`{"files":{"media.ics":{"content":"BEGIN:VCALENDAR\r\nX-MYMEDIA-SOURCE-REVISION:%s\r\nEND:VCALENDAR\r\n"}}}`,
		newerRevision,
	)}
	stubGistServer(t, stub)
	content := []byte("BEGIN:VCALENDAR\r\nX-MYMEDIA-SOURCE-REVISION:" + olderRevision + "\r\nEND:VCALENDAR\r\n")
	require.NoError(t, catalogue.PatchCalendarGist(context.Background(), content, "test-token"))
	require.Equal(t, 1, stub.patches)
}

func TestCalendarPublishDoesNotFetchUpstreamDuringGistRead(t *testing.T) {
	repoPath, remotePath := setupPublishableCalendar(t)
	commitCalendarItems(t, repoPath, core.MediaItem{
		ID:              "tt1000068",
		Title:           "Calendar Race",
		NextReleaseDate: ptr("2026-11-01"),
	})

	clonePath := cloneCalendarRepo(t, remotePath)
	updated := false
	stub := &gistStub{getBody: `{"files":{}}`}
	stub.onGet = func() {
		if updated {
			return
		}
		updated = true
		commitRemoteWatchlistEvent(t, clonePath, "race-node.jsonl")
	}
	stubGistServer(t, stub)

	require.NoError(t, catalogue.SyncCalendar(context.Background(), repoPath, true))
	require.Equal(t, 1, stub.patches, "publishing uses the watchlist revision instead of a Git fetch")
}

func TestConcurrentCalendarPublishersUseConditionalGistUpdates(t *testing.T) {
	var getMu sync.Mutex
	getCount := 0
	getsReady := make(chan struct{})
	var patchMu sync.Mutex
	currentETag := `"revision-1"`
	patchCount := 0
	stubHTTPClient(t, func(req *http.Request) *http.Response {
		header := make(http.Header)
		if req.Method == http.MethodGet {
			getMu.Lock()
			getCount++
			if getCount == 2 {
				close(getsReady)
			}
			getMu.Unlock()
			<-getsReady
			header.Set("ETag", `"revision-1"`)
			return &http.Response{StatusCode: http.StatusOK, Header: header, Body: io.NopCloser(strings.NewReader(`{}`))}
		}

		patchMu.Lock()
		defer patchMu.Unlock()
		patchCount++
		status := http.StatusPreconditionFailed
		if req.Header.Get("If-Match") == currentETag {
			currentETag = `"revision-2"`
			status = http.StatusOK
		}
		return &http.Response{StatusCode: status, Header: header, Body: io.NopCloser(strings.NewReader(`{}`))}
	})

	results := make(chan error, 2)
	for _, content := range [][]byte{[]byte("machine-a"), []byte("machine-b")} {
		go func(content []byte) {
			results <- catalogue.PatchCalendarGist(context.Background(), content, "test-token")
		}(content)
	}

	var succeeded, conflicted int
	for range 2 {
		if err := <-results; err != nil {
			conflicted++
		} else {
			succeeded++
		}
	}
	require.Equal(t, 1, succeeded)
	require.Equal(t, 1, conflicted)
	require.Equal(t, 2, patchCount)
}

func TestSyncCalendarGistRecoversFrom400WithoutIfMatch(t *testing.T) {
	repoPath, _ := setupPublishableCalendar(t)
	commitCalendarItems(t, repoPath, core.MediaItem{
		ID:              "tt1000070",
		Title:           "Recover 400",
		NextReleaseDate: ptr("2026-11-01"),
	})

	stub := &gistStub{}
	stubHTTPClient(t, func(req *http.Request) *http.Response {
		header := make(http.Header)
		if req.Method == http.MethodGet {
			header.Set("ETag", `W/"revision-weak"`)
			return &http.Response{StatusCode: http.StatusOK, Header: header, Body: io.NopCloser(strings.NewReader(`{"files":{}}`))}
		}
		stub.patches++
		if req.Header.Get("If-Match") != "" {
			return &http.Response{
				StatusCode: http.StatusBadRequest,
				Header:     header,
				Body:       io.NopCloser(strings.NewReader(`{"message":"Header If-Match is not supported","documentation_url":"https://docs.github.com/en/rest/gists/gists"}`)),
			}
		}
		return &http.Response{StatusCode: http.StatusOK, Header: header, Body: io.NopCloser(strings.NewReader(`{}`))}
	})

	require.NoError(t, catalogue.SyncCalendar(context.Background(), repoPath, true))
	require.Equal(t, 2, stub.patches, "expected initial attempt with If-Match followed by retry without If-Match")
	require.Contains(t, readCalendarFile(t), "Recover 400")
}

func TestSyncCalendarDeterministicDTSTAMP(t *testing.T) {
	newCalendarStorage(t)
	content := generateCalendar(t, core.MediaItem{
		ID:              "tt1000071",
		Title:           "Deterministic MediaItem",
		AddedAt:         time.Date(2026, 5, 1, 10, 0, 0, 0, time.UTC),
		NextReleaseDate: ptr("2026-12-01"),
		NextReleaseUnit: ptr(uint32(2)),
	})
	require.Contains(t, content, "DTSTAMP:20260501T100000Z\r\n")

	require.NoError(t, catalogue.SyncCalendar(context.Background(), t.TempDir(), true))
	synced := readCalendarFile(t)
	for _, line := range strings.Split(synced, "\r\n") {
		if stamp, ok := strings.CutPrefix(line, "DTSTAMP:"); ok {
			require.Equal(t, "20260501T100000Z", stamp,
				"a stamp from the sync clock would rewrite the file on every run")
		}
	}
	require.Equal(t, content, synced, "identical output must not create Git churn")
}

func TestCalendarICSFoldsLongLinesWithoutSplittingRunes(t *testing.T) {
	newCalendarStorage(t)
	sourceRevision := "sha256:" + strings.Repeat("a", 64)
	emojiTitle := strings.Repeat("😀", 25)
	asciiTitle := "A" + strings.Repeat("b", 60)
	firstDate, secondDate := "2026-11-20", "2026-11-21"
	unit := uint32(1)
	content := string(catalogue.RenderCalendarICS([]*core.MediaItem{
		{ID: "tt2000100", Title: emojiTitle, NextReleaseDate: &firstDate, NextReleaseUnit: &unit},
		{ID: "tt2000101", Title: asciiTitle, NextReleaseDate: &secondDate, NextReleaseUnit: &unit},
	}, sourceRevision))

	for line := range strings.SplitSeq(strings.TrimSuffix(content, "\r\n"), "\r\n") {
		require.LessOrEqual(t, len(line), 75, "RFC 5545 line exceeds 75 octets: %q", line)
	}
	unfolded := strings.ReplaceAll(content, "\r\n ", "")
	require.Contains(t, unfolded, "X-MYMEDIA-SOURCE-REVISION:"+sourceRevision+"\r\n")
	require.Contains(t, unfolded, "SUMMARY:🎬 "+strings.Repeat("😀", 19)+"… S01\r\n")
	require.Contains(t, unfolded, "SUMMARY:🎬 "+asciiTitle[:19]+"… S01\r\n")

	var direct bytes.Buffer
	catalogue.WriteICSLine(&direct, "SUMMARY:"+strings.Repeat("é", 80))
	for line := range strings.SplitSeq(strings.TrimSuffix(direct.String(), "\r\n"), "\r\n") {
		require.LessOrEqual(t, len(line), 75)
		require.True(t, utf8.ValidString(line), "folding must not split a UTF-8 rune")
	}
	require.Equal(t, "SUMMARY:"+strings.Repeat("é", 80)+"\r\n", strings.ReplaceAll(direct.String(), "\r\n ", ""))
}

func TestGistClientDirectGetAndPatch(t *testing.T) {
	var lastHeader http.Header
	client := catalogue.NewGistClient(&http.Client{
		Transport: roundTripFunc(func(req *http.Request) *http.Response {
			lastHeader = req.Header
			return &http.Response{
				StatusCode: http.StatusOK,
				Header:     make(http.Header),
				Body:       io.NopCloser(strings.NewReader(`{"files":{}}`)),
			}
		}),
	}, "test-gist-id")

	resp, err := client.GetGist(t.Context(), "token-123")
	require.NoError(t, err)
	defer func() { _ = resp.Body.Close() }()
	require.Equal(t, 200, resp.StatusCode)
	require.True(t, lastHeader.Get("Authorization") == "Bearer token-123", "gist request did not include the expected authorization")

	patchResp, err := client.PatchGist(t.Context(), "token-123", []byte(`{}`), `"etag-1"`)
	require.NoError(t, err)
	defer func() { _ = patchResp.Body.Close() }()
	require.Equal(t, 200, patchResp.StatusCode)
	require.Equal(t, `"etag-1"`, lastHeader.Get("If-Match"))
}

func TestSyncCalendarKeepsTrackedUnwatchedShow(t *testing.T) {
	newCalendarStorage(t)
	next := time.Now().UTC().AddDate(0, 0, 14).Format(time.DateOnly)

	ics := generateCalendar(t, core.MediaItem{ID: "tt2000090", Title: "Never Started", Type: core.MediaTypeTV,
		TotalUnits: ptr(uint32(4)), NextReleaseUnit: ptr(uint32(5)), NextReleaseDate: ptr(next),
		TrackNextSeason: ptr(true)})

	require.Contains(t, ics, "SUMMARY:🎬 Never Started S05",
		"a tracked season must reach the calendar even when the show was never started")
}
