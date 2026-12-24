package watchlist

import (
	"bufio"
	"context"
	"encoding/json/v2"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"sync"
	"testing"
	"time"

	app "github.com/actions-bot-builder/dotfiles/watchlistd/app"
	core "github.com/actions-bot-builder/dotfiles/watchlistd/core"
	watchorder "github.com/actions-bot-builder/dotfiles/watchlistd/watchorder"
	"github.com/stretchr/testify/require"

	watchlistapi "github.com/actions-bot-builder/dotfiles/watchlistd/api"
)

func TestGeneratedClientHealthRevisionAndVersion(t *testing.T) {
	client := newContractClient(t)
	ctx := context.Background()

	version, err := client.VersionWithResponse(ctx)
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, version.StatusCode())

	ping, err := client.PingWithResponse(ctx)
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, ping.StatusCode())
	require.Equal(t, string(core.BackgroundStatusOK), ping.JSON200.Status)

	health, err := client.GetHealthWithResponse(ctx)
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, health.StatusCode())
	require.Equal(t, string(core.BackgroundStatusOK), health.JSON200.Status)

	title := "Revision Check"
	_, err = client.CreateItemWithResponse(ctx, watchlistapi.CreateItemJSONRequestBody{
		Id: "tt3000010", Type: watchlistapi.CreateItemInputTypeMovie, Title: &title,
	})
	require.NoError(t, err)

	revision, err := client.GetRevisionWithResponse(ctx)
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, revision.StatusCode())
	require.NotEmpty(t, revision.JSON200.Revision)

	list := mustList(t, client)
	require.NotNil(t, list.HTTPResponse.Header.Get("X-Watchlist-Revision"))
	require.Equal(t, revision.JSON200.Revision, list.HTTPResponse.Header.Get("X-Watchlist-Revision"),
		"the revision endpoint and list header must describe the same state")
}

func TestGeneratedClientIgnoredAndCustomOrder(t *testing.T) {
	client := newContractClient(t)
	ctx := context.Background()

	added, err := client.AddIgnoredWithResponse(ctx, "tt3000020")
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, added.StatusCode())

	ignored, err := client.GetIgnoredListWithResponse(ctx)
	require.NoError(t, err)
	require.Equal(t, []string{"tt3000020"}, *ignored.JSON200)

	removed, err := client.RemoveIgnoredWithResponse(ctx, "tt3000020")
	require.NoError(t, err)
	require.Equal(t, http.StatusNoContent, removed.StatusCode())

	ignored, err = client.GetIgnoredListWithResponse(ctx)
	require.NoError(t, err)
	require.Empty(t, *ignored.JSON200)

	order := watchlistapi.CustomOrder{"tt3000021", "tt3000022"}
	saved, err := client.SetCustomOrderWithResponse(ctx, order)
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, saved.StatusCode())
	loaded, err := client.GetCustomOrderWithResponse(ctx)
	require.NoError(t, err)
	require.Equal(t, order, *loaded.JSON200)
}

// The generated router and the embedded OpenAPI document must stay in sync:
// malformed path/query/body values have to be rejected before they reach the
// domain layer.
func TestGeneratedClientRejectsContractViolations(t *testing.T) {
	client := newContractClient(t)
	ctx := context.Background()

	invalidID, err := client.DeleteItemWithResponse(ctx, "not a valid id")
	require.NoError(t, err)
	require.Equal(t, http.StatusBadRequest, invalidID.StatusCode())
	require.NotNil(t, invalidID.JSON400)

	invalidType, err := client.CreateItemWithResponse(ctx, watchlistapi.CreateItemJSONRequestBody{
		Id: "tt3000030", Type: watchlistapi.CreateItemInputType("podcast"),
	})
	require.NoError(t, err)
	require.Equal(t, http.StatusBadRequest, invalidType.StatusCode())
	require.NotNil(t, invalidType.JSON400)

	emptyQuery, err := client.SearchGamesWithResponse(ctx, &watchlistapi.SearchGamesParams{})
	require.NoError(t, err)
	require.Equal(t, http.StatusBadRequest, emptyQuery.StatusCode())

	notes := "orphan"
	missingNotes, err := client.UpdateNotesWithResponse(ctx, "tt3999999", watchlistapi.UpdateNotesJSONRequestBody{Notes: notes})
	require.NoError(t, err)
	require.Equal(t, http.StatusNotFound, missingNotes.StatusCode())
	require.NotNil(t, missingNotes.JSON404)

	missingRefresh, err := client.RefreshItemMetadataWithResponse(ctx, "tt3999999")
	require.NoError(t, err)
	require.Equal(t, http.StatusNotFound, missingRefresh.StatusCode())
	require.NotNil(t, missingRefresh.JSON404)

	missingDelete, err := client.DeleteItemWithResponse(ctx, "tt9999998")
	require.NoError(t, err)
	require.Equal(t, http.StatusNotFound, missingDelete.StatusCode())
	require.NotNil(t, missingDelete.JSON404)
	require.Equal(t, string(core.ApiErrorItemNotFound), missingDelete.JSON404.Code)
}

func TestGeneratedRouterRejectsSchemaInvalidPatchFields(t *testing.T) {
	_, baseURL := newContractServer(t)
	request, err := http.NewRequestWithContext(context.Background(), http.MethodPatch,
		baseURL+"/api/items/tt3000031", strings.NewReader(`{"operation_id":"invalid-progress","progress":"not-an-integer"}`))
	require.NoError(t, err)
	request.Header.Set("Content-Type", "application/json")
	response, err := http.DefaultClient.Do(request)
	require.NoError(t, err)
	t.Cleanup(func() { _ = response.Body.Close() })
	_, err = io.Copy(io.Discard, response.Body)
	require.NoError(t, err)
	require.Equal(t, http.StatusBadRequest, response.StatusCode,
		"schema-invalid request properties should fail OpenAPI validation before reaching the handler")
}

