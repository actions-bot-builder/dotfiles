package rss

import (
	"context"
	"net/http"
	"net/http/httptest"
	"reflect"
	"strconv"
	"strings"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
)

const rssFixture = `<?xml version="1.0" encoding="UTF-8"?>
<rss version="2.0">
  <channel>
    <title>Example Feed</title>
    <item>
      <title>Older &amp; first</title>
      <link>https://example.com/older</link>
      <guid>guid-older</guid>
      <pubDate>Mon, 07 Dec 2026 10:00:00 GMT</pubDate>
    </item>
    <item>
      <title><![CDATA[Newest Story]]></title>
      <link>https://example.com/newest</link>
      <pubDate>Mon, 08 Dec 2026 12:30:00 GMT</pubDate>
    </item>
    <item>
      <title>Relative link</title>
      <link>/relative</link>
      <pubDate>Mon, 08 Dec 2026 09:00:00 GMT</pubDate>
    </item>
    <item>
      <title>   </title>
      <link>https://example.com/blank-title</link>
    </item>
    <item>
      <title>Missing link</title>
    </item>
    <item>
      <title>Unsafe link</title>
      <link>javascript:alert(1)</link>
    </item>
  </channel>
</rss>`

const atomFixture = `<?xml version="1.0" encoding="utf-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <title>Atom Feed</title>
  <entry>
    <title>Atom Newer</title>
    <link rel="alternate" href="https://example.com/atom-newer"/>
    <id>tag:example.com,2026:newer</id>
    <published>2026-12-08T11:00:00Z</published>
  </entry>
  <entry>
    <title>Atom Updated Only</title>
    <link href="https://example.com/atom-updated"/>
    <updated>2026-12-08T08:00:00Z</updated>
  </entry>
  <entry>
    <title>Atom No Link</title>
    <id>tag:example.com,2026:no-links</id>
  </entry>
</feed>`

func TestParseFeedRSSSortsByRecencyAndSkipsInvalidItems(t *testing.T) {
	fetched := time.Date(2026, 12, 8, 13, 0, 0, 0, time.UTC)
	items, err := parseFeed([]byte(rssFixture), config.RSSSource{URL: "https://example.com/feed.xml"}, fetched)
	if err != nil {
		t.Fatalf("parseFeed() error = %v", err)
	}
	if len(items) != 3 {
		t.Fatalf("parseFeed() returned %d items, want 3: %+v", len(items), items)
	}
	if items[0].Title != "Newest Story" || items[0].URL != "https://example.com/newest" {
		t.Fatalf("newest item = %+v", items[0])
	}
	if items[0].Source != "Example Feed" {
		t.Fatalf("source = %q, want feed title", items[0].Source)
	}
	if want := time.Date(2026, 12, 8, 12, 30, 0, 0, time.UTC); !items[0].Published.Equal(want) {
		t.Fatalf("newest published = %v, want %v", items[0].Published, want)
	}
	if items[1].Title != "Relative link" || items[1].URL != "https://example.com/relative" {
		t.Fatalf("relative item = %+v", items[1])
	}
	if items[2].Title != "Older & first" || items[2].ID != "guid-older" {
		t.Fatalf("older item = %+v", items[2])
	}
	for _, item := range items {
		if strings.Contains(item.URL, "javascript:") || item.Title == "Missing link" || item.Title == "" {
			t.Fatalf("invalid item survived parsing: %+v", item)
		}
	}
}

