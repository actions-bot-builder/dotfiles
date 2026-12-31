package hackernews

import (
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"reflect"
	"testing"
	"time"
)

func assertDigestStateEqual(t *testing.T, got, want DigestState) {
	t.Helper()
	if !got.LastDigestAt.Equal(want.LastDigestAt) {
		t.Fatalf("LastDigestAt = %v, want %v", got.LastDigestAt, want.LastDigestAt)
	}
	if len(got.Stories) != len(want.Stories) {
		t.Fatalf("stories count = %d, want %d", len(got.Stories), len(want.Stories))
	}
	for id, wantStory := range want.Stories {
		gotStory, ok := got.Stories[id]
		if !ok {
			t.Fatalf("missing story %d", id)
		}
		if gotStory.ID != wantStory.ID || gotStory.Count != wantStory.Count ||
			!gotStory.SeenAt.Equal(wantStory.SeenAt) {
			t.Fatalf("story %d = %+v, want %+v", id, gotStory, wantStory)
		}
	}
	if len(got.DigestHistory) != len(want.DigestHistory) {
		t.Fatalf("digest history count = %d, want %d", len(got.DigestHistory), len(want.DigestHistory))
	}
	for id, wantAt := range want.DigestHistory {
		gotAt, ok := got.DigestHistory[id]
		if !ok || !gotAt.Equal(wantAt) {
			t.Fatalf("digest history %d = %v, want %v", id, gotAt, wantAt)
		}
	}
}

func TestDigestStateRoundTripAndIdempotentSave(t *testing.T) {
	path := filepath.Join(t.TempDir(), "hackernews", "digest-state.json")
	now := time.Date(2026, 12, 28, 13, 0, 0, 0, time.UTC)
	want := DigestState{
		LastDigestAt: time.Date(2026, 12, 27, 14, 0, 0, 0, time.UTC),
		Stories: map[int]Story{
			42: {ID: 42, Title: "Not persisted", URL: "https://example.com/first", Count: 7, SeenAt: now},
			7:  {ID: 7, Count: 2, SeenAt: now.Add(-time.Hour)},
		},
		DigestHistory: map[int]time.Time{
			42: now.Add(-24 * time.Hour),
			9:  now.Add(-2 * time.Hour),
		},
	}
	if err := saveDigestState(path, want); err != nil {
		t.Fatalf("saveDigestState() error = %v", err)
	}
	got, needsRewrite, err := loadDigestState(path)
	if err != nil {
		t.Fatalf("loadDigestState() error = %v", err)
	}
	if needsRewrite {
		t.Fatal("current revision must not request a rewrite")
	}
	wantLoaded := DigestState{
		LastDigestAt: want.LastDigestAt,
		Stories: map[int]Story{
			42: {ID: 42, Count: 7, SeenAt: now},
			7:  {ID: 7, Count: 2, SeenAt: now.Add(-time.Hour)},
		},
		DigestHistory: want.DigestHistory,
	}
	assertDigestStateEqual(t, got, wantLoaded)
	if got.Stories[42].Title != "" || got.Stories[42].URL != "" {
		t.Fatalf("loaded story retained local metadata: %+v", got.Stories[42])
	}
	if link := got.Stories[42].LinkURL(); link != "https://news.ycombinator.com/item?id=42" {
		t.Fatalf("story 42 link URL = %q, want comments link", link)
	}
	if link := got.Stories[7].LinkURL(); link != "https://news.ycombinator.com/item?id=7" {
		t.Fatalf("story 7 link URL = %q, want comments link", link)
	}

	first, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	var document map[string]json.RawMessage
	if err := json.Unmarshal(first, &document); err != nil {
		t.Fatal(err)
	}
	if string(document[dataRevisionField]) != "5" {
		t.Fatalf("data_revision = %s, want 5", document[dataRevisionField])
	}
	var historyDocument map[string]time.Time
	if err := json.Unmarshal(document[digestHistoryField], &historyDocument); err != nil {
		t.Fatal(err)
	}
	if !historyDocument["42"].Equal(now.Add(-24*time.Hour)) || !historyDocument["9"].Equal(now.Add(-2*time.Hour)) {
		t.Fatalf("digest_history = %#v", historyDocument)
	}
	var storiesDocument struct {
		Stories map[string]map[string]any `json:"stories"`
	}
	if err := json.Unmarshal(first, &storiesDocument); err != nil {
		t.Fatal(err)
	}
	if storiesDocument.Stories["42"]["count"] != float64(7) {
		t.Fatalf("story 42 count = %#v, want 7", storiesDocument.Stories["42"]["count"])
	}
	if storiesDocument.Stories["7"]["count"] != float64(2) {
		t.Fatalf("story 7 count = %#v, want 2", storiesDocument.Stories["7"]["count"])
	}
	for _, forbidden := range []string{storyTitleField, storyURLField, storyPointsField} {
		if _, ok := storiesDocument.Stories["42"][forbidden]; ok {
			t.Fatalf("story 42 unexpectedly stored %q", forbidden)
		}
	}
	seenAt, ok := storiesDocument.Stories["42"][storySeenAtField].(string)
	if !ok {
		t.Fatalf("story 42 seen_at = %#v, want timestamp", storiesDocument.Stories["42"][storySeenAtField])
	}
	parsedSeenAt, err := time.Parse(time.RFC3339Nano, seenAt)
	if err != nil || !parsedSeenAt.Equal(now) {
		t.Fatalf("story 42 seen_at = %q, want %v", seenAt, now)
	}
	if err := saveDigestState(path, got); err != nil {
		t.Fatal(err)
	}
	second, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	if string(first) != string(second) {
		t.Fatalf("save is not idempotent:\nfirst:  %s\nsecond: %s", first, second)
	}
}

