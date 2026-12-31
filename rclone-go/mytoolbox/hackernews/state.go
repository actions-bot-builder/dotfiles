// Persists the rolling Hacker News story-count state with revisioned JSON.

package hackernews

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"maps"
	"os"
	"strconv"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/filelock"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

const (
	digestStateRevision uint64 = 5
	digestStateFilename        = "digest-state.json"
)

const (
	dataRevisionField  = "data_revision"
	lastDigestField    = "last_digest_at"
	storiesField       = "stories"
	digestHistoryField = "digest_history"
	storyTitleField    = "title"
	storyURLField      = "url"
	storyCountField    = "count"
	storyPointsField   = "points" // Legacy revision 1 field; dropped on rewrite.
	storySeenAtField   = "seen_at"
)

var errDigestStateReadOnly = errors.New("hackernews digest state is read-only")

// DigestState is the persisted rolling story-count window and last digest time.
type DigestState struct {
	LastDigestAt  time.Time
	Stories       map[int]Story
	DigestHistory map[int]time.Time
}

type digestStateDocument struct {
	top      map[string]json.RawMessage
	stories  map[string]map[string]json.RawMessage
	revision uint64
	readOnly error
}

func parseDigestStateRevision(raw json.RawMessage, present bool) (uint64, bool) {
	if !present {
		return 0, true
	}
	trimmed := strings.TrimSpace(string(raw))
	if trimmed == "" {
		return ^uint64(0), false
	}
	for _, r := range trimmed {
		if r < '0' || r > '9' {
			return ^uint64(0), false
		}
	}
	revision, err := strconv.ParseUint(trimmed, 10, 64)
	if err != nil {
		return ^uint64(0), false
	}
	return revision, true
}

func decodeStoryFields(raw json.RawMessage) (map[string]json.RawMessage, error) {
	trimmed := bytes.TrimSpace(raw)
	if len(trimmed) == 0 || trimmed[0] != '{' {
		return nil, errors.New("expected JSON object")
	}
	var fields map[string]json.RawMessage
	if err := json.Unmarshal(trimmed, &fields); err != nil {
		return nil, err
	}
	return fields, nil
}

func readDigestStateDocument(path string) (*digestStateDocument, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	var top map[string]json.RawMessage
	if err := json.Unmarshal(data, &top); err != nil {
		return nil, fmt.Errorf("decode hackernews digest state %s: %w", path, err)
	}
	if top == nil {
		return nil, fmt.Errorf("decode hackernews digest state %s: expected JSON object", path)
	}

	rawRevision, hasRevision := top[dataRevisionField]
	revision, validRevision := parseDigestStateRevision(rawRevision, hasRevision)
	doc := &digestStateDocument{
		top:      top,
		stories:  make(map[string]map[string]json.RawMessage),
		revision: revision,
	}
	switch {
	case !validRevision:
		doc.readOnly = fmt.Errorf("%w: invalid data_revision", errDigestStateReadOnly)
	case revision > digestStateRevision:
		doc.readOnly = fmt.Errorf("%w: data_revision %d is newer than supported %d", errDigestStateReadOnly, revision, digestStateRevision)
	}

	if rawLastDigest, ok := top[lastDigestField]; ok && !bytes.Equal(bytes.TrimSpace(rawLastDigest), []byte("null")) {
		var parsed time.Time
		if err := json.Unmarshal(rawLastDigest, &parsed); err != nil {
			return nil, fmt.Errorf("decode last_digest_at in %s: %w", path, err)
		}
	}

	if rawStories, ok := top[storiesField]; ok && !bytes.Equal(bytes.TrimSpace(rawStories), []byte("null")) {
		var entries map[string]json.RawMessage
		if err := json.Unmarshal(rawStories, &entries); err != nil {
			return nil, fmt.Errorf("decode stories in %s: %w", path, err)
		}
		for rawID, rawStory := range entries {
			id, err := strconv.Atoi(rawID)
			if err != nil || id <= 0 {
				return nil, fmt.Errorf("decode story id %q in %s: expected positive integer", rawID, path)
			}
			fields, err := decodeStoryFields(rawStory)
			if err != nil {
				return nil, fmt.Errorf("decode story %q in %s: %w", rawID, path, err)
			}
			if err := validateStoryFields(fields, path, rawID); err != nil {
				return nil, err
			}
			doc.stories[rawID] = fields
		}
	}
	if rawHistory, ok := top[digestHistoryField]; ok {
		if err := validateDigestHistory(rawHistory, path); err != nil {
			return nil, err
		}
	}
	return doc, nil
}