func TestParseFeedAtomUsesAlternateLinkAndUpdatedFallback(t *testing.T) {
	fetched := time.Date(2026, 12, 8, 13, 0, 0, 0, time.UTC)
	items, err := parseFeed([]byte(atomFixture), config.RSSSource{Name: "Custom", URL: "https://example.com/atom.xml"}, fetched)
	if err != nil {
		t.Fatalf("parseFeed() error = %v", err)
	}
	if len(items) != 2 {
		t.Fatalf("parseFeed() returned %d items, want 2: %+v", len(items), items)
	}
	if items[0].Title != "Atom Newer" || items[0].URL != "https://example.com/atom-newer" || items[0].Source != "Custom" {
		t.Fatalf("newer atom item = %+v", items[0])
	}
	if items[0].ID != "tag:example.com,2026:newer" {
		t.Fatalf("atom id = %q", items[0].ID)
	}
	if items[1].Title != "Atom Updated Only" || items[1].URL != "https://example.com/atom-updated" {
		t.Fatalf("updated atom item = %+v", items[1])
	}
	if want := time.Date(2026, 12, 8, 8, 0, 0, 0, time.UTC); !items[1].Published.Equal(want) {
		t.Fatalf("updated atom published = %v, want %v", items[1].Published, want)
	}
}

func TestParseFeedVariants(t *testing.T) {
	fetched := time.Date(2026, 12, 8, 13, 0, 0, 0, time.UTC)
	cases := []struct {
		name   string
		data   string
		source config.RSSSource
		want   []News
	}{
		{
			name: "rss-guid-and-date-fallback",
			data: `<rss><channel><title>Feed Title</title><item>
				<title>  Guid   Story </title>
				<guid> https://example.com/guid </guid>
				<date>2026-12-08T10:00:00Z</date>
			</item></channel></rss>`,
			source: config.RSSSource{URL: "https://feeds.example.test/rss.xml"},
			want: []News{{
				ID:        "https://example.com/guid",
				Title:     "Guid Story",
				URL:       "https://example.com/guid",
				Source:    "Feed Title",
				Published: time.Date(2026, 12, 8, 10, 0, 0, 0, time.UTC),
			}},
		},
		{
			name: "rss-relative-link-resolves-against-feed",
			data: `<rss><channel><title>Feed Title</title><item>
				<title>Relative</title>
				<link>item-1</link>
				<pubDate>Tue, 08 Dec 2026 10:00:00 GMT</pubDate>
			</item></channel></rss>`,
			source: config.RSSSource{Name: "Configured", URL: "https://feeds.example.test/dir/feed.xml"},
			want: []News{{
				ID:        "https://feeds.example.test/dir/item-1",
				Title:     "Relative",
				URL:       "https://feeds.example.test/dir/item-1",
				Source:    "Configured",
				Published: time.Date(2026, 12, 8, 10, 0, 0, 0, time.UTC),
			}},
		},
		{
			name: "rdf-items-use-channel-title",
			data: `<rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#" xmlns="http://purl.org/rss/1.0/">
				<channel><title>RDF Feed</title></channel>
				<item>
					<title>RDF One</title>
					<link>https://example.com/rdf</link>
					<date>2026-12-08T09:00:00Z</date>
				</item>
			</rdf:RDF>`,
			source: config.RSSSource{URL: "https://feeds.example.test/rdf.xml"},
			want: []News{{
				ID:        "https://example.com/rdf",
				Title:     "RDF One",
				URL:       "https://example.com/rdf",
				Source:    "RDF Feed",
				Published: time.Date(2026, 12, 8, 9, 0, 0, 0, time.UTC),
			}},
		},
		{
			name: "atom-self-link-ignored-for-alternate",
			data: `<feed xmlns="http://www.w3.org/2005/Atom"><title>Atom Feed</title><entry>
				<title>Atom Alt</title>
				<link rel="self" href="https://example.com/self"/>
				<link rel="alternate" href="https://example.com/alt"/>
				<id>atom-1</id>
				<published>2026-12-08T11:00:00Z</published>
			</entry></feed>`,
			source: config.RSSSource{URL: "https://example.com/atom.xml"},
			want: []News{{
				ID:        "atom-1",
				Title:     "Atom Alt",
				URL:       "https://example.com/alt",
				Source:    "Atom Feed",
				Published: time.Date(2026, 12, 8, 11, 0, 0, 0, time.UTC),
			}},
		},
		{
			name: "atom-any-link-fallback",
			data: `<feed xmlns="http://www.w3.org/2005/Atom"><entry>
				<title>Fallback</title>
				<link rel="related" href="https://example.com/related"/>
				<updated>2026-12-08T08:00:00Z</updated>
			</entry></feed>`,
			source: config.RSSSource{URL: "https://feeds.example.test/atom.xml"},
			want: []News{{
				ID:        "https://example.com/related",
				Title:     "Fallback",
				URL:       "https://example.com/related",
				Source:    "feeds.example.test",
				Published: time.Date(2026, 12, 8, 8, 0, 0, 0, time.UTC),
			}},
		},
		{
			name:   "empty-feed-returns-empty-list",
			data:   `<rss><channel><title>Empty</title></channel></rss>`,
			source: config.RSSSource{URL: "https://example.com/empty.xml"},
			want:   []News{},
		},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			items, err := parseFeed([]byte(tc.data), tc.source, fetched)
			if err != nil {
				t.Fatalf("parseFeed() error = %v", err)
			}
			if !reflect.DeepEqual(items, tc.want) {
				t.Fatalf("parseFeed() = %+v, want %+v", items, tc.want)
			}
		})
	}
}

