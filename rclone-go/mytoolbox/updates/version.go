// Parses and compares release version strings.

package updates

import (
	"regexp"
	"strconv"
	"strings"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
)

var versionTokenRE = regexp.MustCompile(`v?(\d+(?:\.\d+)+(?:-[A-Za-z0-9.]+)?)`)

// ParsedVersion holds a normalized version broken into epoch, numeric components,
// and optional pre-release suffix.
type ParsedVersion struct {
	Raw        string
	Epoch      int
	Parts      []int
	Prerelease string
}

// ParseVersion parses SemVer, CalVer, and Arch Linux epoch:pkgver-pkgrel strings.
func ParseVersion(raw string) (ParsedVersion, bool) {
	s := strings.TrimSpace(raw)
	s = strings.TrimPrefix(s, "v")
	s = strings.TrimPrefix(s, "V")
	if s == "" {
		return ParsedVersion{}, false
	}

	parsed := ParsedVersion{Raw: raw}

	if colon := strings.IndexByte(s, ':'); colon > 0 && isAllDigits(s[:colon]) {
		epoch, err := strconv.Atoi(s[:colon])
		if err != nil {
			return ParsedVersion{}, false
		}
		parsed.Epoch = epoch
		s = s[colon+1:]
	}

	if plus := strings.IndexByte(s, '+'); plus >= 0 {
		s = s[:plus]
	}

	if dash := strings.LastIndexByte(s, '-'); dash > 0 {
		suffix := s[dash+1:]
		if isArchPkgrel(suffix) {
			s = s[:dash]
		} else {
			parsed.Prerelease = suffix
			s = s[:dash]
		}
	}

	segments := strings.Split(s, ".")
	parts := make([]int, 0, len(segments))
	for _, seg := range segments {
		num, ok := leadingInt(seg)
		if !ok {
			break
		}
		parts = append(parts, num)
	}
	if len(parts) == 0 {
		return ParsedVersion{}, false
	}
	parsed.Parts = parts
	return parsed, true
}

// CompareParsed returns -1, 0, or 1 comparing a against b.
func CompareParsed(a, b ParsedVersion) int {
	if a.Epoch != b.Epoch {
		if a.Epoch < b.Epoch {
			return -1
		}
		return 1
	}

	maxLen := max(len(a.Parts), len(b.Parts))
	for i := range maxLen {
		va, vb := 0, 0
		if i < len(a.Parts) {
			va = a.Parts[i]
		}
		if i < len(b.Parts) {
			vb = b.Parts[i]
		}
		if va < vb {
			return -1
		}
		if va > vb {
			return 1
		}
	}

	switch {
	case a.Prerelease == "" && b.Prerelease == "":
		return 0
	case a.Prerelease == "":
		return 1
	case b.Prerelease == "":
		return -1
	case a.Prerelease < b.Prerelease:
		return -1
	case a.Prerelease > b.Prerelease:
		return 1
	default:
		return 0
	}
}

// ShouldNotify reports whether updating from installed to latest satisfies policy.
func ShouldNotify(installed, latest string, policy config.UpdatePolicy) bool {
	instTrim := strings.TrimSpace(installed)
	latTrim := strings.TrimSpace(latest)
	if latTrim == "" {
		return false
	}
	if instTrim == "" {
		return false
	}
	if instTrim == latTrim {
		return false
	}

	inst, instOK := ParseVersion(instTrim)
	lat, latOK := ParseVersion(latTrim)

	switch policy {
	case config.UpdatePolicyMajor:
		if !instOK || !latOK {
			return false
		}
		if lat.Epoch > inst.Epoch {
			return true
		}
		if lat.Epoch < inst.Epoch {
			return false
		}
		return lat.Parts[0] > inst.Parts[0]
	case config.UpdatePolicyCalVerYear:
		if !instOK || !latOK {
			return false
		}
		return lat.Parts[0] > inst.Parts[0]
	default:
		if instOK && latOK {
			return CompareParsed(lat, inst) > 0
		}
		return instTrim != latTrim
	}
}

func normalizeVersionText(raw string) string {
	s := strings.TrimSpace(raw)
	s = strings.TrimPrefix(s, "v")
	s = strings.TrimPrefix(s, "V")
	return s
}

func extractVersionString(raw string, pattern *regexp.Regexp) string {
	if pattern != nil {
		match := pattern.FindStringSubmatch(raw)
		if len(match) > 1 {
			return normalizeVersionText(match[1])
		}
		if len(match) == 1 {
			return normalizeVersionText(match[0])
		}
		return ""
	}

	firstLine, _, _ := strings.Cut(strings.TrimSpace(raw), "\n")
	firstLine = strings.TrimSpace(firstLine)
	if _, ok := ParseVersion(firstLine); ok {
		return normalizeVersionText(firstLine)
	}
	if match := versionTokenRE.FindStringSubmatch(firstLine); len(match) > 1 {
		return normalizeVersionText(match[1])
	}
	return normalizeVersionText(firstLine)
}

func isAllDigits(s string) bool {
	if s == "" {
		return false
	}
	for i := range len(s) {
		if s[i] < '0' || s[i] > '9' {
			return false
		}
	}
	return true
}

func isArchPkgrel(s string) bool {
	if s == "" {
		return false
	}
	hasDigit := false
	for i := range len(s) {
		c := s[i]
		if c >= '0' && c <= '9' {
			hasDigit = true
			continue
		}
		if c == '.' && i > 0 && i < len(s)-1 {
			continue
		}
		return false
	}
	return hasDigit
}

func leadingInt(s string) (int, bool) {
	i := 0
	for i < len(s) && s[i] >= '0' && s[i] <= '9' {
		i++
	}
	if i == 0 {
		return 0, false
	}
	val, err := strconv.Atoi(s[:i])
	if err != nil {
		return 0, false
	}
	return val, true
}