func validateDigestHistory(raw json.RawMessage, path string) error {
	trimmed := bytes.TrimSpace(raw)
	if bytes.Equal(trimmed, []byte("null")) {
		return nil
	}
	if len(trimmed) == 0 || trimmed[0] != '{' {
		return fmt.Errorf("decode digest_history in %s: expected JSON object", path)
	}
	var entries map[string]json.RawMessage
	if err := json.Unmarshal(trimmed, &entries); err != nil {
		return fmt.Errorf("decode digest_history in %s: %w", path, err)
	}
	for rawID, rawAt := range entries {
		id, err := strconv.Atoi(rawID)
		if err != nil || id <= 0 {
			return fmt.Errorf("decode digest history id %q in %s: expected positive integer", rawID, path)
		}
		var at time.Time
		if err := json.Unmarshal(rawAt, &at); err != nil {
			return fmt.Errorf("decode digest history %q in %s: %w", rawID, path, err)
		}
	}
	return nil
}

func validateStoryFields(fields map[string]json.RawMessage, path, rawID string) error {
	if raw, ok := fields[storyTitleField]; ok {
		var title string
		if err := json.Unmarshal(raw, &title); err != nil {
			return fmt.Errorf("decode story %q title in %s: %w", rawID, path, err)
		}
	}
	if raw, ok := fields[storyURLField]; ok {
		var storyURL string
		if err := json.Unmarshal(raw, &storyURL); err != nil {
			return fmt.Errorf("decode story %q url in %s: %w", rawID, path, err)
		}
	}
	if raw, ok := fields[storyCountField]; ok {
		var count int
		if err := json.Unmarshal(raw, &count); err != nil {
			return fmt.Errorf("decode story %q count in %s: %w", rawID, path, err)
		}
	}
	if raw, ok := fields[storyPointsField]; ok {
		var points int
		if err := json.Unmarshal(raw, &points); err != nil {
			return fmt.Errorf("decode story %q points in %s: %w", rawID, path, err)
		}
	}
	if raw, ok := fields[storySeenAtField]; ok && !bytes.Equal(bytes.TrimSpace(raw), []byte("null")) {
		var seenAt time.Time
		if err := json.Unmarshal(raw, &seenAt); err != nil {
			return fmt.Errorf("decode story %q seen_at in %s: %w", rawID, path, err)
		}
	}
	return nil
}

// loadDigestState reads the state file and reports whether an old revision
// needs to be rewritten. Unsupported or corrupt revisions load known fields
// read-only so callers never overwrite or downgrade them.
func loadDigestState(path string) (DigestState, bool, error) {
	state := DigestState{
		Stories:       make(map[int]Story),
		DigestHistory: make(map[int]time.Time),
	}
	if path == "" {
		return state, false, nil
	}
	doc, err := readDigestStateDocument(path)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return state, false, nil
		}
		return state, false, err
	}
	if rawLastDigest := doc.top[lastDigestField]; rawLastDigest != nil && !bytes.Equal(bytes.TrimSpace(rawLastDigest), []byte("null")) {
		var parsed time.Time
		if err := json.Unmarshal(rawLastDigest, &parsed); err != nil {
			return state, false, fmt.Errorf("decode last_digest_at in %s: %w", path, err)
		}
		state.LastDigestAt = parsed.UTC()
	}
	fallbackSeenAt := state.LastDigestAt
	if meta, statErr := os.Stat(path); statErr == nil {
		if modified := meta.ModTime().UTC(); !modified.IsZero() {
			fallbackSeenAt = modified
		}
	}
	for rawID, fields := range doc.stories {
		id, _ := strconv.Atoi(rawID)
		story := Story{ID: id}
		if raw, ok := fields[storyCountField]; ok {
			_ = json.Unmarshal(raw, &story.Count)
		}
		// Revision 4 rewrote story objects without seen_at, so older rows have
		// no timestamp. Use the last save time as the closest available age.
		if raw, ok := fields[storySeenAtField]; ok && !bytes.Equal(bytes.TrimSpace(raw), []byte("null")) {
			var seenAt time.Time
			if err := json.Unmarshal(raw, &seenAt); err != nil {
				return state, false, fmt.Errorf("decode story %q seen_at in %s: %w", rawID, path, err)
			}
			story.SeenAt = seenAt.UTC()
		}
		if story.SeenAt.IsZero() {
			story.SeenAt = fallbackSeenAt
		}
		// Legacy revision 1 tracked story points without occurrence counts.
		// Each retained story already appeared at least once, so migrate it to
		// one appearance.
		if story.Count == 0 && doc.revision < 2 {
			story.Count = 1
		}
		state.Stories[id] = story
	}
	if rawHistory := doc.top[digestHistoryField]; rawHistory != nil && !bytes.Equal(bytes.TrimSpace(rawHistory), []byte("null")) {
		var entries map[string]time.Time
		if err := json.Unmarshal(rawHistory, &entries); err != nil {
			return state, false, fmt.Errorf("decode digest_history in %s: %w", path, err)
		}
		for rawID, at := range entries {
			id, _ := strconv.Atoi(rawID)
			state.DigestHistory[id] = at.UTC()
		}
	}
	needsRewrite := doc.readOnly == nil && doc.revision < digestStateRevision
	if doc.readOnly != nil {
		return state, false, doc.readOnly
	}
	return state, needsRewrite, nil
}