func TestDigestStateMigratesLegacyRevisions(t *testing.T) {
	cases := []struct {
		name         string
		revisionLine string
		wantCount    int
	}{
		{name: "unversioned", revisionLine: "", wantCount: 1},
		{name: "revision-zero", revisionLine: `"data_revision": 0,` + "\n", wantCount: 1},
		{name: "revision-one", revisionLine: `"data_revision": 1,` + "\n", wantCount: 1},
		{name: "revision-two", revisionLine: `"data_revision": 2,` + "\n", wantCount: 0},
		{name: "revision-three", revisionLine: `"data_revision": 3,` + "\n", wantCount: 0},
		{name: "revision-four", revisionLine: `"data_revision": 4,` + "\n", wantCount: 0},
	}
	legacySeenAt := time.Date(2026, 12, 27, 13, 0, 0, 0, time.UTC)
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			path := filepath.Join(t.TempDir(), "digest-state.json")
			original := "{\n" + tc.revisionLine + `  "last_digest_at": "2026-12-27T14:00:00Z",
  "future_top_level": {"keep": true},
  "stories": {
    "42": {
      "title": "Legacy story",
      "url": "https://example.com/legacy",
      "points": 123,
      "seen_at": "2026-12-27T13:00:00Z",
      "future_story_field": {"nested": [1, 2, 3]}
    }
  }
}`
			if err := os.WriteFile(path, []byte(original), 0o600); err != nil {
				t.Fatal(err)
			}
			state, needsRewrite, err := loadDigestState(path)
			if err != nil {
				t.Fatalf("loadDigestState() error = %v", err)
			}
			if !needsRewrite {
				t.Fatal("legacy revision must request a rewrite to stamp the current revision")
			}
			if len(state.Stories) != 1 || state.Stories[42].Count != tc.wantCount {
				t.Fatalf("loaded stories = %+v", state.Stories)
			}
			if state.Stories[42].Title != "" || state.Stories[42].URL != "" ||
				!state.Stories[42].SeenAt.Equal(legacySeenAt) {
				t.Fatalf("legacy story metadata was loaded incorrectly: %+v", state.Stories[42])
			}
			if len(state.DigestHistory) != 0 {
				t.Fatalf("legacy digest history = %+v, want empty", state.DigestHistory)
			}
			if err := saveDigestState(path, state); err != nil {
				t.Fatal(err)
			}
			var document map[string]json.RawMessage
			data, err := os.ReadFile(path)
			if err != nil {
				t.Fatal(err)
			}
			if err := json.Unmarshal(data, &document); err != nil {
				t.Fatal(err)
			}
			if string(document[dataRevisionField]) != "5" {
				t.Fatalf("data_revision = %s, want 5", document[dataRevisionField])
			}
			var migrated map[string]any
			if err := json.Unmarshal(data, &migrated); err != nil {
				t.Fatal(err)
			}
			if !reflect.DeepEqual(migrated["future_top_level"], map[string]any{"keep": true}) {
				t.Fatalf("future_top_level = %#v, want preserved value", migrated["future_top_level"])
			}
			var stories map[string]map[string]any
			if err := json.Unmarshal(document[storiesField], &stories); err != nil {
				t.Fatal(err)
			}
			for _, stripped := range []string{storyTitleField, storyURLField, storyPointsField} {
				if _, ok := stories["42"][stripped]; ok {
					t.Fatalf("migrated story kept legacy field %q", stripped)
				}
			}
			if stories["42"]["count"] != float64(tc.wantCount) {
				t.Fatalf("migrated count = %#v, want %d", stories["42"]["count"], tc.wantCount)
			}
			if stories["42"][storySeenAtField] != legacySeenAt.Format(time.RFC3339) {
				t.Fatalf("migrated seen_at = %#v, want %s", stories["42"][storySeenAtField], legacySeenAt.Format(time.RFC3339))
			}
			if !reflect.DeepEqual(stories["42"]["future_story_field"],
				map[string]any{"nested": []any{float64(1), float64(2), float64(3)}}) {
				t.Fatalf("future_story_field = %#v, want preserved value", stories["42"]["future_story_field"])
			}
			reloaded, needsRewrite, err := loadDigestState(path)
			if err != nil {
				t.Fatal(err)
			}
			if needsRewrite {
				t.Fatal("migrated state must not request another rewrite")
			}
			assertDigestStateEqual(t, reloaded, state)
		})
	}
}

