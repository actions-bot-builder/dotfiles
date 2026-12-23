// File-per-playlist storage with name validation.

package watchlist

import (
	"encoding/json/v2"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"unicode"
	"unicode/utf8"
)

// A playlist is one JSON file under <config>/mymedia/playlists/, so adding or
// removing a title touches a single small file instead of rewriting the whole
// journal, and a playlist survives an item leaving the watchlist.
const (
	playlistsDirname     = "playlists"
	playlistFileSuffix   = ".json"
	playlistNameMaxRunes = 80
)

var (
	errPlaylistNotFound = errors.New("playlist not found")
	errPlaylistExists   = errors.New("playlist already exists")
	// Request-level rejections: the handlers answer 400, not 500.
	errInvalidPlaylistName = errors.New("invalid playlist name")
	errInvalidPlaylistItem = errors.New("invalid media ID")
)

type playlist struct {
	Name    string   `json:"name"`
	ItemIDs []string `json:"item_ids"`
}

func playlistsDir() string {
	return filepath.Join(getBaseDir(), playlistsDirname)
}

// cleanPlaylistName trims the name and rejects the ones a file name cannot
// carry. The name is the user-facing label; the file name is derived from it.
func cleanPlaylistName(name string) (string, error) {
	trimmed := strings.TrimSpace(name)
	if trimmed == "" {
		return "", fmt.Errorf("%w: it is empty", errInvalidPlaylistName)
	}
	if !utf8.ValidString(trimmed) {
		return "", fmt.Errorf("%w: it is not valid UTF-8", errInvalidPlaylistName)
	}
	if len([]rune(trimmed)) > playlistNameMaxRunes {
		return "", fmt.Errorf("%w: it is longer than %d characters", errInvalidPlaylistName,
			playlistNameMaxRunes)
	}
	if len(playlistFilename(trimmed)) > 255 {
		return "", fmt.Errorf("%w: its encoded file name is too long", errInvalidPlaylistName)
	}
	if trimmed == "." || trimmed == ".." || strings.ContainsAny(trimmed, `/\`) {
		return "", fmt.Errorf("%w: it cannot contain a path separator", errInvalidPlaylistName)
	}
	if strings.ContainsFunc(trimmed, unicode.IsControl) {
		return "", fmt.Errorf("%w: it cannot contain control characters", errInvalidPlaylistName)
	}
	return trimmed, nil
}

// playlistFilename keeps the (cleaned) name readable on disk while replacing
// the characters a file name cannot carry.
func playlistFilename(name string) string {
	var b strings.Builder
	for _, r := range name {
		switch {
		case r == '/' || r == '\\' || unicode.IsSpace(r) || unicode.IsControl(r):
			b.WriteRune('_')
		default:
			b.WriteRune(r)
		}
	}
	return b.String() + playlistFileSuffix
}

func readPlaylistFile(path string) (playlist, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return playlist{}, err
	}
	var stored playlist
	if err := json.Unmarshal(data, &stored); err != nil {
		return playlist{}, fmt.Errorf("decode playlist %s: %w", filepath.Base(path), err)
	}
	name, err := cleanPlaylistName(stored.Name)
	if err != nil || name != stored.Name || filepath.Base(path) != playlistFilename(name) {
		return playlist{}, fmt.Errorf("invalid playlist name in %s", filepath.Base(path))
	}
	ids := make([]string, 0, len(stored.ItemIDs))
	seen := make(map[string]struct{}, len(stored.ItemIDs))
	for _, raw := range stored.ItemIDs {
		id, valid := cleanMediaID(raw)
		if !valid {
			return playlist{}, fmt.Errorf("invalid media ID in playlist %s: %q",
				filepath.Base(path), raw)
		}
		if _, ok := seen[id]; !ok {
			seen[id] = struct{}{}
			ids = append(ids, id)
		}
	}
	sort.Strings(ids)
	stored.ItemIDs = ids
	return stored, nil
}

func writePlaylistFile(path string, value playlist) error {
	value.ItemIDs = append([]string{}, value.ItemIDs...)
	sort.Strings(value.ItemIDs)
	if err := writeJSONSidecar(path, value); err != nil {
		return fmt.Errorf("write playlist %s: %w", filepath.Base(path), err)
	}
	return nil
}

func loadPlaylists() ([]playlist, error) {
	return withStorageLockErr(func() ([]playlist, error) {
		entries, err := os.ReadDir(playlistsDir())
		if errors.Is(err, os.ErrNotExist) {
			return []playlist{}, nil
		}
		if err != nil {
			return nil, fmt.Errorf("read playlists directory: %w", err)
		}
		loaded := make([]playlist, 0, len(entries))
		for _, entry := range entries {
			if entry.IsDir() || !strings.HasSuffix(entry.Name(), playlistFileSuffix) {
				continue
			}
			value, err := readPlaylistFile(filepath.Join(playlistsDir(), entry.Name()))
			if err != nil {
				return nil, err
			}
			loaded = append(loaded, value)
		}
		sort.Slice(loaded, func(i, j int) bool {
			left := strings.ToLower(loaded[i].Name)
			right := strings.ToLower(loaded[j].Name)
			if left == right {
				return loaded[i].Name < loaded[j].Name
			}
			return left < right
		})
		return loaded, nil
	})
}

func findPlaylist(name string) (playlist, error) {
	cleaned, err := cleanPlaylistName(name)
	if err != nil {
		return playlist{}, err
	}
	path := filepath.Join(playlistsDir(), playlistFilename(cleaned))
	value, err := readPlaylistFile(path)
	if errors.Is(err, os.ErrNotExist) {
		return playlist{}, errPlaylistNotFound
	}
	if err == nil && value.Name != cleaned {
		return playlist{}, errPlaylistNotFound
	}
	return value, err
}

func createPlaylist(name string) (playlist, error) {
	cleaned, err := cleanPlaylistName(name)
	if err != nil {
		return playlist{}, err
	}
	path := filepath.Join(playlistsDir(), playlistFilename(cleaned))
	unlock, ok := lockStorageFiles()
	if !ok {
		return playlist{}, errStorageUnlocked
	}
	defer unlock()

	if _, err := os.Stat(path); err == nil {
		return playlist{}, errPlaylistExists
	} else if !errors.Is(err, os.ErrNotExist) {
		return playlist{}, fmt.Errorf("stat playlist: %w", err)
	}
	created := playlist{Name: cleaned, ItemIDs: []string{}}
	if err := writePlaylistFile(path, created); err != nil {
		return playlist{}, err
	}
	return created, nil
}

func deletePlaylist(name string) error {
	cleaned, err := cleanPlaylistName(name)
	if err != nil {
		return err
	}
	unlock, ok := lockStorageFiles()
	if !ok {
		return errStorageUnlocked
	}
	defer unlock()

	if _, err := findPlaylist(cleaned); err != nil {
		return err
	}
	path := filepath.Join(playlistsDir(), playlistFilename(cleaned))
	if err := os.Remove(path); err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return errPlaylistNotFound
		}
		return fmt.Errorf("remove playlist: %w", err)
	}
	return nil
}

// setPlaylistItems marks every id as present in the playlist or drops it from
// the playlist. Ids that already match are left alone, so a context-menu click
// on a mixed selection only changes what it has to.
func setPlaylistItems(name string, ids []string, present bool) (playlist, error) {
	cleaned, err := cleanPlaylistName(name)
	if err != nil {
		return playlist{}, err
	}
	normalized := make([]string, 0, len(ids))
	for _, raw := range ids {
		id, valid := cleanMediaID(raw)
		if !valid {
			return playlist{}, fmt.Errorf("%w: %q", errInvalidPlaylistItem, raw)
		}
		normalized = append(normalized, id)
	}

	unlock, ok := lockStorageFiles()
	if !ok {
		return playlist{}, errStorageUnlocked
	}
	defer unlock()

	value, err := findPlaylist(cleaned)
	if err != nil {
		return playlist{}, err
	}

	members := make(map[string]struct{}, len(value.ItemIDs))
	for _, id := range value.ItemIDs {
		members[id] = struct{}{}
	}
	for _, id := range normalized {
		if present {
			members[id] = struct{}{}
		} else {
			delete(members, id)
		}
	}
	result := make([]string, 0, len(members))
	for id := range members {
		result = append(result, id)
	}
	value.ItemIDs = result
	path := filepath.Join(playlistsDir(), playlistFilename(cleaned))
	if err := writePlaylistFile(path, value); err != nil {
		return playlist{}, err
	}
	sort.Strings(value.ItemIDs)
	return value, nil
}
