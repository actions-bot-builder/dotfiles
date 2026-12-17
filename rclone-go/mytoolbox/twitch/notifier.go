// Package twitch implements Twitch stream notification with OAuth.
package twitch

import (
	"context"
	"encoding/json"
	"fmt"
	"log/slog"
	"maps"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/samber/lo"
	"golang.org/x/oauth2/clientcredentials"
)

type NotifierStatus string

const twitchClientIDHeader = "Client-ID"

const (
	notifierStatusAuthError    NotifierStatus = "Auth Error"
	notifierStatusAuthMissing  NotifierStatus = "Auth Missing"
	notifierStatusDisabled     NotifierStatus = omnitray.PollerStatusDisabled
	notifierStatusInitializing NotifierStatus = omnitray.PollerStatusInitializing
	notifierStatusNetworkError NotifierStatus = "Network Error"
	notifierStatusOK           NotifierStatus = omnitray.PollerStatusOK
	notifierStatusRequestError NotifierStatus = "Request Error"
)

type HTTPError struct {
	Operation  string
	StatusCode int
}

func (e *HTTPError) Error() string {
	return fmt.Sprintf("%s returned HTTP %d", e.Operation, e.StatusCode)
}

// Stream is one live channel as the tray and the widget consume it.
type Stream struct {
	UserLogin string
	UserName  string
	Title     string
	Category  string
	AvatarURL string
}

type TwitchCallback func(title, body, iconPath, channel, avatarURL string)

type Notifier struct {
	markerFile      string
	avatarCacheDir  string
	persistenceFile string
	client          *http.Client
	oauthConfig     *clientcredentials.Config
	oauthClient     *http.Client
	cfg             *config.AppConfig
	channels        []config.TwitchChannel

	mu      sync.RWMutex
	state   notifierState
	oauthMu sync.RWMutex

	isChecking atomic.Bool
	poller     *omnitray.Poller[map[string]Stream]

	StatusCh        chan struct{}
	OnNotification  TwitchCallback
	_telegramSender *TelegramSender

	testMode       bool
	retryBaseDelay time.Duration
	refreshMu      sync.Mutex
}

type notifierState struct {
	lastOKTime          *time.Time
	lastSelfHealAttempt *time.Time
	channelStatus       map[string]bool
	liveStreams         map[string]Stream
	// startupCheckDone marks the first Helix response of this process. It only
	// seeds live state so restarting the app never replays notifications for
	// channels that were already live.
	startupCheckDone bool
	// avatarURLs caches Helix profile images so repeated polls and the widget
	// refresh do not spend an API request per channel.
	avatarURLs map[string]string
}

func NewNotifier(cfg *config.AppConfig) *Notifier {
	avatarDir := config.AppCachePath(filepath.Join("twitch", "avatars"))
	persistenceFile := config.AppCachePath(filepath.Join("twitch", "live-state.json"))

	client := &http.Client{
		Timeout: 30 * time.Second,
		Transport: &http.Transport{
			MaxIdleConns:        16,
			MaxIdleConnsPerHost: 8,
			MaxConnsPerHost:     8,
			IdleConnTimeout:     90 * time.Second,
		},
	}

	channelStatus := make(map[string]bool)
	if data, err := os.ReadFile(persistenceFile); err == nil {
		if info, err := os.Stat(persistenceFile); err == nil {
			age := time.Since(info.ModTime())
			if age < 300*time.Second {
				var status map[string]bool
				if err := json.Unmarshal(data, &status); err == nil {
					channelStatus = status
				} else {
					slog.Warn("Twitch Notifier: failed to parse cached live state", "path", persistenceFile, "error", err)
				}
			}
		}
	}

	now := time.Now().UTC()
	n := &Notifier{
		markerFile:      config.AppConfigPath("twitch_notifier"),
		avatarCacheDir:  avatarDir,
		persistenceFile: persistenceFile,
		client:          client,
		oauthConfig: &clientcredentials.Config{
			ClientID:     cfg.TwitchNotifier.ClientID,
			ClientSecret: cfg.TwitchNotifier.ClientSecret,
			TokenURL:     "https://id.twitch.tv/oauth2/token", // #nosec G101 -- OAuth token endpoint, not a credential
		},
		cfg:             cfg,
		channels:        cfg.TwitchNotifier.Channels,
		_telegramSender: newTelegramSender(cfg.TwitchNotifier.TelegramBotToken, cfg.TwitchNotifier.TelegramChatID, client),
		state: notifierState{
			lastOKTime:    &now,
			channelStatus: channelStatus,
			liveStreams:   make(map[string]Stream),
			avatarURLs:    make(map[string]string),
		},
		retryBaseDelay: time.Second,
	}
	n.ensurePoller()
	return n
}

