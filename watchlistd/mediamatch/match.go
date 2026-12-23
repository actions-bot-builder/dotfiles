// Pure-stdlib media filename normalization, title matching, and season/episode parsing
// shared between watchlistd and mytoolbox/mediaserver.
package mediamatch

import (
	"fmt"
	"path/filepath"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"unicode"
)

var (
	BracketRegex = regexp.MustCompile(`\[[^\]]*\]`)
	ParenRegex   = regexp.MustCompile(`\(([^()]*)\)`)

	EpisodeCodeRegex         = regexp.MustCompile(`(?i)(?:^|[^a-z0-9])s([0-9]{1,2})[ ._-]*e(?:p)?([0-9]{1,3})(?:v[0-9]+)?(?:[^0-9]|$)`)
	seCrossRegex             = regexp.MustCompile(`(?i)(?:^|[^a-z0-9])([0-9]{1,2})x([0-9]{1,3})(?:v[0-9]+)?(?:[^0-9]|$)`)
	epKeywordRegex           = regexp.MustCompile(`(?i)(?:^|[^a-z0-9])ep(?:isode)?[ ._-]*([0-9]{1,4})(?:v[0-9]+)?(?:[^0-9]|$)`)
	epDashRegex              = regexp.MustCompile(`(?:^|\s)-\s*([0-9]{1,4})(?:v[0-9]+)?(?:\s|$)`)
	seasonNumberRegex1       = regexp.MustCompile(`(?i)\bseason\s+(\d+)\b`)
	seasonNumberRegex2       = regexp.MustCompile(`(?i)\b(\d+)(?:st|nd|rd|th)\s+season\b`)
	trailingRomanSeasonRegex = regexp.MustCompile(`(?i)\b(II|III|IV|VI{1,3}|IX|XI{1,3}|XIV|XV)\s*$`)
	leadingRomanSeasonRegex  = regexp.MustCompile(`(?i)\s(II|III|IV|VI{1,3}|IX|XI{1,3}|XIV|XV)\s*:`)
	seasonPrefixRegex        = regexp.MustCompile(`(?i)(?:^|[^a-z0-9])s(\d{1,2})(?:$|[^a-z0-9])`)

	partNumberWords = map[string]string{
		"one": "1", "two": "2", "three": "3", "four": "4", "five": "5",
		"six": "6", "seven": "7", "eight": "8", "nine": "9", "ten": "10",
	}

	// Bare I/V/X are too ambiguous ("Sonic X").
	romanSeasonNumbers = map[string]uint32{
		"II": 2, "III": 3, "IV": 4, "VI": 6, "VII": 7,
		"VIII": 8, "IX": 9, "XI": 11, "XII": 12, "XIII": 13,
		"XIV": 14, "XV": 15,
	}
)

func AlphanumericKey(s string) string {
	var sb strings.Builder
	for _, r := range strings.ToLower(s) {
		if unicode.IsLetter(r) || unicode.IsDigit(r) {
			sb.WriteRune(r)
		}
	}
	return sb.String()
}

func SanitizedWords(s string) []string {
	return strings.FieldsFunc(strings.ToLower(s), func(r rune) bool {
		return !unicode.IsLetter(r) && !unicode.IsDigit(r)
	})
}

func isShortNumber(value string) bool {
	if len(value) == 0 || len(value) > 2 {
		return false
	}
	for _, r := range value {
		if !unicode.IsDigit(r) {
			return false
		}
	}
	return true
}

func CanonicalWords(value string) ([]string, string) {
	raw := SanitizedWords(value)
	canonical := make([]string, 0, len(raw))
	part := ""
	for index := 0; index < len(raw); index++ {
		word := raw[index]
		if word == "part" && index+1 < len(raw) {
			next := raw[index+1]
			number := partNumberWords[next]
			if number == "" && isShortNumber(next) {
				number = next
			}
			if number != "" {
				canonical = append(canonical, number)
				part = number
				index++
				continue
			}
		}
		canonical = append(canonical, word)
	}
	return canonical, part
}

type PreparedTitle struct {
	Key   string
	Words []string
	Part  string
}

type PreparedName struct {
	Key          string
	PrimaryWords []string
	AliasWords   [][]string
	Part         string
}

func PrepareTitle(title string) PreparedTitle {
	clean := strings.TrimSpace(BracketRegex.ReplaceAllString(title, ""))
	words, part := CanonicalWords(clean)
	return PreparedTitle{
		Key:   strings.Join(words, ""),
		Words: words,
		Part:  part,
	}
}