// rawPostJSON issues an application/json POST that the typed client cannot
// express, such as a body omitting a required field or setting it to null.
func rawPostJSON(t *testing.T, url, body string) (*http.Response, watchlistapi.ApiError) {
	t.Helper()
	response, err := http.Post(url, "application/json", strings.NewReader(body))
	require.NoError(t, err)
	t.Cleanup(func() { _ = response.Body.Close() })
	var apiError watchlistapi.ApiError
	_ = json.UnmarshalRead(response.Body, &apiError)
	return response, apiError
}

func TestGeneratedClientStreamsEvents(t *testing.T) {
	client := newContractClient(t)
	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()

	response, err := client.SubscribeEvents(ctx)
	require.NoError(t, err)
	defer func() { _ = response.Body.Close() }()
	require.Contains(t, response.Header.Get("Content-Type"), "text/event-stream")

	reader := bufio.NewReader(response.Body)
	firstRevision := readRevisionEvent(t, reader, ctx)
	require.NotEmpty(t, firstRevision)

	title := "Streamed Item"
	_, err = client.CreateItemWithResponse(ctx, watchlistapi.CreateItemJSONRequestBody{
		Id: "tt1239999", Type: watchlistapi.CreateItemInputTypeTv, Title: &title,
	})
	require.NoError(t, err)
	require.NotEqual(t, firstRevision, readRevisionEvent(t, reader, ctx))
}

func TestConcurrentWritesSSERevisionMatchesRevisionEndpoint(t *testing.T) {
	handler, baseDir, _ := setupTestApp(t)
	server := httptest.NewServer(handler)
	defer server.Close()
	client, err := watchlistapi.NewClientWithResponses(server.URL)
	require.NoError(t, err)

	ctx, cancel := context.WithTimeout(context.Background(), 10*time.Second)
	defer cancel()
	stream, err := client.SubscribeEvents(ctx)
	require.NoError(t, err)
	defer func() { _ = stream.Body.Close() }()
	reader := bufio.NewReader(stream.Body)
	_ = readRevisionEvent(t, reader, ctx)

	const itemID = "tt3000055"
	title := "Concurrent revision"
	created, err := client.CreateItemWithResponse(ctx, watchlistapi.CreateItemJSONRequestBody{
		Id: itemID, Type: watchlistapi.CreateItemInputTypeMovie, Title: &title,
	})
	require.NoError(t, err)
	require.Equal(t, http.StatusCreated, created.StatusCode())

	var wait sync.WaitGroup
	errs := make(chan error, 3)
	wait.Add(3)
	go func() {
		defer wait.Done()
		_, appendErr := core.CurrentEventStore().Append(ctx, core.Event{
			Type: core.EventIgnoredAdd, ItemID: "tt3000056", Payload: core.EventPayloadData{},
		})
		errs <- appendErr
	}()
	go func() {
		defer wait.Done()
		collection := "local shelf"
		patched, patchErr := client.PatchItemWithResponse(ctx, itemID, watchlistapi.PatchItemJSONRequestBody{
			OperationId: "concurrent-local-patch", Collection: &collection,
		})
		if patchErr == nil && patched.StatusCode() != http.StatusOK {
			patchErr = fmt.Errorf("local patch returned HTTP %d", patched.StatusCode())
		}
		errs <- patchErr
	}()
	go func() {
		defer wait.Done()
		now := time.Now().UTC()
		saveErr := app.SaveWatchOrderRecord(baseDir, watchorder.WatchOrderRecord{
			WatchlistID: itemID, Title: title, LastCheckedAt: &now,
			Items: []watchorder.WatchOrderStoredEntry{{ID: watchorder.FlexUint64(43), TitleEnglish: title, Section: watchorder.WatchOrderSectionMain}},
		})
		errs <- saveErr
	}()
	wait.Wait()
	close(errs)
	for writeErr := range errs {
		require.NoError(t, writeErr)
	}

	revision, err := client.GetRevisionWithResponse(ctx)
	require.NoError(t, err)
	require.Equal(t, http.StatusOK, revision.StatusCode())
	want := revision.JSON200.Revision
	deadline := time.Now().Add(5 * time.Second)
	for time.Now().Before(deadline) {
		if got := readRevisionEvent(t, reader, ctx); got == want {
			return
		}
	}
	t.Fatalf("last SSE revision did not settle to API revision %q", want)
}

func readRevisionEvent(t *testing.T, reader *bufio.Reader, ctx context.Context) string {
	t.Helper()
	deadline := time.Now().Add(5 * time.Second)
	for time.Now().Before(deadline) {
		require.NoError(t, ctx.Err())
		line, err := reader.ReadString('\n')
		if err != nil && ctx.Err() == nil {
			t.Fatalf("read SSE stream: %v", err)
		}
		data, ok := strings.CutPrefix(strings.TrimRight(line, "\r\n"), "data: ")
		if !ok {
			continue
		}
		var payload struct {
			Revision string `json:"revision"`
		}
		if json.Unmarshal([]byte(data), &payload) == nil && payload.Revision != "" {
			return payload.Revision
		}
	}
	t.Fatal("timed out waiting for an SSE revision event")
	return ""
}
