// Parses Telegram channel preview pages into posts.

package telegramfilter

import (
	"bytes"
	"context"
	"fmt"
	stdhtml "html"
	"net/http"
	"net/url"
	"sort"
	"strconv"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
	xhtml "golang.org/x/net/html"
)

const telegramPreviewBaseURL = "https://t.me"

// Post is one public channel message parsed from a t.me preview page.
type Post struct {
	Channel     string
	ID          int
	URL         string
	PublishedAt time.Time
	// HTML is sanitized for Telegram's HTML parse mode.
	HTML string
	Text string
}

// PreviewClient reads the public web preview of a channel. It never needs a
// Telegram account or bot membership.
type PreviewClient struct {
	client  *http.Client
	baseURL string
}

func NewPreviewClient(client *http.Client) *PreviewClient {
	if client == nil {
		client = &http.Client{Timeout: 30 * time.Second}
	}
	return &PreviewClient{client: client, baseURL: telegramPreviewBaseURL}
}

// Posts returns a page of messages in ascending message-ID order. beforeID
// requests the page immediately older than that message ID.
func (c *PreviewClient) Posts(ctx context.Context, channel string, beforeID int) ([]Post, error) {
	pageURL := strings.TrimRight(c.baseURL, "/") + "/s/" + url.PathEscape(channel)
	if beforeID > 0 {
		pageURL += "?before=" + strconv.Itoa(beforeID)
	}
	body, _, err := httputil.Get(ctx, c.client, pageURL, httputil.Header("User-Agent", "Mozilla/5.0"))
	if err != nil {
		return nil, fmt.Errorf("fetch Telegram preview for %s: %w", channel, err)
	}
	return ParsePreview(channel, body)
}

// ParsePreview extracts message posts from a t.me/s/<channel> HTML document.
func ParsePreview(channel string, body []byte) ([]Post, error) {
	doc, err := xhtml.Parse(bytes.NewReader(body))
	if err != nil {
		return nil, fmt.Errorf("parse Telegram preview for %s: %w", channel, err)
	}
	base, err := url.Parse(strings.TrimRight(telegramPreviewBaseURL, "/") + "/" + channel)
	if err != nil {
		return nil, fmt.Errorf("build Telegram channel URL for %s: %w", channel, err)
	}

	var posts []Post
	var walk func(*xhtml.Node)
	walk = func(node *xhtml.Node) {
		if node.Type == xhtml.ElementNode && node.Data == "div" && hasClass(node, "tgme_widget_message") {
			if post, ok := parseMessageNode(node, base); ok {
				posts = append(posts, post)
			}
			return
		}
		for child := node.FirstChild; child != nil; child = child.NextSibling {
			walk(child)
		}
	}
	walk(doc)

	sort.Slice(posts, func(i, j int) bool { return posts[i].ID < posts[j].ID })
	return posts, nil
}

func parseMessageNode(node *xhtml.Node, base *url.URL) (Post, bool) {
	dataPost := attrValue(node, "data-post")
	channel, rawID, ok := strings.Cut(dataPost, "/")
	if !ok || channel == "" {
		return Post{}, false
	}
	id, err := strconv.Atoi(rawID)
	if err != nil || id <= 0 {
		return Post{}, false
	}

	textNode := findDescendant(node, func(n *xhtml.Node) bool {
		return n.Type == xhtml.ElementNode && n.Data == "div" && hasClass(n, "tgme_widget_message_text")
	})
	if textNode == nil {
		return Post{}, false
	}

	post := Post{
		Channel: channel,
		ID:      id,
		URL:     fmt.Sprintf("https://t.me/%s/%d", channel, id),
		HTML:    sanitizeMessageHTML(textNode, base),
		Text:    nodeText(textNode),
	}
	if dateNode := findDescendant(node, func(n *xhtml.Node) bool {
		return n.Type == xhtml.ElementNode && n.Data == "time" && attrValue(n, "datetime") != ""
	}); dateNode != nil {
		if published, err := time.Parse(time.RFC3339, attrValue(dateNode, "datetime")); err == nil {
			post.PublishedAt = published.UTC()
		}
	}
	return post, true
}

