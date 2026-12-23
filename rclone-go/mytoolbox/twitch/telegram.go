// Sends Twitch notifications through Telegram.

package twitch

import (
	"context"
	"encoding/json"
	"fmt"
	"io"
	"log/slog"
	"net/http"
	"net/url"
	"strings"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
)

type telegramEndpoint string

const (
	telegramEndpointGetChat        telegramEndpoint = "getChat"
	telegramEndpointSendPhoto      telegramEndpoint = "sendPhoto"
	telegramEndpointSendMessage    telegramEndpoint = "sendMessage"
	telegramEndpointPinChatMessage telegramEndpoint = "pinChatMessage"

	telegramParamChatID              = "chat_id"
	telegramParamPhoto               = "photo"
	telegramParamCaption             = "caption"
	telegramParamText                = "text"
	telegramParamMessageID           = "message_id"
	telegramParamDisableNotification = "disable_notification"
)

// TelegramSender sends deduplicated Twitch live notifications to Telegram via pinned messages.
type TelegramSender struct {
	botToken   string
	chatID     string
	httpClient *http.Client
}

func newTelegramSender(botToken, chatID string, httpClient *http.Client) *TelegramSender {
	if botToken == "" || chatID == "" {
		return nil
	}
	return &TelegramSender{
		botToken:   botToken,
		chatID:     chatID,
		httpClient: httpClient,
	}
}

type telegramResponse[T any] struct {
	OK     bool `json:"ok"`
	Result *T   `json:"result"`
}

type telegramMessage struct {
	MessageID int64   `json:"message_id"`
	Text      *string `json:"text"`
	Caption   *string `json:"caption"`
	Date      *int64  `json:"date"`
}

type telegramChat struct {
	PinnedMessage *telegramMessage `json:"pinned_message"`
}

// IsDuplicate reports if a notification was pinned within the last 12 hours.
func (t *TelegramSender) IsDuplicate(ctx context.Context, channelName string) bool {
	if t == nil || t.botToken == "" || t.chatID == "" {
		return false
	}

	apiURL := fmt.Sprintf(
		"https://api.telegram.org/bot%s/%s?%s=%s",
		t.botToken,
		telegramEndpointGetChat,
		telegramParamChatID,
		url.QueryEscape(t.chatID),
	)

	req, err := http.NewRequestWithContext(ctx, http.MethodGet, apiURL, http.NoBody)
	if err != nil {
		slog.Warn("telegram dedup: build getChat request", "error", err)
		return false
	}
	resp, err := t.httpClient.Do(req)
	if err != nil {
		slog.Warn("telegram dedup: getChat failed", "error", err)
		return false
	}
	defer httputil.Close(resp.Body, "telegram dedup: failed to close getChat response body")

	data, _ := io.ReadAll(resp.Body)
	var body telegramResponse[telegramChat]
	if json.Unmarshal(data, &body) != nil || !body.OK || body.Result == nil {
		return false
	}

	pm := body.Result.PinnedMessage
	if pm == nil {
		return false
	}

	text := ""
	if pm.Text != nil {
		text = *pm.Text
	} else if pm.Caption != nil {
		text = *pm.Caption
	}

	marker := channelName + " is now live"
	if !strings.Contains(strings.ToLower(text), strings.ToLower(marker)) {
		return false
	}

	if pm.Date == nil {
		return false
	}
	msgTime := time.Unix(*pm.Date, 0).UTC()
	age := time.Since(msgTime)
	if age > 12*time.Hour {
		return false
	}
	slog.Debug("telegram dedup: skipping duplicate notification",
		"channel", channelName, "pinned_age", age)
	return true
}

