// Season layout parsing and aired-unit counting.

package watchorder

import (
	"cmp"
	"fmt"
	"math"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/actions-bot-builder/dotfiles/watchlistd/mediamatch"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/samber/lo"
)

func ParseSeasonNumber(title string) uint32 {
	return mediamatch.ParseSeasonNumber(title)
}

var (
	seasonMarkerRegex   = regexp.MustCompile(`(?i)\bseason\s+\d+\b`)
	partMarkerRegex     = regexp.MustCompile(`(?i)\b(?:part|cour)\s+\d+\b`)
	stageMarkerRegex    = regexp.MustCompile(`(?i)\b(?:\d+(?:st|nd|rd|th)?\s*(?:[-–&]\s*)?)+\s*stage\b`)
	mediaSuffixRegex    = regexp.MustCompile(`(?i)\s*\((?:tv|ona|ova|special)\)\s*`)
	trailingNumberRegex = regexp.MustCompile(`(?i)\s+\d+\s*$`)
	nonWordRegex        = regexp.MustCompile(`[^a-z0-9]+`)
)

type EpisodeRef = mediamatch.EpisodeRef

func ParseFolderSeason(name string) int {
	return mediamatch.ParseFolderSeason(name)
}

func ParseSeasonEpisode(filePath string) EpisodeRef {
	return mediamatch.ParseSeasonEpisode(filePath)
}

// Maps franchise entries to TV seasons; split cours share one.
type WatchOrderSeasons struct {
	Count int
	// NumberByEntry is the franchise season; a split cour's batches share it.
	NumberByEntry map[uint64]int
	// UnitByEntry is the progress position: a newest-season split cour's later
	// batch is one past the batch before it.
	UnitByEntry   map[uint64]int
	StartBySeason map[int]string
	// Every dated start of a season, so a premiered pin can be checked against
	// the record without assuming which cour the pin came from.
	StartsBySeason map[int][]string
	// Start date -> the counted season it opens (0 for a row that is not a
	// counted season, e.g. an OVA). This is how a pin built from an OVA's date
	// is recognised as stale.
	SeasonByStart map[string]int
	// Aired continuation-batch dates by season; these batches can be the next
	// viewing unit without incrementing the season number.
	Continuation map[int]string
	airedUnits   int
	firstUnitNum int
}

// AiredUnits adds split-cour batches; Count stays the season number.
func (seasons WatchOrderSeasons) AiredUnits() int {
	return seasons.airedUnits
}

func (seasons WatchOrderSeasons) firstUnit() int {
	return seasons.firstUnitNum
}

// unitForEntry is the row's progress position in the franchise; 0 means the
// walk placed no numbered season for it (a film, a special, an unplaced row).
func (seasons WatchOrderSeasons) UnitForEntry(entry WatchOrderStoredEntry) int {
	return seasons.UnitByEntry[uint64(entry.ID)]
}

type watchOrderSeasonGroup struct {
	number   int
	base     string
	words    []string
	earliest string
	// aired is set once any entry of the group has started airing; an announced
	// season is numbered but not counted as an available season.
	aired bool
	// airedStarts holds the distinct start dates of the group's aired rows: two
	// mean a split cour, and the later one is the batch that does not raise the
	// season number.
	airedStarts []string
}

// Strips split-cour markers; a bare trailing number is kept ("To Love Ru Darkness 2").
func seasonTitleBase(title string) string {
	clean := strings.ToLower(title)
	clean = seasonMarkerRegex.ReplaceAllString(clean, " ")
	clean = partMarkerRegex.ReplaceAllString(clean, " ")
	clean = stageMarkerRegex.ReplaceAllString(clean, " ")
	clean = mediaSuffixRegex.ReplaceAllString(clean, " ")
	clean = nonWordRegex.ReplaceAllString(clean, " ")
	return strings.Join(strings.Fields(clean), " ")
}

func hasBareTrailingNumber(title string) bool {
	lower := strings.ToLower(title)
	if seasonMarkerRegex.MatchString(lower) || partMarkerRegex.MatchString(lower) ||
		stageMarkerRegex.MatchString(lower) {
		return false
	}
	return trailingNumberRegex.MatchString(lower)
}

func seasonTitleWords(base string) []string {
	return strings.Fields(base)
}

func watchOrderSeasonGap(previousStart, nextStart string) bool {
	return watchOrderSeasonGapWithin(previousStart, nextStart, 305*24*time.Hour)
}

