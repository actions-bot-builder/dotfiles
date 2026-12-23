// Event types, payload keys, ordering and validation.

package watchlist

import (
	"cmp"
	"crypto/rand"
	"encoding/hex"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"errors"
	"fmt"
	"log/slog"
	"maps"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"time"

	"github.com/samber/lo"
)

type EventType string

const (
	EventItemUpsert      EventType = "ITEM_UPSERT"
	EventItemProgressSet EventType = "ITEM_PROGRESS_SET"
	// Legacy event from before playback moved to history/<host>.json; kept so old
	// journals keep validating, but ignored and never written.
	EventItemPlaybackSet    EventType = "ITEM_PLAYBACK_SET"
	EventItemBacklogSet     EventType = "ITEM_BACKLOG_SET"
	EventItemDeleted        EventType = "ITEM_DELETED"
	EventItemRestored       EventType = "ITEM_RESTORED"
	EventItemPurged         EventType = "ITEM_PURGED"
	EventIgnoredAdd         EventType = "IGNORED_ADD"
	EventIgnoredRemove      EventType = "IGNORED_REMOVE"
	EventCustomOrderSet     EventType = "CUSTOM_ORDER_SET"
	EventPatchReceipt       EventType = "PATCH_RECEIPT"
	EventTagSuppressionsSet EventType = "TAG_SUPPRESSIONS_SET"
)

func (event Event) isPartialItemUpsert() bool {
	return event.Type == EventItemUpsert && event.Payload[itemUpsertPartialKey].Kind() == jsontext.KindTrue
}

func itemUpsertPayload(item jsontext.Value, partial bool) eventPayloadData {
	return eventPayloadData{
		itemUpsertItemKey:    item,
		itemUpsertPartialKey: jsontext.Value(strconv.FormatBool(partial)),
	}
}

// mediaIDPattern accepts namespaced provider ids: tt1234567, ol:OL123W,
// al:manga:30013, igdb:119171.
var mediaIDPattern = regexp.MustCompile(`^[a-zA-Z0-9_\-:]+$`)

// DATA CONTRACT: the journal's on-disk line format, written by every past build.
// Renaming a field strands all stored history; additive only.
type Event struct {
	ID            string           `json:"id"`
	Lamport       uint64           `json:"lamport"`
	Sequence      uint64           `json:"sequence"`
	Timestamp     time.Time        `json:"timestamp"`
	NodeID        string           `json:"node_id"`
	Type          EventType        `json:"type"`
	ItemID        string           `json:"item_id"`
	Payload       eventPayloadData `json:"payload"`
	OperationID   string           `json:"operation_id,omitzero"`
	Fingerprint   string           `json:"operation_fingerprint,omitzero"`
	unknownFields []string         `json:"-"`
}

func decodeEvent(data []byte) (Event, error) {
	var event Event
	if err := json.Unmarshal(data, &event); err != nil {
		return Event{}, err
	}
	var members map[string]jsontext.Value
	if err := json.Unmarshal(data, &members); err != nil {
		return Event{}, err
	}
	for name := range members {
		if _, known := eventJSONFields[name]; !known {
			event.unknownFields = append(event.unknownFields, name)
		}
	}
	slices.Sort(event.unknownFields)
	return event, nil
}

func CompareEvents(left, right Event) int {
	if compared := cmp.Compare(left.Lamport, right.Lamport); compared != 0 {
		return compared
	}
	if compared := left.Timestamp.Compare(right.Timestamp); compared != 0 {
		return compared
	}
	if compared := strings.Compare(left.NodeID, right.NodeID); compared != 0 {
		return compared
	}
	return strings.Compare(left.ID, right.ID)
}