func (t *TelegramSender) sendNotificationRequest(ctx context.Context, endpoint telegramEndpoint, form url.Values) (int64, error) {
	if t == nil || t.botToken == "" || t.chatID == "" {
		return 0, fmt.Errorf("telegram not configured")
	}

	apiURL := fmt.Sprintf("https://api.telegram.org/bot%s/%s", t.botToken, endpoint)
	req, err := http.NewRequestWithContext(ctx, http.MethodPost, apiURL, strings.NewReader(form.Encode()))
	if err != nil {
		return 0, fmt.Errorf("%s request: %w", endpoint, err)
	}
	req.Header.Set("Content-Type", "application/x-www-form-urlencoded")
	resp, err := t.httpClient.Do(req)
	if err != nil {
		return 0, fmt.Errorf("%s request: %w", endpoint, err)
	}
	defer httputil.Close(resp.Body, fmt.Sprintf("telegram %s: failed to close response body", endpoint))

	data, _ := io.ReadAll(resp.Body)
	if resp.StatusCode >= 400 {
		return 0, fmt.Errorf("%s HTTP %d: %s", endpoint, resp.StatusCode, string(data))
	}

	var body telegramResponse[telegramMessage]
	if err := json.Unmarshal(data, &body); err != nil || !body.OK {
		return 0, fmt.Errorf("%s: unexpected response", endpoint)
	}
	if body.Result == nil {
		return 0, nil
	}
	return body.Result.MessageID, nil
}

func telegramLiveText(channelName, streamTitle string) string {
	return fmt.Sprintf("🔴 %s is now live!\n%s\nhttps://twitch.tv/%s", channelName, streamTitle, channelName)
}

// SendPhoto sends an avatar notification and returns the message ID for pinning.
func (t *TelegramSender) SendPhoto(ctx context.Context, avatarURL, channelName, streamTitle string) (int64, error) {
	return t.sendNotificationRequest(ctx, telegramEndpointSendPhoto, url.Values{
		telegramParamChatID:  {t.chatID},
		telegramParamPhoto:   {avatarURL},
		telegramParamCaption: {telegramLiveText(channelName, streamTitle)},
	})
}

// SendMessage sends a text notification fallback and returns the message ID for pinning.
func (t *TelegramSender) SendMessage(ctx context.Context, channelName, streamTitle string) (int64, error) {
	return t.sendNotificationRequest(ctx, telegramEndpointSendMessage, url.Values{
		telegramParamChatID: {t.chatID},
		telegramParamText:   {telegramLiveText(channelName, streamTitle)},
	})
}

// PinMessage silently pins a message for cross-machine deduplication.
func (t *TelegramSender) PinMessage(ctx context.Context, messageID int64) error {
	if t == nil || t.botToken == "" || t.chatID == "" {
		return fmt.Errorf("telegram not configured")
	}

	apiURL := fmt.Sprintf("https://api.telegram.org/bot%s/%s", t.botToken, telegramEndpointPinChatMessage)
	form := url.Values{
		telegramParamChatID:              {t.chatID},
		telegramParamMessageID:           {fmt.Sprintf("%d", messageID)},
		telegramParamDisableNotification: {"true"},
	}
	req, err := http.NewRequestWithContext(ctx, http.MethodPost, apiURL, strings.NewReader(form.Encode()))
	if err != nil {
		return fmt.Errorf("pinChatMessage request: %w", err)
	}
	req.Header.Set("Content-Type", "application/x-www-form-urlencoded")
	resp, err := t.httpClient.Do(req)
	if err != nil {
		return fmt.Errorf("pinChatMessage request: %w", err)
	}
	httputil.Close(resp.Body, "telegram pinChatMessage: failed to close response body")
	if resp.StatusCode >= 400 {
		return fmt.Errorf("pinChatMessage HTTP %d", resp.StatusCode)
	}
	return nil
}

// Notify sends a deduplicated notification: check pinned → send photo/message → pin result.
func (t *TelegramSender) Notify(ctx context.Context, channelName, streamTitle, avatarURL string) {
	if t == nil || t.botToken == "" || t.chatID == "" {
		return
	}
	if t.IsDuplicate(ctx, channelName) {
		return
	}

	var msgID int64
	var err error
	if avatarURL != "" {
		msgID, err = t.SendPhoto(ctx, avatarURL, channelName, streamTitle)
	}
	if err != nil || avatarURL == "" {
		msgID, err = t.SendMessage(ctx, channelName, streamTitle)
	}
	if err != nil {
		slog.Warn("telegram notify: failed to send", "channel", channelName, "error", err)
		return
	}
	if msgID > 0 {
		if err := t.PinMessage(ctx, msgID); err != nil {
			slog.Warn("telegram notify: failed to pin message", "error", err)
		}
	}
}
