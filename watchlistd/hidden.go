// Hidden-id sidecars, keyed by media id and by related title.

package watchlist

import (
	"encoding/json/v2"
	"errors"
	"fmt"
	"os"
	"path/filepath"
)

const (
	hiddenFilename = "hidden.json"
	// Related items the user removed from the Related items feed, keyed by the
	// feed row's item id, so the same id found through another relation stays
	// hidden.
	hiddenRelatedFilename = "hidden_related.json"
)

func readHiddenFile(path string) (map[string]struct{}, error) {
	ids := make(map[string]struct{})
	data, err := os.ReadFile(path)
	if errors.Is(err, os.ErrNotExist) {
		return ids, nil
	}
	if err != nil {
		return nil, fmt.Errorf("read hidden list: %w", err)
	}
	var stored []string
	if err := json.Unmarshal(data, &stored); err != nil {
		return nil, fmt.Errorf("decode hidden list: %w", err)
	}
	if stored == nil {
		return nil, errors.New("hidden list must be a JSON array")
	}
	for _, value := range stored {
		id, valid := cleanMediaID(value)
		if !valid {
			return nil, fmt.Errorf("invalid media ID in hidden list: %q", value)
		}
		ids[id] = struct{}{}
	}
	return ids, nil
}

func writeHiddenFile(path string, ids map[string]struct{}) error {
	if err := writeJSONSidecar(path, sortedIDs(ids)); err != nil {
		return fmt.Errorf("write hidden list: %w", err)
	}
	return nil
}

func loadHiddenList(filename string) ([]string, error) {
	return withStorageLockErr(func() ([]string, error) {
		ids, err := readHiddenFile(filepath.Join(getBaseDir(), filename))
		if err != nil {
			return nil, err
		}
		if len(ids) == 0 {
			return []string{}, nil
		}
		return sortedIDs(ids), nil
	})
}

func setHiddenIn(filename, id string, hidden bool) error {
	unlock, ok := lockStorageFiles()
	if !ok {
		return errStorageUnlocked
	}
	defer unlock()

	path := filepath.Join(getBaseDir(), filename)
	ids, err := readHiddenFile(path)
	if err != nil {
		return err
	}
	_, exists := ids[id]
	if exists == hidden {
		return nil
	}
	if hidden {
		ids[id] = struct{}{}
	} else {
		delete(ids, id)
	}
	return writeHiddenFile(path, ids)
}

func loadHidden() ([]string, error) {
	return loadHiddenList(hiddenFilename)
}

func setHidden(id string, hidden bool) error {
	return setHiddenIn(hiddenFilename, id, hidden)
}

// The set the Related items feed filters against, read once per pass instead
// of taking the storage lock inside the feed loop.
func loadHiddenRelated() (map[string]struct{}, error) {
	return withStorageLockErr(func() (map[string]struct{}, error) {
		return readHiddenFile(filepath.Join(getBaseDir(), hiddenRelatedFilename))
	})
}

func setHiddenRelated(id string, hidden bool) error {
	return setHiddenIn(hiddenRelatedFilename, id, hidden)
}
