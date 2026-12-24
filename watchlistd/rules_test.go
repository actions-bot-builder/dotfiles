package watchlist

import (
	"encoding/json/v2"
	"os"
	"path/filepath"
	"testing"
	"time"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	rulespkg "github.com/actions-bot-builder/dotfiles/watchlistd/rules"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

func testRuleNow() time.Time {
	return time.Date(2026, 12, 15, 12, 0, 0, 0, time.UTC)
}

func TestDefaultRulesProduceBadgesAndPriority(t *testing.T) {
	baseDir := newTestStorage(t)
	snapshot := rulespkg.LoadRuleSnapshot(baseDir)
	require.NotEmpty(t, snapshot.Rules)

	now := testRuleNow()
	deleted := core.MediaItem{ID: "tt1", Type: core.MediaTypeTV, Title: "Deleted", IsDeleted: new(true)}
	rule, badge, subtitle, ok := rulespkg.EvaluateItem(snapshot, deleted, now)
	require.True(t, ok)
	require.Equal(t, "rule_trash", rule.ID)
	require.Equal(t, 100, *rule.Priority)
	require.Equal(t, "TRASH", badge)
	require.Equal(t, "Soft-deleted", subtitle)

	tv := core.MediaItem{ID: "tt2", Type: core.MediaTypeTV, Title: "Show", TotalUnits: new(uint32(3))}
	rule, badge, subtitle, ok = rulespkg.EvaluateItem(snapshot, tv, now)
	require.True(t, ok)
	require.Equal(t, "rule_unwatched_series", rule.ID)
	require.Equal(t, 3, *rule.Priority)
	require.Empty(t, badge)
	require.Equal(t, "Not started  •  S3 Aired", subtitle)

	book := core.MediaItem{
		ID: "ol:1", Type: core.MediaTypeBook, Title: "Book", Creator: new("Author"),
		Progress: new(uint32(25)), TotalUnits: new(uint32(100)),
	}
	rule, badge, subtitle, ok = rulespkg.EvaluateItem(snapshot, book, now)
	require.True(t, ok)
	require.Equal(t, "rule_reading", rule.ID)
	require.Equal(t, "READING", badge)
	require.Equal(t, "Page 25 of 100", subtitle)
}

func TestCustomRulesAndReadingWordingAreApplied(t *testing.T) {
	baseDir := newTestStorage(t)
	rules := `{"rules":[
		{"id":"rule_reading_custom","name":"Reading custom","priority":0,"sort_rank":2,
		 "badge_text":"WATCHING",
		 "subtitle_template":"Watched S{watched}  •  S{latest} Aired",
		 "conditions":[{"field":"is_reading","op":"equals","value":true}]},
		{"id":"rule_fallback","name":"Fallback","priority":7,"sort_rank":0,
		 "badge_text":"WATCHING","subtitle_template":"Watched S{watched}","conditions":[]}
	]}`
	require.NoError(t, os.WriteFile(filepath.Join(baseDir, "watchlist_rules.json"), []byte(rules), 0o644))
	wording := `{"reading":[
		{"from":"Watched S{watched}","to":"Read {watched} pages"},
		{"from":"S{latest} Aired","to":"{latest} pages total"},
		{"from":"WATCHING","to":"READING"}
	]}`
	require.NoError(t, os.WriteFile(filepath.Join(baseDir, "watchlist_wording.json"), []byte(wording), 0o644))

	book := core.MediaItem{
		ID: "ol:2", Type: core.MediaTypeBook, Title: "Book",
		Progress: new(uint32(12)), TotalUnits: new(uint32(80)),
	}
	snapshot := rulespkg.LoadRuleSnapshot(baseDir)
	rule, badge, subtitle, ok := rulespkg.EvaluateItem(snapshot, book, testRuleNow())
	require.True(t, ok)
	require.Equal(t, "rule_reading_custom", rule.ID)
	require.Equal(t, "READING", badge)
	require.Equal(t, "Read 12 pages  •  80 pages total", subtitle)
	require.Equal(t, 2, *rule.SortRank)

	movie := core.MediaItem{ID: "tt3", Type: core.MediaTypeMovie, Title: "Movie"}
	rule, badge, subtitle, ok = rulespkg.EvaluateItem(snapshot, movie, testRuleNow())
	require.True(t, ok)
	require.Equal(t, "rule_fallback", rule.ID)
	require.Equal(t, "WATCHING", badge, "video wording is not rewritten for reading media")
	require.Equal(t, "Watched S0", subtitle)
}

func TestInvalidRulesFallBackToDefaultsAndCacheReloads(t *testing.T) {
	baseDir := newTestStorage(t)
	path := filepath.Join(baseDir, "watchlist_rules.json")
	require.NoError(t, os.WriteFile(path, []byte(`{"rules":[{"id":"bad","name":"Bad",
		"badge_text":"BAD","subtitle_template":"Bad",
		"conditions":[{"field":"does_not_exist","op":"equals","value":true}]}]}`), 0o644))
	snapshot := rulespkg.LoadRuleSnapshot(baseDir)
	require.Equal(t, "rule_trash", snapshot.Rules[0].ID)

	replacement := `{"rules":[
		{"id":"rule_first","name":"First","priority":9,"sort_rank":3,
		 "badge_text":"FIRST","subtitle_template":"First badge",
		 "conditions":[{"field":"type","op":"equals","value":"movie"}]},
		{"id":"rule_second","name":"Second","priority":1,"sort_rank":0,
		 "badge_text":"SECOND","subtitle_template":"Second badge",
		 "conditions":[{"field":"type","op":"equals","value":"tv"}]}
	]}`
	require.NoError(t, os.WriteFile(path, []byte(replacement), 0o644))
	snapshot = rulespkg.LoadRuleSnapshot(baseDir)
	require.Len(t, snapshot.Rules, 2)
	require.Equal(t, "rule_first", snapshot.Rules[0].ID)
	require.Equal(t, 3, *snapshot.Rules[0].SortRank)

	movie := core.MediaItem{ID: "tt4", Type: core.MediaTypeMovie, Title: "Movie"}
	rule, badge, subtitle, ok := rulespkg.EvaluateItem(snapshot, movie, testRuleNow())
	require.True(t, ok)
	require.Equal(t, "rule_first", rule.ID)
	require.Equal(t, "FIRST", badge)
	require.Equal(t, "First badge", subtitle)

	tv := core.MediaItem{ID: "tt5", Type: core.MediaTypeTV, Title: "Show"}
	rule, badge, subtitle, ok = rulespkg.EvaluateItem(snapshot, tv, testRuleNow())
	require.True(t, ok)
	require.Equal(t, "rule_second", rule.ID)
	require.Equal(t, "SECOND", badge)
	require.Equal(t, "Second badge", subtitle)
}

func TestAPIItemsAttachDerivedRuleFieldsWithoutStoringThem(t *testing.T) {
	baseDir := newTestStorage(t)
	item := core.MediaItem{
		ID: "ol:ol0000001w", Type: core.MediaTypeBook, Title: "Example Novel C", Creator: new("Example Author A"),
		AddedAt: testRuleNow(),
	}
	storage.SaveItem(item)

	response := (&app.WatchlistServer{}).ApiItems(storage.LoadItems())
	require.Len(t, response, 1)
	require.NotNil(t, response[0].Derived)
	require.Equal(t, "rule_unstarted_reading", response[0].Derived.RuleId)
	require.Equal(t, int64(3), response[0].Derived.Priority)
	require.Equal(t, "Example Author A  •  Not started", response[0].Derived.Subtitle)

	stored := storage.GetItem("ol:ol0000001w")
	require.NotNil(t, stored)
	storedJSON, err := json.Marshal(stored)
	require.NoError(t, err)
	require.NotContains(t, string(storedJSON), `"derived"`,
		"derived fields are response-only and must not be persisted")

	require.NoError(t, os.WriteFile(filepath.Join(baseDir, "watchlist_rules.json"), []byte(`{"rules":[
		{"id":"rule_only_deleted","name":"Only deleted","priority":8,"sort_rank":0,
		 "badge_text":"DELETED","subtitle_template":"Deleted",
		 "conditions":[{"field":"is_deleted","op":"equals","value":true}]}
	]}`), 0o644))
	response = (&app.WatchlistServer{}).ApiItems(storage.LoadItems())
	require.Len(t, response, 1)
	require.Nil(t, response[0].Derived, "no matching rule leaves the client local fallback in charge")
}
