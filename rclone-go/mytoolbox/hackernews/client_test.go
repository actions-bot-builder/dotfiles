package hackernews

import (
	"context"
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"slices"
	"strings"
	"sync"
	"testing"
	"time"
)

func TestNewClientDefaultsToTopStoriesJSONEndpoint(t *testing.T) {
	if got, want := defaultAPIBaseURL, "https://hacker-news.firebaseio.com/v0"; got != want {
		t.Fatalf("defaultAPIBaseURL = %q, want %q", got, want)
	}
	client := NewClient(nil)
	if client.apiBaseURL != defaultAPIBaseURL {
		t.Fatalf("apiBaseURL = %q, want %q", client.apiBaseURL, defaultAPIBaseURL)
	}
	if client.httpClient == nil {
		t.Fatal("NewClient(nil) did not create an HTTP client")
	}
	if got, want := client.httpClient.Timeout, 30*time.Second; got != want {
		t.Fatalf("HTTP client timeout = %v, want %v", got, want)
	}
}

func TestClientTopStoryIDs(t *testing.T) {
	ids := make([]int, 500)
	for i := range ids {
		ids[i] = i + 1
	}
	validBody, err := json.Marshal(ids)
	if err != nil {
		t.Fatal(err)
	}

	cases := []struct {
		name    string
		status  int
		body    string
		want    []int
		wantErr bool
	}{
		{name: "all-ids", status: http.StatusOK, body: string(validBody), want: ids},
		{name: "empty-list", status: http.StatusOK, body: `[]`, want: []int{}},
		{name: "null-list", status: http.StatusOK, body: `null`, want: nil},
		{name: "malformed-json", status: http.StatusOK, body: `[1,2`, wantErr: true},
		{name: "non-array-json", status: http.StatusOK, body: `{"stories":[1]}`, wantErr: true},
		{name: "server-error", status: http.StatusInternalServerError, body: `upstream down`, wantErr: true},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			var gotMethod, gotPath, gotUA string
			server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
				gotMethod = r.Method
				gotPath = r.URL.Path
				gotUA = r.Header.Get("User-Agent")
				w.WriteHeader(tc.status)
				_, _ = w.Write([]byte(tc.body))
			}))
			defer server.Close()

			client := NewClient(server.Client())
			// A trailing slash verifies endpoint joining without double slashes.
			client.apiBaseURL = server.URL + "/"
			got, err := client.TopStoryIDs(context.Background())

			if gotMethod != http.MethodGet {
				t.Fatalf("request method = %q, want GET", gotMethod)
			}
			if gotPath != "/topstories.json" {
				t.Fatalf("request path = %q, want /topstories.json", gotPath)
			}
			if gotUA != hackerNewsUserAgent {
				t.Fatalf("User-Agent = %q, want %q", gotUA, hackerNewsUserAgent)
			}
			if tc.wantErr {
				if err == nil {
					t.Fatalf("TopStoryIDs() = %v, want an error", got)
				}
				return
			}
			if err != nil {
				t.Fatalf("TopStoryIDs() error = %v", err)
			}
			if !slices.Equal(got, tc.want) {
				t.Fatalf("TopStoryIDs() = %v, want %v", got, tc.want)
			}
		})
	}
}