// saveDigestState writes the current revision atomically while preserving
// unknown top-level keys and unknown fields inside retained story objects. Only
// the story ID (map key), count, and seen_at are stored; links and other story
// metadata are dropped from known fields.
func saveDigestState(path string, state DigestState) error {
	if path == "" {
		return nil
	}
	release, err := filelock.LockPaths(path + ".lock")
	if err != nil {
		return fmt.Errorf("lock hackernews digest state: %w", err)
	}
	defer release()

	doc, err := readDigestStateDocument(path)
	if err != nil {
		if !errors.Is(err, os.ErrNotExist) {
			return err
		}
		doc = &digestStateDocument{
			top:     make(map[string]json.RawMessage),
			stories: make(map[string]map[string]json.RawMessage),
		}
	}
	if doc.readOnly != nil {
		return doc.readOnly
	}

	newStories := make(map[string]json.RawMessage, len(state.Stories))
	for id, story := range state.Stories {
		if id <= 0 {
			continue
		}
		key := strconv.Itoa(id)
		fields := maps.Clone(doc.stories[key])
		if fields == nil {
			fields = make(map[string]json.RawMessage)
		}
		// Keep seen_at so restarting does not reset the 24-hour window and make
		// stale stories immortal. Remove legacy metadata/links while preserving
		// unknown fields for forward compatibility.
		delete(fields, storyPointsField)
		delete(fields, storyTitleField)
		delete(fields, storyURLField)
		count, err := json.Marshal(story.Count)
		if err != nil {
			return fmt.Errorf("marshal story %d count: %w", id, err)
		}
		fields[storyCountField] = count
		if story.SeenAt.IsZero() {
			delete(fields, storySeenAtField)
		} else {
			seenAt, err := json.Marshal(story.SeenAt.UTC())
			if err != nil {
				return fmt.Errorf("marshal story %d seen_at: %w", id, err)
			}
			fields[storySeenAtField] = seenAt
		}
		encoded, err := json.Marshal(fields)
		if err != nil {
			return fmt.Errorf("marshal story %d: %w", id, err)
		}
		newStories[key] = encoded
	}

	top := maps.Clone(doc.top)
	if top == nil {
		top = make(map[string]json.RawMessage)
	}
	revision, err := json.Marshal(digestStateRevision)
	if err != nil {
		return err
	}
	top[dataRevisionField] = revision
	if state.LastDigestAt.IsZero() {
		delete(top, lastDigestField)
	} else {
		lastDigest, err := json.Marshal(state.LastDigestAt.UTC())
		if err != nil {
			return fmt.Errorf("marshal last_digest_at: %w", err)
		}
		top[lastDigestField] = lastDigest
	}
	encodedStories, err := json.Marshal(newStories)
	if err != nil {
		return fmt.Errorf("marshal stories: %w", err)
	}
	top[storiesField] = encodedStories
	historyEntries := make(map[string]time.Time, len(state.DigestHistory))
	for id, at := range state.DigestHistory {
		if id <= 0 || at.IsZero() {
			continue
		}
		historyEntries[strconv.Itoa(id)] = at.UTC()
	}
	encodedHistory, err := json.Marshal(historyEntries)
	if err != nil {
		return fmt.Errorf("marshal digest_history: %w", err)
	}
	top[digestHistoryField] = encodedHistory
	return omnitray.WriteJSONFile(path, top, 0o600)
}
