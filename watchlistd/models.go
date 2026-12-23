// Domain types and their derived predicates, shared by storage and the API.

package watchlist

import (
	"slices"
	"strings"
	"time"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

type MediaType string

const (
	providerPrefixIMDb         = "tt"
	providerPrefixOpenLibrary  = "ol:"
	providerPrefixIGDB         = "igdb:"
	providerPrefixAniList      = "al:"
	providerPrefixAniListAnime = "al:anime:"
	providerPrefixAniListManga = "al:manga:"
	providerPrefixAniListNovel = "al:novel:"
)

const (
	MediaTypeMovie MediaType = MediaType(watchlistapi.CreateItemInputTypeMovie)
	MediaTypeTV    MediaType = MediaType(watchlistapi.CreateItemInputTypeTv)
	MediaTypeBook  MediaType = MediaType(watchlistapi.CreateItemInputTypeBook)
	MediaTypeManga MediaType = MediaType(watchlistapi.CreateItemInputTypeManga)
	MediaTypeNovel MediaType = MediaType(watchlistapi.CreateItemInputTypeNovel)
	MediaTypeGame  MediaType = MediaType(watchlistapi.CreateItemInputTypeGame)
)

type MediaItem struct {
	ID              string     `json:"id"`
	Type            MediaType  `json:"type"`
	Title           string     `json:"title"`
	Creator         *string    `json:"creator,omitzero"` // Author, developer, studio
	AddedAt         time.Time  `json:"added_at"`
	ReleaseDate     *string    `json:"release_date,omitzero"`
	NextReleaseDate *string    `json:"next_release_date,omitzero"`
	NextReleaseUnit *uint32    `json:"next_release_unit,omitzero"`
	Progress        *uint32    `json:"progress,omitzero"`
	TotalUnits      *uint32    `json:"total_units,omitzero"`
	UnitName        *string    `json:"unit_name,omitzero"`
	Status          *string    `json:"status,omitzero"`
	CompletedAt     *time.Time `json:"completed_at,omitzero"`
	// When the user last set progress (marked seasons/chapters watched).
	// Journal-derived; a provider refresh never advances it.
	ProgressUpdatedAt *time.Time `json:"progress_updated_at,omitzero"`
	LastCheckedAt     *time.Time `json:"last_checked_at,omitzero"`
	// When this item's own data last changed, not when a provider was polled.
	// Derived from journal timestamps and the TVMaze sidecar; never client-supplied.
	UpdatedAt *time.Time `json:"updated_at,omitzero"`
	// Overlaid from merged history/<host>.json on every load; never journaled.
	LastWatchedAt   *time.Time `json:"last_watched_at,omitzero"`
	LastWatchedPath *string    `json:"last_watched_path,omitzero"`
	// Stop position of LastWatchedPath in seconds; nil means unknown for that path.
	LastWatchedPosition        *float64   `json:"last_watched_position,omitzero"`
	TorrentLastWatchedAt       *time.Time `json:"torrent_last_watched_at,omitzero"`
	TorrentLastWatchedPath     *string    `json:"torrent_last_watched_path,omitzero"`
	TorrentLastWatchedPosition *float64   `json:"torrent_last_watched_position,omitzero"`
	// Written only by the player's playback report.
	TorrentLastWatchedSource *string `json:"torrent_last_watched_source,omitzero"`
	TorrentLastWatchedHash   *string `json:"torrent_last_watched_hash,omitzero"`
	TorrentLastWatchedFileID *int64  `json:"torrent_last_watched_file_id,omitzero"`
	// Newest first; the last_* fields above remain the source of truth.
	ViewHistory []ViewHistoryEntry `json:"view_history,omitzero"`
	Notes       *string            `json:"notes,omitzero"`
	Synopsis    *string            `json:"synopsis,omitzero"`
	CoverURL    *string            `json:"cover_url,omitzero"`
	Tags        *[]string          `json:"tags,omitzero"`
	Genres      *[]string          `json:"genres,omitzero"`
	IsBacklog   *bool              `json:"is_backlog,omitzero"`
	IsIgnored   *bool              `json:"is_ignored,omitzero"`
	IsDeleted   *bool              `json:"is_deleted,omitzero"`
	// Keeps a show on the calendar and flags premieres even if never watched.
	TrackNextSeason *bool `json:"track_next_season,omitzero"`

	// Populated only for TV items.
	TvmazeID              *uint64 `json:"tvmaze_id,omitzero"`
	PremiereStartedSeason *uint32 `json:"premiere_started_season,omitzero"`
	PremiereStartedDate   *string `json:"premiere_started_date,omitzero"`
	LastAirDate           *string `json:"last_air_date,omitzero"`
	// Resolved on demand from marked media folders; never journaled.
	LocalPath   string   `json:"local_path,omitzero"`
	RemoteHosts []string `json:"remote_hosts,omitzero"` // Response only.
	// Machine-local, overlaid on every response: this host's collection,
	// KOReader reading date, poster review state and ignored Kindle import flag.
	// They describe one machine's view of a shared title, so they are never journaled.
	Collection    *string `json:"collection,omitzero"`
	LastRead      *string `json:"last_read,omitzero"`
	PosterStatus  *string `json:"poster_status,omitzero"`
	KindleIgnored *bool   `json:"kindle_ignored,omitzero"`
	// Provider scores, overlaid from the machine-local ratings cache on every
	// response and never journaled. Each provider is independent; nil means it
	// has no score, not a zero.
	ImdbRating    *float32 `json:"imdb_rating,omitzero"`
	ImdbVotes     *int64   `json:"imdb_votes,omitzero"`
	AnilistRating *float32 `json:"anilist_rating,omitzero"`
	AnilistVotes  *int64   `json:"anilist_votes,omitzero"`
	AnilistID     *int64   `json:"anilist_id,omitzero"`
	AnilistSeason *int64   `json:"anilist_season,omitzero"`
}

// hasUnitCount reports a real unit total. Providers that do not count units
// store a zero, which must not make a title look finished.
func (m MediaItem) hasUnitCount() bool {
	return m.TotalUnits != nil && *m.TotalUnits > 0
}

// hasWatchedUnits reports progress past zero; zero is how a reset is stored.
func (m MediaItem) hasWatchedUnits() bool {
	return m.Progress != nil && *m.Progress > 0
}

// hasStatus compares a provider status answer, which may arrive padded or in a
// different case than the stored one.
func (m MediaItem) hasStatus(status mediaStatus) bool {
	return m.Status != nil && strings.EqualFold(strings.TrimSpace(*m.Status), string(status))
}

func (m MediaItem) IsCompleted() bool {
	if m.CompletedAt != nil && !m.CompletedAt.IsZero() {
		return true
	}
	if m.hasUnitCount() && m.Progress != nil {
		return *m.Progress >= *m.TotalUnits
	}
	return false
}

func (m MediaItem) HasPlaybackHistory() bool {
	if m.LastWatchedAt != nil && !m.LastWatchedAt.IsZero() {
		return true
	}
	if m.LastWatchedPath != nil && *m.LastWatchedPath != "" {
		return true
	}
	if m.TorrentLastWatchedAt != nil && !m.TorrentLastWatchedAt.IsZero() {
		return true
	}
	if m.TorrentLastWatchedPath != nil && *m.TorrentLastWatchedPath != "" {
		return true
	}
	return m.hasWatchedUnits()
}

func (m MediaItem) IsMovie() bool {
	return m.Type == MediaTypeMovie
}

func (m MediaItem) IsTV() bool {
	return m.Type == MediaTypeTV
}

// isReadingOwner reports the owner row of a reading-side franchise. Books are
// left out on purpose: only manga and novel rows own watch-order records, so a
// book item must not flip a row to the other side of the franchise.
func (m MediaItem) isReadingOwner() bool {
	return m.Type == MediaTypeManga || m.Type == MediaTypeNovel
}

// Deep-copies without serializing: state clones run on every load. Every reference
// field needs its own copy or two states alias. TestCloneMediaItemCopiesEveryField
// fails when a new field is added without being cloned.
func cloneMediaItem(item MediaItem) MediaItem {
	cloned := item
	cloned.RemoteHosts = slices.Clone(item.RemoteHosts)
	cloned.Creator = clonePointer(item.Creator)
	cloned.ReleaseDate = clonePointer(item.ReleaseDate)
	cloned.NextReleaseDate = clonePointer(item.NextReleaseDate)
	cloned.NextReleaseUnit = clonePointer(item.NextReleaseUnit)
	cloned.Progress = clonePointer(item.Progress)
	cloned.TotalUnits = clonePointer(item.TotalUnits)
	cloned.UnitName = clonePointer(item.UnitName)
	cloned.Status = clonePointer(item.Status)
	cloned.CompletedAt = clonePointer(item.CompletedAt)
	cloned.Collection = clonePointer(item.Collection)
	cloned.LastRead = clonePointer(item.LastRead)
	cloned.PosterStatus = clonePointer(item.PosterStatus)
	cloned.KindleIgnored = clonePointer(item.KindleIgnored)
	cloned.ImdbRating = clonePointer(item.ImdbRating)
	cloned.ImdbVotes = clonePointer(item.ImdbVotes)
	cloned.AnilistRating = clonePointer(item.AnilistRating)
	cloned.AnilistVotes = clonePointer(item.AnilistVotes)
	cloned.AnilistID = clonePointer(item.AnilistID)
	cloned.AnilistSeason = clonePointer(item.AnilistSeason)
	cloned.ProgressUpdatedAt = clonePointer(item.ProgressUpdatedAt)
	cloned.LastCheckedAt = clonePointer(item.LastCheckedAt)
	cloned.UpdatedAt = clonePointer(item.UpdatedAt)
	cloned.LastWatchedAt = clonePointer(item.LastWatchedAt)
	cloned.LastWatchedPath = clonePointer(item.LastWatchedPath)
	cloned.LastWatchedPosition = clonePointer(item.LastWatchedPosition)
	cloned.TorrentLastWatchedAt = clonePointer(item.TorrentLastWatchedAt)
	cloned.TorrentLastWatchedPath = clonePointer(item.TorrentLastWatchedPath)
	cloned.TorrentLastWatchedPosition = clonePointer(item.TorrentLastWatchedPosition)
	cloned.TorrentLastWatchedSource = clonePointer(item.TorrentLastWatchedSource)
	cloned.TorrentLastWatchedHash = clonePointer(item.TorrentLastWatchedHash)
	cloned.TorrentLastWatchedFileID = clonePointer(item.TorrentLastWatchedFileID)
	cloned.ViewHistory = cloneViewHistory(item.ViewHistory)
	cloned.Notes = clonePointer(item.Notes)
	cloned.Synopsis = clonePointer(item.Synopsis)
	cloned.CoverURL = clonePointer(item.CoverURL)
	cloned.Tags = cloneStringSlice(item.Tags)
	cloned.Genres = cloneStringSlice(item.Genres)
	cloned.IsBacklog = clonePointer(item.IsBacklog)
	cloned.IsIgnored = clonePointer(item.IsIgnored)
	cloned.IsDeleted = clonePointer(item.IsDeleted)
	cloned.TrackNextSeason = clonePointer(item.TrackNextSeason)
	cloned.TvmazeID = clonePointer(item.TvmazeID)
	cloned.PremiereStartedSeason = clonePointer(item.PremiereStartedSeason)
	cloned.PremiereStartedDate = clonePointer(item.PremiereStartedDate)
	cloned.LastAirDate = clonePointer(item.LastAirDate)
	return cloned
}

// normalizeMediaItem drops explicit-false flags, which mean the same as absent.
func normalizeMediaItem(item *MediaItem) {
	if item.IsBacklog != nil && !*item.IsBacklog {
		item.IsBacklog = nil
	}
	if item.IsIgnored != nil && !*item.IsIgnored {
		item.IsIgnored = nil
	}
	if item.TrackNextSeason != nil && !*item.TrackNextSeason {
		item.TrackNextSeason = nil
	}
}

// CreateItemPayload serves both create and update.
type CreateItemPayload struct {
	ID          string     `json:"id"`
	Type        MediaType  `json:"type"`
	Title       string     `json:"title"`
	Creator     *string    `json:"creator,omitzero"`
	ReleaseDate *string    `json:"release_date,omitzero"`
	Progress    *uint32    `json:"progress,omitzero"`
	TotalUnits  *uint32    `json:"total_units,omitzero"`
	UnitName    *string    `json:"unit_name,omitzero"`
	Notes       *string    `json:"notes,omitzero"`
	Synopsis    *string    `json:"synopsis,omitzero"`
	CoverURL    *string    `json:"cover_url,omitzero"`
	Tags        *[]string  `json:"tags,omitzero"`
	Genres      *[]string  `json:"genres,omitzero"`
	Completed   *bool      `json:"completed,omitzero"`
	CompletedAt *time.Time `json:"completed_at,omitzero"`
	IsBacklog   *bool      `json:"is_backlog,omitzero"`
	IsIgnored   *bool      `json:"is_ignored,omitzero"`
}

type SetProgressPayload struct {
	Progress    *uint32    `json:"progress,omitzero"`
	Completed   *bool      `json:"completed,omitzero"`
	CompletedAt *time.Time `json:"completed_at,omitzero"`
}

type UpdateNotesPayload struct {
	Notes string `json:"notes"`
}

type UpdateTagsPayload struct {
	Tags []string `json:"tags"`
}

type PatchItemPayload struct {
	Type       *MediaType `json:"type,omitzero"`
	Title      *string    `json:"title,omitzero"`
	Creator    *string    `json:"creator,omitzero"`
	Notes      *string    `json:"notes,omitzero"`
	Synopsis   *string    `json:"synopsis,omitzero"`
	CoverURL   *string    `json:"cover_url,omitzero"`
	Progress   *uint32    `json:"progress,omitzero"`
	TotalUnits *uint32    `json:"total_units,omitzero"`
	UnitName   *string    `json:"unit_name,omitzero"`
	Status     *string    `json:"status,omitzero"`
	Tags       *[]string  `json:"tags,omitzero"`
	// Machine-local fields, stored beside the watchlist instead of journaled.
	Collection   *string `json:"collection,omitzero"`
	LastRead     *string `json:"last_read,omitzero"`
	PosterStatus *string `json:"poster_status,omitzero"`
	// Tri-state: nil leaves the flag alone, false clears it.
	TrackNextSeason *bool `json:"track_next_season,omitzero"`
	KindleIgnored   *bool `json:"kindle_ignored,omitzero"`
}

type UpdateBacklogPayload struct {
	Backlog *bool `json:"backlog,omitzero"`
}

type TriggerUpdatesPayload struct {
	Force         *bool `json:"force,omitzero"`
	IncludeEnded  *bool `json:"include_ended,omitzero"`
	IncludeFuture *bool `json:"include_future,omitzero"`
}

type TvmazeShow struct {
	ID       uint64          `json:"id"`
	Status   *string         `json:"status,omitzero"`
	Ended    *string         `json:"ended,omitzero"`
	Summary  *string         `json:"summary,omitzero"`
	Genres   []string        `json:"genres,omitempty"`
	Image    *TvmazeImage    `json:"image,omitzero"`
	Embedded *TvmazeEmbedded `json:"_embedded,omitzero"`
}

type TvmazeImage struct {
	Medium   *string `json:"medium,omitzero"`
	Original *string `json:"original,omitzero"`
}

type TvmazeEmbedded struct {
	Seasons         []TvmazeSeason `json:"seasons,omitempty"`
	PreviousEpisode *TvmazeEpisode `json:"previousepisode,omitzero"`
}

type TvmazeEpisode struct {
	Airdate *string `json:"airdate,omitzero"`
	Season  *uint32 `json:"season,omitzero"`
	Number  *uint32 `json:"number,omitzero"`
}

type TvmazeSeason struct {
	Number       uint32  `json:"number"`
	PremiereDate *string `json:"premiereDate,omitzero"`
	EndDate      *string `json:"endDate,omitzero"`
}
