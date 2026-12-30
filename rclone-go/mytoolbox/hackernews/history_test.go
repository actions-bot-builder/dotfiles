package hackernews

import (
	"context"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func TestDigestHistoryTextCacheFormatAndExpiry(t *testing.T) {
	now := time.Date(2026, 12, 30, 12, 0, 0, 0, time.UTC)
	path := filepath.Join(t.TempDir(), "hackernews", digestHistoryFilename)
	active := map[int]time.Time{
		3: now.Add(-time.Hour),
		1: now.Add(-6 * 24 * time.Hour),
	}
	if err := writeDigestHistory(path, active); err != nil {
		t.Fatal(err)
	}
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	if got := string(data); got != "1\n3\n" {
		t.Fatalf("digest history contents = %q, want sorted one-per-line IDs", got)
	}
	meta, err := os.Stat(path)
	if err != nil {
		t.Fatal(err)
	}
	if meta.Mode().Perm() != 0o600 {
		t.Fatalf("digest history mode = %o, want 600", meta.Mode().Perm())
	}

	stored := map[int]time.Time{
		3: now.Add(-time.Hour),
		1: now.Add(-6 * 24 * time.Hour),
		9: now.Add(-8 * 24 * time.Hour),
	}
	history := readDigestHistory(path, stored, now)
	if len(history) != 2 || !history[1].Equal(stored[1]) || !history[3].Equal(stored[3]) {
		t.Fatalf("readDigestHistory() = %+v, want only retained timestamps", history)
	}

	// A manually written text cache without state timestamps falls back to the
	// file's modification time and ignores malformed lines.
	if err := os.WriteFile(path, []byte("7\nbad\n-2\n"), 0o600); err != nil {
		t.Fatal(err)
	}
	modified := now.Add(-2 * time.Hour)
	if err := os.Chtimes(path, modified, modified); err != nil {
		t.Fatal(err)
	}
	history = readDigestHistory(path, nil, now)
	if len(history) != 1 || !history[7].Equal(modified) {
		t.Fatalf("text-only history = %+v, want ID 7 at file mtime", history)
	}

	expired := now.Add(-8 * 24 * time.Hour)
	if err := os.Chtimes(path, expired, expired); err != nil {
		t.Fatal(err)
	}
	if history = readDigestHistory(path, nil, now); len(history) != 0 {
		t.Fatalf("expired text-only history = %+v, want empty", history)
	}
}

func TestDigestExcludesStoriesFromPreviousWeekAndRewritesCache(t *testing.T) {
	day1 := time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC)
	h := newTestHarness(t, day1)
	p := h.plugin
	p.state = DigestState{
		LastDigestAt: day1.Add(-25 * time.Hour),
		Stories: map[int]Story{
			1: {ID: 1, Title: "First", Count: 5, SeenAt: day1.Add(-time.Hour)},
			2: {ID: 2, Title: "Second", Count: 4, SeenAt: day1.Add(-time.Hour)},
		},
	}
	p.runDigestIfDue(context.Background(), day1)
	h.clickOpen(t, 0)

	historyPath := p.digestHistoryPath()
	data, err := os.ReadFile(historyPath)
	if err != nil {
		t.Fatal(err)
	}
	if got := string(data); got != "1\n2\n" {
		t.Fatalf("history after first digest = %q, want 1\\n2\\n", got)
	}
	persisted, needsRewrite, err := loadDigestState(p.statePath)
	if err != nil || needsRewrite {
		t.Fatalf("loadDigestState() = (%+v, %v, %v)", persisted, needsRewrite, err)
	}
	if !persisted.DigestHistory[1].Equal(day1) || !persisted.DigestHistory[2].Equal(day1) {
		t.Fatalf("persisted digest history = %+v, want both IDs at %v", persisted.DigestHistory, day1)
	}

	day2 := day1.Add(24 * time.Hour)
	h.setNow(day2)
	p.state.Stories = map[int]Story{
		1: {ID: 1, Title: "First", Count: 10, SeenAt: day2.Add(-time.Hour)},
		2: {ID: 2, Title: "Second", Count: 9, SeenAt: day2.Add(-time.Hour)},
		3: {ID: 3, Title: "Third", Count: 1, SeenAt: day2.Add(-time.Hour)},
	}
	p.runDigestIfDue(context.Background(), day2)
	if got := h.notificationCount(); got != 2 {
		t.Fatalf("notifications after second digest = %d, want 2", got)
	}
	h.clickOpen(t, 1)
	digestData, err := os.ReadFile(p.digestPath)
	if err != nil {
		t.Fatal(err)
	}
	html := string(digestData)
	if !strings.Contains(html, ">Third</a>") {
		t.Fatalf("second digest omitted new story:\n%s", html)
	}
	if strings.Contains(html, ">First</a>") || strings.Contains(html, ">Second</a>") {
		t.Fatalf("second digest repeated previous stories:\n%s", html)
	}
	data, err = os.ReadFile(historyPath)
	if err != nil {
		t.Fatal(err)
	}
	if got := string(data); got != "1\n2\n3\n" {
		t.Fatalf("history after second digest = %q, want 1\\n2\\n3\\n", got)
	}

	persisted, needsRewrite, err = loadDigestState(p.statePath)
	if err != nil || needsRewrite {
		t.Fatalf("loadDigestState() = (%+v, %v, %v)", persisted, needsRewrite, err)
	}
	if !persisted.DigestHistory[1].Equal(day1) || !persisted.DigestHistory[2].Equal(day1) || !persisted.DigestHistory[3].Equal(day2) {
		t.Fatalf("persisted digest history after second digest = %+v", persisted.DigestHistory)
	}

	day3 := day1.Add(7*24*time.Hour + time.Hour)
	h.setNow(day3)
	p.state.Stories = map[int]Story{
		1: {ID: 1, Title: "First", Count: 3, SeenAt: day3.Add(-time.Hour)},
		3: {ID: 3, Title: "Third", Count: 2, SeenAt: day3.Add(-time.Hour)},
		2: {ID: 2, Title: "Second", Count: 1, SeenAt: day3.Add(-time.Hour)},
	}
	p.runDigestIfDue(context.Background(), day3)
	h.clickOpen(t, 2)
	digestData, err = os.ReadFile(p.digestPath)
	if err != nil {
		t.Fatal(err)
	}
	html = string(digestData)
	if !strings.Contains(html, ">First</a>") || !strings.Contains(html, ">Second</a>") {
		t.Fatalf("third digest omitted stories older than one week:\n%s", html)
	}
	if strings.Contains(html, ">Third</a>") {
		t.Fatalf("third digest repeated a story still within one week:\n%s", html)
	}
	data, err = os.ReadFile(historyPath)
	if err != nil {
		t.Fatal(err)
	}
	if got := string(data); got != "1\n2\n3\n" {
		t.Fatalf("history after expiring entries = %q, want 1\\n2\\n3\\n", got)
	}
	persisted, needsRewrite, err = loadDigestState(p.statePath)
	if err != nil || needsRewrite {
		t.Fatalf("loadDigestState() = (%+v, %v, %v)", persisted, needsRewrite, err)
	}
	if !persisted.DigestHistory[1].Equal(day3) || !persisted.DigestHistory[2].Equal(day3) || !persisted.DigestHistory[3].Equal(day2) {
		t.Fatalf("persisted digest history after third digest = %+v", persisted.DigestHistory)
	}
}

func TestRenderDigestHTMLUsesDarkTheme(t *testing.T) {
	output := renderDigestHTML([]Story{{ID: 1, Title: "Dark", Count: 1}}, time.Date(2026, 12, 28, 15, 0, 0, 0, time.UTC))
	for _, want := range []string{
		"color-scheme: dark;",
		"background: #17191d;",
		"color: #e6e8ec;",
		"a { color: #8ab4f8; }",
	} {
		if !strings.Contains(output, want) {
			t.Fatalf("dark digest HTML missing %q:\n%s", want, output)
		}
	}
}