func TestDigestStateMigratesRevision4MissingSeenAtFromFileModTime(t *testing.T) {
	path := filepath.Join(t.TempDir(), "digest-state.json")
	legacyModified := time.Date(2026, 12, 27, 12, 30, 0, 0, time.UTC)
	original := `{
  "data_revision": 4,
  "last_digest_at": "2026-12-27T08:00:00Z",
  "stories": {
    "42": {"count": 3, "future_story_field": true}
  }
}`
	if err := os.WriteFile(path, []byte(original), 0o600); err != nil {
		t.Fatal(err)
	}
	if err := os.Chtimes(path, legacyModified, legacyModified); err != nil {
		t.Fatal(err)
	}
	state, needsRewrite, err := loadDigestState(path)
	if err != nil {
		t.Fatal(err)
	}
	if !needsRewrite {
		t.Fatal("revision 4 state must migrate to the current revision")
	}
	if state.Stories[42].Count != 3 || !state.Stories[42].SeenAt.Equal(legacyModified) {
		t.Fatalf("migrated story = %+v, want count 3 and seen_at %v", state.Stories[42], legacyModified)
	}
	if err := saveDigestState(path, state); err != nil {
		t.Fatal(err)
	}
	var document struct {
		Revision json.RawMessage           `json:"data_revision"`
		Stories  map[string]map[string]any `json:"stories"`
	}
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	if err := json.Unmarshal(data, &document); err != nil {
		t.Fatal(err)
	}
	if string(document.Revision) != "5" {
		t.Fatalf("data_revision = %s, want 5", document.Revision)
	}
	if document.Stories["42"][storySeenAtField] != legacyModified.Format(time.RFC3339) {
		t.Fatalf("saved seen_at = %#v, want %s", document.Stories["42"][storySeenAtField], legacyModified.Format(time.RFC3339))
	}
	if saved, ok := document.Stories["42"]["future_story_field"].(bool); !ok || !saved {
		t.Fatalf("future_story_field = %#v, want preserved true", document.Stories["42"]["future_story_field"])
	}
	reloaded, needsRewrite, err := loadDigestState(path)
	if err != nil {
		t.Fatal(err)
	}
	if needsRewrite {
		t.Fatal("migrated revision 4 state must not request another rewrite")
	}
	assertDigestStateEqual(t, reloaded, state)
}