func TestParseFeedUsesFetchedTimeWhenDateMissing(t *testing.T) {
	fetched := time.Date(2026, 12, 8, 13, 0, 0, 0, time.UTC)
	const fixture = `<rss><channel><item><title>No date</title><link>https://example.com/no-date</link></item></channel></rss>`
	items, err := parseFeed([]byte(fixture), config.RSSSource{Name: "Example", URL: "https://example.com/feed.xml"}, fetched)
	if err != nil {
		t.Fatal(err)
	}
	if len(items) != 1 || !items[0].Published.Equal(fetched) {
		t.Fatalf("items = %+v, want one item timestamped at fetch time", items)
	}
}

func TestParseFeedTimeFormats(t *testing.T) {
	want := time.Date(2026, 12, 8, 12, 30, 0, 0, time.UTC)
	cases := []struct {
		name  string
		input string
		want  time.Time
	}{
		{name: "rfc3339nano", input: "2026-12-08T12:30:00.123456789Z", want: want.Add(123456789 * time.Nanosecond)},
		{name: "rfc3339", input: "2026-12-08T12:30:00Z", want: want},
		{name: "rfc3339-offset", input: "2026-12-08T13:30:00+01:00", want: want},
		{name: "rfc1123z", input: "Tue, 08 Dec 2026 12:30:00 +0000", want: want},
		{name: "rfc1123", input: "Tue, 08 Dec 2026 12:30:00 GMT", want: want},
		{name: "rfc822z", input: "08 Dec 26 12:30 +0000", want: want},
		{name: "rfc822", input: "08 Dec 26 12:30 GMT", want: want},
		{name: "rfc850", input: "Tuesday, 08-Dec-26 12:30:00 GMT", want: want},
		{name: "ansic", input: "Tue Dec  8 12:30:00 2026", want: want},
		{name: "space-separated", input: "2026-12-08 12:30:00", want: want},
		{name: "blank", input: "   ", want: time.Time{}},
		{name: "invalid", input: "yesterday", want: time.Time{}},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			if got := parseFeedTime(tc.input); !got.Equal(tc.want) {
				t.Fatalf("parseFeedTime(%q) = %v, want %v", tc.input, got, tc.want)
			}
		})
	}
}

func TestParseFeedRejectsMalformedAndUnsupportedDocuments(t *testing.T) {
	cases := []struct {
		name string
		data string
	}{
		{name: "malformed-xml", data: "<rss><channel>"},
		{name: "unsupported-html", data: "<html><body/></html>"},
		{name: "unsupported-root", data: "<foo/>"},
		{name: "empty-document", data: ""},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			if _, err := parseFeed([]byte(tc.data), config.RSSSource{URL: "https://example.com"}, time.Now()); err == nil {
				t.Fatalf("parseFeed(%q) error = nil, want rejection", tc.data)
			}
		})
	}
}

