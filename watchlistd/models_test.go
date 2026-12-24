package watchlist

import (
	"fmt"
	"reflect"
	"testing"
	"time"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	"github.com/stretchr/testify/require"
)

// mediaItemFieldCount is a tripwire for struct changes. Bump it only after
// checking that cloneMediaItem copies any field added to MediaItem: a reference
// field left out of the clone aliases the store's cached state, so mutating one
// caller's copy silently edits another's.
const mediaItemFieldCount = 51

var cloneFixtureTime = time.Date(2026, 1, 2, 3, 4, 5, 0, time.UTC)

func TestCloneMediaItemCopiesEveryField(t *testing.T) {
	require.Equal(t, mediaItemFieldCount, reflect.TypeFor[core.MediaItem]().NumField(),
		"MediaItem changed: make cloneMediaItem copy the new field, then update mediaItemFieldCount")

	original := populatedMediaItem(t)
	cloned := core.CloneMediaItem(original)
	require.Equal(t, original, cloned, "the clone must keep every field value")

	// Walk the clone against the original: any pointer, slice or nested
	// reference still reachable from both means cloneMediaItem forgot a field.
	originalValue := reflect.ValueOf(&original).Elem()
	clonedValue := reflect.ValueOf(&cloned).Elem()
	for i := range originalValue.NumField() {
		field := originalValue.Type().Field(i)
		requireNoSharedMemory(t, field.Name, originalValue.Field(i), clonedValue.Field(i))
	}
}

// populatedMediaItem fills every field through reflection, so a field added to
// MediaItem is exercised without touching this file.
func populatedMediaItem(t *testing.T) core.MediaItem {
	t.Helper()
	var item core.MediaItem
	value := reflect.ValueOf(&item).Elem()
	for i := range value.NumField() {
		populateField(t, value.Field(i), value.Type().Field(i).Name)
	}
	return item
}

func populateField(t *testing.T, field reflect.Value, name string) {
	t.Helper()
	switch field.Kind() {
	case reflect.String:
		field.SetString("value-" + name)
	case reflect.Bool:
		field.SetBool(true)
	case reflect.Uint32, reflect.Uint64:
		field.SetUint(7)
	case reflect.Int64:
		field.SetInt(9)
	case reflect.Float32, reflect.Float64:
		field.SetFloat(12.5)
	case reflect.Pointer:
		pointee := reflect.New(field.Type().Elem())
		populateField(t, pointee.Elem(), name)
		field.Set(pointee)
	case reflect.Slice:
		field.Set(reflect.MakeSlice(field.Type(), 2, 2))
		for i := range field.Len() {
			populateField(t, field.Index(i), fmt.Sprintf("%s-%d", name, i))
		}
	case reflect.Struct:
		if field.Type() == reflect.TypeFor[time.Time]() {
			field.Set(reflect.ValueOf(cloneFixtureTime))
			break
		}
		for i := range field.NumField() {
			populateField(t, field.Field(i), field.Type().Field(i).Name)
		}
	default:
		t.Fatalf("populateField: unhandled kind %s for %s", field.Kind(), name)
	}
}

// requireNoSharedMemory asserts that cloned holds no memory reachable from
// original, field by field.
func requireNoSharedMemory(t *testing.T, name string, original, cloned reflect.Value) {
	t.Helper()
	switch original.Kind() {
	case reflect.Pointer:
		require.Equal(t, original.IsNil(), cloned.IsNil(), "%s: clone changed nil-ness", name)
		if original.IsNil() {
			return
		}
		require.NotEqual(t, original.Pointer(), cloned.Pointer(),
			"%s: clone shares the original pointer", name)
		requireNoSharedMemory(t, name, original.Elem(), cloned.Elem())
	case reflect.Slice:
		require.Equal(t, original.Len(), cloned.Len(), "%s: clone changed the length", name)
		if original.Len() == 0 {
			return
		}
		require.NotEqual(t, original.Pointer(), cloned.Pointer(),
			"%s: clone shares the original backing array", name)
		for i := range original.Len() {
			requireNoSharedMemory(t, fmt.Sprintf("%s[%d]", name, i), original.Index(i), cloned.Index(i))
		}
	case reflect.Struct:
		for i := range original.NumField() {
			if !original.Field(i).CanInterface() {
				// A copied value already detaches unexported internals such as
				// time.Time's, which are immutable by contract.
				continue
			}
			requireNoSharedMemory(t, name+"."+original.Type().Field(i).Name,
				original.Field(i), cloned.Field(i))
		}
	}
}
