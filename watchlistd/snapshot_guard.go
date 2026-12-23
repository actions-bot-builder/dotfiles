// Unknown-field detection, quarantine and recovery for corrupt state.

package watchlist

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
)

var (
	snapshotJSONStructFields  = jsonStructFieldsFor(Snapshot{})
	snapshotJSONFields        = snapshotJSONStructFields.names()
	mediaItemJSONStructFields = jsonStructFieldsFor(MediaItem{})
	mediaItemJSONFields       = mediaItemJSONStructFields.names()
	mediaItemIDFieldName      = mediaItemJSONStructFields.key("ID")
	eventJSONFields           = jsonFieldNames(Event{})
	snapshotItemsFieldName    = snapshotJSONStructFields.key("Items")
	snapshotTrashFieldName    = snapshotJSONStructFields.key("Trash")
	knownEventPayloadFields   = map[EventType][]eventPayloadKey{
		EventItemUpsert:         {itemUpsertItemKey, itemUpsertPartialKey, eventTagSuppressionsKey, manualMetadataKey, manualMetadataClearKey},
		EventPatchReceipt:       {eventTagSuppressionsKey, manualMetadataKey, manualMetadataClearKey},
		EventTagSuppressionsSet: {eventTagSuppressionsKey},
		EventItemProgressSet:    {eventProgressKey, eventCompletedKey, eventCompletedAtKey, eventPremiereSeasonKey, eventPremiereDateKey, eventSeasonMarkKey},
		EventItemPlaybackSet:    {eventPlaybackPathKey, eventPlaybackPositionKey, eventPlaybackWatchedAtKey},
		EventItemBacklogSet:     {eventBacklogKey},
		EventItemDeleted:        {}, EventItemRestored: {}, EventItemPurged: {},
		EventIgnoredAdd: {}, EventIgnoredRemove: {},
		EventCustomOrderSet: {eventOrderKey},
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
func eventUnknownItemField(event Event) string {
	if event.Type != EventItemUpsert {
		return ""
	}
	raw, found := event.Payload[itemUpsertItemKey]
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

func eventUnknownField(event Event) string {
	if len(event.unknownFields) > 0 {
		return "event." + event.unknownFields[0]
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
	entries, err := os.ReadDir(filepath.Join(rootDir, snapshotRecoveryDirName))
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
	eventDir := filepath.Join(rootDir, eventsDirName)
	entries, err := os.ReadDir(eventDir)
	if err != nil {
		return false
	}
	for _, entry := range entries {
		if !entry.IsDir() && strings.HasSuffix(entry.Name(), journalFileExt) {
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
			if !file.IsDir() && strings.HasSuffix(file.Name(), journalFileExt) {
				return true
			}
		}
	}
	return false
}

func hasQuarantinedSnapshot(rootDir string) (bool, error) {
	entries, err := os.ReadDir(filepath.Join(rootDir, snapshotRecoveryDirName))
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
	_ = filepath.WalkDir(filepath.Join(rootDir, eventsDirName), func(path string, entry os.DirEntry, err error) error {
		if err != nil || entry.IsDir() || filepath.Ext(entry.Name()) != journalFileExt {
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