func TestResolveFeedURL(t *testing.T) {
	const base = "https://example.com/dir/feed.xml"
	cases := []struct {
		name      string
		baseURL   string
		candidate string
		want      string
	}{
		{name: "absolute-https", baseURL: base, candidate: "https://example.org/a", want: "https://example.org/a"},
		{name: "absolute-http", baseURL: base, candidate: "http://example.org/a", want: "http://example.org/a"},
		{name: "root-relative", baseURL: base, candidate: "/item", want: "https://example.com/item"},
		{name: "relative", baseURL: base, candidate: "item-1", want: "https://example.com/dir/item-1"},
		{name: "protocol-relative", baseURL: base, candidate: "//cdn.example.com/a", want: "https://cdn.example.com/a"},
		{name: "javascript", baseURL: base, candidate: "javascript:alert(1)", want: ""},
		{name: "ftp", baseURL: base, candidate: "ftp://example.com/a", want: ""},
		{name: "blank", baseURL: base, candidate: "   ", want: ""},
		{name: "invalid-candidate", baseURL: base, candidate: "http://[::1", want: ""},
		{name: "invalid-base-for-relative", baseURL: "://bad", candidate: "/item", want: ""},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			if got := resolveFeedURL(tc.baseURL, tc.candidate); got != tc.want {
				t.Fatalf("resolveFeedURL(%q, %q) = %q, want %q", tc.baseURL, tc.candidate, got, tc.want)
			}
		})
	}
}

func TestAtomEntryLinkSelection(t *testing.T) {
	cases := []struct {
		name  string
		links []rawLink
		want  string
	}{
		{
			name:  "prefers-alternate-over-self",
			links: []rawLink{{Href: "https://example.com/self", Rel: "self"}, {Href: "https://example.com/alt", Rel: " alternate "}},
			want:  "https://example.com/alt",
		},
		{
			name:  "uses-default-relation",
			links: []rawLink{{Href: "https://example.com/default"}},
			want:  "https://example.com/default",
		},
		{
			name:  "falls-back-to-any-relation",
			links: []rawLink{{Href: "https://example.com/related", Rel: "related"}},
			want:  "https://example.com/related",
		},
		{
			name:  "skips-empty-href",
			links: []rawLink{{Href: "   ", Rel: "alternate"}, {Href: "https://example.com/next", Rel: "next"}},
			want:  "https://example.com/next",
		},
		{
			name:  "empty",
			links: nil,
			want:  "",
		},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			if got := atomEntryLink(tc.links); got != tc.want {
				t.Fatalf("atomEntryLink() = %q, want %q", got, tc.want)
			}
		})
	}
}

func TestSortNewsTieBreakers(t *testing.T) {
	base := time.Date(2026, 12, 8, 12, 0, 0, 0, time.UTC)
	items := []News{
		{Title: "B", URL: "https://example.com/b", Published: base},
		{Title: "A", URL: "https://example.com/z", Published: base},
		{Title: "A", URL: "https://example.com/a", Published: base},
		{Title: "Older", URL: "https://example.com/older", Published: base.Add(-time.Minute)},
		{Title: "Newest", URL: "https://example.com/newest", Published: base.Add(time.Minute)},
	}
	sortNews(items)
	want := []string{
		"Newest|https://example.com/newest",
		"A|https://example.com/a",
		"A|https://example.com/z",
		"B|https://example.com/b",
		"Older|https://example.com/older",
	}
	for index, wantItem := range want {
		got := items[index].Title + "|" + items[index].URL
		if got != wantItem {
			t.Fatalf("sorted[%d] = %q, want %q", index, got, wantItem)
		}
	}
}

