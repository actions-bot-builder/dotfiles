// Fetches and parses RSS and Atom feeds into a bounded newest-first news list.

package rss

import (
	"context"
	"encoding/xml"
	"fmt"
	"net/http"
	"net/url"
	"sort"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
)

const (
	maxNewsItems        = 60
	feedUserAgent       = "mytoolbox-rss"
	feedAcceptHeader    = "application/rss+xml, application/atom+xml, application/xml, text/xml, */*"
	maxFeedResponseSize = 4 << 20
)

// News is one feed entry exposed to the widget and tray dialog.
type News struct {
	ID          string    `json:"id,omitempty"`
	Title       string    `json:"title"`
	URL         string    `json:"url"`
	Source      string    `json:"source"`
	Published   time.Time `json:"published"`
	Highlighted bool      `json:"highlighted,omitempty"`
}

type feedDocument struct {
	XMLName xml.Name
	Channel struct {
		Title string    `xml:"title"`
		Items []rawItem `xml:"item"`
	} `xml:"channel"`
	Items   []rawItem  `xml:"item"`
	Entries []rawEntry `xml:"entry"`
	Title   string     `xml:"title"`
}

type rawItem struct {
	Title   string `xml:"title"`
	Link    string `xml:"link"`
	GUID    string `xml:"guid"`
	PubDate string `xml:"pubDate"`
	Date    string `xml:"date"`
}

type rawEntry struct {
	Title     string    `xml:"title"`
	Links     []rawLink `xml:"link"`
	ID        string    `xml:"id"`
	Published string    `xml:"published"`
	Updated   string    `xml:"updated"`
}

type rawLink struct {
	Href string `xml:"href,attr"`
	Rel  string `xml:"rel,attr"`
}

// Client downloads and parses RSS and Atom feeds.
type Client struct {
	httpClient *http.Client
	now        func() time.Time
}

func NewClient(httpClient *http.Client) *Client {
	if httpClient == nil {
		httpClient = &http.Client{Timeout: 30 * time.Second}
	}
	return &Client{
		httpClient: httpClient,
		now:        time.Now,
	}
}

// Fetch downloads one source and returns its newest bounded items.
func (c *Client) Fetch(ctx context.Context, source config.RSSSource) ([]News, error) {
	body, _, err := httputil.Get(ctx, c.httpClient, source.URL,
		httputil.Header("User-Agent", feedUserAgent),
		httputil.Header("Accept", feedAcceptHeader),
	)
	if err != nil {
		return nil, fmt.Errorf("fetch rss feed %s: %w", source.URL, err)
	}
	if len(body) > maxFeedResponseSize {
		return nil, fmt.Errorf("fetch rss feed %s: response is larger than %d bytes", source.URL, maxFeedResponseSize)
	}
	fetchedAt := c.now().UTC()
	items, err := parseFeed(body, source, fetchedAt)
	if err != nil {
		return nil, fmt.Errorf("parse rss feed %s: %w", source.URL, err)
	}
	sortNews(items)
	if len(items) > maxNewsItems {
		items = items[:maxNewsItems]
	}
	return items, nil
}

func parseFeed(data []byte, source config.RSSSource, fetchedAt time.Time) ([]News, error) {
	var document feedDocument
	if err := xml.Unmarshal(data, &document); err != nil {
		return nil, err
	}
	sourceName := strings.TrimSpace(source.Name)
	feedURL, _ := url.Parse(source.URL)
	feedTitle := strings.TrimSpace(document.Channel.Title)
	if feedTitle == "" {
		feedTitle = strings.TrimSpace(document.Title)
	}
	if sourceName == "" {
		sourceName = feedTitle
	}
	if sourceName == "" && feedURL != nil {
		sourceName = feedURL.Host
	}

	var rawItems []rawItem
	var rawEntries []rawEntry
	switch strings.ToLower(document.XMLName.Local) {
	case "rss":
		rawItems = document.Channel.Items
	case "rdf":
		rawItems = append(rawItems, document.Items...)
		rawItems = append(rawItems, document.Channel.Items...)
	case "feed":
		rawEntries = document.Entries
	default:
		return nil, fmt.Errorf("unsupported feed root element %q", document.XMLName.Local)
	}

	items := make([]News, 0, len(rawItems)+len(rawEntries))
	for _, raw := range rawItems {
		item, ok := newsFromRSSItem(raw, sourceName, source.URL, fetchedAt)
		if ok {
			items = append(items, item)
		}
	}
	for _, raw := range rawEntries {
		item, ok := newsFromAtomEntry(raw, sourceName, source.URL, fetchedAt)
		if ok {
			items = append(items, item)
		}
	}
	sortNews(items)
	return items, nil
}

