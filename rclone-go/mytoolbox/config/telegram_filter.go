// Normalizes Telegram channel filter configuration.

package config

import (
	"fmt"
	"net/url"
	"regexp"
	"strings"
)

var telegramChannelRE = regexp.MustCompile(`^[A-Za-z][A-Za-z0-9_]{1,31}$`)

// NormalizeTelegramChannel accepts a public channel username, @username, or
// t.me URL and returns the lowercase username used in preview URLs and state.
func NormalizeTelegramChannel(raw string) (string, error) {
	value := strings.TrimSpace(raw)
	if value == "" {
		return "", fmt.Errorf("must not be empty")
	}

	lower := strings.ToLower(value)
	if strings.Contains(value, "://") ||
		strings.HasPrefix(lower, "t.me/") ||
		strings.HasPrefix(lower, "www.t.me/") ||
		strings.HasPrefix(lower, "telegram.me/") ||
		strings.HasPrefix(lower, "www.telegram.me/") {
		if !strings.Contains(value, "://") {
			value = "https://" + value
		}
		parsed, err := url.Parse(value)
		if err != nil {
			return "", fmt.Errorf("invalid URL %q: %w", raw, err)
		}
		host := strings.TrimPrefix(strings.ToLower(parsed.Hostname()), "www.")
		if host != "t.me" && host != "telegram.me" {
			return "", fmt.Errorf("unsupported host %q", parsed.Hostname())
		}
		path := strings.Trim(parsed.Path, "/")
		path = strings.TrimPrefix(path, "s/")
		channel, _, _ := strings.Cut(path, "/")
		value = channel
	}

	value = strings.TrimPrefix(strings.TrimSpace(value), "@")
	if strings.EqualFold(value, "joinchat") || strings.HasPrefix(value, "+") {
		return "", fmt.Errorf("invite links are not public channels")
	}
	if !telegramChannelRE.MatchString(value) {
		return "", fmt.Errorf("invalid public channel username %q", raw)
	}
	return strings.ToLower(value), nil
}

// Validate checks the Telegram filter's structural invariants.
func (c TelegramFilterConfig) Validate() error {
	var problems []string

	if c.PollingInterval <= 0 {
		problems = append(problems, "telegram.filter.polling_interval must be greater than 0")
	}
	if c.Enabled && len(c.Channels) == 0 {
		problems = append(problems, "telegram.filter.enabled requires at least one telegram.filter.channels entry")
	}
	if c.Enabled && len(c.Queries) == 0 {
		problems = append(problems, "telegram.filter.enabled requires at least one telegram.filter.queries entry")
	}

	seenChannels := make(map[string]struct{}, len(c.Channels))
	for idx, channel := range c.Channels {
		prefix := fmt.Sprintf("telegram.filter.channels[%d]", idx)
		if strings.TrimSpace(channel) == "" {
			problems = append(problems, prefix+" must not be empty")
			continue
		}
		if !telegramChannelRE.MatchString(channel) {
			problems = append(problems, fmt.Sprintf("%s %q is not a valid public channel username", prefix, channel))
			continue
		}
		key := strings.ToLower(channel)
		if _, exists := seenChannels[key]; exists {
			problems = append(problems, fmt.Sprintf("%s %q is duplicated", prefix, channel))
		}
		seenChannels[key] = struct{}{}
	}

	for idx, query := range c.Queries {
		prefix := fmt.Sprintf("telegram.filter.queries[%d]", idx)
		if len(query) == 0 {
			problems = append(problems, prefix+" must contain at least one term")
			continue
		}
		seenTerms := make(map[string]struct{}, len(query))
		for termIdx, term := range query {
			trimmed := strings.TrimSpace(term)
			if trimmed == "" {
				problems = append(problems, fmt.Sprintf("%s[%d] must not be empty", prefix, termIdx))
				continue
			}
			key := strings.ToLower(trimmed)
			if _, exists := seenTerms[key]; exists {
				problems = append(problems, fmt.Sprintf("%s[%d] %q is duplicated", prefix, termIdx, trimmed))
			}
			seenTerms[key] = struct{}{}
		}
	}

	if len(problems) > 0 {
		return fmt.Errorf("%s", strings.Join(problems, "; "))
	}
	return nil
}