func TestClientFetchCapsAtSixtyNewestItems(t *testing.T) {
	var b strings.Builder
	b.WriteString(`<rss><channel><title>T</title>`)
	for i := 0; i < 70; i++ {
		// i=0 is the newest; RFC3339 is accepted by parseFeedTime.
		stamp := time.Date(2026, 12, 8, 12, 0, 0, 0, time.UTC).Add(-time.Duration(i) * time.Minute).Format(time.RFC1123Z)
		b.WriteString("<item><title>Story ")
		b.WriteString(strconv.Itoa(i))
		b.WriteString("</title><link>https://example.com/")
		b.WriteString(strconv.Itoa(i))
		b.WriteString("</link><pubDate>")
		b.WriteString(stamp)
		b.WriteString("</pubDate></item>")
	}
	b.WriteString("</channel></rss>")

	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path != "/feed.xml" {
			t.Errorf("request path = %q, want /feed.xml", r.URL.Path)
		}
		if got := r.Header.Get("User-Agent"); got != feedUserAgent {
			t.Errorf("User-Agent = %q, want %q", got, feedUserAgent)
		}
		if got := r.Header.Get("Accept"); got != feedAcceptHeader {
			t.Errorf("Accept = %q, want %q", got, feedAcceptHeader)
		}
		w.Header().Set("Content-Type", "application/rss+xml")
		_, _ = w.Write([]byte(b.String()))
	}))
	defer server.Close()

	client := NewClient(server.Client())
	items, err := client.Fetch(context.Background(), config.RSSSource{Name: "Example", URL: server.URL + "/feed.xml"})
	if err != nil {
		t.Fatalf("Fetch() error = %v", err)
	}
	if len(items) != maxNewsItems {
		t.Fatalf("Fetch() returned %d items, want %d", len(items), maxNewsItems)
	}
	if items[0].Title != "Story 0" || items[len(items)-1].Title != "Story 59" {
		t.Fatalf("items were not capped to the newest 60: first=%q last=%q", items[0].Title, items[len(items)-1].Title)
	}
	for index := 1; index < len(items); index++ {
		if items[index].Published.After(items[index-1].Published) {
			t.Fatalf("items are not sorted newest first at %d", index)
		}
	}
}

func TestClientFetchUsesInjectedClockForMissingDate(t *testing.T) {
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		_, _ = w.Write([]byte(`<rss><channel><item><title>No date</title><link>https://example.com/no-date</link></item></channel></rss>`))
	}))
	defer server.Close()
	fetched := time.Date(2026, 12, 8, 13, 0, 0, 0, time.UTC)
	client := NewClient(server.Client())
	client.now = func() time.Time { return fetched }
	items, err := client.Fetch(context.Background(), config.RSSSource{URL: server.URL + "/feed.xml"})
	if err != nil {
		t.Fatalf("Fetch() error = %v", err)
	}
	if len(items) != 1 || !items[0].Published.Equal(fetched) {
		t.Fatalf("items = %+v, want published at injected clock %v", items, fetched)
	}
}

func TestClientFetchReportsBadResponses(t *testing.T) {
	cases := []struct {
		name   string
		status int
		body   string
	}{
		{name: "not-found", status: http.StatusNotFound, body: "missing"},
		{name: "bad-gateway", status: http.StatusBadGateway, body: "down"},
		{name: "malformed-xml", status: http.StatusOK, body: "<rss><channel>"},
		{name: "unsupported-root", status: http.StatusOK, body: "<html/>"},
		{name: "oversized-response", status: http.StatusOK, body: strings.Repeat("a", maxFeedResponseSize+1)},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
				if r.URL.Path != "/feed.xml" {
					t.Errorf("request path = %q, want /feed.xml", r.URL.Path)
				}
				if got := r.Header.Get("User-Agent"); got != feedUserAgent {
					t.Errorf("User-Agent = %q, want %q", got, feedUserAgent)
				}
				w.WriteHeader(tc.status)
				_, _ = w.Write([]byte(tc.body))
			}))
			defer server.Close()
			client := NewClient(server.Client())
			if _, err := client.Fetch(context.Background(), config.RSSSource{URL: server.URL + "/feed.xml"}); err == nil {
				t.Fatalf("Fetch() error = nil for %s, want failure", tc.name)
			}
		})
	}
}
