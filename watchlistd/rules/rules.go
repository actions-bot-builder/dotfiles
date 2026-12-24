// Daemon-owned rule and badge evaluation.
//
// The rules and reading wording files are edited by the UI but evaluated here
// so every client sees the same badges and ordering. Files are read once and
// reused until their stat stamp changes; evaluation itself walks the rules per
// item and adds no request, timer, or resident per-item state.

package rules

import (
	"encoding/json/v2"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"sync"
	"time"
	"unicode/utf8"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

type ruleCondition struct {
	Field string `json:"field"`
	Op    string `json:"op"`
	Value any    `json:"value"`
}

type watchlistRule struct {
	ID               string          `json:"id"`
	Name             string          `json:"name"`
	Priority         *int            `json:"priority"`
	SortRank         *int            `json:"sort_rank"`
	BadgeText        string          `json:"badge_text"`
	BadgeColor       string          `json:"badge_color"`
	StripeColor      string          `json:"stripe_color"`
	SubtitleTemplate string          `json:"subtitle_template"`
	Conditions       []ruleCondition `json:"conditions"`
}

type rulesFile struct {
	Rules []watchlistRule `json:"rules"`
}

type wordingMapping struct {
	From string `json:"from"`
	To   string `json:"to"`
}

type wordingFile struct {
	Reading []wordingMapping `json:"reading"`
}

type RuleSnapshot struct {
	Rules   []watchlistRule
	wording []wordingMapping
}

type rulesCacheState struct {
	rulesPath    string
	rulesModTime time.Time
	rulesSize    int64
	rules        []watchlistRule

	wordingPath    string
	wordingModTime time.Time
	wordingSize    int64
	wording        []wordingMapping
}

var (
	rulesCacheMu    sync.Mutex
	rulesCache      rulesCacheState
	defaultRules    = buildDefaultRules()
	defaultWording  = defaultReadingMappings()
	placeholderExpr = regexp.MustCompile(`\{([A-Za-z_][A-Za-z0-9_]*)\}`)
	seasonPatterns  = []*regexp.Regexp{
		regexp.MustCompile(`(?i)s(\d{1,3})[\s._-]*(?:e|ep)?\s*(\d{1,4})`),
		regexp.MustCompile(`(?i)season[\s._-]*(\d{1,3})[\s._-]*(?:-|\.|_)?[\s._-]*(\d{1,4})`),
	}
)

func buildDefaultRules() []watchlistRule {
	return []watchlistRule{
		{
			ID: "rule_trash", Name: "Soft-deleted / Trash", Priority: new(100),
			Conditions:       []ruleCondition{{Field: "is_deleted", Op: "equals", Value: true}},
			BadgeText:        "TRASH",
			SubtitleTemplate: "Soft-deleted",
		},
		{
			ID: "rule_ignored", Name: "Ignored", Priority: new(90),
			Conditions:       []ruleCondition{{Field: "is_ignored", Op: "equals", Value: true}},
			BadgeText:        "IGNORED",
			SubtitleTemplate: "Ignored",
		},
		{
			ID: "rule_playing_game", Name: "Actively Playing Game", Priority: new(0),
			Conditions: []ruleCondition{
				{Field: "type", Op: "equals", Value: "game"},
				{Field: "is_in_progress", Op: "equals", Value: true},
				{Field: "is_backlog", Op: "equals", Value: false},
			},
			BadgeText:        "PLAYING",
			SubtitleTemplate: "Currently playing",
		},
		{
			ID: "rule_reading", Name: "Actively Reading", Priority: new(0),
			Conditions: []ruleCondition{
				{Field: "is_in_progress", Op: "equals", Value: true},
				{Field: "is_reading", Op: "equals", Value: true},
				{Field: "is_backlog", Op: "equals", Value: false},
			},
			BadgeText:        "READING",
			SubtitleTemplate: "{unit_name} {progress} of {total_units}",
		},
		{
			ID: "rule_tracked_season", Name: "Tracked Season Aired", Priority: new(0),
			Conditions: []ruleCondition{
				{Field: "has_tracked_season_aired", Op: "equals", Value: true},
				{Field: "is_backlog", Op: "equals", Value: false},
			},
			BadgeText:        "NEW SEASON",
			SubtitleTemplate: "Season {premiere_season} aired  •  Tracked",
		},
		{
			ID: "rule_new_season", Name: "New Season Ready", Priority: new(0),
			Conditions: []ruleCondition{
				{Field: "type", Op: "equals", Value: "tv"},
				{Field: "is_backlog", Op: "equals", Value: false},
				{Field: "watched_seasons", Op: "greater_than", Value: 0},
				{Field: "seasons_behind", Op: "equals", Value: 1},
				{Field: "season_aired_after_mark", Op: "equals", Value: true},
			},
			BadgeText:        "NEW SEASON",
			SubtitleTemplate: "Watched S{watched}  •  S{latest} Aired",
		},
		{
			ID: "rule_new_season_after_break", Name: "New Season After a Long Break", Priority: new(0),
			Conditions: []ruleCondition{
				{Field: "type", Op: "equals", Value: "tv"},
				{Field: "is_backlog", Op: "equals", Value: false},
				{Field: "watched_seasons", Op: "greater_than", Value: 0},
				{Field: "seasons_behind", Op: "greater_equals", Value: 1},
				{Field: "season_aired_after_mark", Op: "equals", Value: true},
				{Field: "days_since_mark", Op: "greater_than", Value: 180},
			},
			BadgeText:        "NEW SEASON",
			SubtitleTemplate: "Watched S{watched}  •  S{latest} Aired",
		},
		{
			ID: "rule_upcoming_release", Name: "Upcoming Release", Priority: new(1),
			Conditions: []ruleCondition{
				{Field: "has_upcoming_release", Op: "equals", Value: true},
				{Field: "is_backlog", Op: "equals", Value: false},
			},
			BadgeText:        "Release: {next_release}",
			SubtitleTemplate: "Awaiting release",
		},
		{
			ID: "rule_backlog", Name: "Backlog Queue", Priority: new(2),
			Conditions: []ruleCondition{
				{Field: "is_backlog", Op: "equals", Value: true},
				{Field: "is_completed", Op: "equals", Value: false},
			},
			BadgeText:        "BACKLOG",
			SubtitleTemplate: "Backlog",
		},
		{
			ID: "rule_pending_movie", Name: "Pending Movies", Priority: new(3),
			Conditions: []ruleCondition{
				{Field: "type", Op: "equals", Value: "movie"},
				{Field: "is_completed", Op: "equals", Value: false},
			},
			BadgeText:        "MOVIE",
			SubtitleTemplate: "Pending Movie",
		},
		{
			ID: "rule_unwatched_series", Name: "Unwatched TV Series", Priority: new(3),
			Conditions: []ruleCondition{
				{Field: "type", Op: "equals", Value: "tv"},
				{Field: "is_completed", Op: "equals", Value: false},
			},
			BadgeText:        "",
			SubtitleTemplate: "Not started  •  S{latest} Aired",
		},
		{
			ID: "rule_unstarted_reading", Name: "Unstarted Reading", Priority: new(3),
			Conditions: []ruleCondition{
				{Field: "type", Op: "equals", Value: "book"},
				{Field: "is_completed", Op: "equals", Value: false},
			},
			BadgeText:        "",
			SubtitleTemplate: "{creator}  •  Not started",
		},
		{
			ID: "rule_unstarted_manga", Name: "Unstarted Manga / Light Novel", Priority: new(3),
			Conditions: []ruleCondition{
				{Field: "type", Op: "equals", Value: "manga"},
				{Field: "is_completed", Op: "equals", Value: false},
			},
			BadgeText:        "",
			SubtitleTemplate: "{creator}  •  Not started",
		},
		{
			ID: "rule_unstarted_novel", Name: "Unstarted Light Novel", Priority: new(3),
			Conditions: []ruleCondition{
				{Field: "type", Op: "equals", Value: "novel"},
				{Field: "is_completed", Op: "equals", Value: false},
			},
			BadgeText:        "",
			SubtitleTemplate: "{creator}  •  Not started",
		},
		{
			ID: "rule_unplayed_game", Name: "Unplayed Game", Priority: new(3),
			Conditions: []ruleCondition{
				{Field: "type", Op: "equals", Value: "game"},
				{Field: "is_completed", Op: "equals", Value: false},
			},
			BadgeText:        "GAME",
			SubtitleTemplate: "{creator}  •  Not played",
		},
		{
			ID: "rule_completed", Name: "Completed / Finished", Priority: new(4),
			Conditions:       []ruleCondition{{Field: "is_completed", Op: "equals", Value: true}},
			BadgeText:        "COMPLETED",
			SubtitleTemplate: "Finished",
		},
	}
}

func defaultReadingMappings() []wordingMapping {
	return []wordingMapping{
		{From: "Watched S{watched}", To: "Read {watched} pages"},
		{From: "S{latest} Aired", To: "{latest} pages total"},
		{From: "Latest S{latest}", To: "{latest} pages total"},
		{From: "WATCHING", To: "READING"},
		{From: "REWATCH", To: "REREAD"},
		{From: "Watching", To: "Reading"},
	}
}

// loadRuleSnapshot returns the current rules and wording, reloading either file
// only when its path, modification time, or size changed. A missing or invalid
// file falls back to the same defaults the UI starts with.
func LoadRuleSnapshot(baseDir string) RuleSnapshot {
	rulesPath := filepath.Join(baseDir, "watchlist_rules.json")
	wordingPath := filepath.Join(baseDir, "watchlist_wording.json")
	rulesInfo, rulesErr := os.Stat(rulesPath)
	wordingInfo, wordingErr := os.Stat(wordingPath)
	if rulesErr != nil {
		rulesInfo = nil
	}
	if wordingErr != nil {
		wordingInfo = nil
	}

	rulesCacheMu.Lock()
	defer rulesCacheMu.Unlock()

	rulesMod := time.Time{}
	rulesSize := int64(0)
	if rulesInfo != nil {
		rulesMod = rulesInfo.ModTime()
		rulesSize = rulesInfo.Size()
	}
	if rulesCache.rulesPath != rulesPath || !rulesCache.rulesModTime.Equal(rulesMod) ||
		rulesCache.rulesSize != rulesSize {
		rulesCache.rules = loadRulesFile(rulesPath)
		rulesCache.rulesPath = rulesPath
		rulesCache.rulesModTime = rulesMod
		rulesCache.rulesSize = rulesSize
	}

	wordingMod := time.Time{}
	wordingSize := int64(0)
	if wordingInfo != nil {
		wordingMod = wordingInfo.ModTime()
		wordingSize = wordingInfo.Size()
	}
	if rulesCache.wordingPath != wordingPath || !rulesCache.wordingModTime.Equal(wordingMod) ||
		rulesCache.wordingSize != wordingSize {
		rulesCache.wording = loadWordingFile(wordingPath)
		rulesCache.wordingPath = wordingPath
		rulesCache.wordingModTime = wordingMod
		rulesCache.wordingSize = wordingSize
	}

	return RuleSnapshot{Rules: rulesCache.rules, wording: rulesCache.wording}
}

func loadRulesFile(path string) []watchlistRule {
	data, err := os.ReadFile(path)
	if err != nil {
		return defaultRules
	}
	var parsed rulesFile
	if err := json.Unmarshal(data, &parsed); err != nil || len(parsed.Rules) == 0 {
		return defaultRules
	}
	loaded := make([]watchlistRule, 0, len(parsed.Rules))
	for index, rule := range parsed.Rules {
		if rule.Priority == nil {
			rule.Priority = new(4)
		}
		if rule.SortRank == nil {
			rule.SortRank = new(0)
		}
		if ruleValidationProblem(rule, index == len(parsed.Rules)-1) != "" {
			continue
		}
		loaded = append(loaded, rule)
	}
	if len(loaded) == 0 {
		return defaultRules
	}
	return loaded
}

func loadWordingFile(path string) []wordingMapping {
	data, err := os.ReadFile(path)
	if err != nil {
		return defaultWording
	}
	var parsed wordingFile
	if err := json.Unmarshal(data, &parsed); err != nil {
		return defaultWording
	}
	if parsed.Reading == nil {
		return defaultWording
	}
	mappings := make([]wordingMapping, 0, len(parsed.Reading))
	for _, mapping := range parsed.Reading {
		if mapping.From == "" {
			continue
		}
		mappings = append(mappings, mapping)
	}
	return mappings
}

var ruleFieldTypes = map[string]string{
	"type": "text", "is_movie": "bool", "is_backlog": "bool", "is_watched": "bool",
	"is_ignored": "bool", "is_deleted": "bool", "is_reading": "bool",
	"is_in_progress": "bool", "has_local_media": "bool", "has_playback_history": "bool",
	"has_upcoming_release": "bool", "is_completed": "bool", "has_upcoming_premiere": "bool",
	"premiere_has_started": "bool", "track_next_season": "bool",
	"has_tracked_season_aired": "bool", "season_aired_after_mark": "bool",
	"is_watching_latest_season": "bool", "watched_seasons": "int", "latest_seasons": "int",
	"seasons_behind": "int", "days_since_played": "int", "days_since_mark": "int",
	"days_until_next_release": "int", "progress": "int", "total_units": "int",
	"status": "text", "tags": "tags",
}

var ruleOperators = map[string]string{
	"==": "equals", "!=": "not_equals", ">": "greater_than", ">=": "greater_equals",
	"<": "less_than", "<=": "less_equals", "contains": "contains",
	"not_contains": "not_contains", "equals": "equals", "not_equals": "not_equals",
	"greater_than": "greater_than", "greater_equals": "greater_equals",
	"less_than": "less_than", "less_equals": "less_equals",
}

var placeholderTokens = map[string]bool{
	"{title}": true, "{imdb_id}": true, "{type}": true, "{creator}": true,
	"{watched}": true, "{latest}": true, "{progress}": true, "{total_units}": true,
	"{unit_name}": true, "{next_air}": true, "{next_release}": true,
	"{last_air}": true, "{premiere_season}": true, "{last_played}": true,
	"{status}": true, "{notes}": true, "{synopsis}": true,
}

func operatorCanApply(fieldType, operator string) bool {
	switch fieldType {
	case "bool":
		return operator == "equals" || operator == "not_equals"
	case "int":
		return operator != "contains" && operator != "not_contains"
	case "text", "tags":
		return operator == "equals" || operator == "not_equals" ||
			operator == "contains" || operator == "not_contains"
	default:
		return false
	}
}

func validBraces(value string) bool {
	depth := 0
	for _, character := range value {
		switch character {
		case '{':
			depth++
		case '}':
			depth--
			if depth < 0 {
				return false
			}
		}
	}
	return depth == 0
}

func validTemplate(value string) bool {
	if !validBraces(value) {
		return false
	}
	for _, match := range placeholderExpr.FindAllString(value, -1) {
		if !placeholderTokens[match] {
			return false
		}
	}
	return utf8.ValidString(value)
}

func ruleValidationProblem(rule watchlistRule, isFinal bool) string {
	if strings.TrimSpace(rule.Name) == "" {
		return "name is empty"
	}
	if len(rule.Conditions) == 0 && !isFinal {
		return "unconditional rule is not last"
	}
	if !validTemplate(rule.SubtitleTemplate) || !validTemplate(rule.BadgeText) {
		return "invalid template"
	}
	for _, condition := range rule.Conditions {
		fieldType, ok := ruleFieldTypes[strings.ToLower(strings.TrimSpace(condition.Field))]
		if !ok {
			return "unknown field"
		}
		operator, ok := ruleOperators[strings.ToLower(strings.TrimSpace(condition.Op))]
		if !ok || !operatorCanApply(fieldType, operator) {
			return "unknown operator"
		}
	}
	return ""
}

func itemIsReading(item core.MediaItem) bool {
	return item.Type == core.MediaTypeBook || item.Type == core.MediaTypeManga || item.Type == core.MediaTypeNovel
}

func itemIsCompleted(item core.MediaItem) bool {
	hasCounter := item.HasUnitCount() && item.Progress != nil
	if item.IsTV() && hasCounter {
		return *item.Progress >= *item.TotalUnits
	}
	if item.CompletedAt != nil && !item.CompletedAt.IsZero() {
		return true
	}
	return hasCounter && *item.Progress >= *item.TotalUnits
}

func itemWasWatched(item core.MediaItem) bool {
	return itemIsCompleted(item)
}

func itemUnitName(item core.MediaItem) string {
	if item.UnitName != nil && strings.TrimSpace(*item.UnitName) != "" {
		return *item.UnitName
	}
	switch item.Type {
	case core.MediaTypeTV:
		return "Season"
	case core.MediaTypeManga:
		return "Chapter"
	case core.MediaTypeNovel:
		return "Volume"
	case core.MediaTypeBook:
		return "Page"
	default:
		return "Unit"
	}
}

func stringValue(pointer *string) string {
	if pointer == nil {
		return ""
	}
	return *pointer
}

func boolValue(pointer *bool) bool {
	return pointer != nil && *pointer
}

func uint32Value(pointer *uint32) uint32 {
	if pointer == nil {
		return 0
	}
	return *pointer
}

func validTime(pointer *time.Time) bool {
	return pointer != nil && !pointer.IsZero()
}

func itemLastWatchedMark(item core.MediaItem) time.Time {
	var mark time.Time
	for _, stamp := range []*time.Time{item.ProgressUpdatedAt, item.CompletedAt, item.LastWatchedAt} {
		if !validTime(stamp) {
			continue
		}
		candidate := stamp.UTC()
		if mark.IsZero() || candidate.After(mark) {
			mark = candidate
		}
	}
	if mark.IsZero() && item.HasWatchedUnits() && validTime(item.UpdatedAt) {
		mark = item.UpdatedAt.UTC()
	}
	return mark
}

func itemLatestPlaybackTime(item core.MediaItem) time.Time {
	var latest time.Time
	for _, stamp := range []*time.Time{item.LastWatchedAt, item.TorrentLastWatchedAt} {
		if !validTime(stamp) {
			continue
		}
		candidate := stamp.UTC()
		if latest.IsZero() || candidate.After(latest) {
			latest = candidate
		}
	}
	return latest
}

func itemLastPlayedPath(item core.MediaItem) string {
	if path := strings.TrimSpace(stringValue(item.LastWatchedPath)); path != "" {
		return path
	}
	return stringValue(item.TorrentLastWatchedPath)
}

func lastPlayedSeason(item core.MediaItem) uint32 {
	path := itemLastPlayedPath(item)
	for _, pattern := range seasonPatterns {
		if matches := pattern.FindStringSubmatch(path); len(matches) >= 3 {
			season := 0
			for _, character := range matches[1] {
				if character < '0' || character > '9' {
					season = 0
					break
				}
				season = season*10 + int(character-'0')
			}
			if season > 0 {
				return uint32(season)
			}
		}
	}
	return 0
}

func itemHasSeasonAiredAfterMark(item core.MediaItem) bool {
	aired, ok := parseDatePart(stringValue(item.LastAirDate))
	if !ok {
		return false
	}
	mark := itemLastWatchedMark(item)
	if mark.IsZero() {
		return false
	}
	return aired.After(ruleDateOnly(mark.UTC()))
}

func itemHasUnacknowledgedPremiere(item core.MediaItem) bool {
	if !item.IsTV() {
		return false
	}
	watched := uint32Value(item.Progress)
	latest := uint32Value(item.TotalUnits)
	if item.PremiereStartedSeason != nil {
		started := *item.PremiereStartedSeason
		firstSeasonStarted := watched == 0 && started == 1 && latest >= 1
		returningSeasonStarted := watched > 0 && started == watched+1 && latest >= started
		if firstSeasonStarted || returningSeasonStarted {
			return true
		}
	}
	if _, ok := parseDatePart(stringValue(item.NextReleaseDate)); !ok {
		return false
	}
	next := uint32Value(item.NextReleaseUnit)
	firstSeasonUpcoming := watched == 0 && latest == 0 && (next == 0 || next == 1)
	returningSeasonUpcoming := watched > 0 && watched == latest && (next == 0 || next == watched+1)
	return firstSeasonUpcoming || returningSeasonUpcoming
}

func itemPriority(item core.MediaItem) int {
	watched := uint32Value(item.Progress)
	latest := uint32Value(item.TotalUnits)
	if item.IsTV() && !boolValue(item.IsBacklog) && itemHasUnacknowledgedPremiere(item) {
		return 1
	}
	if item.IsTV() && latest == watched+1 && watched > 0 && !boolValue(item.IsBacklog) &&
		itemHasSeasonAiredAfterMark(item) {
		return 0
	}
	if itemWasWatched(item) {
		return 4
	}
	if boolValue(item.IsBacklog) {
		return 2
	}
	if item.IsTV() && latest > watched {
		return 3
	}
	switch {
	case item.IsMovie():
		if item.CompletedAt == nil || item.CompletedAt.IsZero() {
			return 3
		}
	case itemIsReading(item) || item.Type == core.MediaTypeGame:
		if itemIsInProgress(item) {
			return 0
		}
	case watched == 0:
		return 3
	}
	return 4
}

func itemIsInProgress(item core.MediaItem) bool {
	if itemIsCompleted(item) {
		return false
	}
	if itemIsReading(item) {
		return item.HasWatchedUnits()
	}
	if item.Type == core.MediaTypeGame {
		return strings.EqualFold(strings.TrimSpace(stringValue(item.Status)), "Playing")
	}
	return false
}

func itemHasTrackedSeasonAired(item core.MediaItem) bool {
	if !item.IsTV() || !boolValue(item.TrackNextSeason) || item.PremiereStartedSeason == nil {
		return false
	}
	return *item.PremiereStartedSeason > uint32Value(item.Progress)
}

func itemPremiereHasStarted(item core.MediaItem, now time.Time) bool {
	if item.PremiereStartedSeason == nil || strings.TrimSpace(stringValue(item.PremiereStartedDate)) == "" {
		return false
	}
	premiereDate, ok := parseDatePart(stringValue(item.PremiereStartedDate))
	return ok && !premiereDate.After(ruleDateOnly(now.UTC()))
}

func itemPremiereSeasonForDisplay(item core.MediaItem) uint32 {
	if item.PremiereStartedSeason != nil && itemHasUnacknowledgedPremiere(item) {
		return *item.PremiereStartedSeason
	}
	if item.NextReleaseUnit != nil && itemHasUnacknowledgedPremiere(item) {
		return *item.NextReleaseUnit
	}
	return uint32Value(item.TotalUnits)
}

func itemIsWatchingLatestSeason(item core.MediaItem) bool {
	if !item.IsTV() {
		return false
	}
	latest := uint32Value(item.TotalUnits)
	played := lastPlayedSeason(item)
	return latest > 0 && played > 0 && played >= latest
}

func parseDatePart(value string) (time.Time, bool) {
	text := strings.TrimSpace(value)
	if text == "" {
		return time.Time{}, false
	}
	if parsed, err := time.Parse("2006-01-02", text); err == nil {
		return parsed.UTC(), true
	}
	if len(text) >= 10 {
		if parsed, err := time.Parse("2006-01-02", text[:10]); err == nil {
			return parsed.UTC(), true
		}
	}
	return time.Time{}, false
}

func ruleDateOnly(value time.Time) time.Time {
	year, month, day := value.Date()
	return time.Date(year, month, day, 0, 0, 0, 0, time.UTC)
}

func dayMonthYear(value string) string {
	if strings.TrimSpace(value) == "" {
		return ""
	}
	if parsed, ok := parseDatePart(value); ok {
		return parsed.Format("02/01/2006")
	}
	return value
}

func daysBetween(from, to time.Time) int {
	return int(to.Sub(from) / (24 * time.Hour))
}

func asInt(value any) int {
	switch typed := value.(type) {
	case float64:
		return int(typed)
	case int:
		return typed
	case int64:
		return int(typed)
	case uint32:
		return int(typed)
	default:
		return 0
	}
}

func asBool(value any) bool {
	typed, ok := value.(bool)
	return ok && typed
}

func asString(value any) string {
	typed, _ := value.(string)
	return typed
}

func compareText(left, operator, right string) bool {
	lhs := strings.TrimSpace(left)
	rhs := strings.TrimSpace(right)
	switch operator {
	case "equals":
		return strings.EqualFold(lhs, rhs)
	case "not_equals":
		return !strings.EqualFold(lhs, rhs)
	case "contains":
		return strings.Contains(strings.ToLower(lhs), strings.ToLower(rhs))
	case "not_contains":
		return !strings.Contains(strings.ToLower(lhs), strings.ToLower(rhs))
	default:
		return false
	}
}

func compareInt(left int, operator string, right int) bool {
	switch operator {
	case "equals":
		return left == right
	case "not_equals":
		return left != right
	case "greater_than":
		return left > right
	case "greater_equals":
		return left >= right
	case "less_than":
		return left < right
	case "less_equals":
		return left <= right
	default:
		return false
	}
}

func compareTags(tags []string, operator, right string) bool {
	wanted := strings.TrimSpace(right)
	has := false
	for _, tag := range tags {
		if strings.EqualFold(strings.TrimSpace(tag), wanted) {
			has = true
			break
		}
	}
	switch operator {
	case "equals", "contains":
		return has
	case "not_equals", "not_contains":
		return !has
	default:
		return false
	}
}

func conditionValue(item core.MediaItem, now time.Time, field string) (any, string, bool) {
	lastPlayed := itemLatestPlaybackTime(item)
	switch field {
	case "type":
		return string(item.Type), "text", true
	case "is_movie":
		return item.IsMovie(), "bool", true
	case "is_backlog":
		return boolValue(item.IsBacklog), "bool", true
	case "is_watched", "is_completed":
		return itemWasWatched(item), "bool", true
	case "is_ignored":
		return boolValue(item.IsIgnored), "bool", true
	case "is_deleted":
		return boolValue(item.IsDeleted), "bool", true
	case "is_reading":
		return itemIsReading(item), "bool", true
	case "is_in_progress":
		return itemIsInProgress(item), "bool", true
	case "has_local_media":
		return item.LocalPath != "", "bool", true
	case "has_playback_history":
		return !lastPlayed.IsZero(), "bool", true
	case "has_upcoming_release":
		next, ok := parseDatePart(stringValue(item.NextReleaseDate))
		return ok && !next.Before(ruleDateOnly(now.UTC())), "bool", true
	case "has_upcoming_premiere":
		return item.IsTV() && itemPriority(item) == 1, "bool", true
	case "premiere_has_started":
		return itemPremiereHasStarted(item, now), "bool", true
	case "track_next_season":
		return boolValue(item.TrackNextSeason), "bool", true
	case "has_tracked_season_aired":
		return itemHasTrackedSeasonAired(item), "bool", true
	case "season_aired_after_mark":
		return itemHasSeasonAiredAfterMark(item), "bool", true
	case "is_watching_latest_season":
		return itemIsWatchingLatestSeason(item), "bool", true
	case "watched_seasons", "progress":
		return int(uint32Value(item.Progress)), "int", true
	case "latest_seasons", "total_units":
		return int(uint32Value(item.TotalUnits)), "int", true
	case "seasons_behind":
		latest := int(uint32Value(item.TotalUnits))
		watched := int(uint32Value(item.Progress))
		if latest-watched < 0 {
			return 0, "int", true
		}
		return latest - watched, "int", true
	case "days_since_played":
		if lastPlayed.IsZero() {
			return 999999, "int", true
		}
		return daysBetween(lastPlayed, now), "int", true
	case "days_since_mark":
		mark := itemLastWatchedMark(item)
		if mark.IsZero() {
			return 999999, "int", true
		}
		return daysBetween(mark, now), "int", true
	case "days_until_next_release":
		next, ok := parseDatePart(stringValue(item.NextReleaseDate))
		if !ok {
			return 999999, "int", true
		}
		days := daysBetween(ruleDateOnly(now.UTC()), next)
		if days < 0 {
			return 999999, "int", true
		}
		return days, "int", true
	case "status":
		return stringValue(item.Status), "text", true
	case "tags":
		if item.Tags == nil {
			return []string(nil), "tags", true
		}
		return *item.Tags, "tags", true
	default:
		return nil, "", false
	}
}

func ruleConditionMatches(condition ruleCondition, item core.MediaItem, now time.Time) bool {
	field := strings.ToLower(strings.TrimSpace(condition.Field))
	operator, ok := ruleOperators[strings.ToLower(strings.TrimSpace(condition.Op))]
	if !ok {
		return false
	}
	value, fieldType, ok := conditionValue(item, now, field)
	if !ok {
		return false
	}
	switch fieldType {
	case "bool":
		lhs, _ := value.(bool)
		rhs := asBool(condition.Value)
		switch operator {
		case "equals":
			return lhs == rhs
		case "not_equals":
			return lhs != rhs
		default:
			return false
		}
	case "int":
		lhs, _ := value.(int)
		return compareInt(lhs, operator, asInt(condition.Value))
	case "text":
		lhs, _ := value.(string)
		return compareText(lhs, operator, asString(condition.Value))
	case "tags":
		lhs, _ := value.([]string)
		return compareTags(lhs, operator, asString(condition.Value))
	default:
		return false
	}
}

func ruleMatches(rule watchlistRule, item core.MediaItem, now time.Time) bool {
	for _, condition := range rule.Conditions {
		if !ruleConditionMatches(condition, item, now) {
			return false
		}
	}
	return true
}

func applyReadingWording(item core.MediaItem, text string, mappings []wordingMapping) string {
	if !itemIsReading(item) {
		return text
	}
	result := text
	for _, mapping := range mappings {
		result = strings.ReplaceAll(result, mapping.From, mapping.To)
	}
	return result
}

func expandPlaceholders(template string, item core.MediaItem, lastPlayed time.Time) string {
	if template == "" {
		return ""
	}
	replacements := []struct {
		token string
		value string
	}{
		{"{title}", item.Title},
		{"{imdb_id}", item.ID},
		{"{type}", string(item.Type)},
		{"{creator}", stringValue(item.Creator)},
		{"{watched}", itoa(int(uint32Value(item.Progress)))},
		{"{latest}", itoa(int(uint32Value(item.TotalUnits)))},
		{"{progress}", itoa(int(uint32Value(item.Progress)))},
		{"{total_units}", itoa(int(uint32Value(item.TotalUnits)))},
		{"{unit_name}", itemUnitName(item)},
		{"{next_air}", dayMonthYear(stringValue(item.NextReleaseDate))},
		{"{next_release}", dayMonthYear(stringValue(item.NextReleaseDate))},
		{"{last_air}", dayMonthYear(stringValue(item.LastAirDate))},
		{"{premiere_season}", itoa(int(itemPremiereSeasonForDisplay(item)))},
		{"{last_played}", formatLastPlayed(lastPlayed)},
		{"{status}", stringValue(item.Status)},
		{"{notes}", stringValue(item.Notes)},
		{"{synopsis}", stringValue(item.Synopsis)},
	}
	result := template
	for _, replacement := range replacements {
		result = strings.ReplaceAll(result, replacement.token, replacement.value)
	}
	return result
}

func itoa(value int) string {
	if value == 0 {
		return "0"
	}
	negative := value < 0
	if negative {
		value = -value
	}
	var digits [20]byte
	index := len(digits)
	for value > 0 {
		index--
		digits[index] = byte('0' + value%10)
		value /= 10
	}
	if negative {
		index--
		digits[index] = '-'
	}
	return string(digits[index:])
}

func formatLastPlayed(lastPlayed time.Time) string {
	if lastPlayed.IsZero() {
		return ""
	}
	return lastPlayed.UTC().Format("02/01/2006")
}

// evaluateItem returns the first matching rule's badge and ordering fields.
// When no rule matches it reports false and the caller leaves the item without
// derived fields, so clients use their local priority fallback.
func EvaluateItem(snapshot RuleSnapshot, item core.MediaItem, now time.Time) (watchlistRule, string, string, bool) {
	for _, rule := range snapshot.Rules {
		if !ruleMatches(rule, item, now) {
			continue
		}
		lastPlayed := itemLatestPlaybackTime(item)
		badge := expandPlaceholders(applyReadingWording(item, rule.BadgeText, snapshot.wording), item, lastPlayed)
		subtitle := expandPlaceholders(applyReadingWording(item, rule.SubtitleTemplate, snapshot.wording), item, lastPlayed)
		return rule, badge, subtitle, true
	}
	return watchlistRule{}, "", "", false
}
