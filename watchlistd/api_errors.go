// Stable API error codes, plus the 404/500 mapping shared by item writes.

package watchlist

import "errors"

// itemMutationResult answers a failed item write: 404 when the item is gone, 500
// for any other cause. Both response objects are built at the call site because
// each generated operation declares its own response types.
func itemMutationResult[Response any](err error, notFound, saveFailed Response) Response {
	if errors.Is(err, errItemNotFound) {
		return notFound
	}
	return saveFailed
}

// Message bodies shared by the write endpoints.
const (
	msgRequestBodyRequired = "request body is required"
	msgIDRequired          = "id is required"
)

type apiErrorCode string

const (
	apiErrorActionRunning             apiErrorCode = "ACTION_RUNNING"
	apiErrorAniList                   apiErrorCode = "ANILIST_ERROR"
	apiErrorAnilistNotFound           apiErrorCode = "ANILIST_NOT_FOUND"
	apiErrorCalendarSyncFailed        apiErrorCode = "CALENDAR_SYNC_FAILED"
	apiErrorContractMismatch          apiErrorCode = "CONTRACT_MISMATCH"
	apiErrorCustomOrderSaveFailed     apiErrorCode = "CUSTOM_ORDER_SAVE_FAILED"
	apiErrorCustomOrderUnavailable    apiErrorCode = "CUSTOM_ORDER_UNAVAILABLE"
	apiErrorHiddenListUnavailable     apiErrorCode = "HIDDEN_LIST_UNAVAILABLE"
	apiErrorHiddenUpdateFailed        apiErrorCode = "HIDDEN_UPDATE_FAILED"
	apiErrorIgdbError                 apiErrorCode = "IGDB_ERROR"
	apiErrorIgnoredUpdateFailed       apiErrorCode = "IGNORED_UPDATE_FAILED"
	apiErrorImdbError                 apiErrorCode = "IMDB_ERROR"
	apiErrorInvalidBacklogPayload     apiErrorCode = "INVALID_BACKLOG_PAYLOAD"
	apiErrorInvalidCustomOrder        apiErrorCode = "INVALID_CUSTOM_ORDER"
	apiErrorInvalidImdbId             apiErrorCode = "INVALID_IMDB_ID"
	apiErrorInvalidItemPatch          apiErrorCode = "INVALID_ITEM_PATCH"
	apiErrorInvalidItemPayload        apiErrorCode = "INVALID_ITEM_PAYLOAD"
	apiErrorInvalidLanRequest         apiErrorCode = "INVALID_LAN_REQUEST"
	apiErrorInvalidMediaID            apiErrorCode = "INVALID_MEDIA_ID"
	apiErrorInvalidNotesPayload       apiErrorCode = "INVALID_NOTES_PAYLOAD"
	apiErrorInvalidPlaybackReport     apiErrorCode = "INVALID_PLAYBACK_REPORT"
	apiErrorInvalidProgressPayload    apiErrorCode = "INVALID_PROGRESS_PAYLOAD"
	apiErrorInvalidQuery              apiErrorCode = "INVALID_QUERY"
	apiErrorInvalidRequest            apiErrorCode = "INVALID_REQUEST"
	apiErrorInvalidTagsPayload        apiErrorCode = "INVALID_TAGS_PAYLOAD"
	apiErrorInvalidTitle              apiErrorCode = "INVALID_TITLE"
	apiErrorInvalidWatchOrderMutation apiErrorCode = "INVALID_WATCH_ORDER_MUTATION"
	apiErrorInvalidWatchOrderPatch    apiErrorCode = "INVALID_WATCH_ORDER_PATCH"
	apiErrorItemsUnavailable          apiErrorCode = "ITEMS_UNAVAILABLE"
	apiErrorItemDeleteFailed          apiErrorCode = "ITEM_DELETE_FAILED"
	apiErrorItemNotFound              apiErrorCode = "ITEM_NOT_FOUND"
	apiErrorItemPurgeFailed           apiErrorCode = "ITEM_PURGE_FAILED"
	apiErrorItemRestoreFailed         apiErrorCode = "ITEM_RESTORE_FAILED"
	apiErrorItemSaveFailed            apiErrorCode = "ITEM_SAVE_FAILED"
	apiErrorLanEncodeFailed           apiErrorCode = "LAN_ENCODE_FAILED"
	apiErrorLanUnavailable            apiErrorCode = "LAN_UNAVAILABLE"
	apiErrorLocalIntent               apiErrorCode = "LOCAL_INTENT"
	apiErrorMaintenanceUnavailable    apiErrorCode = "MAINTENANCE_UNAVAILABLE"
	apiErrorMediaScanFailed           apiErrorCode = "MEDIA_SCAN_FAILED"
	apiErrorMetadataPreviewFailed     apiErrorCode = "METADATA_PREVIEW_FAILED"
	apiErrorNotMaster                 apiErrorCode = "NOT_MASTER"
	apiErrorOmdbRefreshFailed         apiErrorCode = "OMDB_REFRESH_FAILED"
	apiErrorOpenlibraryError          apiErrorCode = "OPENLIBRARY_ERROR"
	apiErrorOperationIDReused         apiErrorCode = "OPERATION_ID_REUSED"
	apiErrorPlaybackSaveFailed        apiErrorCode = "PLAYBACK_SAVE_FAILED"
	apiErrorInvalidPlaylistName       apiErrorCode = "INVALID_PLAYLIST_NAME"
	apiErrorInvalidPlaylistPayload    apiErrorCode = "INVALID_PLAYLIST_PAYLOAD"
	apiErrorPlaylistExists            apiErrorCode = "PLAYLIST_EXISTS"
	apiErrorPlaylistListUnavailable   apiErrorCode = "PLAYLIST_LIST_UNAVAILABLE"
	apiErrorPlaylistNotFound          apiErrorCode = "PLAYLIST_NOT_FOUND"
	apiErrorPlaylistSaveFailed        apiErrorCode = "PLAYLIST_SAVE_FAILED"
	apiErrorResponseEncodeFailed      apiErrorCode = "RESPONSE_ENCODE_FAILED"
	apiErrorRevisionUnavailable       apiErrorCode = "REVISION_UNAVAILABLE"
	apiErrorRouteNotModelled          apiErrorCode = "ROUTE_NOT_MODELLED"
	apiErrorSchemaValidationFailed    apiErrorCode = "SCHEMA_VALIDATION_FAILED"
	apiErrorSeriesgraphError          apiErrorCode = "SERIESGRAPH_ERROR"
	apiErrorSeriesgraphNotFound       apiErrorCode = "SERIESGRAPH_NOT_FOUND"
	apiErrorShuttingDown              apiErrorCode = "SHUTTING_DOWN"
	apiErrorSseUnavailable            apiErrorCode = "SSE_UNAVAILABLE"
	apiErrorUnknownMaintenanceAction  apiErrorCode = "UNKNOWN_MAINTENANCE_ACTION"
	apiErrorWatchlistUnavailable      apiErrorCode = "WATCHLIST_UNAVAILABLE"
	apiErrorWatchOrdersReadFailed     apiErrorCode = "WATCH_ORDERS_READ_FAILED"
	apiErrorWatchOrderEntryNotFound   apiErrorCode = "WATCH_ORDER_ENTRY_NOT_FOUND"
	apiErrorWatchOrderNotFound        apiErrorCode = "WATCH_ORDER_NOT_FOUND"
	apiErrorWatchOrderReadFailed      apiErrorCode = "WATCH_ORDER_READ_FAILED"
	apiErrorWatchOrderSaveFailed      apiErrorCode = "WATCH_ORDER_SAVE_FAILED"
	apiErrorWatchProgressSaveFailed   apiErrorCode = "WATCH_PROGRESS_SAVE_FAILED"
)