func validateEvent(event Event) error {
	if event.ID == "" {
		return errors.New("event id is required")
	}
	if event.Lamport == 0 {
		return errors.New("event lamport clock must be greater than zero")
	}
	if event.Sequence == 0 {
		return errors.New("event sequence must be greater than zero")
	}
	if event.Timestamp.IsZero() {
		return errors.New("event timestamp is required")
	}
	if !validNodeID(event.NodeID) {
		return fmt.Errorf("invalid event node id %q", event.NodeID)
	}
	if event.Type == "" {
		return errors.New("event type is required")
	}
	if event.Type != EventCustomOrderSet && !mediaIDPattern.MatchString(cleanID(event.ItemID)) {
		return fmt.Errorf("invalid media id %q", event.ItemID)
	}
	if event.Payload == nil {
		return errors.New("event payload is required")
	}
	if (event.OperationID == "") != (event.Fingerprint == "") {
		return errors.New("operation id and fingerprint must be provided together")
	}
	if event.Type == EventPatchReceipt && event.OperationID == "" {
		return errors.New("patch receipt event requires an operation id")
	}
	return nil
}

func validNodeID(nodeID string) bool {
	return nodeID != "" && nodeID != "." && nodeID != ".." &&
		!strings.ContainsAny(nodeID, "/\\\x00")
}

func newEventID() (string, error) {
	var bytes [16]byte
	if _, err := rand.Read(bytes[:]); err != nil {
		return "", fmt.Errorf("generate event id: %w", err)
	}
	return hex.EncodeToString(bytes[:]), nil
}

type WatchlistState struct {
	Items             map[string]MediaItem
	Trash             map[string]MediaItem
	Ignored           map[string]struct{}
	CustomOrder       []string
	OperationReceipts map[string]string
	TagSuppressions   map[string][]string
	ManualMetadata    map[string]manualMetadata
}

func cloneWatchlistState(state WatchlistState) WatchlistState {
	return WatchlistState{
		Items:             lo.MapValues(state.Items, func(item MediaItem, _ string) MediaItem { return cloneMediaItem(item) }),
		Trash:             lo.MapValues(state.Trash, func(item MediaItem, _ string) MediaItem { return cloneMediaItem(item) }),
		Ignored:           lo.Assign(map[string]struct{}{}, state.Ignored),
		CustomOrder:       slices.Clone(state.CustomOrder),
		OperationReceipts: lo.Assign(map[string]string{}, state.OperationReceipts),
		ManualMetadata:    cloneManualMetadata(state.ManualMetadata),
		TagSuppressions: lo.MapValues(state.TagSuppressions, func(tags []string, _ string) []string {
			return slices.Clone(tags)
		}),
	}
}

func clonePointer[T any](value *T) *T {
	if value == nil {
		return nil
	}
	cloned := *value
	return &cloned
}

// Replaying history must reproduce the original change time, not the load time.
func stampUpdatedAt(item *MediaItem, at time.Time) {
	if at.IsZero() {
		return
	}
	at = at.UTC()
	if item.UpdatedAt == nil || at.After(*item.UpdatedAt) {
		item.UpdatedAt = &at
	}
}

// cloneStringSlice preserves the nil vs empty distinction.
func cloneStringSlice(values *[]string) *[]string {
	if values == nil {
		return nil
	}
	cloned := slices.Clone(*values)
	return &cloned
}

func emptyWatchlistState() WatchlistState {
	return WatchlistState{
		Items:             make(map[string]MediaItem),
		Trash:             make(map[string]MediaItem),
		Ignored:           make(map[string]struct{}),
		OperationReceipts: make(map[string]string),
		TagSuppressions:   make(map[string][]string),
	}
}

func sortedItems(items map[string]MediaItem) []MediaItem {
	return slices.SortedFunc(maps.Values(items), func(left, right MediaItem) int {
		return strings.Compare(left.ID, right.ID)
	})
}

func sortedIDs(ids map[string]struct{}) []string {
	return slices.Sorted(maps.Keys(ids))
}

func ReplayEvents(events []Event) (WatchlistState, error) {
	state := emptyWatchlistState()
	skipped := replayEventsIntoState(&state, events)
	if skipped > 0 {
		return state, fmt.Errorf("replay refused %d unappliable event(s)", skipped)
	}
	return state, nil
}