func watchOrderSeasonGapWithin(previousStart, nextStart string, window time.Duration) bool {
	if previousStart == "" || nextStart == "" {
		return true
	}
	previous, err := time.Parse(time.DateOnly, previousStart)
	if err != nil {
		return true
	}
	next, err := time.Parse(time.DateOnly, nextStart)
	if err != nil {
		return true
	}
	if next.Before(previous) {
		return false
	}
	return next.Sub(previous) <= window
}

func hasSubtitleAfterColon(title string) bool {
	_, subtitle, found := strings.Cut(title, ":")
	if !found {
		return false
	}
	return seasonTitleBase(subtitle) != ""
}

func watchOrderSeasonGapUndecided(previousStart, nextStart string) bool {
	for _, start := range []string{previousStart, nextStart} {
		if strings.TrimSpace(start) == "" {
			return true
		}
		if _, err := time.Parse(time.DateOnly, start); err != nil {
			return true
		}
	}
	return false
}

func sameWatchOrderSeason(previous *watchOrderSeasonGroup, title, start string) bool {
	if hasBareTrailingNumber(title) || !watchOrderSeasonGap(previous.earliest, start) {
		return false
	}
	base := seasonTitleBase(title)
	if base == "" || previous.base == "" {
		return false
	}
	// Without dates a distinct subtitle means a new season.
	if watchOrderSeasonGapUndecided(previous.earliest, start) && hasSubtitleAfterColon(title) {
		return false
	}
	if base == previous.base || strings.HasPrefix(base, previous.base+" ") ||
		strings.HasPrefix(previous.base, base+" ") {
		return true
	}
	words := seasonTitleWords(base)
	if len(previous.words) < 2 || len(words) < 2 ||
		previous.words[0] != words[0] || previous.words[1] != words[1] {
		return false
	}
	return watchOrderSeasonGapWithin(previous.earliest, start, 120*24*time.Hour)
}

func WatchOrderEntryAired(entry WatchOrderStoredEntry, today string) bool {
	if entry.Status == anilist.MediaStatusNotYetReleased {
		return false
	}
	start := strings.TrimSpace(entry.StartDate)
	return start == "" || start <= today
}

// A pinned zero excludes the entry from season numbering.
func WatchOrderSeasonOverride(record WatchOrderRecord, entry WatchOrderStoredEntry) (int, bool) {
	raw, pinned := record.entryOverride(uint64(entry.ID), WatchOrderOverrideFieldSeason)
	if !pinned {
		return 0, false
	}
	season, err := strconv.Atoi(strings.TrimSpace(raw))
	if err != nil || season < 0 || uint64(season) > math.MaxUint32 {
		return 0, false
	}
	return season, true
}

// The flag lives in overrides, so it survives every refresh.
func WatchOrderEntryIgnored(record WatchOrderRecord, entry WatchOrderStoredEntry) bool {
	value, ok := record.entryOverride(uint64(entry.ID), WatchOrderOverrideFieldIgnored)
	return ok && strings.EqualFold(strings.TrimSpace(value), "true")
}

func WatchOrderEntryWithOverrides(record WatchOrderRecord, entry WatchOrderStoredEntry) WatchOrderStoredEntry {
	if value, ok := record.entryOverride(uint64(entry.ID), WatchOrderOverrideFieldFormat); ok {
		entry.Format = anilist.MediaFormat(strings.ToUpper(strings.TrimSpace(value)))
	}
	if value, ok := record.entryOverride(uint64(entry.ID), WatchOrderOverrideFieldSection); ok {
		entry.Section = WatchOrderSection(value)
	}
	if value, ok := record.entryOverride(uint64(entry.ID), WatchOrderOverrideFieldLinkedWatchlistID); ok {
		entry.LinkedWatchlistID = value
	}
	return entry
}

func BuildWatchOrderSeasons(record WatchOrderRecord) WatchOrderSeasons {
	return BuildWatchOrderSeasonsForDate(record, time.Now().UTC().Format(time.DateOnly))
}

func BuildWatchOrderSeasonsForDate(record WatchOrderRecord, today string) WatchOrderSeasons {
	info := WatchOrderSeasons{
		NumberByEntry:  make(map[uint64]int),
		StartBySeason:  make(map[int]string),
		StartsBySeason: make(map[int][]string),
	}
	series := watchOrderSeriesEntries(record)
	groups, startsByGroup := assignWatchOrderSeasonGroups(record, series, today, &info)
	info.Count, info.airedUnits, info.Continuation = watchOrderSeasonCounts(groups)
	info.UnitByEntry, info.firstUnitNum = watchOrderEntryUnits(
		series, info.NumberByEntry, startsByGroup, newestSeasonNumber(groups))
	info.SeasonByStart = watchOrderSeasonStartOwners(record, info.NumberByEntry)
	return info
}

