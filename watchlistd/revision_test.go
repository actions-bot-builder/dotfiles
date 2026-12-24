package watchlist

import (
	"reflect"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/stretchr/testify/require"
)

var responseOnlyFields = map[string]bool{
	"Collection": true, "LastRead": true, "PosterStatus": true, "KindleIgnored": true,
	// Provider scores, overlaid on read from the machine-local ratings cache.
	"ImdbRating": true, "ImdbVotes": true, "AnilistRating": true,
	"AnilistVotes": true, "AnilistID": true, "AnilistSeason": true,
}

func revisionOf(t *testing.T, state core.WatchlistState) string {
	t.Helper()
	return core.RevisionForState(state)
}

// A field left out of revisionForState would leave clients looking at stale
// data while the revision claims nothing changed, so every field must move it.
func TestRevisionTracksEveryField(t *testing.T) {
	item := populatedMediaItem(t)
	unchanged := revisionOf(t, core.WatchlistState{Items: map[string]core.MediaItem{item.ID: item}})

	itemValue := reflect.ValueOf(&item).Elem()
	for i := range itemValue.NumField() {
		field := itemValue.Type().Field(i)
		if responseOnlyFields[field.Name] {
			// Overlaid on read from machine-local state (this host's collection,
			// reading date, poster status, Kindle-ignored flag) and never
			// stored in shared state, so it cannot move a revision.
			continue
		}
		changed := populatedMediaItem(t)
		mutateField(t, reflect.ValueOf(&changed).Elem().Field(i), field.Name)
		changedRevision := revisionOf(t, core.WatchlistState{Items: map[string]core.MediaItem{changed.ID: changed}})
		require.NotEqual(t, unchanged, changedRevision,
			"revision ignores MediaItem.%s", field.Name)
	}
}

func TestRevisionDistinguishesStateSections(t *testing.T) {
	item := populatedMediaItem(t)
	items := map[string]core.MediaItem{item.ID: item}
	unchanged := revisionOf(t, core.WatchlistState{Items: items})

	require.NotEqual(t, unchanged, revisionOf(t, core.WatchlistState{Trash: items}),
		"a trashed item must change the revision")
	require.NotEqual(t, unchanged, revisionOf(t, core.WatchlistState{
		Items: items, Ignored: map[string]struct{}{"ignored-id": {}},
	}), "an ignored id must change the revision")
	require.NotEqual(t, unchanged, revisionOf(t, core.WatchlistState{
		Items: items, CustomOrder: []string{item.ID},
	}), "the custom order must change the revision")
}

// Field values are length-prefixed: concatenating them without boundaries would
// let different states hash identically.
func TestRevisionSeparatesAdjacentFieldValues(t *testing.T) {
	left, right := populatedMediaItem(t), populatedMediaItem(t)
	leftNotes, leftSynopsis := "ab", "c"
	rightNotes, rightSynopsis := "a", "bc"
	left.Notes, left.Synopsis = &leftNotes, &leftSynopsis
	right.Notes, right.Synopsis = &rightNotes, &rightSynopsis

	require.NotEqual(t,
		revisionOf(t, core.WatchlistState{Items: map[string]core.MediaItem{left.ID: left}}),
		revisionOf(t, core.WatchlistState{Items: map[string]core.MediaItem{right.ID: right}}))
}

func TestRevisionIsStableAcrossMapOrder(t *testing.T) {
	first, second := populatedMediaItem(t), populatedMediaItem(t)
	second.ID, second.Title = "second-item", "Second"
	forward := map[string]core.MediaItem{first.ID: first, second.ID: second}
	backward := make(map[string]core.MediaItem, len(forward))
	for id, item := range forward {
		backward[id] = item
	}

	revision := revisionOf(t, core.WatchlistState{Items: forward})
	require.Equal(t, revision, revisionOf(t, core.WatchlistState{Items: backward}))
	require.Len(t, revision, 64, "the revision must keep its sha256 hex form for ETags")
}

func mutateField(t *testing.T, field reflect.Value, name string) {
	t.Helper()
	switch field.Kind() {
	case reflect.Pointer:
		field.SetZero()
	case reflect.Slice:
		// Append rather than replace: a slice of structs must stay assignable.
		field.Set(reflect.Append(field, reflect.Zero(field.Type().Elem())))
	case reflect.String:
		field.SetString(field.String() + "-changed")
	case reflect.Bool:
		field.SetBool(!field.Bool())
	case reflect.Uint32, reflect.Uint64:
		field.SetUint(field.Uint() + 1)
	case reflect.Int64:
		field.SetInt(field.Int() + 1)
	case reflect.Struct:
		require.Equal(t, reflect.TypeFor[time.Time](), field.Type(),
			"mutateField does not know how to change %s", name)
		field.Set(reflect.ValueOf(field.Interface().(time.Time).Add(time.Second)))
	default:
		t.Fatalf("mutateField: unhandled kind %s for %s", field.Kind(), name)
	}
}