func replayEventsIntoState(state *WatchlistState, events []Event) uint64 {
	skipped, _ := replayEventsIntoStateDetailed(state, events)
	return skipped
}

// Replays in total order, deferring dependent events until their base exists.
func replayEventsIntoStateDetailed(state *WatchlistState, events []Event) (uint64, map[string]struct{}) {
	ordered := slices.Clone(events)
	slices.SortFunc(ordered, CompareEvents)
	unique := lo.UniqBy(ordered, func(event Event) string { return event.ID })
	refused := make(map[string]struct{})
	lastErrs := make(map[string]error)
	deferred := make(map[string][]Event)
	var skipped uint64

	flushDeferred := func(id string) {
		pending := deferred[id]
		for len(pending) > 0 {
			var retry []Event
			for _, event := range pending {
				if err := applyEvent(state, event); err != nil {
					lastErrs[event.ID] = err
					retry = append(retry, event)
					continue
				}
				delete(lastErrs, event.ID)
			}
			if len(retry) == len(pending) {
				deferred[id] = retry
				return
			}
			pending = retry
		}
		delete(deferred, id)
	}

	for _, event := range unique {
		if err := applyEvent(state, event); err != nil {
			lastErrs[event.ID] = err
			id := cleanID(event.ItemID)
			deferred[id] = append(deferred[id], event)
			continue
		}
		delete(lastErrs, event.ID)
		if id := cleanID(event.ItemID); id != "" {
			flushDeferred(id)
		}
	}

	var remaining []Event
	for _, pending := range deferred {
		remaining = append(remaining, pending...)
	}
	slices.SortFunc(remaining, CompareEvents)
	for _, event := range remaining {
		slog.Warn("Skipping unappliable watchlist event", "event_id", event.ID, "type", event.Type, "error", lastErrs[event.ID])
		skipped++
		refused[event.ID] = struct{}{}
	}
	return skipped, refused
}

func itemFromState(state *WatchlistState, id string) (MediaItem, bool, bool) {
	if item, ok := state.Items[id]; ok {
		return item, true, false
	}
	item, ok := state.Trash[id]
	return item, ok, ok
}

func storeItem(state *WatchlistState, id string, item MediaItem, trashed bool) {
	if trashed {
		state.Trash[id] = item
		return
	}
	state.Items[id] = item
}

// An ignored (purged) id makes later mutations no-ops instead of unknown-item errors.
func missingItemIsTerminal(state *WatchlistState, id string) bool {
	_, ignored := state.Ignored[id]
	return ignored
}

const jsonNullLiteral = "null"

var jsonNullValue = jsontext.Value(jsonNullLiteral)

// payloadClearsField reports an explicit JSON null, the only value a progress
// event uses for a field it clears.
func payloadClearsField(raw jsontext.Value) bool {
	return len(raw) > 0 && strings.TrimSpace(string(raw)) == jsonNullLiteral
}

func mergeItemPayload(existing MediaItem, payload jsontext.Value, id string) (MediaItem, error) {
	var mergedFields map[string]jsontext.Value
	current, err := json.Marshal(existing)
	if err != nil {
		return MediaItem{}, err
	}
	if err := json.Unmarshal(current, &mergedFields); err != nil {
		return MediaItem{}, err
	}
	if mergedFields == nil {
		mergedFields = make(map[string]jsontext.Value)
	}
	var updates map[string]jsontext.Value
	if err := json.Unmarshal(payload, &updates); err != nil {
		return MediaItem{}, err
	}
	for key, value := range updates {
		if key != mediaItemIDFieldName {
			mergedFields[key] = value
		}
	}
	merged, err := json.Marshal(mergedFields)
	if err != nil {
		return MediaItem{}, err
	}
	var item MediaItem
	if err := json.Unmarshal(merged, &item); err != nil {
		return MediaItem{}, err
	}
	item.ID = id
	return item, nil
}
