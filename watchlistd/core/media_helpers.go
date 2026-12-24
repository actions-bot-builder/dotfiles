// Pure media helper predicates shared by server features.

package core

import (
	"context"
	"encoding/base32"
	"encoding/hex"
	"log/slog"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"
)

const IncompleteDownloadSuffix = ".!qb"

func IsReadingType(t MediaType) bool {
	return t == MediaTypeBook || t == MediaTypeManga || t == MediaTypeNovel
}

func ExpandHome(path string) string {
	home := os.Getenv("HOME")
	if path == "" || home == "" {
		return path
	}
	if path == "~" {
		return home
	}
	if strings.HasPrefix(path, "~/") {
		return filepath.Join(home, path[2:])
	}
	return path
}

func IsMediaFileName(name string) bool {
	lower := strings.ToLower(name)
	lower = strings.TrimSuffix(lower, IncompleteDownloadSuffix)
	_, ok := mediaExtensions[filepath.Ext(lower)]
	return ok
}

func isBookFileName(name string) bool {
	_, ok := bookExtensions[filepath.Ext(strings.ToLower(name))]
	return ok
}

func NormalizeInfoHash(value string) string {
	value = strings.ToLower(strings.TrimSpace(value))
	switch len(value) {
	case 40:
		if _, err := hex.DecodeString(value); err == nil {
			return value
		}
	case 32:
		raw, err := base32.StdEncoding.WithPadding(base32.NoPadding).DecodeString(strings.ToUpper(value))
		if err == nil && len(raw) == 20 {
			return hex.EncodeToString(raw)
		}
	}
	return ""
}

func IsHTTPURL(value string) bool {
	lower := strings.ToLower(strings.TrimSpace(value))
	return strings.HasPrefix(lower, "http://") || strings.HasPrefix(lower, "https://")
}

// sameOptional compares pointer values: nil matches nil, and nil never equals
// a set value.
func SameOptional[T comparable](left, right *T) bool {
	if left == nil || right == nil {
		return left == nil && right == nil
	}
	return *left == *right
}

// genreTagOverrides returns the tags the user removed for an item, when the
// configured store persists them. Refreshes that run without a store (unit
// tests, previews) have no overrides to honour.
func GenreTagOverrides(id string) []string {
	store := CurrentEventStore()
	if store == nil {
		return nil
	}
	overrides, err := store.TagOverrides(context.Background(), id)
	if err != nil {
		slog.Warn("Failed to read tag overrides", "id", id, "error", err)
		return nil
	}
	return overrides
}

// equalTagSlices compares two optional tag lists, treating nil and empty as
// the same so a merge that adds nothing does not mark the item changed.
func EqualTagSlices(a, b *[]string) bool {
	left, right := []string{}, []string{}
	if a != nil {
		left = *a
	}
	if b != nil {
		right = *b
	}
	return slices.Equal(left, right)
}

func ReopenAfterNewEpisodes(item *MediaItem, latestAiredDate string) bool {
	if !item.IsTV() || !item.IsCompleted() || latestAiredDate == "" {
		return false
	}
	// Only an episode that aired since the last sync is new to us; the stored air
	// date is what already answered this question.
	if item.LastAirDate == nil || latestAiredDate <= *item.LastAirDate {
		return false
	}
	aired, err := time.Parse(time.DateOnly, latestAiredDate)
	if err != nil {
		return false
	}
	// Comparing against the completion instant treats "aired on the day it was
	// marked" as already covered.
	if item.CompletedAt != nil && !aired.After(*item.CompletedAt) {
		return false
	}
	watched := uint32(0)
	if item.Progress != nil {
		watched = *item.Progress
	}
	if watched > 1 {
		watched--
		item.Progress = &watched
	} else {
		item.Progress = nil
	}
	item.CompletedAt = nil
	return true
}

func IsAnimeTagged(item MediaItem) bool {
	if strings.HasPrefix(item.ID, ProviderPrefixAniList) {
		return true
	}
	for _, list := range []*[]string{item.Tags, item.Genres} {
		if list == nil {
			continue
		}
		for _, tag := range *list {
			if strings.EqualFold(strings.TrimSpace(tag), AnimeTag) {
				return true
			}
		}
	}
	return false
}

// wantsNextSeason reads the per-show "track new seasons" opt-in, which keeps a
// show on the routine scan cadence so its premieres are noticed on time.
func WantsNextSeason(item *MediaItem) bool {
	return item.TrackNextSeason != nil && *item.TrackNextSeason
}

// animeTag marks a title as anime in either the user's tags or the provider's
// genres; matching is case-insensitive.
const AnimeTag = "ANIME"
