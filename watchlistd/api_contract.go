// Constructors for the generated contract's error bodies, and the domain-item to contract-item mapping every item response uses.

package watchlist

import (
	"context"
	"fmt"
	"log/slog"
	"math"
	"net/http"
	"time"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
	"github.com/samber/lo"
)

func newBadRequest(code apiErrorCode, message string) watchlistapi.BadRequestJSONResponse {
	return watchlistapi.BadRequestJSONResponse(apiError(code, message))
}

// itemNotFound is the one wording for a missing active item.
func itemNotFound() watchlistapi.NotFoundJSONResponse {
	return newNotFound(apiErrorItemNotFound, "item was not found")
}

func newNotFound(code apiErrorCode, message string) watchlistapi.NotFoundJSONResponse {
	return watchlistapi.NotFoundJSONResponse(apiError(code, message))
}

func newServerError(code apiErrorCode, message string) watchlistapi.ServerErrorJSONResponse {
	return watchlistapi.ServerErrorJSONResponse(apiError(code, message))
}

func newForbidden(code apiErrorCode, message string) watchlistapi.ForbiddenJSONResponse {
	return watchlistapi.ForbiddenJSONResponse(apiError(code, message))
}

func newConflict(code apiErrorCode, message string) watchlistapi.ConflictJSONResponse {
	return watchlistapi.ConflictJSONResponse(apiError(code, message))
}

func newServiceUnavailable(code apiErrorCode, message string) watchlistapi.ServiceUnavailableJSONResponse {
	return watchlistapi.ServiceUnavailableJSONResponse(apiError(code, message))
}

func newBadGateway(code apiErrorCode, message string) watchlistapi.BadGatewayJSONResponse {
	return watchlistapi.BadGatewayJSONResponse(apiError(code, message))
}

func apiError(code apiErrorCode, message string) watchlistapi.ApiError {
	return watchlistapi.ApiError{Code: string(code), Message: message}
}

// itemSaveFailed answers a write the store could not persist. Clients keep a 4xx
// edit only while it never reached the daemon, so a storage failure has to be a
// retryable 500 rather than a 404 they would treat as a refusal.
func itemSaveFailed(err error) watchlistapi.ServerErrorJSONResponse {
	return newServerError(apiErrorItemSaveFailed, err.Error())
}

func createItemPayloadFromInput(input watchlistapi.CreateItemInput) (CreateItemPayload, error) {
	payload := CreateItemPayload{
		ID:          input.Id,
		Type:        MediaType(input.Type),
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
		return CreateItemPayload{}, fmt.Errorf("unsupported media type %q", input.Type)
	}
	var err error
	if payload.Progress, err = contractUnitPtr(input.Progress, contractUnitFieldProgress); err != nil {
		return CreateItemPayload{}, err
	}
	if payload.TotalUnits, err = contractUnitPtr(input.TotalUnits, contractUnitFieldTotalUnits); err != nil {
		return CreateItemPayload{}, err
	}
	return payload, nil
}

type contractUnitField string

var (
	createItemInputJSONStructFields = jsonStructFieldsFor(watchlistapi.CreateItemInput{})
	contractUnitFieldProgress       = contractUnitField(createItemInputJSONStructFields.key("Progress"))
	contractUnitFieldTotalUnits     = contractUnitField(createItemInputJSONStructFields.key("TotalUnits"))
)

