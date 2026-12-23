package watchlist

import (
	"encoding/json/v2"
	"path/filepath"
	"reflect"
	"strings"
	"testing"
	"time"
	"unicode/utf8"
)

func FuzzParseTorrentStreamURL(f *testing.F) {
	for _, seed := range []string{
		"",
		"/media/local/Show.S01E02.mkv",
		"http://127.0.0.1:8787/torrents/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa/stream/2/file.mkv",
		"http://127.0.0.1:8787/torrents/not-a-hash/stream/2/file.mkv",
		"magnet:?xt=urn:btih:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
	} {
		f.Add(seed)
	}
	f.Fuzz(func(t *testing.T, value string) {
		ref, ok := parseTorrentStreamURL(value)
		again, againOK := parseTorrentStreamURL(value)
		if ok != againOK || ref != again {
			t.Fatalf("parseTorrentStreamURL(%q) is not deterministic", value)
		}
		if ok && ref.FileName == "" {
			t.Fatalf("accepted stream URL has no file name: %#v", ref)
		}
		if ok && ref.HasFileID && ref.FileID <= 0 {
			t.Fatalf("accepted stream URL has an invalid file id: %#v", ref)
		}
		if ok && !ref.HasFileID && ref.FileID != 0 {
			t.Fatalf("stream URL without a file id has a nonzero id: %#v", ref)
		}
	})
}

func FuzzDecodeEvent(f *testing.F) {
	f.Add([]byte(`{"id":"event-1","lamport":1,"sequence":1,"timestamp":"2026-01-02T03:04:05Z","node_id":"node-a","type":"ITEM_UPSERT","item_id":"tt1234567","payload":{}}`))
	f.Add([]byte(`{"id":"event-2","unknown":true}`))
	f.Add([]byte{0xff, 0x00, '{', '}'})
	f.Fuzz(func(t *testing.T, data []byte) {
		first, firstErr := decodeEvent(data)
		second, secondErr := decodeEvent(data)
		if (firstErr == nil) != (secondErr == nil) || !reflect.DeepEqual(first, second) {
			t.Fatal("decodeEvent is not deterministic")
		}
	})
}

func FuzzReplayEvents(f *testing.F) {
	seed, _ := json.Marshal([]Event{{
		ID: "event-1", Lamport: 1, Sequence: 1, NodeID: "node-a", Type: EventIgnoredAdd,
		ItemID: "tt1234567", Timestamp: time.Date(2026, 1, 2, 3, 4, 5, 0, time.UTC), Payload: eventPayloadData{},
	}})
	f.Add(seed)
	f.Add([]byte("[]"))
	f.Add([]byte("null"))
	f.Fuzz(func(t *testing.T, data []byte) {
		var events []Event
		if err := json.Unmarshal(data, &events); err != nil {
			return
		}
		first, firstErr := ReplayEvents(events)
		second, secondErr := ReplayEvents(events)
		if (firstErr == nil) != (secondErr == nil) || !reflect.DeepEqual(first, second) {
			t.Fatal("ReplayEvents is not deterministic")
		}
	})
}

func FuzzSafeJoin(f *testing.F) {
	for _, seed := range []string{"", ".", "media/Show.mkv", "../outside", `..\outside`, "%2e%2e/outside", "a//b"} {
		f.Add(seed)
	}
	base := filepath.Join(string(filepath.Separator), "watchlist-fuzz-root")
	f.Fuzz(func(t *testing.T, rest string) {
		joined, ok := safeJoin(base, rest)
		if !ok {
			return
		}
		if !pathWithin(base, joined) {
			t.Fatalf("safeJoin(%q) escaped %q to %q", rest, base, joined)
		}
	})
}

func FuzzEscapeHref(f *testing.F) {
	for _, seed := range []string{"", "plain name.mkv", `a\" onload=alert(1)`, "a&b#c?d%25", "<script>alert(1)</script>"} {
		f.Add(seed)
	}
	f.Fuzz(func(t *testing.T, value string) {
		escaped := escapeHref(value)
		if strings.ContainsAny(escaped, "#?\"<>&`") {
			t.Fatalf("escaped href retained a reserved delimiter: %q", escaped)
		}
		if !utf8.ValidString(escaped) {
			t.Fatalf("escapeHref returned invalid UTF-8 for %q", value)
		}
	})
}

func FuzzParseJackett(f *testing.F) {
	f.Add([]byte(jackettFixture))
	f.Add([]byte(`<rss><channel><item><title>x</title></item></channel></rss>`))
	f.Add([]byte{0xff, 0x00})
	f.Fuzz(func(t *testing.T, body []byte) {
		_, _ = parseJackettResults(body)
	})
}

func FuzzParseNyaa(f *testing.F) {
	f.Add([]byte(`<rss><channel><item><title>Show</title><link>magnet:?xt=urn:btih:aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa</link></item></channel></rss>`))
	f.Add([]byte{0xff, '<', '>'})
	f.Fuzz(func(t *testing.T, body []byte) {
		_, _ = parseNyaaResults(body)
	})
}

func FuzzParsePirateBay(f *testing.F) {
	f.Add([]byte(`[{"id":"1","name":"Show","info_hash":"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa","seeders":"1"}]`))
	f.Add([]byte(`{"unexpected":true}`))
	f.Fuzz(func(t *testing.T, body []byte) {
		_, _ = parsePirateBayResults(body)
	})
}

func FuzzParseRutor(f *testing.F) {
	f.Add([]byte(rutorFixture))
	f.Add([]byte(`<table><tr><td> hostile <script`))
	f.Fuzz(func(t *testing.T, body []byte) {
		_ = parseRutorResults(body)
	})
}

func FuzzCleanHTMLSummary(f *testing.F) {
	for _, seed := range []string{"", "plain text", "<p>Hello<br>world</p>", "&lt;script&gt;", "<img src=x onerror=alert(1)>"} {
		f.Add(seed)
	}
	f.Fuzz(func(t *testing.T, value string) {
		first := cleanHTMLSummary(value)
		if again := cleanHTMLSummary(value); again != first {
			t.Fatal("cleanHTMLSummary is not deterministic")
		}
	})
}