func TestClientDetailsFetchesOnlyRequestedIDsAndSkipsUnusableItems(t *testing.T) {
	var mu sync.Mutex
	requested := make(map[int]int)
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.Method != http.MethodGet || r.Header.Get("User-Agent") != hackerNewsUserAgent {
			t.Errorf("item request method=%q User-Agent=%q, want GET and %q",
				r.Method, r.Header.Get("User-Agent"), hackerNewsUserAgent)
		}
		var id int
		if _, err := fmt.Sscanf(r.URL.Path, "/item/%d.json", &id); err != nil {
			http.NotFound(w, r)
			return
		}
		mu.Lock()
		requested[id]++
		mu.Unlock()
		switch id {
		case 3:
			http.NotFound(w, r)
			return
		case 8:
			http.Error(w, "item unavailable", http.StatusInternalServerError)
			return
		case 9:
			_, _ = w.Write([]byte(`{"id":`))
			return
		}
		item := map[string]any{
			"id":    id,
			"title": fmt.Sprintf(" Story %d ", id),
		}
		if id != 5 {
			item["url"] = fmt.Sprintf(" https://example.com/story-%d ", id)
		}
		if id == 1 {
			item["time"] = int64(1798600000)
		}
		if id == 2 {
			item["pubDate"] = "Wed, 30 Dec 2026 06:35:19 +0000"
		}
		switch id {
		case 4:
			item["deleted"] = true
		case 6:
			item["dead"] = true
		case 7:
			item["title"] = "   "
		}
		_ = json.NewEncoder(w).Encode(item)
	}))
	defer server.Close()

	client := NewClient(server.Client())
	client.apiBaseURL = server.URL
	ids := []int{1, 2, 3, 4, 5, 6, 7, 8, 9}
	stories, err := client.Details(context.Background(), ids)
	if err != nil {
		t.Fatalf("Details() error = %v", err)
	}
	if len(stories) != 3 {
		t.Fatalf("Details() returned %d stories, want 3: %+v", len(stories), stories)
	}
	wantTitles := map[int]string{1: "Story 1", 2: "Story 2", 5: "Story 5"}
	wantPubDates := map[int]time.Time{
		1: time.Unix(1798600000, 0).UTC(),
		2: time.Date(2026, 12, 30, 6, 35, 19, 0, time.UTC),
	}
	for _, story := range stories {
		if wantTitles[story.ID] != story.Title {
			t.Fatalf("story %d title = %q, want %q", story.ID, story.Title, wantTitles[story.ID])
		}
		if story.URL != "" {
			t.Fatalf("story %d stored URL locally: %q", story.ID, story.URL)
		}
		wantURL := fmt.Sprintf("https://news.ycombinator.com/item?id=%d", story.ID)
		if got := story.LinkURL(); got != wantURL {
			t.Fatalf("story %d link URL = %q, want %q", story.ID, got, wantURL)
		}
		if want, ok := wantPubDates[story.ID]; ok && !story.PubDate.Equal(want) {
			t.Fatalf("story %d pubDate = %v, want %v", story.ID, story.PubDate, want)
		}
	}
	mu.Lock()
	defer mu.Unlock()
	for _, id := range ids {
		if requested[id] == 0 {
			t.Fatalf("story %d was not requested", id)
		}
	}
	if len(requested) != len(ids) {
		t.Fatalf("requested IDs = %v, want only %v", requested, ids)
	}
}

func TestClientDetailsReportsErrorWhenEveryRequestFails(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		http.Error(w, "service unavailable", http.StatusServiceUnavailable)
	}))
	defer server.Close()

	client := NewClient(server.Client())
	client.apiBaseURL = server.URL
	stories, err := client.Details(context.Background(), []int{1, 2, 3})
	if err == nil {
		t.Fatalf("Details() error = nil, want error when all item requests fail (stories=%v)", stories)
	}
	if len(stories) != 0 {
		t.Fatalf("Details() stories = %v, want none", stories)
	}
}

func TestClientDetailsEmptyListMakesNoRequests(t *testing.T) {
	var requests int
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		requests++
		http.NotFound(w, r)
	}))
	defer server.Close()

	client := NewClient(server.Client())
	client.apiBaseURL = server.URL
	stories, err := client.Details(context.Background(), nil)
	if err != nil {
		t.Fatalf("Details(nil) error = %v", err)
	}
	if len(stories) != 0 || requests != 0 {
		t.Fatalf("Details(nil) = %+v with %d requests, want empty and 0", stories, requests)
	}
}

func TestStoryLinkURLAlwaysUsesCommentsPage(t *testing.T) {
	cases := []struct {
		name string
		url  string
	}{
		{name: "https", url: "https://example.com/a"},
		{name: "http-trimmed", url: " http://example.com/b "},
		{name: "empty", url: ""},
		{name: "javascript", url: "javascript:alert(1)"},
		{name: "relative", url: "relative/path"},
		{name: "protocol-relative", url: "//example.com/c"},
		{name: "ftp", url: "ftp://example.com/file"},
		{name: "missing-host", url: "https://"},
	}
	want := "https://news.ycombinator.com/item?id=9"
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			story := Story{ID: 9, URL: tc.url}
			if got := story.LinkURL(); got != want {
				t.Fatalf("LinkURL(%q) = %q, want %q", tc.url, got, want)
			}
		})
	}
	if got := strings.TrimSpace((Story{ID: 9}).CommentURL()); got != want {
		t.Fatalf("CommentURL() = %q", got)
	}
}

func TestParseItemPubDateSupportsUnixAndRFC1123Z(t *testing.T) {
	want := time.Date(2026, 12, 30, 6, 35, 19, 0, time.UTC)
	if got := parseItemPubDate(itemResponse{PubDate: "Wed, 30 Dec 2026 06:35:19 +0000"}); !got.Equal(want) {
		t.Fatalf("RFC1123Z pubDate = %v, want %v", got, want)
	}
	if got := parseItemPubDate(itemResponse{Time: want.Unix()}); !got.Equal(want) {
		t.Fatalf("unix time pubDate = %v, want %v", got, want)
	}
	if got := parseItemPubDate(itemResponse{}); !got.IsZero() {
		t.Fatalf("missing pubDate = %v, want zero", got)
	}
}
