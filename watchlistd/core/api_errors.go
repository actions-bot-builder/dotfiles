// Stable API error codes, plus the 404/500 mapping shared by item writes.

package core

import (
	"net/http"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

// Message bodies shared by the write endpoints.
const (
	MsgRequestBodyRequired = "request body is required"
	MsgIDRequired          = "id is required"
)

type ApiErrorCode string

const (
	ApiErrorActionRunning             ApiErrorCode = "ACTION_RUNNING"
	ApiErrorAniList                   ApiErrorCode = "ANILIST_ERROR"
	ApiErrorAnilistNotFound           ApiErrorCode = "ANILIST_NOT_FOUND"
	ApiErrorCalendarSyncFailed        ApiErrorCode = "CALENDAR_SYNC_FAILED"
	ApiErrorContractMismatch          ApiErrorCode = "CONTRACT_MISMATCH"
	ApiErrorCustomOrderSaveFailed     ApiErrorCode = "CUSTOM_ORDER_SAVE_FAILED"
	ApiErrorCustomOrderUnavailable    ApiErrorCode = "CUSTOM_ORDER_UNAVAILABLE"
	ApiErrorHiddenListUnavailable     ApiErrorCode = "HIDDEN_LIST_UNAVAILABLE"
	ApiErrorHiddenUpdateFailed        ApiErrorCode = "HIDDEN_UPDATE_FAILED"
	ApiErrorIgdbError                 ApiErrorCode = "IGDB_ERROR"
	ApiErrorIgnoredUpdateFailed       ApiErrorCode = "IGNORED_UPDATE_FAILED"
	ApiErrorImdbError                 ApiErrorCode = "IMDB_ERROR"
	ApiErrorInvalidBacklogPayload     ApiErrorCode = "INVALID_BACKLOG_PAYLOAD"
	ApiErrorInvalidCustomOrder        ApiErrorCode = "INVALID_CUSTOM_ORDER"
	ApiErrorInvalidImdbId             ApiErrorCode = "INVALID_IMDB_ID"
	ApiErrorInvalidItemPatch          ApiErrorCode = "INVALID_ITEM_PATCH"
	ApiErrorInvalidItemPayload        ApiErrorCode = "INVALID_ITEM_PAYLOAD"
	ApiErrorInvalidLanRequest         ApiErrorCode = "INVALID_LAN_REQUEST"
	ApiErrorInvalidMediaID            ApiErrorCode = "INVALID_MEDIA_ID"
	ApiErrorInvalidNotesPayload       ApiErrorCode = "INVALID_NOTES_PAYLOAD"
	ApiErrorInvalidPlaybackReport     ApiErrorCode = "INVALID_PLAYBACK_REPORT"
	ApiErrorInvalidProgressPayload    ApiErrorCode = "INVALID_PROGRESS_PAYLOAD"
	ApiErrorInvalidQuery              ApiErrorCode = "INVALID_QUERY"
	ApiErrorInvalidRequest            ApiErrorCode = "INVALID_REQUEST"
	ApiErrorInvalidTagsPayload        ApiErrorCode = "INVALID_TAGS_PAYLOAD"
	ApiErrorInvalidTitle              ApiErrorCode = "INVALID_TITLE"
	ApiErrorInvalidWatchOrderMutation ApiErrorCode = "INVALID_WATCH_ORDER_MUTATION"
	ApiErrorInvalidWatchOrderPatch    ApiErrorCode = "INVALID_WATCH_ORDER_PATCH"
	ApiErrorItemsUnavailable          ApiErrorCode = "ITEMS_UNAVAILABLE"
	ApiErrorItemDeleteFailed          ApiErrorCode = "ITEM_DELETE_FAILED"
	ApiErrorItemNotFound              ApiErrorCode = "ITEM_NOT_FOUND"
	ApiErrorItemPurgeFailed           ApiErrorCode = "ITEM_PURGE_FAILED"
	ApiErrorItemRestoreFailed         ApiErrorCode = "ITEM_RESTORE_FAILED"
	ApiErrorItemSaveFailed            ApiErrorCode = "ITEM_SAVE_FAILED"
	ApiErrorLanEncodeFailed           ApiErrorCode = "LAN_ENCODE_FAILED"
	ApiErrorLanUnavailable            ApiErrorCode = "LAN_UNAVAILABLE"
	ApiErrorLocalIntent               ApiErrorCode = "LOCAL_INTENT"
	ApiErrorMaintenanceUnavailable    ApiErrorCode = "MAINTENANCE_UNAVAILABLE"
	ApiErrorMediaScanFailed           ApiErrorCode = "MEDIA_SCAN_FAILED"
	ApiErrorMetadataPreviewFailed     ApiErrorCode = "METADATA_PREVIEW_FAILED"
	ApiErrorNotMaster                 ApiErrorCode = "NOT_MASTER"
	ApiErrorOmdbRefreshFailed         ApiErrorCode = "OMDB_REFRESH_FAILED"
	ApiErrorOpenlibraryError          ApiErrorCode = "OPENLIBRARY_ERROR"
	ApiErrorOperationIDReused         ApiErrorCode = "OPERATION_ID_REUSED"
	ApiErrorPlaybackSaveFailed        ApiErrorCode = "PLAYBACK_SAVE_FAILED"
	ApiErrorInvalidPlaylistName       ApiErrorCode = "INVALID_PLAYLIST_NAME"
	ApiErrorInvalidPlaylistPayload    ApiErrorCode = "INVALID_PLAYLIST_PAYLOAD"
	ApiErrorPlaylistExists            ApiErrorCode = "PLAYLIST_EXISTS"
	ApiErrorPlaylistListUnavailable   ApiErrorCode = "PLAYLIST_LIST_UNAVAILABLE"
	ApiErrorPlaylistNotFound          ApiErrorCode = "PLAYLIST_NOT_FOUND"
	ApiErrorPlaylistSaveFailed        ApiErrorCode = "PLAYLIST_SAVE_FAILED"
	ApiErrorResponseEncodeFailed      ApiErrorCode = "RESPONSE_ENCODE_FAILED"
	ApiErrorRevisionUnavailable       ApiErrorCode = "REVISION_UNAVAILABLE"
	ApiErrorRouteNotModelled          ApiErrorCode = "ROUTE_NOT_MODELLED"
	ApiErrorSchemaValidationFailed    ApiErrorCode = "SCHEMA_VALIDATION_FAILED"
	ApiErrorSeriesgraphError          ApiErrorCode = "SERIESGRAPH_ERROR"
	ApiErrorSeriesgraphNotFound       ApiErrorCode = "SERIESGRAPH_NOT_FOUND"
	ApiErrorShuttingDown              ApiErrorCode = "SHUTTING_DOWN"
	ApiErrorSseUnavailable            ApiErrorCode = "SSE_UNAVAILABLE"
	ApiErrorUnknownMaintenanceAction  ApiErrorCode = "UNKNOWN_MAINTENANCE_ACTION"
	ApiErrorWatchlistUnavailable      ApiErrorCode = "WATCHLIST_UNAVAILABLE"
	ApiErrorWatchOrdersReadFailed     ApiErrorCode = "WATCH_ORDERS_READ_FAILED"
	ApiErrorWatchOrderEntryNotFound   ApiErrorCode = "WATCH_ORDER_ENTRY_NOT_FOUND"
	ApiErrorWatchOrderNotFound        ApiErrorCode = "WATCH_ORDER_NOT_FOUND"
	ApiErrorWatchOrderReadFailed      ApiErrorCode = "WATCH_ORDER_READ_FAILED"
	ApiErrorWatchOrderSaveFailed      ApiErrorCode = "WATCH_ORDER_SAVE_FAILED"
	ApiErrorWatchProgressSaveFailed   ApiErrorCode = "WATCH_PROGRESS_SAVE_FAILED"
)

func NewBadRequest(code ApiErrorCode, message string) watchlistapi.BadRequestJSONResponse {
	return watchlistapi.BadRequestJSONResponse(apiError(code, message))
}

// itemNotFound is the one wording for a missing active item.
func ItemNotFound() watchlistapi.NotFoundJSONResponse {
	return NewNotFound(ApiErrorItemNotFound, "item was not found")
}

func NewNotFound(code ApiErrorCode, message string) watchlistapi.NotFoundJSONResponse {
	return watchlistapi.NotFoundJSONResponse(apiError(code, message))
}

func NewServerError(code ApiErrorCode, message string) watchlistapi.ServerErrorJSONResponse {
	return watchlistapi.ServerErrorJSONResponse(apiError(code, message))
}

func NewForbidden(code ApiErrorCode, message string) watchlistapi.ForbiddenJSONResponse {
	return watchlistapi.ForbiddenJSONResponse(apiError(code, message))
}

func NewConflict(code ApiErrorCode, message string) watchlistapi.ConflictJSONResponse {
	return watchlistapi.ConflictJSONResponse(apiError(code, message))
}

func NewServiceUnavailable(code ApiErrorCode, message string) watchlistapi.ServiceUnavailableJSONResponse {
	return watchlistapi.ServiceUnavailableJSONResponse(apiError(code, message))
}

func NewBadGateway(code ApiErrorCode, message string) watchlistapi.BadGatewayJSONResponse {
	return watchlistapi.BadGatewayJSONResponse(apiError(code, message))
}

func apiError(code ApiErrorCode, message string) watchlistapi.ApiError {
	return watchlistapi.ApiError{Code: string(code), Message: message}
}

// itemSaveFailed answers a write the store could not persist. Clients keep a 4xx
// edit only while it never reached the daemon, so a storage failure has to be a
// retryable 500 rather than a 404 they would treat as a refusal.
func ItemSaveFailed(err error) watchlistapi.ServerErrorJSONResponse {
	return NewServerError(ApiErrorItemSaveFailed, err.Error())
}

func WriteAPIError(w http.ResponseWriter, status int, code ApiErrorCode, message string) {
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	_ = writeJSONLine(w, apiError(code, message))
}
