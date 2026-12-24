package watchlist

import (
	"context"
	"encoding/json/jsontext"
	"encoding/json/v2"
	"fmt"
	"net/http"
	"net/http/httptest"
	"strings"
	"sync"
	"testing"

	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	storage "github.com/actions-bot-builder/dotfiles/watchlistd/storage"
	"github.com/stretchr/testify/require"
)

func appendViewItem(store *storage.JSONLStore, id, title string) error {
	_, err := store.Append(context.Background(), core.Event{
		Type: core.EventItemUpsert, ItemID: id,
		Payload: core.EventPayloadData{
			core.ItemUpsertItemKey:    jsontext.Value(fmt.Sprintf(`{"id":%q,"type":"movie","title":%q,"tags":["one"]}`, id, title)),
			core.ItemUpsertPartialKey: jsontext.Value("false"),
		},
	})
	return err
}

func TestViewStateReadsTheStoreWithoutCloning(t *testing.T) {
	store, err := storage.NewJSONLStore(t.TempDir(), "node-a")
	require.NoError(t, err)
	require.NoError(t, appendViewItem(store, "tt0000001", "First"))

	var item core.MediaItem
	var revision string
	require.NoError(t, store.ViewState(context.Background(), func(state core.WatchlistState, currentRevision string) {
		item = state.Items["tt0000001"]
		revision = currentRevision
	}))
	require.Equal(t, "First", item.Title)
	require.NotEmpty(t, revision)

	// Listing code copies item values out of the view; those copies share the
	// pointer fields, which is what makes listings cheap. If this ever needs a
	// deep copy, listings are cloning the state again.
	require.True(t, store.CachedState.Items["tt0000001"].Tags == item.Tags,
		"ViewState must not clone item internals")
}

// The listing marks ignored ids from inside the read view; without that the
// flag would silently disappear when the view stopped cloning the state.
func TestListItemsMarksIgnoredIDsFromTheReadView(t *testing.T) {
	handler, _, _ := setupTestApp(t)
	created := httptest.NewRecorder()
	handler.ServeHTTP(created, newTestRequest(http.MethodPost, "/api/items",
		strings.NewReader(`{"id":"tt4000001","type":"movie","title":"Ignored"}`)))
	require.Equal(t, http.StatusCreated, created.Code, created.Body.String())
	require.True(t, storage.AddIgnored("tt4000001"))

	listed := httptest.NewRecorder()
	handler.ServeHTTP(listed, newTestRequest(http.MethodGet, "/api/items", nil))
	require.Equal(t, http.StatusOK, listed.Code, listed.Body.String())

	var items []struct {
		ID        string `json:"id"`
		IsIgnored *bool  `json:"is_ignored"`
	}
	require.NoError(t, json.Unmarshal(listed.Body.Bytes(), &items))
	require.Len(t, items, 1)
	require.NotNil(t, items[0].IsIgnored)
	require.True(t, *items[0].IsIgnored)
}

func TestViewStateRemainsConsistentWhileAppending(t *testing.T) {
	store, err := storage.NewJSONLStore(t.TempDir(), "node-a")
	require.NoError(t, err)
	require.NoError(t, appendViewItem(store, "tt0000001", "First"))

	var readers, writers sync.WaitGroup
	readErrs := make(chan error, 4)
	writers.Add(1)
	go func() {
		defer writers.Done()
		for i := range 20 {
			if err := appendViewItem(store, fmt.Sprintf("tt%07d", i+2), "Item"); err != nil {
				t.Errorf("append during reads: %v", err)
				return
			}
		}
	}()
	for range 4 {
		readers.Add(1)
		go func() {
			defer readers.Done()
			for range 20 {
				err := store.ViewState(context.Background(), func(state core.WatchlistState, _ string) {
					if state.Items["tt0000001"].Title != "First" {
						readErrs <- fmt.Errorf("read view lost the existing item")
					}
				})
				if err != nil {
					readErrs <- fmt.Errorf("view during appends: %w", err)
					return
				}
			}
		}()
	}
	writers.Wait()
	readers.Wait()
	close(readErrs)
	for err := range readErrs {
		require.NoError(t, err)
	}

	var itemCount int
	require.NoError(t, store.ViewState(context.Background(), func(state core.WatchlistState, _ string) {
		itemCount = len(state.Items)
	}))
	require.Equal(t, 21, itemCount)
}