func contractUnitPtr(value *int64, field contractUnitField) (*uint32, error) {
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

func (m MediaType) Valid() bool {
	switch m {
	case MediaTypeMovie, MediaTypeTV, MediaTypeBook, MediaTypeManga, MediaTypeNovel, MediaTypeGame:
		return true
	default:
		return false
	}
}

func apiViewHistory(entries []ViewHistoryEntry) *[]watchlistapi.ViewHistoryEntry {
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

func apiItem(item MediaItem) watchlistapi.MediaItem {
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
		ViewHistory:                apiViewHistory(item.ViewHistory),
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
func (server *watchlistServer) apiItemWithLocalPath(item MediaItem) watchlistapi.MediaItem {
	items := []MediaItem{loadLocalState(getBaseDir()).overlaid(item)}
	items = server.itemRatings.overlay(items)
	enrichLocalPaths(items)
	items[0].RemoteHosts = remoteAvailability(getBaseDir()).hosts[cleanID(item.ID)]
	converted := apiItem(items[0])
	converted.Derived = derivedEvaluationFor(items[0], loadRuleSnapshot(getBaseDir()))
	return converted
}

func (server *watchlistServer) apiItems(items []MediaItem) []watchlistapi.MediaItem {
	local := loadLocalState(getBaseDir())
	for i := range items {
		items[i] = local.overlaid(items[i])
	}
	items = server.itemRatings.overlay(items)
	snapshot := loadRuleSnapshot(getBaseDir())
	converted := make([]watchlistapi.MediaItem, len(items))
	for i, item := range items {
		converted[i] = apiItem(item)
		converted[i].Derived = derivedEvaluationFor(item, snapshot)
	}
	return converted
}

// derivedEvaluationFor evaluates the first matching rule once per serialized
// item. The rules and wording snapshot is loaded once per response by callers.
func derivedEvaluationFor(item MediaItem, snapshot ruleSnapshot) *watchlistapi.DerivedEvaluation {
	rule, badge, subtitle, ok := evaluateItem(snapshot, item, time.Now().UTC())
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
func encodeAPIItems(items []MediaItem) []watchlistapi.MediaItem {
	converted := make([]watchlistapi.MediaItem, len(items))
	for i, item := range items {
		converted[i] = apiItem(item)
	}
	return converted
}

func refreshItemMetadataAfterCreate(parent context.Context, id, repoPath string, implicitProgress bool, ratings *itemRatingsCache) {
	if parent == nil {
		parent = context.Background()
	}
	ctx, cancel := context.WithTimeout(parent, 35*time.Second)
	defer cancel()
	item := GetItem(id)
	if item == nil || !item.IsTV() {
		return
	}
	before := cloneMediaItem(*item)
	changed, completed := refreshShowTVMaze(ctx, item)
	if completed {
		RecordItemChecked(id, time.Now().UTC())
	}
	if changed {
		if !updateItemTVMazeMetadata(before, *item) {
			slog.Error("Watchlist: failed to persist TVMaze metadata after item creation", "id", id)
			return
		}
	}
	if completed && implicitProgress {
		if _, err := applyImplicitProgress(id); err != nil {
			slog.Error("Watchlist: failed to apply implicit progress after item creation", "id", id, "error", err)
			return
		}
	}
	if changed {
		scheduleCalendarSync(repoPath)
	}
	if current := GetItem(id); current != nil {
		ratings.refresh(ctx, *current)
	}
}

// sseHeartbeatInterval is a variable so a test can exercise the keep-alive path
// without waiting out the production interval.
var sseHeartbeatInterval = 30 * time.Second

func serveWatchlistEvents(ctx context.Context, w http.ResponseWriter, r *http.Request) {
	flusher, ok := w.(http.Flusher)
	if !ok {
		writeAPIError(w, http.StatusInternalServerError, apiErrorSseUnavailable, "streaming is not supported")
		return
	}
	w.Header().Set("Content-Type", "text/event-stream")
	w.Header().Set("Cache-Control", "no-cache")
	w.Header().Set("Connection", "keep-alive")
	w.Header().Set("X-Accel-Buffering", "no")

	subscription := GlobalHub.Subscribe()
	defer GlobalHub.Unsubscribe(subscription)

	var lastRevision string
	sendRevision := func(revision string) error {
		revision = decorateWatchlistRevision(getBaseDir(), revision)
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
	if revision, err := GetRevision(); err == nil && sendRevision(revision) != nil {
		return
	}
	heartbeat := time.NewTicker(sseHeartbeatInterval)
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
			if revision, err := GetRevision(); err == nil && sendRevision(revision) != nil {
				return
			}
		case <-heartbeat.C:
			if revision, err := GetRevision(); err == nil && sendRevision(revision) != nil {
				return
			}
			if _, err := fmt.Fprint(w, ": keep-alive\n\n"); err != nil {
				return
			}
			flusher.Flush()
		}
	}
}