func NewTestNotifier(channels []config.TwitchChannel) *Notifier {
	now := time.Now().UTC()
	channelStatus := make(map[string]bool)
	for _, ch := range channels {
		channelStatus[strings.ToLower(ch.Name)] = false
	}
	client := &http.Client{Timeout: time.Second}
	n := &Notifier{
		markerFile:      filepath.Join(os.TempDir(), "test-twitch-notifier"),
		avatarCacheDir:  os.TempDir(),
		persistenceFile: filepath.Join(os.TempDir(), "test-twitch-live.json"),
		client:          client,
		oauthClient:     client,
		channels:        channels,
		state: notifierState{
			lastOKTime:       &now,
			channelStatus:    channelStatus,
			liveStreams:      make(map[string]Stream),
			startupCheckDone: true,
			avatarURLs:       make(map[string]string),
		},
		testMode:       true,
		retryBaseDelay: time.Millisecond,
	}
	n.ensurePoller()
	return n
}

func (n *Notifier) ensurePoller() *omnitray.Poller[map[string]Stream] {
	if n.poller != nil {
		return n.poller
	}
	n.poller = omnitray.NewPoller(omnitray.PollerConfig[map[string]Stream]{
		Name:          "Twitch Notifier",
		GetMarkerFile: func() string { return n.markerFile },
		GetInterval: func() time.Duration {
			if n.cfg != nil && n.cfg.TwitchNotifier.PollingInterval > 0 {
				return n.cfg.TwitchNotifier.PollingInterval
			}
			return config.DefaultTwitchPollingInterval
		},
		IsConfigEnabled: func() bool {
			return n.cfg == nil || n.cfg.TwitchNotifier.Enabled
		},
		OnInit: func() {
			if n.avatarCacheDir != "" {
				if err := os.MkdirAll(n.avatarCacheDir, 0o750); err != nil {
					slog.Warn("Twitch Notifier: failed to create avatar cache directory", "path", n.avatarCacheDir, "error", err)
				}
			}
			if n.Enabled() {
				slog.Debug("Twitch Notifier: Monitoring channels",
					"channels", strings.Join(lo.Map(n.channels, func(ch config.TwitchChannel, _ int) string {
						return ch.Name
					}), ", "))
			}
		},
		OnCheck: func(ctx context.Context) {
			n.CheckStreams(ctx)
		},
		OnDisable: func() {
			n.mu.Lock()
			n.state.liveStreams = make(map[string]Stream)
			n.state.channelStatus = make(map[string]bool)
			n.state.startupCheckDone = false
			n.mu.Unlock()
		},
		SelfHealInterval: 60 * time.Second,
		OnSelfHeal: func(ctx context.Context) {
			n.onSelfHealTimeout(ctx)
		},
	})
	if n.StatusCh == nil {
		n.StatusCh = n.poller.StatusCh
	} else {
		n.poller.StatusCh = n.StatusCh
	}
	return n.poller
}

func (n *Notifier) Enabled() bool {
	return n.ensurePoller().Enabled()
}

func (n *Notifier) CurrentStatus() NotifierStatus {
	return NotifierStatus(n.ensurePoller().CurrentStatus())
}

func (n *Notifier) LastCheckTime() *time.Time {
	return n.ensurePoller().LastCheckTime()
}

func (n *Notifier) Toggle(ctx context.Context) {
	n.ensurePoller().Toggle(ctx)
}

func (n *Notifier) Run(ctx context.Context) {
	n.ensurePoller().Run(ctx)
}

func (n *Notifier) emitStatus(status NotifierStatus, lastCheck *time.Time) {
	n.ensurePoller().EmitStatus(string(status), lastCheck)
}

