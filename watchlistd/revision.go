// Derives the watchlist revision clients poll from the replayed state.

package watchlist

import (
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"hash"
	"maps"
	"math"
	"slices"
	"time"
)

// Bump when the encoding below changes; revisions from different builds must not collide.
const revisionVersion = "watchlist-revision-v3"

const (
	sectionItems byte = iota + 1
	sectionTrash
	sectionIgnored
	sectionCustomOrder
)

// Hashes field by field rather than JSON-encoding the whole state (that allocated
// a full copy on every load, refresh and listing). Every MediaItem field must reach
// the digest: TestRevisionTracksEveryField fails when one is left out.
func revisionForState(state WatchlistState) string {
	revision := stateRevision{digest: sha256.New()}
	revision.text(revisionVersion)

	revision.section(sectionItems, len(state.Items))
	for _, id := range slices.Sorted(maps.Keys(state.Items)) {
		revision.mediaItem(state.Items[id])
	}

	revision.section(sectionTrash, len(state.Trash))
	for _, id := range slices.Sorted(maps.Keys(state.Trash)) {
		revision.mediaItem(state.Trash[id])
	}

	revision.section(sectionIgnored, len(state.Ignored))
	for _, id := range slices.Sorted(maps.Keys(state.Ignored)) {
		revision.text(id)
	}

	revision.section(sectionCustomOrder, len(state.CustomOrder))
	for _, id := range state.CustomOrder {
		revision.text(id)
	}

	return hex.EncodeToString(revision.digest.Sum(nil))
}

// stateRevision feeds a digest from a buffer reused across writes, so hashing a
// state allocates only the sorted key slices.
type stateRevision struct {
	digest hash.Hash
	buf    []byte
}

func (r *stateRevision) flush(b []byte) {
	r.buf = b
	r.digest.Write(b)
}

func (r *stateRevision) section(tag byte, count int) {
	r.flush(binary.AppendUvarint(append(r.buf[:0], tag), uint64(count)))
}

func (r *stateRevision) text(value string) {
	r.flush(appendString(r.buf[:0], value))
}

func (r *stateRevision) mediaItem(item MediaItem) {
	b := r.buf[:0]
	b = appendString(b, item.ID)
	b = appendString(b, string(item.Type))
	b = appendString(b, item.Title)
	b = appendOptionalString(b, item.Creator)
	b = appendTime(b, item.AddedAt)
	b = appendOptionalString(b, item.ReleaseDate)
	b = appendOptionalString(b, item.NextReleaseDate)
	b = appendOptionalUint32(b, item.NextReleaseUnit)
	b = appendOptionalUint32(b, item.Progress)
	b = appendOptionalUint32(b, item.TotalUnits)
	b = appendOptionalString(b, item.UnitName)
	b = appendOptionalString(b, item.Status)
	b = appendOptionalTime(b, item.CompletedAt)
	b = appendOptionalTime(b, item.ProgressUpdatedAt)
	b = appendOptionalTime(b, item.LastCheckedAt)
	b = appendOptionalTime(b, item.UpdatedAt)
	b = appendOptionalTime(b, item.LastWatchedAt)
	b = appendOptionalString(b, item.LastWatchedPath)
	b = appendOptionalFloat64(b, item.LastWatchedPosition)
	b = appendOptionalTime(b, item.TorrentLastWatchedAt)
	b = appendOptionalString(b, item.TorrentLastWatchedPath)
	b = appendOptionalFloat64(b, item.TorrentLastWatchedPosition)
	b = appendOptionalString(b, item.TorrentLastWatchedSource)
	b = appendOptionalString(b, item.TorrentLastWatchedHash)
	b = appendOptionalInt64(b, item.TorrentLastWatchedFileID)
	for _, entry := range item.ViewHistory {
		b = appendString(b, entry.Path)
		b = appendTime(b, entry.At)
		b = appendOptionalFloat64(b, entry.Position)
		b = appendString(b, entry.Kind)
		b = appendOptionalString(b, entry.Source)
		b = appendOptionalString(b, entry.Hash)
		b = appendOptionalInt64(b, entry.FileID)
	}
	b = appendOptionalString(b, item.Notes)
	b = appendOptionalString(b, item.Synopsis)
	b = appendOptionalString(b, item.CoverURL)
	b = appendOptionalStrings(b, item.Tags)
	b = appendOptionalStrings(b, item.Genres)
	b = appendOptionalBool(b, item.IsBacklog)
	b = appendOptionalBool(b, item.IsIgnored)
	b = appendOptionalBool(b, item.IsDeleted)
	b = appendOptionalBool(b, item.TrackNextSeason)
	b = appendOptionalUint64(b, item.TvmazeID)
	b = appendOptionalUint32(b, item.PremiereStartedSeason)
	b = appendOptionalString(b, item.PremiereStartedDate)
	b = appendOptionalString(b, item.LastAirDate)
	b = appendString(b, item.LocalPath)
	b = appendOptionalStrings(b, &item.RemoteHosts)
	r.flush(b)
}

// appendString and friends are length-prefixed, so no two different contents
// can encode to the same bytes.

func appendString(b []byte, value string) []byte {
	b = binary.AppendUvarint(b, uint64(len(value)))
	return append(b, value...)
}

func appendOptionalString(b []byte, value *string) []byte {
	if value == nil {
		return append(b, 0)
	}
	return appendString(append(b, 1), *value)
}

func appendOptionalStrings(b []byte, values *[]string) []byte {
	if values == nil {
		return append(b, 0)
	}
	b = binary.AppendUvarint(append(b, 1), uint64(len(*values)))
	for _, value := range *values {
		b = appendString(b, value)
	}
	return b
}

func appendOptionalUint32(b []byte, value *uint32) []byte {
	if value == nil {
		return append(b, 0)
	}
	return binary.AppendUvarint(append(b, 1), uint64(*value))
}

func appendOptionalUint64(b []byte, value *uint64) []byte {
	if value == nil {
		return append(b, 0)
	}
	return binary.AppendUvarint(append(b, 1), *value)
}

func appendOptionalInt64(b []byte, value *int64) []byte {
	if value == nil {
		return append(b, 0)
	}
	return binary.AppendVarint(append(b, 1), *value)
}

func appendOptionalFloat64(b []byte, value *float64) []byte {
	if value == nil {
		return append(b, 0)
	}
	return binary.LittleEndian.AppendUint64(append(b, 1), math.Float64bits(*value))
}

func appendOptionalBool(b []byte, value *bool) []byte {
	if value == nil {
		return append(b, 0)
	}
	if *value {
		return append(b, 1, 1)
	}
	return append(b, 1, 0)
}

// appendTime hashes the instant, not its location, so the same timestamp stored
// in different zones still yields the same revision.
func appendTime(b []byte, value time.Time) []byte {
	return binary.AppendVarint(b, value.UTC().UnixNano())
}

func appendOptionalTime(b []byte, value *time.Time) []byte {
	if value == nil {
		return append(b, 0)
	}
	return appendTime(append(b, 1), *value)
}
