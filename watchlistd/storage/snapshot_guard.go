// Unknown-field detection, quarantine and recovery for corrupt state.

package storage

import (
	"encoding/json/jsontext"
	"encoding/json/v2"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"

	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
)

var (
	snapshotJSONStructFields = core.JsonStructFieldsFor(core.Snapshot{})
	snapshotJSONFields       = snapshotJSONStructFields.Names()
	mediaItemJSONFields      = core.MediaItemJSONStructFields.Names()
	snapshotItemsFieldName   = snapshotJSONStructFields.Key("Items")
	snapshotTrashFieldName   = snapshotJSONStructFields.Key("Trash")
	knownEventPayloadFields  = map[core.EventType][]core.EventPayloadKey{
		core.EventItemUpsert:         {core.ItemUpsertItemKey, core.ItemUpsertPartialKey, core.EventTagSuppressionsKey, core.ManualMetadataKey, core.ManualMetadataClearKey},
		core.EventPatchReceipt:       {core.EventTagSuppressionsKey, core.ManualMetadataKey, core.ManualMetadataClearKey},
		core.EventTagSuppressionsSet: {core.EventTagSuppressionsKey},
		core.EventItemProgressSet:    {core.EventProgressKey, core.EventCompletedKey, core.EventCompletedAtKey, core.EventPremiereSeasonKey, core.EventPremiereDateKey, core.EventSeasonMarkKey},
		core.EventItemPlaybackSet:    {core.EventPlaybackPathKey, core.EventPlaybackPositionKey, core.EventPlaybackWatchedAtKey},
		core.EventItemBacklogSet:     {core.EventBacklogKey},
		core.EventItemDeleted:        {}, core.EventItemRestored: {}, core.EventItemPurged: {},
		core.EventIgnoredAdd: {}, core.EventIgnoredRemove: {},
		core.EventCustomOrderSet: {core.EventOrderKey},
	}
)

func snapshotUnknownField(data []byte) string {
	var root map[string]jsontext.Value
	if err := json.Unmarshal(data, &root); err != nil {
		return ""
	}
	for name := range root {
		if _, known := snapshotJSONFields[name]; !known {
			return "snapshot member " + name
		}
	}
	for _, section := range []string{snapshotItemsFieldName, snapshotTrashFieldName} {
		raw, found := root[section]
		if !found || len(raw) == 0 {
			continue
		}
		var items []map[string]jsontext.Value
		if err := json.Unmarshal(raw, &items); err != nil {
			continue
		}
		for index, item := range items {
			for name := range item {
				if _, known := mediaItemJSONFields[name]; !known {
					return fmt.Sprintf("%s[%d] member %s", section, index, name)
				}
			}
		}
	}
	return ""
}

// eventUnknownItemField reports the first item member an upsert carries that a
// typed MediaItem would discard, such as a field a newer build added.
func eventUnknownItemField(event core.Event) string {
	if event.Type != core.EventItemUpsert {
		return ""
	}
	raw, found := event.Payload[core.ItemUpsertItemKey]
	if !found || len(raw) == 0 {
		return ""
	}
	var item map[string]jsontext.Value
	if err := json.Unmarshal(raw, &item); err != nil {
		return ""
	}
	for name := range item {
		if _, known := mediaItemJSONFields[name]; !known {
			return name
		}
	}
	return ""
}

func eventUnknownField(event core.Event) string {
	if len(event.UnknownFields) > 0 {
		return "event." + event.UnknownFields[0]
	}

	known, ok := knownEventPayloadFields[event.Type]
	if !ok {
		return ""
	}
	for name := range event.Payload {
		if !slices.Contains(known, name) {
			return "payload." + string(name)
		}
	}
	return eventUnknownItemField(event)
}

func quarantineCorruptFile(rootDir, recoveryDirName, prefix, path string, ignoreMissing bool) (string, error) {
	recoveryPath, err := omnitray.QuarantineFile(path, filepath.Join(rootDir, recoveryDirName), prefix, ".json")
	if ignoreMissing && errors.Is(err, os.ErrNotExist) {
		return recoveryPath, nil
	}
	return recoveryPath, err
}

func syncDirectories(dirs ...string) error {
	for _, dir := range dirs {
		if err := omnitray.SyncDir(dir); err != nil {
			return err
		}
	}
	return nil
}

// Blocks persisting an accidental empty state when journals are unreadable.
func ensureRecoverableState(rootDir string, journalEvents int, skipped uint64) error {
	if journalEvents > 0 || skipped == 0 {
		return nil
	}
	entries, err := os.ReadDir(filepath.Join(rootDir, SnapshotRecoveryDirName))
	if err != nil {
		return nil
	}
	for _, entry := range entries {
		if entry.IsDir() {
			continue
		}
		return fmt.Errorf("watchlist snapshot was quarantined but no event journal lines could be read (%d unreadable lines preserved under %s/events)", skipped, rootDir)
	}
	return nil
}

func hasEventJournals(rootDir string) bool {
	eventDir := filepath.Join(rootDir, EventsDirName)
	entries, err := os.ReadDir(eventDir)
	if err != nil {
		return false
	}
	for _, entry := range entries {
		if !entry.IsDir() && strings.HasSuffix(entry.Name(), JournalFileExt) {
			return true
		}
	}
	archiveEntries, err := os.ReadDir(filepath.Join(eventDir, journalArchiveDirName))
	if err != nil {
		return false
	}
	for _, nodeDir := range archiveEntries {
		if !nodeDir.IsDir() {
			continue
		}
		files, err := os.ReadDir(filepath.Join(eventDir, journalArchiveDirName, nodeDir.Name()))
		if err != nil {
			continue
		}
		for _, file := range files {
			if !file.IsDir() && strings.HasSuffix(file.Name(), JournalFileExt) {
				return true
			}
		}
	}
	return false
}

func hasQuarantinedSnapshot(rootDir string) (bool, error) {
	entries, err := os.ReadDir(filepath.Join(rootDir, SnapshotRecoveryDirName))
	if errors.Is(err, os.ErrNotExist) {
		return false, nil
	}
	if err != nil {
		return false, err
	}
	return len(entries) > 0, nil
}

func hasEventJournalData(rootDir string) bool {
	if !hasEventJournals(rootDir) {
		return false
	}
	found := false
	_ = filepath.WalkDir(filepath.Join(rootDir, EventsDirName), func(path string, entry os.DirEntry, err error) error {
		if err != nil || entry.IsDir() || filepath.Ext(entry.Name()) != JournalFileExt {
			return nil
		}
		info, statErr := entry.Info()
		if statErr == nil && info.Size() > 0 {
			found = true
			return filepath.SkipAll
		}
		return nil
	})
	return found
}