// watchOrderSeriesEntries keeps only the rows that can be a season: main-section
// series formats the user has not hidden, with their overrides applied and in
// the provider's own order.
func watchOrderSeriesEntries(record WatchOrderRecord) []WatchOrderStoredEntry {
	series := make([]WatchOrderStoredEntry, 0, len(record.Items))
	for _, stored := range record.Items {
		entry := WatchOrderEntryWithOverrides(record, stored)
		if WatchOrderEntryIgnored(record, entry) {
			continue
		}
		if entry.Section == WatchOrderSectionMain && IsSeriesSeasonFormat(entry.Format) {
			series = append(series, entry)
		}
	}
	slices.SortStableFunc(series, func(a, b WatchOrderStoredEntry) int {
		return CompareNodes(a.ToNode(), b.ToNode())
	})
	return series
}

// assignWatchOrderSeasonGroups numbers every row and records the dates the later
// counting steps need. A pinned season wins, a sequel title names its own, and
// anything else either joins the previous group or opens the next free number.
func assignWatchOrderSeasonGroups(record WatchOrderRecord, series []WatchOrderStoredEntry,
	today string, info *WatchOrderSeasons) ([]*watchOrderSeasonGroup, map[int][]string) {
	startsByGroup := make(map[int][]string, len(series))
	var groups []*watchOrderSeasonGroup
	used := make(map[int]bool)
	nextNumber := 1

	for _, entry := range series {
		node := entry.ToNode()
		title := node.DisplayTitle()
		start := strings.TrimSpace(node.StartDate)
		validDate := validWatchOrderDate(start)
		explicit, pinned := WatchOrderSeasonOverride(record, entry)
		if pinned && explicit == 0 {
			continue
		}
		if !pinned {
			explicit = int(ParseSeasonNumber(title))
		}

		var group *watchOrderSeasonGroup
		if explicit > 0 {
			group = findWatchOrderSeasonGroup(groups, explicit)
			if group == nil {
				group = &watchOrderSeasonGroup{number: explicit}
				groups = append(groups, group)
				used[explicit] = true
			}
		} else if len(groups) > 0 {
			previous := groups[len(groups)-1]
			if sameWatchOrderSeason(previous, title, start) {
				group = previous
			}
		}
		if group == nil {
			for used[nextNumber] {
				nextNumber++
			}
			group = &watchOrderSeasonGroup{number: nextNumber}
			used[nextNumber] = true
			nextNumber++
			groups = append(groups, group)
		}

		if group.base == "" {
			group.base = seasonTitleBase(title)
			group.words = seasonTitleWords(group.base)
		}
		info.NumberByEntry[node.ID] = group.number
		if start != "" {
			startsByGroup[group.number] = append(startsByGroup[group.number], start)
		}
		if WatchOrderEntryAired(entry, today) {
			group.aired = true
			if validDate && !slices.Contains(group.airedStarts, start) {
				group.airedStarts = append(group.airedStarts, start)
			}
		}
		if validDate && (group.earliest == "" || start < group.earliest) {
			group.earliest = start
		}
		if group.earliest != "" {
			if existing, ok := info.StartBySeason[group.number]; !ok || group.earliest < existing {
				info.StartBySeason[group.number] = group.earliest
			}
		}
		if validDate && !slices.Contains(info.StartsBySeason[group.number], start) {
			info.StartsBySeason[group.number] = append(info.StartsBySeason[group.number], start)
		}
	}
	return groups, startsByGroup
}

func findWatchOrderSeasonGroup(groups []*watchOrderSeasonGroup, number int) *watchOrderSeasonGroup {
	for _, candidate := range groups {
		if candidate.number == number {
			return candidate
		}
	}
	return nil
}

func validWatchOrderDate(start string) bool {
	_, err := time.Parse(time.DateOnly, start)
	return err == nil
}

// watchOrderSeasonCounts reports how many seasons aired and how many viewing
// units that is: two aired start dates in one group mean a split cour whose
// later batch does not raise the season number.
func watchOrderSeasonCounts(groups []*watchOrderSeasonGroup) (int, int, map[int]string) {
	continuation := make(map[int]string)
	count := 0
	for _, group := range groups {
		if group.aired && group.number > count {
			count = group.number
		}
	}
	airedUnits := count
	for _, group := range groups {
		if len(group.airedStarts) < 2 {
			continue
		}
		starts := slices.Clone(group.airedStarts)
		slices.Sort(starts)
		if latest := starts[len(starts)-1]; latest != group.earliest {
			continuation[group.number] = latest
		}
		if group.number <= 0 || group.number > count {
			continue
		}
		airedUnits += len(starts) - 1
	}
	return count, airedUnits, continuation
}

