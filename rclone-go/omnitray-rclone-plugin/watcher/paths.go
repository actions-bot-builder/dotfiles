// Watcher exclude-prefix normalization and path filtering.

package watcher

import (
	"strings"

	"github.com/bmatcuk/doublestar/v4"
)

// NormalizeWatcherExcludePrefix converts an exclusion pattern into an absolute prefix path.
func NormalizeWatcherExcludePrefix(remoteRoot, pattern string) string {
	p := strings.TrimPrefix(pattern, "./")
	globIdx := -1
	for i, c := range p {
		if c == '*' || c == '?' {
			globIdx = i
			break
		}
	}
	if globIdx >= 0 {
		prefix, suffix := p[:globIdx], p[globIdx:]
		switch suffix {
		case "*", "/*", "**", "/**", "/**/*", "/**/", "**/*":
			clean := strings.TrimRight(prefix, "/")
			if clean == "" {
				return strings.TrimRight(remoteRoot, "/")
			}
			return strings.TrimRight(remoteRoot, "/") + "/" + clean
		}
		return strings.TrimRight(remoteRoot, "/") + "/" + strings.TrimRight(p, "/")
	}
	if p == "" {
		return strings.TrimRight(remoteRoot, "/")
	}
	return strings.TrimRight(remoteRoot, "/") + "/" + strings.TrimRight(p, "/")
}

// PathIsExcluded matches a path against exclusion prefixes: plain strings use
// prefix matching; globs use doublestar and exclude the match plus all children.
func PathIsExcluded(path string, excludedPrefixes []string) bool {
	for _, prefix := range excludedPrefixes {
		if strings.ContainsAny(prefix, "*?") {
			if globExcluded(path, prefix) {
				return true
			}
			continue
		}
		if path == prefix || strings.HasPrefix(path, prefix+"/") {
			return true
		}
	}
	return false
}

func globExcluded(path, pattern string) bool {
	normPath := strings.ReplaceAll(path, "\\", "/")
	normPattern := strings.ReplaceAll(pattern, "\\", "/")

	// Prefix semantics: match the pattern itself and pattern+"/**", so an
	// ancestor match excludes the path and all its descendants.
	if matched, _ := doublestar.Match(normPattern, normPath); matched {
		return true
	}
	prefixPattern := strings.TrimRight(normPattern, "/") + "/**"
	matched, _ := doublestar.Match(prefixPattern, normPath)
	return matched
}