func (n *Notifier) markCheckOK(lastCheck *time.Time) {
	n.emitStatus(notifierStatusOK, lastCheck)
	n.mu.Lock()
	now := time.Now().UTC()
	n.state.lastOKTime = &now
	n.mu.Unlock()
}

func (n *Notifier) LiveStreams() map[string]Stream {
	n.mu.RLock()
	defer n.mu.RUnlock()
	return maps.Clone(n.state.liveStreams)
}

// avatarURL returns a channel's profile image URL, querying Helix at most once
// per channel per process run.
func (n *Notifier) avatarURL(ctx context.Context, userLogin string) string {
	n.mu.RLock()
	cached := n.state.avatarURLs[userLogin]
	n.mu.RUnlock()
	if cached != "" {
		return cached
	}

	url := n.getUserAvatarURL(ctx, userLogin)
	if url == "" {
		return ""
	}
	n.mu.Lock()
	if n.state.avatarURLs == nil {
		n.state.avatarURLs = make(map[string]string)
	}
	n.state.avatarURLs[userLogin] = url
	n.mu.Unlock()
	return url
}

func (n *Notifier) CheckStreams(ctx context.Context) {
	if !n.isChecking.CompareAndSwap(false, true) {
		return
	}
	defer n.isChecking.Store(false)
	if ctx == nil {
		ctx = context.Background()
	}

	now := time.Now().UTC()
	lastCheck := &now

	apiClient, err := n.ensureOAuthClient(ctx)
	if err != nil {
		slog.Warn("Twitch Notifier: failed to initialize OAuth client", "error", err)
		n.emitStatus(notifierStatusAuthMissing, lastCheck)
		return
	}

	if n.testMode {
		n.markCheckOK(lastCheck)
		return
	}

	maxRetries := 4
	for attempt := 1; attempt <= maxRetries; attempt++ {
		if attempt > 1 {
			delay := omnitray.ExponentialBackoffDelay(n.retryBaseDelay, attempt-1)
			if !omnitray.SleepContext(ctx, delay) {
				return
			}
		}

		params := lo.Map(n.channels, func(ch config.TwitchChannel, _ int) string {
			return "user_login=" + url.QueryEscape(ch.Name)
		})
		apiURL := "https://api.twitch.tv/helix/streams?" + strings.Join(params, "&")

		req, err := http.NewRequestWithContext(ctx, http.MethodGet, apiURL, http.NoBody)
		if err != nil {
			slog.Error("Twitch Notifier: failed to build streams request", "error", err)
			n.emitStatus(notifierStatusRequestError, lastCheck)
			return
		}
		req.Header.Set(twitchClientIDHeader, n.cfg.TwitchNotifier.ClientID)

		var body streamResponse
		status, decodeErr := httputil.DoJSON(apiClient, req, &body)
		if status == 0 && decodeErr != nil {
			if ctx.Err() != nil {
				return
			}
			n.emitStatus(notifierStatusNetworkError, lastCheck)
			continue
		}

		switch {
		case status == http.StatusOK && decodeErr == nil:
			n.processStreamResponse(ctx, body.Data)
			n.markCheckOK(lastCheck)
			return
		case status == http.StatusOK:
			slog.Warn("Twitch Notifier: failed to decode streams response", "error", decodeErr)
		case status == http.StatusUnauthorized || status == http.StatusForbidden:
			slog.Warn("Twitch Notifier: auth error from streams API", "error", &HTTPError{Operation: "streams API", StatusCode: status})
			n.resetOAuthClient()
			n.emitStatus(notifierStatusAuthError, lastCheck)
			return
		case status >= 400 && status < 500:
			slog.Warn("Twitch Notifier: non-retryable streams API error", "error", &HTTPError{Operation: "streams API", StatusCode: status})
			n.emitStatus(NotifierStatus(fmt.Sprintf("API Error %d", status)), lastCheck)
			return
		default:
			slog.Warn("Twitch Notifier: retryable streams API error", "error", &HTTPError{Operation: "streams API", StatusCode: status})
			n.emitStatus(notifierStatusNetworkError, lastCheck)
		}
	}
	n.emitStatus(notifierStatusNetworkError, lastCheck)
}

