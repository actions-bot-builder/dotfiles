// Sends matched posts through the configured Telegram bot.

package telegramfilter

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	stdhtml "html"
	"log/slog"
	"net/http"
	"net/url"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
)

const (
	telegramAPIBaseURL = "https://api.telegram.org"
	// Telegram rejects text longer than 4096 UTF-16 code units. Keep a margin
	// for the source link and prefer truncating over dropping a long post.
	maxTelegramTextUnits = 3900
)

// TelegramClient sends matched posts through the existing bot to the shared
// chat. It deliberately does not depend on the Twitch package so the filter
// remains usable when Twitch notifications are disabled.
type TelegramClient struct {
	client   *http.Client
	botToken string
	chatID   string
	baseURL  string
}

func NewTelegramClient(client *http.Client, botToken, chatID string) *TelegramClient {
	if client == nil {
		client = &http.Client{Timeout: 30 * time.Second}
	}
	if strings.TrimSpace(botToken) == "" || strings.TrimSpace(chatID) == "" {
		return nil
	}
	return &TelegramClient{
		client:   client,
		botToken: strings.TrimSpace(botToken),
		chatID:   strings.TrimSpace(chatID),
		baseURL:  telegramAPIBaseURL,
	}
}

func (c *TelegramClient) SendPost(ctx context.Context, post Post) error {
	if c == nil {
		return fmt.Errorf("telegram client is not configured")
	}

	body := formatTelegramPost(post)
	if telegramTextUnits(body) > maxTelegramTextUnits {
		// Truncating HTML could split a tag, so send the plain-text form.
		return c.sendMessage(ctx, formatPlainPost(post), "")
	}
	if err := c.sendMessage(ctx, body, "HTML"); err != nil {
		var statusErr *httputil.StatusError
		if errors.As(err, &statusErr) && statusErr.StatusCode == http.StatusBadRequest {
			slog.Warn("Telegram Filter: HTML message rejected, retrying as plain text", "channel", post.Channel, "post", post.ID, "error", err)
			return c.sendMessage(ctx, formatPlainPost(post), "")
		}
		return err
	}
	return nil
}

func formatTelegramPost(post Post) string {
	body := post.HTML
	if strings.TrimSpace(body) == "" {
		body = stdhtml.EscapeString(post.Text)
	}
	return fmt.Sprintf("<a href=\"%s\">@%s</a>\n%s", post.URL, post.Channel, body)
}

func formatPlainPost(post Post) string {
	body := post.Text
	if strings.TrimSpace(body) == "" {
		body = post.URL
	}
	return fmt.Sprintf("@%s\n%s\n\n%s", post.Channel, body, post.URL)
}

func (c *TelegramClient) sendMessage(ctx context.Context, text, parseMode string) error {
	form := url.Values{
		"chat_id": {c.chatID},
		"text":    {truncateTelegramText(text)},
	}
	if parseMode != "" {
		form.Set("parse_mode", parseMode)
	}

	endpoint := strings.TrimRight(c.baseURL, "/") + "/bot" + c.botToken + "/sendMessage"
	req, err := http.NewRequestWithContext(ctx, http.MethodPost, endpoint, strings.NewReader(form.Encode()))
	if err != nil {
		return fmt.Errorf("build Telegram sendMessage request: %w", err)
	}
	req.Header.Set("Content-Type", "application/x-www-form-urlencoded")

	body, _, err := httputil.Do(c.client, req)
	if err != nil {
		return fmt.Errorf("send Telegram message: %w", err)
	}
	var response struct {
		OK          bool   `json:"ok"`
		Description string `json:"description"`
	}
	if err := json.Unmarshal(body, &response); err != nil {
		return fmt.Errorf("decode Telegram sendMessage response: %w", err)
	}
	if !response.OK {
		if response.Description == "" {
			response.Description = "unknown error"
		}
		return fmt.Errorf("telegram sendMessage rejected the message: %s", response.Description)
	}
	return nil
}

func truncateTelegramText(text string) string {
	if telegramTextUnits(text) <= maxTelegramTextUnits {
		return text
	}

	var out strings.Builder
	units := 0
	for _, r := range text {
		size := 1
		if r > 0xFFFF {
			size = 2
		}
		if units+size > maxTelegramTextUnits-1 {
			break
		}
		out.WriteRune(r)
		units += size
	}
	return strings.TrimSpace(out.String()) + "…"
}

func telegramTextUnits(text string) int {
	units := 0
	for _, r := range text {
		if r > 0xFFFF {
			units += 2
			continue
		}
		units++
	}
	return units
}
