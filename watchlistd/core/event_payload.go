// Typed accessors for the event payload's keyed values.

package core

import (
	"encoding/json/jsontext"
	"time"
)

type EventPayloadKey string

type EventPayloadData map[EventPayloadKey]jsontext.Value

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
	SeasonMark            *SeasonMark `json:"season_mark"`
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
	itemUpsertEventPayloadFields = JsonStructFieldsFor(itemUpsertPayloadShape{})
	metadataEventPayloadFields   = JsonStructFieldsFor(metadataEventPayload{})
	progressEventPayloadFields   = JsonStructFieldsFor(progressEventPayload{})
	playbackEventPayloadFields   = JsonStructFieldsFor(playbackEventPayload{})
	backlogEventPayloadFields    = JsonStructFieldsFor(backlogEventPayload{})
	customOrderPayloadFields     = JsonStructFieldsFor(customOrderEventPayload{})

	ItemUpsertItemKey         = EventPayloadKey(itemUpsertEventPayloadFields.Key("Item"))
	ItemUpsertPartialKey      = EventPayloadKey(itemUpsertEventPayloadFields.Key("Partial"))
	EventTagSuppressionsKey   = EventPayloadKey(metadataEventPayloadFields.Key("TagSuppressions"))
	ManualMetadataKey         = EventPayloadKey(metadataEventPayloadFields.Key("ManualMetadata"))
	ManualMetadataClearKey    = EventPayloadKey(metadataEventPayloadFields.Key("ManualMetadataClear"))
	EventProgressKey          = EventPayloadKey(progressEventPayloadFields.Key("Progress"))
	EventCompletedKey         = EventPayloadKey(progressEventPayloadFields.Key("Completed"))
	EventCompletedAtKey       = EventPayloadKey(progressEventPayloadFields.Key("CompletedAt"))
	EventSeasonMarkKey        = EventPayloadKey(progressEventPayloadFields.Key("SeasonMark"))
	EventPremiereSeasonKey    = EventPayloadKey(progressEventPayloadFields.Key("PremiereStartedSeason"))
	EventPremiereDateKey      = EventPayloadKey(progressEventPayloadFields.Key("PremiereStartedDate"))
	EventPlaybackPathKey      = EventPayloadKey(playbackEventPayloadFields.Key("Path"))
	EventPlaybackPositionKey  = EventPayloadKey(playbackEventPayloadFields.Key("Position"))
	EventPlaybackWatchedAtKey = EventPayloadKey(playbackEventPayloadFields.Key("WatchedAt"))
	EventBacklogKey           = EventPayloadKey(backlogEventPayloadFields.Key("Backlog"))
	EventOrderKey             = EventPayloadKey(customOrderPayloadFields.Key("Order"))
)
