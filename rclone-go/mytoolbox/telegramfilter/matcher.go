// Matches Telegram posts against configured keyword terms.

package telegramfilter

import "strings"

// Matches reports whether any query matches text. A query matches only when
// every term occurs in text, compared case-insensitively.
func Matches(text string, queries [][]string) bool {
	lowerText := strings.ToLower(text)
	for _, query := range queries {
		if len(query) == 0 {
			continue
		}
		matched := true
		for _, term := range query {
			term = strings.TrimSpace(term)
			if term == "" || !strings.Contains(lowerText, strings.ToLower(term)) {
				matched = false
				break
			}
		}
		if matched {
			return true
		}
	}
	return false
}