func (n *Notifier) onSelfHealTimeout(ctx context.Context) {
	n.mu.RLock()
	lastOK := n.state.lastOKTime
	lastHeal := n.state.lastSelfHealAttempt
	n.mu.RUnlock()

	if lastOK == nil || time.Since(*lastOK) < 5*time.Minute {
		return
	}
	// Rate-limit self-heals: at most once every 5 minutes.
	if lastHeal != nil && time.Since(*lastHeal) < 5*time.Minute {
		return
	}

	slog.Warn("Twitch Notifier: No OK status for 5 minutes, triggering self-heal")
	now := time.Now().UTC()
	n.mu.Lock()
	n.state.lastSelfHealAttempt = &now
	n.mu.Unlock()

	n.resetOAuthClient()
	n.CheckStreams(ctx)
	// lastOKTime is updated inside CheckStreams on actual success.
}

func (n *Notifier) processStreamResponse(ctx context.Context, data []streamData) {
	currentLive := lo.SliceToMap(data, func(s streamData) (string, Stream) {
		return s.UserLogin, Stream{
			UserLogin: s.UserLogin,
			UserName:  s.UserName,
			Title:     s.Title,
			Category:  s.Category,
		}
	})

	// Resolve avatars here, not only for newly-live channels: the widget draws
	// every live channel and reads these fields straight from the export.
	for login, stream := range currentLive {
		stream.AvatarURL = n.avatarURL(ctx, login)
		currentLive[login] = stream
	}

	var newlyLive []struct {
		channel string
		stream  Stream
		notify  bool
	}
	statusChanged := false

	n.mu.Lock()
	isFirstCheck := !n.state.startupCheckDone
	n.state.startupCheckDone = true
	n.state.liveStreams = currentLive

	for _, channel := range n.channels {
		channelLower := strings.ToLower(channel.Name)
		isLive := false
		if _, ok := currentLive[channelLower]; ok {
			isLive = true
		}
		wasLive := n.state.channelStatus[channelLower]
		if isLive != wasLive {
			statusChanged = true
			if isLive {
				slog.Info("Twitch: channel went live", "channel", channel.Name)
				if stream, ok := currentLive[channelLower]; ok {
					if !isFirstCheck {
						newlyLive = append(newlyLive, struct {
							channel string
							stream  Stream
							notify  bool
						}{channel.Name, stream, channel.Notify})
					}
				}
			}
		}
		n.state.channelStatus[channelLower] = isLive
	}
	n.mu.Unlock()

	if isFirstCheck {
		slog.Info("Twitch Notifier: startup check seeded live state; notifications suppressed", "live", len(currentLive))
	}

	for _, item := range newlyLive {
		if !item.notify {
			continue
		}
		channelLower := strings.ToLower(item.channel)
		avatarPath := filepath.Join(n.avatarCacheDir, channelLower+".png")
		avatarURL := n.avatarURL(ctx, channelLower)

		if avatarURL != "" {
			if _, err := os.Stat(avatarPath); os.IsNotExist(err) {
				n.downloadAvatar(ctx, avatarURL, avatarPath)
			}
		}

		if n.OnNotification != nil {
			n.OnNotification(
				fmt.Sprintf("%s is now live!", item.channel),
				item.stream.Title,
				avatarPath,
				item.channel,
				avatarURL,
			)
		}
	}

	if statusChanged {
		n.savePersistentState()
	}
}

func (n *Notifier) SimulateStreamUpdate(streams map[string]Stream) {
	n.processStreamResponse(context.Background(), lo.Map(lo.Values(streams), func(s Stream, _ int) streamData {
		return streamData{
			UserLogin: strings.ToLower(s.UserName),
			UserName:  s.UserName,
			Title:     s.Title,
			Category:  s.Category,
		}
	}))
}

type streamResponse struct {
	Data []streamData `json:"data"`
}

type streamData struct {
	UserLogin string `json:"user_login"`
	UserName  string `json:"user_name"`
	Title     string `json:"title"`
	Category  string `json:"game_name"`
}

type usersResponse struct {
	Data []userData `json:"data"`
}

type userData struct {
	ProfileImageURL string `json:"profile_image_url"`
}
