package telegramfilter

import (
	"context"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func loadFixture(t *testing.T, name string) []byte {
	t.Helper()
	body, err := os.ReadFile(filepath.Join("testdata", name))
	if err != nil {
		t.Fatalf("read fixture: %v", err)
	}
	return body
}

func TestParsePreviewFindsSyntheticPost(t *testing.T) {
	posts, err := ParsePreview("samplechannel", loadFixture(t, "sample_channel_preview.html"))
	if err != nil {
		t.Fatalf("ParsePreview() error: %v", err)
	}
	if len(posts) == 0 {
		t.Fatal("expected parsed posts")
	}

	var post *Post
	for i := range posts {
		if posts[i].ID == 102 {
			post = &posts[i]
			break
		}
	}
	if post == nil {
		t.Fatal("expected message 102")
	}
	if post.Channel != "samplechannel" {
		t.Fatalf("channel = %q", post.Channel)
	}
	if post.URL != "https://t.me/samplechannel/102" {
		t.Fatalf("url = %q", post.URL)
	}
	if want := time.Date(2024, 1, 2, 3, 4, 5, 0, time.UTC); !post.PublishedAt.Equal(want) {
		t.Fatalf("published = %v, want %v", post.PublishedAt, want)
	}
	if !strings.Contains(post.Text, "Sample Game is available") {
		t.Fatalf("text = %q", post.Text)
	}
	if !strings.Contains(post.Text, "#ExampleStore") {
		t.Fatalf("text lost hashtag: %q", post.Text)
	}
	if !strings.Contains(post.HTML, "https://example.com/deal") {
		t.Fatalf("sanitized HTML lost link: %q", post.HTML)
	}
	if !strings.Contains(post.HTML, "https://t.me/samplechannel?q=%23ExampleStore") {
		t.Fatalf("relative hashtag link was not resolved: %q", post.HTML)
	}
	if strings.Contains(post.HTML, "style=") || strings.Contains(post.HTML, "class=\"emoji\"") {
		t.Fatalf("sanitized HTML kept unsupported attributes: %q", post.HTML)
	}
}

func TestParsePreviewMatchesConfiguredQuery(t *testing.T) {
	posts, err := ParsePreview("samplechannel", loadFixture(t, "sample_channel_preview.html"))
	if err != nil {
		t.Fatalf("ParsePreview() error: %v", err)
	}

	for _, post := range posts {
		if post.ID != 102 {
			continue
		}
		if !Matches(post.Text, [][]string{{"Sample Game"}}) {
			t.Fatalf("today's post did not match query: %q", post.Text)
		}
		if Matches(post.Text, [][]string{{"Sample Game", "Xbox"}}) {
			t.Fatal("post matched when a required term was missing")
		}
		return
	}
	t.Fatal("expected message 102")
}

func TestPreviewClientRequestsOlderPage(t *testing.T) {
	var gotPath, gotBefore string
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		gotPath = r.URL.Path
		gotBefore = r.URL.Query().Get("before")
		w.Header().Set("Content-Type", "text/html")
		_, _ = w.Write(loadFixture(t, "sample_channel_preview.html"))
	}))
	defer server.Close()

	client := NewPreviewClient(server.Client())
	client.baseURL = server.URL
	posts, err := client.Posts(context.Background(), "samplechannel", 101)
	if err != nil {
		t.Fatalf("Posts() error: %v", err)
	}
	if len(posts) != 2 {
		t.Fatalf("posts = %d, want 2", len(posts))
	}
	if gotPath != "/s/samplechannel" {
		t.Fatalf("path = %q", gotPath)
	}
	if gotBefore != "101" {
		t.Fatalf("before = %q", gotBefore)
	}
}