func TestDigestStatePreservesUnknownKeysAndStripsLegacyMetadata(t *testing.T) {
	path := filepath.Join(t.TempDir(), "digest-state.json")
	original := `{
  "data_revision": 5,
  "future_top_level": {"keep": true},
  "last_digest_at": "2026-12-27T14:00:00Z",
  "stories": {
    "42": {
      "title": "Old title",
      "url": "https://example.com/old",
      "count": 1,
      "seen_at": "2026-12-27T13:00:00Z",
      "future_story_field": {"nested": [1, 2, 3]}
    }
  }
}`
	if err := os.WriteFile(path, []byte(original), 0o600); err != nil {
		t.Fatal(err)
	}
	state, needsRewrite, err := loadDigestState(path)
	if err != nil || needsRewrite {
		t.Fatalf("loadDigestState() = (%+v, %v, %v)", state, needsRewrite, err)
	}
	if !state.Stories[42].SeenAt.Equal(time.Date(2026, 12, 27, 13, 0, 0, 0, time.UTC)) {
		t.Fatalf("loaded story seen_at = %v", state.Stories[42].SeenAt)
	}
	story := state.Stories[42]
	story.Count = 4
	state.Stories[42] = story
	state.Stories[43] = Story{
		ID:     43,
		Count:  2,
		SeenAt: time.Date(2026, 12, 28, 13, 0, 0, 0, time.UTC),
	}
	if err := saveDigestState(path, state); err != nil {
		t.Fatal(err)
	}

	var got map[string]any
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	if err := json.Unmarshal(data, &got); err != nil {
		t.Fatal(err)
	}
	wantTop := map[string]any{"keep": true}
	if !reflect.DeepEqual(got["future_top_level"], wantTop) {
		t.Fatalf("future_top_level = %#v, want %#v", got["future_top_level"], wantTop)
	}
	stories, ok := got["stories"].(map[string]any)
	if !ok {
		t.Fatalf("stories = %#v", got["stories"])
	}
	storyJSON, ok := stories["42"].(map[string]any)
	if !ok {
		t.Fatalf("story 42 = %#v", stories["42"])
	}
	wantNested := map[string]any{"nested": []any{float64(1), float64(2), float64(3)}}
	if !reflect.DeepEqual(storyJSON["future_story_field"], wantNested) {
		t.Fatalf("future_story_field = %#v, want %#v", storyJSON["future_story_field"], wantNested)
	}
	if storyJSON["count"] != float64(4) {
		t.Fatalf("updated story count = %#v, want 4", storyJSON["count"])
	}
	for _, stripped := range []string{storyTitleField, storyURLField} {
		if _, ok := storyJSON[stripped]; ok {
			t.Fatalf("saved story 42 kept legacy field %q", stripped)
		}
	}
	if storyJSON[storySeenAtField] != "2026-12-27T13:00:00Z" {
		t.Fatalf("saved story 42 seen_at = %#v, want 2026-12-27T13:00:00Z", storyJSON[storySeenAtField])
	}
	story43, ok := stories["43"].(map[string]any)
	if !ok {
		t.Fatalf("story 43 = %#v", stories["43"])
	}
	if len(story43) != 2 || story43["count"] != float64(2) || story43[storySeenAtField] != "2026-12-28T13:00:00Z" {
		t.Fatalf("story 43 = %#v, want count 2 and seen_at 2026-12-28T13:00:00Z", story43)
	}
}

