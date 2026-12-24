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

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

// A playlist is one JSON file under <config>/mymedia/playlists/, so adding or
// removing a title touches a single small file instead of rewriting the whole
// journal, and a playlist survives an item leaving the watchlist.
const (
	playlistsDirname     = "playlists"
	playlistFileSuffix   = ".json"
	PlaylistNameMaxRunes = 80
)

var (
	ErrPlaylistNotFound = errors.New("playlist not found")
	ErrPlaylistExists   = errors.New("playlist already exists")
	// Request-level rejections: the handlers answer 400, not 500.
	ErrInvalidPlaylistName = errors.New("invalid playlist name")
	ErrInvalidPlaylistItem = errors.New("invalid media ID")
)

type Playlist struct {
	Name    string   `json:"name"`
	ItemIDs []string `json:"item_ids"`
}

func PlaylistsDir() string {
	return filepath.Join(core.GetBaseDir(), playlistsDirname)
}

// cleanPlaylistName trims the name and rejects the ones a file name cannot
// carry. The name is the user-facing label; the file name is derived from it.
func cleanPlaylistName(name string) (string, error) {
	trimmed := strings.TrimSpace(name)
	if trimmed == "" {
		return "", fmt.Errorf("%w: it is empty", ErrInvalidPlaylistName)
	}
	if !utf8.ValidString(trimmed) {
		return "", fmt.Errorf("%w: it is not valid UTF-8", ErrInvalidPlaylistName)
	}
	if len([]rune(trimmed)) > PlaylistNameMaxRunes {
		return "", fmt.Errorf("%w: it is longer than %d characters", ErrInvalidPlaylistName,
			PlaylistNameMaxRunes)
	}
	if len(playlistFilename(trimmed)) > 255 {
		return "", fmt.Errorf("%w: its encoded file name is too long", ErrInvalidPlaylistName)
	}
	if trimmed == "." || trimmed == ".." || strings.ContainsAny(trimmed, `/\`) {
		return "", fmt.Errorf("%w: it cannot contain a path separator", ErrInvalidPlaylistName)
	}
	if strings.ContainsFunc(trimmed, unicode.IsControl) {
		return "", fmt.Errorf("%w: it cannot contain control characters", ErrInvalidPlaylistName)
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

func readPlaylistFile(path string) (Playlist, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return Playlist{}, err
	}
	var stored Playlist
	if err := json.Unmarshal(data, &stored); err != nil {
		return Playlist{}, fmt.Errorf("decode playlist %s: %w", filepath.Base(path), err)
	}
	name, err := cleanPlaylistName(stored.Name)
	if err != nil || name != stored.Name || filepath.Base(path) != playlistFilename(name) {
		return Playlist{}, fmt.Errorf("invalid playlist name in %s", filepath.Base(path))
	}
	ids := make([]string, 0, len(stored.ItemIDs))
	seen := make(map[string]struct{}, len(stored.ItemIDs))
	for _, raw := range stored.ItemIDs {
		id, valid := core.CleanMediaID(raw)
		if !valid {
			return Playlist{}, fmt.Errorf("invalid media ID in playlist %s: %q",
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

func writePlaylistFile(path string, value Playlist) error {
	value.ItemIDs = append([]string{}, value.ItemIDs...)
	sort.Strings(value.ItemIDs)
	if err := core.WriteJSONSidecar(path, value); err != nil {
		return fmt.Errorf("write playlist %s: %w", filepath.Base(path), err)
	}
	return nil
}

func LoadPlaylists() ([]Playlist, error) {
	return core.WithStorageLockErr(func() ([]Playlist, error) {
		entries, err := os.ReadDir(PlaylistsDir())
		if errors.Is(err, os.ErrNotExist) {
			return []Playlist{}, nil
		}
		if err != nil {
			return nil, fmt.Errorf("read playlists directory: %w", err)
		}
		loaded := make([]Playlist, 0, len(entries))
		for _, entry := range entries {
			if entry.IsDir() || !strings.HasSuffix(entry.Name(), playlistFileSuffix) {
				continue
			}
			value, err := readPlaylistFile(filepath.Join(PlaylistsDir(), entry.Name()))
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

func FindPlaylist(name string) (Playlist, error) {
	cleaned, err := cleanPlaylistName(name)
	if err != nil {
		return Playlist{}, err
	}
	path := filepath.Join(PlaylistsDir(), playlistFilename(cleaned))
	value, err := readPlaylistFile(path)
	if errors.Is(err, os.ErrNotExist) {
		return Playlist{}, ErrPlaylistNotFound
	}
	if err == nil && value.Name != cleaned {
		return Playlist{}, ErrPlaylistNotFound
	}
	return value, err
}

func CreatePlaylist(name string) (Playlist, error) {
	cleaned, err := cleanPlaylistName(name)
	if err != nil {
		return Playlist{}, err
	}
	path := filepath.Join(PlaylistsDir(), playlistFilename(cleaned))
	unlock, ok := core.LockStorageFiles()
	if !ok {
		return Playlist{}, core.ErrStorageUnlocked
	}
	defer unlock()

	if _, err := os.Stat(path); err == nil {
		return Playlist{}, ErrPlaylistExists
	} else if !errors.Is(err, os.ErrNotExist) {
		return Playlist{}, fmt.Errorf("stat playlist: %w", err)
	}
	created := Playlist{Name: cleaned, ItemIDs: []string{}}
	if err := writePlaylistFile(path, created); err != nil {
		return Playlist{}, err
	}
	return created, nil
}

func DeletePlaylist(name string) error {
	cleaned, err := cleanPlaylistName(name)
	if err != nil {
		return err
	}
	unlock, ok := core.LockStorageFiles()
	if !ok {
		return core.ErrStorageUnlocked
	}
	defer unlock()

	if _, err := FindPlaylist(cleaned); err != nil {
		return err
	}
	path := filepath.Join(PlaylistsDir(), playlistFilename(cleaned))
	if err := os.Remove(path); err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return ErrPlaylistNotFound
		}
		return fmt.Errorf("remove playlist: %w", err)
	}
	return nil
}

// setPlaylistItems marks every id as present in the playlist or drops it from
// the playlist. Ids that already match are left alone, so a context-menu click
// on a mixed selection only changes what it has to.
func SetPlaylistItems(name string, ids []string, present bool) (Playlist, error) {
	cleaned, err := cleanPlaylistName(name)
	if err != nil {
		return Playlist{}, err
	}
	normalized := make([]string, 0, len(ids))
	for _, raw := range ids {
		id, valid := core.CleanMediaID(raw)
		if !valid {
			return Playlist{}, fmt.Errorf("%w: %q", ErrInvalidPlaylistItem, raw)
		}
		normalized = append(normalized, id)
	}

	unlock, ok := core.LockStorageFiles()
	if !ok {
		return Playlist{}, core.ErrStorageUnlocked
	}
	defer unlock()

	value, err := FindPlaylist(cleaned)
	if err != nil {
		return Playlist{}, err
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
	path := filepath.Join(PlaylistsDir(), playlistFilename(cleaned))
	if err := writePlaylistFile(path, value); err != nil {
		return Playlist{}, err
	}
	sort.Strings(value.ItemIDs)
	return value, nil
}