func PrepareName(name string) PreparedName {
	clean := strings.TrimSpace(BracketRegex.ReplaceAllString(name, ""))
	words, part := CanonicalWords(clean)
	p := PreparedName{Key: strings.Join(words, ""), Part: part}
	primary := strings.TrimSpace(ParenRegex.ReplaceAllString(clean, ""))
	p.PrimaryWords, _ = CanonicalWords(primary)
	for _, match := range ParenRegex.FindAllStringSubmatch(clean, -1) {
		aliasWords, _ := CanonicalWords(match[1])
		p.AliasWords = append(p.AliasWords, aliasWords)
	}
	return p
}

func (p PreparedName) Matches(t PreparedTitle) bool {
	if t.Key == "" || p.Key == "" {
		return false
	}
	if len(t.Words) < 4 {
		if len(p.PrimaryWords) > 0 && p.PrimaryWords[0] == t.Key {
			return true
		}
		if len(p.PrimaryWords) >= len(t.Words) &&
			slices.Equal(p.PrimaryWords[:len(t.Words)], t.Words) {
			return true
		}
		for _, aliasWords := range p.AliasWords {
			if len(aliasWords) >= len(t.Words) &&
				slices.Equal(aliasWords[:len(t.Words)], t.Words) {
				return true
			}
		}
		return false
	}
	if strings.Contains(p.Key, t.Key) {
		return true
	}
	for _, word := range t.Words {
		if !strings.Contains(p.Key, word) {
			return false
		}
	}
	return true
}

func NameMatchesTitle(candidate, title string) bool {
	return PrepareName(candidate).Matches(PrepareTitle(title))
}

func ParseSeasonNumber(title string) uint32 {
	for _, re := range []*regexp.Regexp{seasonNumberRegex1, seasonNumberRegex2} {
		if m := re.FindStringSubmatch(title); len(m) == 2 {
			if n, err := strconv.ParseUint(m[1], 10, 32); err == nil && n > 0 {
				return uint32(n)
			}
		}
	}
	for _, re := range []*regexp.Regexp{trailingRomanSeasonRegex, leadingRomanSeasonRegex} {
		if m := re.FindStringSubmatch(strings.TrimSpace(title)); len(m) == 2 {
			if season, ok := romanSeasonNumbers[strings.ToUpper(m[1])]; ok {
				return season
			}
		}
	}
	return 0
}

func ParseFolderSeason(name string) int {
	if s := int(ParseSeasonNumber(name)); s > 0 {
		return s
	}
	matches := seasonPrefixRegex.FindAllStringSubmatch(name, -1)
	if len(matches) == 1 && len(matches[0]) == 2 {
		if n, err := strconv.Atoi(matches[0][1]); err == nil && n > 0 {
			return n
		}
	}
	return 0
}

type EpisodeRef struct {
	Season  int
	Episode int
}

func (e EpisodeRef) Valid() bool {
	return e.Season > 0 && e.Episode > 0
}

func (e EpisodeRef) Label() string {
	if !e.Valid() {
		return ""
	}
	return fmt.Sprintf("S%02dE%02d", e.Season, e.Episode)
}

func ParseSeasonEpisode(filePath string) EpisodeRef {
	base := filepath.Base(filePath)
	for _, re := range []*regexp.Regexp{EpisodeCodeRegex, seCrossRegex} {
		if m := re.FindStringSubmatch(base); len(m) == 3 {
			s, errS := strconv.Atoi(m[1])
			e, errE := strconv.Atoi(m[2])
			if errS == nil && errE == nil && s > 0 && e > 0 && e < 2000 {
				return EpisodeRef{Season: s, Episode: e}
			}
		}
	}

	season := ParseFolderSeason(base)
	if season == 0 {
		dir := filepath.Dir(filePath)
		for i := 0; i < 4; i++ {
			dirBase := filepath.Base(dir)
			if dirBase == "" || dirBase == "." || dirBase == string(filepath.Separator) {
				break
			}
			if s := ParseFolderSeason(dirBase); s > 0 {
				season = s
				break
			}
			next := filepath.Dir(dir)
			if next == dir {
				break
			}
			dir = next
		}
	}
	if season == 0 {
		season = 1
	}

	ext := filepath.Ext(base)
	stripped := strings.TrimSuffix(base, ext)
	stripped = BracketRegex.ReplaceAllString(stripped, " ")
	stripped = ParenRegex.ReplaceAllString(stripped, " ")
	stripped = strings.Join(strings.Fields(stripped), " ")

	if m := epKeywordRegex.FindStringSubmatch(stripped); len(m) == 2 {
		if e, err := strconv.Atoi(m[1]); err == nil && e > 0 && e < 2000 {
			return EpisodeRef{Season: season, Episode: e}
		}
	}
	if m := epDashRegex.FindStringSubmatch(stripped); len(m) == 2 {
		if e, err := strconv.Atoi(m[1]); err == nil && e > 0 && e < 2000 {
			return EpisodeRef{Season: season, Episode: e}
		}
	}
	return EpisodeRef{}
}
