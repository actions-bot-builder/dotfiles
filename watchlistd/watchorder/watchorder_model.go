// Watch-order record types and their stored JSON shape.

package watchorder

import (
	"fmt"
	"strconv"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/watchlistd/anilist"
)

const (
	AnimeWatchOrderCheckInterval  = 3 * 24 * time.Hour
	AnimeEpisodesCheckInterval    = 3 * 24 * time.Hour
	AnimeWatchOrderLookupInterval = 24 * time.Hour
)

type WatchOrderSection string

const (
	WatchOrderSectionMain        WatchOrderSection = "main"
	WatchOrderSectionSideStory   WatchOrderSection = "side"
	WatchOrderSectionAlternative WatchOrderSection = "alternative"
	WatchOrderSectionSummary     WatchOrderSection = "summary"
	WatchOrderSectionReading     WatchOrderSection = "reading"
)

type FlexUint64 uint64

func (f *FlexUint64) UnmarshalJSON(data []byte) error {
	s := strings.Trim(string(data), `"`)
	if s == "" || s == "null" {
		*f = 0
		return nil
	}
	n, err := strconv.ParseUint(s, 10, 64)
	if err != nil {
		return err
	}
	*f = FlexUint64(n)
	return nil
}

func (f FlexUint64) MarshalJSON() ([]byte, error) {
	return []byte(fmt.Sprintf(`"%d"`, f)), nil
}

type WatchOrderNode struct {
	ID           uint64              `json:"id"`
	IDMal        uint64              `json:"id_mal,omitempty"`
	TitleRomaji  string              `json:"title_romaji,omitempty"`
	TitleEnglish string              `json:"title_english,omitempty"`
	SiteURL      string              `json:"site_url,omitempty"`
	Format       anilist.MediaFormat `json:"format,omitempty"`
	Episodes     int                 `json:"episodes,omitempty"`
	Status       anilist.MediaStatus `json:"status,omitempty"`
	StartDate    string              `json:"start_date,omitempty"`
	CoverImage   string              `json:"cover_image,omitempty"`
}

func (n WatchOrderNode) DisplayTitle() string {
	if strings.TrimSpace(n.TitleEnglish) != "" {
		return strings.TrimSpace(n.TitleEnglish)
	}
	return strings.TrimSpace(n.TitleRomaji)
}

func (n WatchOrderNode) IsReadingFormat() bool {
	switch n.Format {
	case anilist.MediaFormatManga, anilist.MediaFormatNovel, anilist.MediaFormatOneShot:
		return true
	default:
		return false
	}
}

func (n WatchOrderNode) IsVideoFormat() bool {
	switch n.Format {
	case anilist.MediaFormatTv, anilist.MediaFormatMovie, anilist.MediaFormatOva, anilist.MediaFormatOna, anilist.MediaFormatSpecial, anilist.MediaFormatTvShort:
		return true
	default:
		return false
	}
}

type WatchOrderStoredEntry struct {
	ID                FlexUint64          `json:"id"`
	IDMal             FlexUint64          `json:"id_mal,omitempty"`
	TitleRomaji       string              `json:"title_romaji,omitempty"`
	TitleEnglish      string              `json:"title_english,omitempty"`
	SiteURL           string              `json:"site_url,omitempty"`
	Format            anilist.MediaFormat `json:"format,omitempty"`
	Episodes          int                 `json:"episodes,omitempty"`
	Status            anilist.MediaStatus `json:"status,omitempty"`
	StartDate         string              `json:"start_date,omitempty"`
	CoverImage        string              `json:"cover_image,omitempty"`
	Section           WatchOrderSection   `json:"section"`
	AnchorID          FlexUint64          `json:"anchor_id,omitempty"`
	IsNew             bool                `json:"new"`
	Seen              bool                `json:"seen,omitempty"`
	LinkedWatchlistID string              `json:"linked_watchlist_id,omitempty"`
}

func (e WatchOrderStoredEntry) ToNode() WatchOrderNode {
	return WatchOrderNode{
		ID:           uint64(e.ID),
		IDMal:        uint64(e.IDMal),
		TitleRomaji:  e.TitleRomaji,
		TitleEnglish: e.TitleEnglish,
		SiteURL:      e.SiteURL,
		Format:       e.Format,
		Episodes:     e.Episodes,
		Status:       e.Status,
		StartDate:    e.StartDate,
		CoverImage:   e.CoverImage,
	}
}

func EntryFromNode(node WatchOrderNode, section WatchOrderSection, anchorID uint64, isNew bool, linkedWatchlistID string) WatchOrderStoredEntry {
	return WatchOrderStoredEntry{
		ID:                FlexUint64(node.ID),
		IDMal:             FlexUint64(node.IDMal),
		TitleRomaji:       node.TitleRomaji,
		TitleEnglish:      node.TitleEnglish,
		SiteURL:           node.SiteURL,
		Format:            node.Format,
		Episodes:          node.Episodes,
		Status:            node.Status,
		StartDate:         node.StartDate,
		CoverImage:        node.CoverImage,
		Section:           section,
		AnchorID:          FlexUint64(anchorID),
		IsNew:             isNew,
		LinkedWatchlistID: linkedWatchlistID,
	}
}

type WatchOrderRecord struct {
	AniListID     FlexUint64                                    `json:"anilist_id"`
	WatchlistID   string                                        `json:"watchlist_id,omitempty"`
	Title         string                                        `json:"title"`
	LastCheckedAt *time.Time                                    `json:"last_checked_at,omitempty"`
	Overrides     map[string]map[WatchOrderOverrideField]string `json:"overrides,omitempty"`
	// Set by the client after a manual row reorder; every refresh must keep it.
	ManualOrder bool                    `json:"manual_order,omitempty"`
	Items       []WatchOrderStoredEntry `json:"items"`
}

// watchOrderEntryIndex finds a stored row by its AniList id.
func (record WatchOrderRecord) WatchOrderEntryIndex(entryID uint64) (int, bool) {
	for i := range record.Items {
		if uint64(record.Items[i].ID) == entryID {
			return i, true
		}
	}
	return -1, false
}

type WatchOrdersContainer struct {
	Orders map[string]WatchOrderRecord `json:"orders"`
}

type AniListRelation struct {
	FromID       uint64
	RelationType anilist.MediaRelation
	Node         WatchOrderNode
}

type AnimeWatchOrderTimeline struct {
	Selected            WatchOrderNode
	MainStoryline       []WatchOrderNode
	SideStories         []WatchOrderNode
	SideStoryAnchorByID map[uint64]uint64
	Alternatives        []WatchOrderNode
	Summaries           []WatchOrderNode
	ReadingSources      []WatchOrderNode
	// Edges a provider no longer serves. A franchise with a 404'd season looks
	// exactly like a shorter one, so callers must not treat the counts as final.
	SkippedEdges int
}
