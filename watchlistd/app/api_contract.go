// Constructors for the generated contract's error bodies, and the domain-item to contract-item mapping every item response uses.

package app

import (
	"context"
	"fmt"
	"log/slog"
	"math"
	"net/http"
	"time"

	catalogue "github.com/actions-bot-builder/dotfiles/watchlistd/catalogue"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	lan "github.com/actions-bot-builder/dotfiles/watchlistd/media/lan"
	rules "github.com/actions-bot-builder/dotfiles/watchlistd/rules"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

func CreateItemPayloadFromInput(input watchlistapi.CreateItemInput) (core.CreateItemPayload, error) {
	payload := core.CreateItemPayload{
		ID:          input.Id,
		Type:        core.MediaType(input.Type),
		Title:       lo.FromPtr(input.Title),
		Creator:     input.Creator,
		ReleaseDate: input.ReleaseDate,
		Notes:       input.Notes,
		Synopsis:    input.Synopsis,
		CoverURL:    input.CoverUrl,
		Tags:        input.Tags,
		Genres:      input.Genres,
		Completed:   input.Completed,
		CompletedAt: input.CompletedAt,
		IsBacklog:   input.IsBacklog,
		IsIgnored:   input.IsIgnored,
		UnitName:    input.UnitName,
	}
	if !payload.Type.Valid() {
		return core.CreateItemPayload{}, fmt.Errorf("unsupported media type %q", input.Type)
	}
	var err error
	if payload.Progress, err = ContractUnitPtr(input.Progress, ContractUnitFieldProgress); err != nil {
		return core.CreateItemPayload{}, err
	}
	if payload.TotalUnits, err = ContractUnitPtr(input.TotalUnits, ContractUnitFieldTotalUnits); err != nil {
		return core.CreateItemPayload{}, err
	}
	return payload, nil
}

type contractUnitField string

var (
	createItemInputJSONStructFields = core.JsonStructFieldsFor(watchlistapi.CreateItemInput{})
	ContractUnitFieldProgress       = contractUnitField(createItemInputJSONStructFields.Key("Progress"))
	ContractUnitFieldTotalUnits     = contractUnitField(createItemInputJSONStructFields.Key("TotalUnits"))
)

func ContractUnitPtr(value *int64, field contractUnitField) (*uint32, error) {
	if value == nil {
		return nil, nil
	}
	if *value < 0 {
		return nil, fmt.Errorf("%s cannot be negative", string(field))
	}
	if *value > math.MaxUint32 {
		return nil, fmt.Errorf("%s exceeds the maximum supported value", string(field))
	}
	return lo.ToPtr(uint32(*value)), nil
}

func ApiViewHistory(entries []core.ViewHistoryEntry) *[]watchlistapi.ViewHistoryEntry {
	if len(entries) == 0 {
		return nil
	}
	history := make([]watchlistapi.ViewHistoryEntry, 0, len(entries))
	for _, entry := range entries {
		api := watchlistapi.ViewHistoryEntry{
			Path:     entry.Path,
			At:       entry.At,
			Position: entry.Position,
			Source:   entry.Source,
			Hash:     entry.Hash,
			FileId:   entry.FileID,
		}
		if entry.Hostname != "" {
			hostname := entry.Hostname
			api.Hostname = &hostname
		}
		if entry.Kind != "" {
			kind := entry.Kind
			api.Kind = &kind
		}
		history = append(history, api)
	}
	return &history
}

func ApiItem(item core.MediaItem) watchlistapi.MediaItem {
	api := watchlistapi.MediaItem{
		Id:                         item.ID,
		Type:                       watchlistapi.MediaItemType(item.Type),
		Title:                      item.Title,
		Creator:                    item.Creator,
		AddedAt:                    item.AddedAt,
		ReleaseDate:                item.ReleaseDate,
		NextReleaseDate:            item.NextReleaseDate,
		NextReleaseUnit:            apiInt64Ptr(item.NextReleaseUnit),
		Progress:                   apiInt64Ptr(item.Progress),
		TotalUnits:                 apiInt64Ptr(item.TotalUnits),
		UnitName:                   item.UnitName,
		Status:                     item.Status,
		CompletedAt:                apiTimePtr(item.CompletedAt),
		ProgressUpdatedAt:          apiTimePtr(item.ProgressUpdatedAt),
		LastCheckedAt:              apiTimePtr(item.LastCheckedAt),
		UpdatedAt:                  apiTimePtr(item.UpdatedAt),
		LastWatchedAt:              apiTimePtr(item.LastWatchedAt),
		LastWatchedPath:            item.LastWatchedPath,
		LastWatchedPosition:        item.LastWatchedPosition,
		TorrentLastWatchedAt:       apiTimePtr(item.TorrentLastWatchedAt),
		TorrentLastWatchedPath:     item.TorrentLastWatchedPath,
		TorrentLastWatchedPosition: item.TorrentLastWatchedPosition,
		TorrentLastWatchedSource:   item.TorrentLastWatchedSource,
		TorrentLastWatchedHash:     item.TorrentLastWatchedHash,
		TorrentLastWatchedFileId:   item.TorrentLastWatchedFileID,
		ViewHistory:                ApiViewHistory(item.ViewHistory),
		Notes:                      item.Notes,
		Synopsis:                   item.Synopsis,
		CoverUrl:                   item.CoverURL,
		Tags:                       apiStringSlice(item.Tags),
		Genres:                     apiStringSlice(item.Genres),
		IsBacklog:                  item.IsBacklog,
		IsIgnored:                  item.IsIgnored,
		IsDeleted:                  item.IsDeleted,
		TrackNextSeason:            item.TrackNextSeason,
		TvmazeId:                   apiInt64Ptr(item.TvmazeID),
		PremiereStartedSeason:      apiInt64Ptr(item.PremiereStartedSeason),
		PremiereStartedDate:        item.PremiereStartedDate,
		LastAirDate:                item.LastAirDate,
		Collection:                 item.Collection,
		LastRead:                   item.LastRead,
		PosterStatus:               item.PosterStatus,
		KindleIgnored:              item.KindleIgnored,
		ImdbRating:                 item.ImdbRating,
		ImdbVotes:                  item.ImdbVotes,
		AnilistRating:              item.AnilistRating,
		AnilistVotes:               item.AnilistVotes,
		AnilistId:                  item.AnilistID,
		AnilistSeason:              item.AnilistSeason,
	}
	// The contract emits an absent empty string, and an absent empty host list;
	// a non-nil pointer would serialize as "" or [].
	if item.LocalPath != "" {
		api.LocalPath = &item.LocalPath
	}
	if len(item.RemoteHosts) > 0 {
		api.RemoteHosts = &item.RemoteHosts
	}
	return api
}

// apiTimePtr keeps the domain's omitzero behavior: json/v2 omits a pointer
// whose time.Time answers IsZero, so the contract receives no member and the
// mapping must not send 0001-01-01T00:00:00Z in its place.
func apiTimePtr(value *time.Time) *time.Time {
	if value == nil || value.IsZero() {
		return nil
	}
	return value
}

// apiInt64Ptr widens a daemon counter or provider id to the contract's int64.
// nil stays nil: the contract distinguishes an absent value from zero.
func apiInt64Ptr[T ~uint32 | ~uint64](value *T) *int64 {
	if value == nil {
		return nil
	}
	widened := int64(*value)
	return &widened
}

// apiStringSlice keeps the contract's absent/empty distinction: a pointer to a
// nil slice encoded as JSON null, which decodes back to an absent member, while
// a pointer to an empty slice encodes as [].
func apiStringSlice(value *[]string) *[]string {
	if value == nil || *value == nil {
		return nil
	}
	return value
}

// apiItemWithLocalPath serializes one item after attaching the path resolved on
// this host, so a client refresh does not lose the Open/local badge.
func (server *WatchlistServer) apiItemWithLocalPath(item core.MediaItem) watchlistapi.MediaItem {
	items := []core.MediaItem{storage.LoadLocalState(core.GetBaseDir()).Overlaid(item)}
	items = server.ItemRatings.Overlay(items)
	lan.EnrichLocalPaths(items)
	items[0].RemoteHosts = lan.RemoteAvailability(core.GetBaseDir()).Hosts[core.CleanID(item.ID)]
	converted := ApiItem(items[0])
	converted.Derived = derivedEvaluationFor(items[0], rules.LoadRuleSnapshot(core.GetBaseDir()))
	return converted
}

func (server *WatchlistServer) ApiItems(items []core.MediaItem) []watchlistapi.MediaItem {
	local := storage.LoadLocalState(core.GetBaseDir())
	for i := range items {
		items[i] = local.Overlaid(items[i])
	}
	items = server.ItemRatings.Overlay(items)
	snapshot := rules.LoadRuleSnapshot(core.GetBaseDir())
	converted := make([]watchlistapi.MediaItem, len(items))
	for i, item := range items {
		converted[i] = ApiItem(item)
		converted[i].Derived = derivedEvaluationFor(item, snapshot)
	}
	return converted
}

// derivedEvaluationFor evaluates the first matching rule once per serialized
// item. The rules and wording snapshot is loaded once per response by callers.
func derivedEvaluationFor(item core.MediaItem, snapshot rules.RuleSnapshot) *watchlistapi.DerivedEvaluation {
	rule, badge, subtitle, ok := rules.EvaluateItem(snapshot, item, time.Now().UTC())
	if !ok {
		return nil
	}
	priority := 4
	if rule.Priority != nil {
		priority = *rule.Priority
	}
	sortRank := 0
	if rule.SortRank != nil {
		sortRank = *rule.SortRank
	}
	return &watchlistapi.DerivedEvaluation{
		RuleId:    rule.ID,
		Priority:  int64(priority),
		SortRank:  int64(sortRank),
		BadgeText: badge,
		Subtitle:  subtitle,
	}
}

// encodeAPIItems maps in place of a Marshal/Unmarshal round trip, which built two
// full copies of the list on every /api/items response. The result shares the
// item's strings, slices and pointees: callers only serialize it, and the items
// they pass come from a clone of the stored state.
func EncodeAPIItems(items []core.MediaItem) []watchlistapi.MediaItem {
	converted := make([]watchlistapi.MediaItem, len(items))
	for i, item := range items {
		converted[i] = ApiItem(item)
	}
	return converted
}

func RefreshItemMetadataAfterCreate(parent context.Context, id, repoPath string, implicitProgress bool, ratings *catalogue.ItemRatingsCache) {
	if parent == nil {
		parent = context.Background()
	}
	ctx, cancel := context.WithTimeout(parent, 35*time.Second)
	defer cancel()
	item := storage.GetItem(id)
	if item == nil || !item.IsTV() {
		return
	}
	before := core.CloneMediaItem(*item)
	changed, completed := catalogue.RefreshShowTVMazeStatus(ctx, item)
	if completed {
		core.RecordItemChecked(id, time.Now().UTC())
	}
	if changed {
		if !storage.UpdateItemTVMazeMetadata(before, *item) {
			slog.Error("Watchlist: failed to persist TVMaze metadata after item creation", "id", id)
			return
		}
	}
	if completed && implicitProgress {
		if _, err := storage.ApplyImplicitProgress(id); err != nil {
			slog.Error("Watchlist: failed to apply implicit progress after item creation", "id", id, "error", err)
			return
		}
	}
	if changed {
		catalogue.ScheduleCalendarSyncAfterMutation(repoPath)
	}
	if current := storage.GetItem(id); current != nil {
		ratings.Refresh(ctx, *current)
	}
}

// sseHeartbeatInterval is a variable so a test can exercise the keep-alive path
// without waiting out the production interval.
var SseHeartbeatInterval = 30 * time.Second

func ServeWatchlistEvents(ctx context.Context, w http.ResponseWriter, r *http.Request) {
	flusher, ok := w.(http.Flusher)
	if !ok {
		core.WriteAPIError(w, http.StatusInternalServerError, core.ApiErrorSseUnavailable, "streaming is not supported")
		return
	}
	w.Header().Set("Content-Type", "text/event-stream")
	w.Header().Set("Cache-Control", "no-cache")
	w.Header().Set("Connection", "keep-alive")
	w.Header().Set("X-Accel-Buffering", "no")

	subscription := core.GlobalHub.Subscribe()
	defer core.GlobalHub.Unsubscribe(subscription)

	var lastRevision string
	sendRevision := func(revision string) error {
		revision = DecorateWatchlistRevision(core.GetBaseDir(), revision)
		if revision == "" {
			return nil
		}
		if revision == lastRevision {
			return nil
		}
		if _, err := fmt.Fprintf(w, "event: state\ndata: {\"revision\":%q}\n\n", revision); err != nil {
			return err
		}
		lastRevision = revision
		flusher.Flush()
		return nil
	}
	if revision, err := storage.GetRevision(); err == nil && sendRevision(revision) != nil {
		return
	}
	heartbeat := time.NewTicker(SseHeartbeatInterval)
	defer heartbeat.Stop()
	for {
		select {
		case <-ctx.Done():
			return
		case <-r.Context().Done():
			return
		case _, ok := <-subscription:
			if !ok {
				return
			}
			if revision, err := storage.GetRevision(); err == nil && sendRevision(revision) != nil {
				return
			}
		case <-heartbeat.C:
			if revision, err := storage.GetRevision(); err == nil && sendRevision(revision) != nil {
				return
			}
			if _, err := fmt.Fprint(w, ": keep-alive\n\n"); err != nil {
				return
			}
			flusher.Flush()
		}
	}
}
