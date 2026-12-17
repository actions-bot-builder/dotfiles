package telegramfilter

import (
	"context"
	"net/http"
	"net/http/httptest"
	"net/url"
	"strings"
	"sync"
	"testing"
)

func TestTelegramClientSendsHTMLPost(t *testing.T) {
	var (
		mu   sync.Mutex
		form url.Values
	)
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/bot123:abc/sendMessage" {
			t.Errorf("path = %q", r.URL.Path)
		}
		if err := r.ParseForm(); err != nil {
			t.Errorf("ParseForm: %v", err)
		}
		mu.Lock()
		form = r.PostForm
		mu.Unlock()
		_, _ = w.Write([]byte("{\"ok\":true}"))
	}))
	defer server.Close()

	client := NewTelegramClient(server.Client(), "123:abc", "-100123")
	client.baseURL = server.URL
	post := Post{
		Channel: "samplechannel",
		ID:      102,
		URL:     "https://t.me/samplechannel/102",
		Text:    "Sample Game",
		HTML:    "<b>Sample Game</b>",
	}
	if err := client.SendPost(context.Background(), post); err != nil {
		t.Fatalf("SendPost() error: %v", err)
	}

	mu.Lock()
	defer mu.Unlock()
	if form.Get("chat_id") != "-100123" {
		t.Fatalf("chat_id = %q", form.Get("chat_id"))
	}
	if form.Get("parse_mode") != "HTML" {
		t.Fatalf("parse_mode = %q", form.Get("parse_mode"))
	}
	if !strings.Contains(form.Get("text"), "<a href=\"https://t.me/samplechannel/102\">@samplechannel</a>") {
		t.Fatalf("text = %q", form.Get("text"))
	}
}

func TestTelegramClientFallsBackToPlainText(t *testing.T) {
	var (
		mu       sync.Mutex
		requests []url.Values
	)
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if err := r.ParseForm(); err != nil {
			t.Errorf("ParseForm: %v", err)
		}
		mu.Lock()
		requests = append(requests, r.PostForm)
		count := len(requests)
		mu.Unlock()
		if count == 1 {
			w.WriteHeader(http.StatusBadRequest)
			_, _ = w.Write([]byte("{\"ok\":false,\"description\":\"Bad Request: can't parse entities\"}"))
			return
		}
		_, _ = w.Write([]byte("{\"ok\":true}"))
	}))
	defer server.Close()

	client := NewTelegramClient(server.Client(), "123:abc", "-100123")
	client.baseURL = server.URL
	post := Post{Channel: "samplechannel", ID: 102, URL: "https://t.me/samplechannel/102", Text: "Sample Game", HTML: "<b>broken"}
	if err := client.SendPost(context.Background(), post); err != nil {
		t.Fatalf("SendPost() error: %v", err)
	}

	mu.Lock()
	defer mu.Unlock()
	if len(requests) != 2 {
		t.Fatalf("requests = %d, want 2", len(requests))
	}
	if requests[0].Get("parse_mode") != "HTML" {
		t.Fatalf("first parse_mode = %q", requests[0].Get("parse_mode"))
	}
	if requests[1].Get("parse_mode") != "" {
		t.Fatalf("fallback parse_mode = %q", requests[1].Get("parse_mode"))
	}
	if !strings.Contains(requests[1].Get("text"), "https://t.me/samplechannel/102") {
		t.Fatalf("fallback text = %q", requests[1].Get("text"))
	}
}

func TestTelegramClientTruncatesLongPostsAsPlainText(t *testing.T) {
	var form url.Values
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if err := r.ParseForm(); err != nil {
			t.Errorf("ParseForm: %v", err)
		}
		form = r.PostForm
		_, _ = w.Write([]byte(`{"ok":true}`))
	}))
	defer server.Close()

	client := NewTelegramClient(server.Client(), "123:abc", "-100123")
	client.baseURL = server.URL
	longText := strings.Repeat("á", 5000)
	post := Post{
		Channel: "samplechannel",
		ID:      102,
		URL:     "https://t.me/samplechannel/102",
		Text:    longText,
		HTML:    "<b>" + longText + "</b>",
	}
	if err := client.SendPost(context.Background(), post); err != nil {
		t.Fatalf("SendPost() error: %v", err)
	}

	if got := form.Get("parse_mode"); got != "" {
		t.Fatalf("long post parse_mode = %q, want plain text", got)
	}
	if got := telegramTextUnits(form.Get("text")); got > maxTelegramTextUnits {
		t.Fatalf("text length = %d units, want <= %d", got, maxTelegramTextUnits)
	}
	if !strings.HasSuffix(form.Get("text"), "…") {
		t.Fatalf("text was not truncated: %q", form.Get("text"))
	}
}

func TestNewTelegramClientRequiresCredentials(t *testing.T) {
	if client := NewTelegramClient(nil, "", "chat"); client != nil {
		t.Fatal("expected nil client without a bot token")
	}
	if client := NewTelegramClient(nil, "token", " "); client != nil {
		t.Fatal("expected nil client without a chat ID")
	}
}
