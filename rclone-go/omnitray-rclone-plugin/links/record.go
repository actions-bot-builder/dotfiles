// Package links reads the public-link records written by the Dolphin plugin
// (one JSON file per rclone target under the dotfiles-sync checkout) and drops
// the records whose share the provider no longer serves.
package links

import (
	"cmp"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"
)

// Record is the on-disk shape of one rclone-links/<id>.json file. The Dolphin
// plugin writes it, the MyToolbox plasmoid and the overlay plugin read it, so
// field names are a contract.
type Record struct {
	Remote     string `json:"remote"`
	RemoteRoot string `json:"remote_root"`
	RemotePath string `json:"remote_path"`
	Target     string `json:"target"`
	Backend    string `json:"backend"`
	Hostname   string `json:"hostname"`
	LocalPath  string `json:"local_path"`
	URL        string `json:"url"`
	CreatedAt  string `json:"created_at"`
	Expire     string `json:"expire"`
}

// Records returns every valid record in dir, sorted by target then remote so
// the status widget renders a stable list between refreshes. A missing store
// yields an empty slice: having no links is not an error.
func Records(dir string) []Record {
	entries := readAll(dir)
	records := make([]Record, 0, len(entries))
	for _, entry := range entries {
		records = append(records, entry.Record)
	}
	slices.SortFunc(records, func(a, b Record) int {
		if byTarget := cmp.Compare(a.Target, b.Target); byTarget != 0 {
			return byTarget
		}
		return cmp.Compare(a.Remote, b.Remote)
	})
	return records
}

// entry pairs a decoded record with the file holding it.
type entry struct {
	Name   string
	Record Record
}

// readAll returns every valid record in dir. A malformed or half-written file is
// skipped rather than failing the read: one bad record must not hide the rest.
func readAll(dir string) []entry {
	if strings.TrimSpace(dir) == "" {
		return nil
	}

	names, err := filepath.Glob(filepath.Join(dir, "*.json"))
	if err != nil {
		return nil
	}

	entries := make([]entry, 0, len(names))
	for _, path := range names {
		name := filepath.Base(path)
		if record, ok := readEntry(dir, name); ok {
			entries = append(entries, entry{Name: name, Record: record})
		}
	}
	return entries
}

// readEntry decodes one record by file name, so a sweep can confirm the file
// still holds the URL it probed before deleting it.
func readEntry(dir, name string) (Record, bool) {
	data, err := os.ReadFile(filepath.Join(dir, name))
	if err != nil {
		return Record{}, false
	}
	var record Record
	if err := json.Unmarshal(data, &record); err != nil || !record.valid() {
		return Record{}, false
	}
	return record, true
}

func (r Record) valid() bool {
	return strings.TrimSpace(r.Target) != "" && strings.TrimSpace(r.URL) != ""
}

// remove deletes the file backing an entry.
func remove(dir, name string) error {
	if name == "" {
		return fmt.Errorf("link record name is empty")
	}
	if err := os.Remove(filepath.Join(dir, name)); err != nil {
		return fmt.Errorf("remove link record %s: %w", name, err)
	}
	return nil
}