func TestDigestStateRefusesHigherAndCorruptRevisions(t *testing.T) {
	cases := []struct {
		name     string
		revision string
	}{
		{name: "newer-revision", revision: `"data_revision": 6,`},
		{name: "negative", revision: `"data_revision": -1,`},
		{name: "fractional", revision: `"data_revision": 1.5,`},
		{name: "boolean", revision: `"data_revision": true,`},
		{name: "string", revision: `"data_revision": "2",`},
		{name: "null", revision: `"data_revision": null,`},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			path := filepath.Join(t.TempDir(), "digest-state.json")
			original := []byte("{" + tc.revision + `
  "last_digest_at": "2026-12-27T14:00:00Z",
  "stories": {
    "42": {"title": "Existing", "count": 10, "seen_at": "2026-12-27T13:00:00Z"}
  }
}`)
			if err := os.WriteFile(path, original, 0o600); err != nil {
				t.Fatal(err)
			}
			state, needsRewrite, err := loadDigestState(path)
			if !errors.Is(err, errDigestStateReadOnly) {
				t.Fatalf("loadDigestState() error = %v, want read-only error", err)
			}
			if needsRewrite {
				t.Fatal("unsupported revision must not request a rewrite")
			}
			if state.Stories[42].Count != 10 {
				t.Fatalf("known fields were not loaded safely: %+v", state.Stories[42])
			}
			saveErr := saveDigestState(path, DigestState{
				LastDigestAt: time.Now().UTC(),
				Stories:      map[int]Story{43: {ID: 43, Count: 1, SeenAt: time.Now().UTC()}},
			})
			if !errors.Is(saveErr, errDigestStateReadOnly) {
				t.Fatalf("saveDigestState() error = %v, want read-only error", saveErr)
			}
			after, err := os.ReadFile(path)
			if err != nil {
				t.Fatal(err)
			}
			if string(after) != string(original) {
				t.Fatalf("file was modified:\ngot:  %s\nwant: %s", after, original)
			}
		})
	}
}

func TestDigestStatePreservesMalformedJSONOnWrite(t *testing.T) {
	cases := []struct {
		name     string
		original string
	}{
		{name: "malformed-json", original: `{"data_revision": 2, "stories": {`},
		{name: "non-object-root", original: `[]`},
		{name: "invalid-story-shape", original: `{"data_revision": 2, "stories": {"42": "bad"}}`},
		{name: "invalid-story-id", original: `{"data_revision": 2, "stories": {"abc": {"title": "x"}}}`},
		{name: "invalid-last-digest", original: `{"data_revision": 2, "last_digest_at": "not-a-date"}`},
		{name: "invalid-story-count", original: `{"data_revision": 4, "stories": {"42": {"count": "many"}}}`},
		{name: "invalid-story-points", original: `{"data_revision": 1, "stories": {"42": {"points": "lots"}}}`},
		{name: "invalid-story-url", original: `{"data_revision": 3, "stories": {"42": {"url": 123}}}`},
		{name: "invalid-story-seen-at", original: `{"data_revision": 4, "stories": {"42": {"count": 1, "seen_at": "not-a-date"}}}`},
		{name: "invalid-digest-history-shape", original: `{"data_revision": 4, "digest_history": []}`},
		{name: "invalid-digest-history-id", original: `{"data_revision": 4, "digest_history": {"abc": "2026-12-27T13:00:00Z"}}`},
		{name: "invalid-digest-history-time", original: `{"data_revision": 4, "digest_history": {"42": "not-a-date"}}`},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			path := filepath.Join(t.TempDir(), "digest-state.json")
			original := []byte(tc.original)
			if err := os.WriteFile(path, original, 0o600); err != nil {
				t.Fatal(err)
			}
			if _, _, err := loadDigestState(path); err == nil {
				t.Fatal("expected load error for malformed state")
			}
			if err := saveDigestState(path, DigestState{
				LastDigestAt: time.Now().UTC(),
				Stories:      map[int]Story{42: {ID: 42, Count: 1, SeenAt: time.Now().UTC()}},
			}); err == nil {
				t.Fatal("expected save to refuse overwriting malformed state")
			}
			after, err := os.ReadFile(path)
			if err != nil {
				t.Fatal(err)
			}
			if string(after) != string(original) {
				t.Fatalf("malformed file was modified:\ngot:  %s\nwant: %s", after, original)
			}
		})
	}
}