func newsFromRSSItem(raw rawItem, sourceName, baseURL string, fetchedAt time.Time) (News, bool) {
	title := cleanText(raw.Title)
	if title == "" {
		return News{}, false
	}
	link := strings.TrimSpace(raw.Link)
	guid := strings.TrimSpace(raw.GUID)
	if link == "" {
		link = guid
	}
	link = resolveFeedURL(baseURL, link)
	if link == "" {
		return News{}, false
	}
	published := parseFeedTime(raw.PubDate)
	if published.IsZero() {
		published = parseFeedTime(raw.Date)
	}
	if published.IsZero() {
		published = fetchedAt
	}
	id := guid
	if id == "" {
		id = link
	}
	return News{
		ID:        id,
		Title:     title,
		URL:       link,
		Source:    sourceName,
		Published: published,
	}, true
}

func newsFromAtomEntry(raw rawEntry, sourceName, baseURL string, fetchedAt time.Time) (News, bool) {
	title := cleanText(raw.Title)
	if title == "" {
		return News{}, false
	}
	link := atomEntryLink(raw.Links)
	link = resolveFeedURL(baseURL, link)
	if link == "" {
		return News{}, false
	}
	published := parseFeedTime(raw.Published)
	if published.IsZero() {
		published = parseFeedTime(raw.Updated)
	}
	if published.IsZero() {
		published = fetchedAt
	}
	id := strings.TrimSpace(raw.ID)
	if id == "" {
		id = link
	}
	return News{
		ID:        id,
		Title:     title,
		URL:       link,
		Source:    sourceName,
		Published: published,
	}, true
}

func atomEntryLink(links []rawLink) string {
	for _, link := range links {
		rel := strings.ToLower(strings.TrimSpace(link.Rel))
		if (rel == "" || rel == "alternate") && strings.TrimSpace(link.Href) != "" {
			return strings.TrimSpace(link.Href)
		}
	}
	for _, link := range links {
		if strings.TrimSpace(link.Href) != "" {
			return strings.TrimSpace(link.Href)
		}
	}
	return ""
}

func resolveFeedURL(baseURL, candidate string) string {
	candidate = strings.TrimSpace(candidate)
	if candidate == "" {
		return ""
	}
	parsed, err := url.Parse(candidate)
	if err != nil {
		return ""
	}
	if !parsed.IsAbs() {
		base, err := url.Parse(baseURL)
		if err != nil {
			return ""
		}
		parsed = base.ResolveReference(parsed)
	}
	if parsed.Host == "" || (parsed.Scheme != "http" && parsed.Scheme != "https") {
		return ""
	}
	return parsed.String()
}

func cleanText(value string) string {
	return strings.Join(strings.Fields(value), " ")
}

func parseFeedTime(value string) time.Time {
	trimmed := strings.TrimSpace(value)
	if trimmed == "" {
		return time.Time{}
	}
	formats := []string{
		time.RFC3339Nano,
		time.RFC3339,
		time.RFC1123Z,
		time.RFC1123,
		time.RFC822Z,
		time.RFC822,
		"Mon, 02 Jan 2006 15:04:05 MST",
		"Mon, 2 Jan 2006 15:04:05 MST",
		"Mon, 2 Jan 2006 15:04:05 -0700",
		"2006-01-02T15:04:05Z07:00",
		"2006-01-02 15:04:05",
		time.RFC850,
		time.ANSIC,
	}
	for _, format := range formats {
		if parsed, err := time.Parse(format, trimmed); err == nil {
			return parsed.UTC()
		}
	}
	return time.Time{}
}

func sortNews(items []News) {
	sort.SliceStable(items, func(i, j int) bool {
		if !items[i].Published.Equal(items[j].Published) {
			return items[i].Published.After(items[j].Published)
		}
		if items[i].Title != items[j].Title {
			return items[i].Title < items[j].Title
		}
		return items[i].URL < items[j].URL
	})
}

func newsKey(item News) string {
	if key := strings.TrimSpace(item.URL); key != "" {
		return key
	}
	return strings.TrimSpace(item.ID)
}