func newestSeasonNumber(groups []*watchOrderSeasonGroup) int {
	newest := 0
	for _, group := range groups {
		if group.number > newest {
			newest = group.number
		}
	}
	return newest
}

// watchOrderEntryUnits places each row at a viewing position. Only the newest
// season's later batches move one past their season number, so watching an old
// split cour does not skip ahead.
func watchOrderEntryUnits(series []WatchOrderStoredEntry, numberByEntry map[uint64]int,
	startsByGroup map[int][]string, newestGroup int) (map[uint64]int, int) {
	units := make(map[uint64]int, len(series))
	firstUnit := 0
	for _, entry := range series {
		groupNumber, counted := numberByEntry[uint64(entry.ID)]
		if !counted {
			continue
		}
		unit := groupNumber
		if groupNumber == newestGroup {
			unit += countEarlierStarts(startsByGroup[groupNumber], strings.TrimSpace(entry.StartDate))
		}
		units[uint64(entry.ID)] = unit
		if unit > 0 && (firstUnit == 0 || unit < firstUnit) {
			firstUnit = unit
		}
	}
	return units, firstUnit
}

func countEarlierStarts(starts []string, ownStart string) int {
	earlier := make(map[string]bool, len(starts))
	for _, start := range starts {
		if ownStart != "" && start >= ownStart {
			continue
		}
		earlier[start] = true
	}
	return len(earlier)
}

// Every row owns its start date, so a pin built from an OVA's date is
// recognised as stale instead of being matched to a counted season.
func watchOrderSeasonStartOwners(record WatchOrderRecord, numberByEntry map[uint64]int) map[string]int {
	owners := make(map[string]int)
	for _, entry := range record.Items {
		start := strings.TrimSpace(entry.StartDate)
		if start == "" {
			continue
		}
		owner, counted := numberByEntry[uint64(entry.ID)]
		if !counted {
			owner = 0
		}
		if existing, seen := owners[start]; !seen || (existing == 0 && owner > 0) {
			owners[start] = owner
		}
	}
	return owners
}

type WatchOrderSeasonCountIssue struct {
	WatchlistID  string
	Title        string
	TotalUnits   uint32
	AiredSeasons uint32
}

func (i WatchOrderSeasonCountIssue) Error() string {
	return fmt.Sprintf("%s (%s): %d seasons counted, only %d aired",
		i.Title, i.WatchlistID, i.TotalUnits, i.AiredSeasons)
}

// Watched progress remains a valid lower bound when providers lag.
func WatchOrderSeasonCountIssues(baseDir string) ([]WatchOrderSeasonCountIssue, error) {
	if strings.TrimSpace(baseDir) == "" {
		baseDir = core.GetBaseDir()
	}
	orders, err := LoadWatchOrders(baseDir)
	if err != nil {
		return nil, fmt.Errorf("load watch orders: %w", err)
	}

	var issues []WatchOrderSeasonCountIssue
	for _, item := range storage.LoadItems() {
		if !item.IsTV() || item.TotalUnits == nil || *item.TotalUnits == 0 {
			continue
		}
		if item.IsDeleted != nil && *item.IsDeleted {
			continue
		}
		if (item.IsIgnored != nil && *item.IsIgnored) || storage.IsIgnored(item.ID) {
			continue
		}

		record, found := watchOrderForItem(orders, item)
		if !found {
			continue
		}
		seasons := BuildWatchOrderSeasons(record)
		if seasons.Count <= 0 {
			continue
		}
		aired := uint32(seasons.AiredUnits())
		watched := lo.FromPtr(item.Progress)
		if *item.TotalUnits > aired && watched <= aired {
			issues = append(issues, WatchOrderSeasonCountIssue{
				WatchlistID:  item.ID,
				Title:        item.Title,
				TotalUnits:   *item.TotalUnits,
				AiredSeasons: aired,
			})
		}
	}

	slices.SortFunc(issues, func(a, b WatchOrderSeasonCountIssue) int {
		return cmp.Or(strings.Compare(a.Title, b.Title), strings.Compare(a.WatchlistID, b.WatchlistID))
	})
	return issues, nil
}
