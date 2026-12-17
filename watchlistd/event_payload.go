// Typed accessors for the event payload's keyed values.

package watchlist

import (
	"encoding/json/jsontext"
	"time"
)

type eventPayloadKey string

type eventPayloadData map[eventPayloadKey]jsontext.Value

// These payload shapes are both the source for the journal keys and the
// description of each event's on-disk fields. Keeping the tags here makes the
// writer, replay, and compaction key sets follow the same schema.
type itemUpsertPayloadShape struct {
	Item    jsontext.Value `json:"item"`
	Partial bool           `json:"partial"`
}

type metadataEventPayload struct {
	TagSuppressions     []string       `json:"tag_suppressions"`
	ManualMetadata      manualMetadata `json:"manual_metadata"`
	ManualMetadataClear []string       `json:"manual_metadata_clear"`
}

type progressEventPayload struct {
	Progress              *uint32     `json:"progress"`
	Completed             *bool       `json:"completed"`
	CompletedAt           *time.Time  `json:"completed_at"`
	SeasonMark            *seasonMark `json:"season_mark"`
	PremiereStartedSeason *uint32     `json:"premiere_started_season"`
	PremiereStartedDate   *string     `json:"premiere_started_date"`
}

type playbackEventPayload struct {
	Path      string     `json:"path"`
	Position  float64    `json:"position"`
	WatchedAt *time.Time `json:"watched_at"`
}

type backlogEventPayload struct {
	Backlog bool `json:"backlog"`
}

type customOrderEventPayload struct {
	Order []string `json:"order"`
}

var (
	itemUpsertEventPayloadFields = jsonStructFieldsFor(itemUpsertPayloadShape{})
	metadataEventPayloadFields   = jsonStructFieldsFor(metadataEventPayload{})
	progressEventPayloadFields   = jsonStructFieldsFor(progressEventPayload{})
	playbackEventPayloadFields   = jsonStructFieldsFor(playbackEventPayload{})
	backlogEventPayloadFields    = jsonStructFieldsFor(backlogEventPayload{})
	customOrderPayloadFields     = jsonStructFieldsFor(customOrderEventPayload{})

	itemUpsertItemKey         = eventPayloadKey(itemUpsertEventPayloadFields.key("Item"))
	itemUpsertPartialKey      = eventPayloadKey(itemUpsertEventPayloadFields.key("Partial"))
	eventTagSuppressionsKey   = eventPayloadKey(metadataEventPayloadFields.key("TagSuppressions"))
	manualMetadataKey         = eventPayloadKey(metadataEventPayloadFields.key("ManualMetadata"))
	manualMetadataClearKey    = eventPayloadKey(metadataEventPayloadFields.key("ManualMetadataClear"))
	eventProgressKey          = eventPayloadKey(progressEventPayloadFields.key("Progress"))
	eventCompletedKey         = eventPayloadKey(progressEventPayloadFields.key("Completed"))
	eventCompletedAtKey       = eventPayloadKey(progressEventPayloadFields.key("CompletedAt"))
	eventSeasonMarkKey        = eventPayloadKey(progressEventPayloadFields.key("SeasonMark"))
	eventPremiereSeasonKey    = eventPayloadKey(progressEventPayloadFields.key("PremiereStartedSeason"))
	eventPremiereDateKey      = eventPayloadKey(progressEventPayloadFields.key("PremiereStartedDate"))
	eventPlaybackPathKey      = eventPayloadKey(playbackEventPayloadFields.key("Path"))
	eventPlaybackPositionKey  = eventPayloadKey(playbackEventPayloadFields.key("Position"))
	eventPlaybackWatchedAtKey = eventPayloadKey(playbackEventPayloadFields.key("WatchedAt"))
	eventBacklogKey           = eventPayloadKey(backlogEventPayloadFields.key("Backlog"))
	eventOrderKey             = eventPayloadKey(customOrderPayloadFields.key("Order"))
)