func findDescendant(node *xhtml.Node, match func(*xhtml.Node) bool) *xhtml.Node {
	for child := node.FirstChild; child != nil; child = child.NextSibling {
		if match(child) {
			return child
		}
		if found := findDescendant(child, match); found != nil {
			return found
		}
	}
	return nil
}

func attrValue(node *xhtml.Node, key string) string {
	for _, attr := range node.Attr {
		if attr.Key == key {
			return attr.Val
		}
	}
	return ""
}

func hasClass(node *xhtml.Node, class string) bool {
	for _, field := range strings.Fields(attrValue(node, "class")) {
		if field == class {
			return true
		}
	}
	return false
}

var telegramHTMLTags = map[string]string{
	"b":          "b",
	"strong":     "b",
	"i":          "i",
	"em":         "i",
	"u":          "u",
	"ins":        "u",
	"s":          "s",
	"strike":     "s",
	"del":        "s",
	"code":       "code",
	"pre":        "pre",
	"blockquote": "blockquote",
}

func sanitizeMessageHTML(node *xhtml.Node, base *url.URL) string {
	var out strings.Builder
	writeTelegramNode(&out, node, base)
	return normalizeNewlines(out.String())
}

func writeTelegramNode(out *strings.Builder, node *xhtml.Node, base *url.URL) {
	switch node.Type {
	case xhtml.TextNode:
		out.WriteString(stdhtml.EscapeString(node.Data))
		return
	case xhtml.ElementNode:
	default:
		return
	}

	switch node.Data {
	case "script", "style", "svg", "img":
		return
	case "br":
		out.WriteString("\n")
		return
	case "div", "p":
		out.WriteString("\n")
		defer out.WriteString("\n")
	case "a":
		href := resolveHref(attrValue(node, "href"), base)
		if href != "" {
			out.WriteString("<a href=\"")
			out.WriteString(stdhtml.EscapeString(href))
			out.WriteString("\">")
			defer out.WriteString("</a>")
		}
	case "span":
		if hasClass(node, "tg-spoiler") {
			out.WriteString("<span class=\"tg-spoiler\">")
			defer out.WriteString("</span>")
		}
	case "tg-spoiler":
		out.WriteString("<span class=\"tg-spoiler\">")
		defer out.WriteString("</span>")
	case "tg-emoji":
		// The wrapped text already contains the emoji.
	default:
		if tag, ok := telegramHTMLTags[node.Data]; ok {
			out.WriteString("<" + tag + ">")
			defer out.WriteString("</" + tag + ">")
		}
	}

	for child := node.FirstChild; child != nil; child = child.NextSibling {
		writeTelegramNode(out, child, base)
	}
}

func resolveHref(raw string, base *url.URL) string {
	raw = strings.TrimSpace(raw)
	if raw == "" {
		return ""
	}
	parsed, err := url.Parse(raw)
	if err != nil {
		return ""
	}
	if !parsed.IsAbs() {
		parsed = base.ResolveReference(parsed)
	}
	switch strings.ToLower(parsed.Scheme) {
	case "http", "https", "tg", "mailto":
		return parsed.String()
	default:
		return ""
	}
}

func nodeText(node *xhtml.Node) string {
	var out strings.Builder
	var walk func(*xhtml.Node)
	walk = func(current *xhtml.Node) {
		switch current.Type {
		case xhtml.TextNode:
			out.WriteString(current.Data)
			return
		case xhtml.ElementNode:
			switch current.Data {
			case "script", "style", "svg", "img":
				return
			case "br", "div", "p":
				out.WriteString("\n")
			}
		default:
			return
		}
		for child := current.FirstChild; child != nil; child = child.NextSibling {
			walk(child)
		}
		if current.Type == xhtml.ElementNode && (current.Data == "div" || current.Data == "p") {
			out.WriteString("\n")
		}
	}
	walk(node)
	return normalizeNewlines(out.String())
}

func normalizeNewlines(value string) string {
	value = strings.ReplaceAll(value, "\r\n", "\n")
	value = strings.ReplaceAll(value, "\r", "\n")
	for strings.Contains(value, "\n\n\n") {
		value = strings.ReplaceAll(value, "\n\n\n", "\n\n")
	}
	return strings.TrimSpace(value)
}
