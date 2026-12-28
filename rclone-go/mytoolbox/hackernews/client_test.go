package hackernews

import (
	"context"
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"strings"
	"sync"
	"testing"
)

func TestClientFrontPageFetchesOnlyFirstThirtyItems(t *testing.T) {
	ids := make([]int, 50)
	for i := range ids {
		ids[i] = i + 1
	}
	var mu sync.Mutex
	requested := make(map[int]int)
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch {
		case r.URL.Path == "/topstories.json":
			_ = json.NewEncoder(w).Encode(ids)
		case strings.HasPrefix(r.URL.Path, "/item/"):
			var id int
			if _, err := fmt.Sscanf(r.URL.Path, "/item/%d.json", &id); err != nil {
				http.NotFound(w, r)
				return
			}
			mu.Lock()
			requested[id]++
			mu.Unlock()
			if id == 3 {
				http.NotFound(w, r)
				return
			}
			item := map[string]any{
				"id":    id,
				"title": fmt.Sprintf(" Story %d ", id),
				"score": id * 10,
			}
			if id == 4 {
				item["deleted"] = true
			}
			_ = json.NewEncoder(w).Encode(item)
		default:
			http.NotFound(w, r)
		}
	}))
	defer server.Close()

	client := NewClient(server.Client())
	client.apiBaseURL = server.URL

	stories, err := client.FrontPage(context.Background())
	if err != nil {
		t.Fatalf("FrontPage() error = %v", err)
	}
	if len(stories) != 28 {
		t.Fatalf("FrontPage() returned %d stories, want 28", len(stories))
	}
	for _, story := range stories {
		if story.ID == 3 || story.ID == 4 {
			t.Fatalf("FrontPage() included skipped story %d", story.ID)
		}
		if story.Title != fmt.Sprintf("Story %d", story.ID) {
			t.Fatalf("story %d title = %q", story.ID, story.Title)
		}
		if story.Points != story.ID*10 {
			t.Fatalf("story %d points = %d", story.ID, story.Points)
		}
		if got := story.CommentURL(); got != fmt.Sprintf("https://news.ycombinator.com/item?id=%d", story.ID) {
			t.Fatalf("story %d comment URL = %q", story.ID, got)
		}
	}
	mu.Lock()
	defer mu.Unlock()
	for id := 1; id <= 30; id++ {
		if requested[id] == 0 {
			t.Fatalf("story %d was not requested", id)
		}
	}
	for id := 31; id <= 50; id++ {
		if requested[id] != 0 {
			t.Fatalf("story %d beyond the front page was requested", id)
		}
	}
}

func TestClientFrontPageSkipsDeadAndBlankTitleStories(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch r.URL.Path {
		case "/topstories.json":
			_ = json.NewEncoder(w).Encode([]int{1, 2, 3})
		case "/item/1.json":
			_ = json.NewEncoder(w).Encode(map[string]any{"id": 1, "title": "Dead story", "score": 100, "dead": true})
		case "/item/2.json":
			_ = json.NewEncoder(w).Encode(map[string]any{"id": 2, "title": "   ", "score": 200})
		case "/item/3.json":
			_ = json.NewEncoder(w).Encode(map[string]any{"id": 3, "title": " Kept story ", "score": 300})
		default:
			http.NotFound(w, r)
		}
	}))
	defer server.Close()

	client := NewClient(server.Client())
	client.apiBaseURL = server.URL
	stories, err := client.FrontPage(context.Background())
	if err != nil {
		t.Fatalf("FrontPage() error = %v", err)
	}
	if len(stories) != 1 || stories[0].ID != 3 || stories[0].Title != "Kept story" || stories[0].Points != 300 {
		t.Fatalf("FrontPage() stories = %+v", stories)
	}
}

func TestClientFrontPageEmptyTopStories(t *testing.T) {
	var itemRequests int
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path == "/topstories.json" {
			_ = json.NewEncoder(w).Encode([]int{})
			return
		}
		itemRequests++
		http.NotFound(w, r)
	}))
	defer server.Close()

	client := NewClient(server.Client())
	client.apiBaseURL = server.URL
	stories, err := client.FrontPage(context.Background())
	if err != nil {
		t.Fatalf("FrontPage() error = %v", err)
	}
	if len(stories) != 0 {
		t.Fatalf("FrontPage() stories = %+v, want none", stories)
	}
	if itemRequests != 0 {
		t.Fatalf("item requests = %d, want 0", itemRequests)
	}
}

func TestClientFrontPageFailsWhenTopStoriesFails(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		http.Error(w, "upstream down", http.StatusInternalServerError)
	}))
	defer server.Close()

	client := NewClient(server.Client())
	client.apiBaseURL = server.URL
	if _, err := client.FrontPage(context.Background()); err == nil {
		t.Fatal("expected top-stories failure to be reported")
	}
}
