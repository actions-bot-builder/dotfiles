// Package twitch implements Twitch stream notification with OAuth.
package twitch

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log/slog"
	"maps"
	"net/http"
	"net/url"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/filelock"
	"github.com/actions-bot-builder/dotfiles/libs/go-common/httputil"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	"github.com/samber/lo"
	"golang.org/x/oauth2/clientcredentials"
)

type NotifierStatus string

const (
	twitchClientIDHeader         = "Client-ID"
	defaultTwitchAPIBase         = "https://api.twitch.tv/helix"
	notifiedStateFilename        = "notified-streams.json"
	notifiedStateRevision        = 1
	maxNotifiedStreamsPerChannel = 100
	maxMissedVideoResults        = 20
)

var errNotifiedStateReadOnly = errors.New("notified stream state is read-only")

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
	ID        string
	UserLogin string
	UserName  string
	Title     string
	Category  string
	AvatarURL string
}

type TwitchCallback func(title, body, iconPath, channel, avatarURL string)

// PastStreamCallback delivers notifications for streams missed while the
// service was not running, opening vodURL when clicked.
type PastStreamCallback func(title, body, iconPath, channel, vodURL, avatarURL string)

type Notifier struct {
	markerFile        string
	avatarCacheDir    string
	persistenceFile   string
	notifiedStateFile string
	apiBaseURL        string
	client            *http.Client
	oauthConfig       *clientcredentials.Config
	oauthClient       *http.Client
	cfg               *config.AppConfig
	channels          []config.TwitchChannel
	now               func() time.Time

	mu      sync.RWMutex
	state   notifierState
	oauthMu sync.RWMutex

	isChecking atomic.Bool
	poller     *omnitray.Poller[map[string]Stream]

	StatusCh           chan struct{}
	OnNotification     TwitchCallback
	OnPastNotification PastStreamCallback
	_telegramSender    *TelegramSender

	testMode       bool
	retryBaseDelay time.Duration
	refreshMu      sync.Mutex
}

type notifierState struct {
	lastOKTime          *time.Time
	lastSelfHealAttempt *time.Time
	channelStatus       map[string]bool
	liveStreams         map[string]Stream
	// startupCheckDone marks the first Helix response of this process. It seeds
	// live state so restarting the app does not replay notifications for streams
	// already recorded in notifyHistory; streams that started while the app was
	// off and are still live are announced once by their stream ID.
	startupCheckDone bool
	// avatarURLs caches Helix profile images so repeated polls and the widget
	// refresh do not spend an API request per channel.
	avatarURLs map[string]string
	// userIDs caches Helix user IDs resolved from channel logins.
	userIDs map[string]string
	// notifyHistory records notified stream IDs strictly for notify: true channels.
	notifyHistory map[string]channelNotifyHistory
	// missedChecked tracks which notify: true channels have been checked for
	// missed past VODs during this run/enable cycle.
	missedChecked map[string]bool
}

func NewNotifier(cfg *config.AppConfig) *Notifier {
	avatarDir := config.AppCachePath(filepath.Join("twitch", "avatars"))
	persistenceFile := config.AppCachePath(filepath.Join("twitch", "live-state.json"))
	notifiedStateFile := filepath.Join(config.AppDataDir(), "twitch", notifiedStateFilename)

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

	notifySet := notifyEnabledSet(cfg.TwitchNotifier.Channels)
	notifyHistory, pruned, loadErr := loadNotifiedHistory(notifiedStateFile, notifySet)
	if loadErr != nil {
		slog.Warn("Twitch Notifier: refusing to overwrite notified stream state", "path", notifiedStateFile, "error", loadErr)
	} else if pruned {
		if err := saveNotifiedHistoryFile(notifiedStateFile, notifyHistory); err != nil {
			slog.Warn("Twitch Notifier: failed to prune notified stream state", "path", notifiedStateFile, "error", err)
		}
	}

	now := time.Now().UTC()
	n := &Notifier{
		markerFile:        config.AppConfigPath("twitch_notifier"),
		avatarCacheDir:    avatarDir,
		persistenceFile:   persistenceFile,
		notifiedStateFile: notifiedStateFile,
		apiBaseURL:        defaultTwitchAPIBase,
		client:            client,
		oauthConfig: &clientcredentials.Config{
			ClientID:     cfg.TwitchNotifier.ClientID,
			ClientSecret: cfg.TwitchNotifier.ClientSecret,
			TokenURL:     "https://id.twitch.tv/oauth2/token", // #nosec G101 -- OAuth token endpoint, not a credential
		},
		cfg:             cfg,
		channels:        cfg.TwitchNotifier.Channels,
		now:             time.Now,
		_telegramSender: newTelegramSender(cfg.Telegram.BotToken, cfg.Telegram.ChatID, client),
		state: notifierState{
			lastOKTime:    &now,
			channelStatus: channelStatus,
			liveStreams:   make(map[string]Stream),
			avatarURLs:    make(map[string]string),
			userIDs:       make(map[string]string),
			notifyHistory: notifyHistory,
			missedChecked: make(map[string]bool),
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
		apiBaseURL:      defaultTwitchAPIBase,
		client:          client,
		oauthClient:     client,
		channels:        channels,
		now:             time.Now,
		state: notifierState{
			lastOKTime:       &now,
			channelStatus:    channelStatus,
			liveStreams:      make(map[string]Stream),
			startupCheckDone: true,
			avatarURLs:       make(map[string]string),
			userIDs:          make(map[string]string),
			notifyHistory:    make(map[string]channelNotifyHistory),
			missedChecked:    make(map[string]bool),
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
			n.state.missedChecked = make(map[string]bool)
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
	cached, ok := n.state.avatarURLs[userLogin]
	n.mu.RUnlock()
	if ok {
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
		apiURL := n.apiBase() + "/streams?" + strings.Join(params, "&")

		req, err := http.NewRequestWithContext(ctx, http.MethodGet, apiURL, http.NoBody)
		if err != nil {
			slog.Error("Twitch Notifier: failed to build streams request", "error", err)
			n.emitStatus(notifierStatusRequestError, lastCheck)
			return
		}
		req.Header.Set(twitchClientIDHeader, n.clientID())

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
			n.checkMissedStreams(ctx, n.LiveStreams())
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
		return strings.ToLower(s.UserLogin), Stream{
			ID:        s.ID,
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
	historyDirty := false
	now := n.currentTime().UTC()
	notifySet := notifyEnabledSet(n.channels)

	n.mu.Lock()
	isFirstCheck := !n.state.startupCheckDone
	n.state.startupCheckDone = true
	n.state.liveStreams = currentLive
	if n.state.notifyHistory == nil {
		n.state.notifyHistory = make(map[string]channelNotifyHistory)
	}
	if n.state.missedChecked == nil {
		n.state.missedChecked = make(map[string]bool)
	}
	for login := range n.state.notifyHistory {
		if !notifySet[login] {
			delete(n.state.notifyHistory, login)
			historyDirty = true
		}
	}

	for _, channel := range n.channels {
		channelLower := strings.ToLower(channel.Name)
		stream, isLive := currentLive[channelLower]
		wasLive := n.state.channelStatus[channelLower]
		if isLive != wasLive {
			statusChanged = true
			if isLive {
				slog.Info("Twitch: channel went live", "channel", channel.Name)
			}
		}
		n.state.channelStatus[channelLower] = isLive

		if !channel.Notify {
			if isLive && !wasLive && !isFirstCheck {
				newlyLive = append(newlyLive, struct {
					channel string
					stream  Stream
					notify  bool
				}{channel.Name, stream, false})
			}
			continue
		}

		history, hasBaseline := n.state.notifyHistory[channelLower]
		if !hasBaseline {
			history = channelNotifyHistory{BaselineAt: now}
			if isFirstCheck && isLive && stream.ID != "" {
				history.recordStream(stream.ID)
			}
			n.state.notifyHistory[channelLower] = history
			// A channel without prior saved state starts tracking from now
			// instead of replaying historical VODs.
			n.state.missedChecked[channelLower] = true
			historyDirty = true
			if isFirstCheck {
				continue
			}
		}

		if !isLive {
			continue
		}
		if !isFirstCheck && wasLive {
			continue
		}
		if stream.ID == "" && isFirstCheck {
			continue
		}
		if stream.ID != "" && history.hasStream(stream.ID) {
			continue
		}
		newlyLive = append(newlyLive, struct {
			channel string
			stream  Stream
			notify  bool
		}{channel.Name, stream, true})
		if stream.ID != "" {
			history.recordStream(stream.ID)
			n.state.notifyHistory[channelLower] = history
			historyDirty = true
		}
	}
	n.mu.Unlock()

	if isFirstCheck {
		slog.Info("Twitch Notifier: startup check seeded live state", "live", len(currentLive))
	}

	for _, item := range newlyLive {
		if !item.notify {
			continue
		}
		channelLower := strings.ToLower(item.channel)
		avatarPath, avatarURL := n.ensureAvatarPath(ctx, channelLower)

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
	if historyDirty {
		n.saveNotifiedHistory()
	}
}

func (n *Notifier) ensureAvatarPath(ctx context.Context, channelLower string) (string, string) {
	avatarPath := filepath.Join(n.avatarCacheDir, channelLower+".png")
	avatarURL := n.avatarURL(ctx, channelLower)
	if avatarURL != "" {
		if _, err := os.Stat(avatarPath); os.IsNotExist(err) {
			n.downloadAvatar(ctx, avatarURL, avatarPath)
		}
	}
	return avatarPath, avatarURL
}

func (n *Notifier) checkMissedStreams(ctx context.Context, currentLive map[string]Stream) {
	var pending []config.TwitchChannel
	var missingLogins []string

	n.mu.RLock()
	for _, ch := range n.channels {
		if !ch.Notify {
			continue
		}
		login := strings.ToLower(ch.Name)
		if n.state.missedChecked[login] {
			continue
		}
		if _, hasBaseline := n.state.notifyHistory[login]; !hasBaseline {
			continue
		}
		pending = append(pending, ch)
		if n.state.userIDs[login] == "" {
			missingLogins = append(missingLogins, login)
		}
	}
	n.mu.RUnlock()

	if len(pending) == 0 {
		return
	}

	if len(missingLogins) > 0 {
		users, err := n.fetchUserInfos(ctx, missingLogins)
		if err != nil {
			if ctx.Err() == nil {
				slog.Warn("Twitch Notifier: failed to resolve user IDs for missed stream check", "error", err)
			}
			return
		}
		n.mu.Lock()
		if n.state.userIDs == nil {
			n.state.userIDs = make(map[string]string)
		}
		if n.state.avatarURLs == nil {
			n.state.avatarURLs = make(map[string]string)
		}
		for _, u := range users {
			login := strings.ToLower(u.Login)
			if login == "" || u.ID == "" {
				continue
			}
			n.state.userIDs[login] = u.ID
			n.state.avatarURLs[login] = u.ProfileImageURL
		}
		n.mu.Unlock()
	}

	historyDirty := false
	for _, ch := range pending {
		if ctx.Err() != nil {
			return
		}
		channelLower := strings.ToLower(ch.Name)
		n.mu.RLock()
		userID := n.state.userIDs[channelLower]
		history := n.state.notifyHistory[channelLower]
		n.mu.RUnlock()

		if userID == "" {
			n.mu.Lock()
			if n.state.missedChecked == nil {
				n.state.missedChecked = make(map[string]bool)
			}
			n.state.missedChecked[channelLower] = true
			n.mu.Unlock()
			continue
		}

		videos, err := n.fetchArchiveVideos(ctx, userID)
		if err != nil {
			if ctx.Err() == nil {
				slog.Warn("Twitch Notifier: failed to fetch archive videos for missed stream check", "channel", ch.Name, "error", err)
			}
			continue
		}

		type missedVideo struct {
			video     videoData
			streamKey string
			createdAt time.Time
		}
		var missed []missedVideo
		for _, v := range videos {
			if v.Type != "" && !strings.EqualFold(v.Type, "archive") {
				continue
			}
			vodURL := strings.TrimSpace(v.URL)
			if vodURL == "" {
				continue
			}
			streamKey := videoStreamKey(v)
			if streamKey == "" {
				continue
			}
			createdAt, parsedAt := parseVideoCreatedAt(v.CreatedAt)
			if parsedAt && !history.BaselineAt.IsZero() && createdAt.Before(history.BaselineAt) {
				continue
			}
			if v.StreamID != nil {
				if sid := strings.TrimSpace(*v.StreamID); sid != "" {
					if live, ok := currentLive[channelLower]; ok && live.ID == sid {
						continue
					}
				}
			}
			if history.hasStream(streamKey) || (v.ID != "" && history.hasStream("vod:"+strings.TrimSpace(v.ID))) {
				continue
			}
			missed = append(missed, missedVideo{
				video:     v,
				streamKey: streamKey,
				createdAt: createdAt,
			})
		}

		slices.SortStableFunc(missed, func(a, b missedVideo) int {
			if a.createdAt.Equal(b.createdAt) {
				return 0
			}
			if a.createdAt.Before(b.createdAt) {
				return -1
			}
			return 1
		})

		var avatarPath, avatarURL string
		if len(missed) > 0 {
			avatarPath, avatarURL = n.ensureAvatarPath(ctx, channelLower)
		}

		for _, item := range missed {
			body := strings.TrimSpace(item.video.Title)
			if body == "" {
				body = "Past stream"
			}
			title := fmt.Sprintf("%s streamed earlier", ch.Name)
			if n.OnPastNotification != nil {
				n.OnPastNotification(title, body, avatarPath, ch.Name, item.video.URL, avatarURL)
			} else if n.OnNotification != nil {
				n.OnNotification(title, body, avatarPath, ch.Name, avatarURL)
			}

			n.mu.Lock()
			if n.state.notifyHistory == nil {
				n.state.notifyHistory = make(map[string]channelNotifyHistory)
			}
			updated := n.state.notifyHistory[channelLower]
			updated.recordStream(item.streamKey)
			n.state.notifyHistory[channelLower] = updated
			n.mu.Unlock()
			historyDirty = true
		}

		n.mu.Lock()
		if n.state.missedChecked == nil {
			n.state.missedChecked = make(map[string]bool)
		}
		n.state.missedChecked[channelLower] = true
		n.mu.Unlock()
	}

	if historyDirty {
		n.saveNotifiedHistory()
	}
}

func (n *Notifier) fetchUserInfos(ctx context.Context, logins []string) ([]userData, error) {
	apiClient, err := n.ensureOAuthClient(ctx)
	if err != nil {
		return nil, err
	}
	const maxLoginsPerQuery = 100
	var users []userData
	for start := 0; start < len(logins); start += maxLoginsPerQuery {
		end := min(start+maxLoginsPerQuery, len(logins))
		params := make([]string, 0, end-start)
		for _, login := range logins[start:end] {
			params = append(params, "login="+url.QueryEscape(login))
		}
		apiURL := n.apiBase() + "/users?" + strings.Join(params, "&")
		req, err := http.NewRequestWithContext(ctx, http.MethodGet, apiURL, http.NoBody)
		if err != nil {
			return nil, err
		}
		req.Header.Set(twitchClientIDHeader, n.clientID())
		var resp usersResponse
		status, err := httputil.DoJSON(apiClient, req, &resp)
		if err != nil {
			if status == http.StatusUnauthorized || status == http.StatusForbidden {
				n.resetOAuthClient()
			}
			if status != 0 {
				return nil, &HTTPError{Operation: "users API", StatusCode: status}
			}
			return nil, err
		}
		users = append(users, resp.Data...)
	}
	return users, nil
}

func (n *Notifier) fetchArchiveVideos(ctx context.Context, userID string) ([]videoData, error) {
	apiClient, err := n.ensureOAuthClient(ctx)
	if err != nil {
		return nil, err
	}
	query := url.Values{
		"user_id": {userID},
		"type":    {"archive"},
		"sort":    {"time"},
		"first":   {strconv.Itoa(maxMissedVideoResults)},
	}
	apiURL := n.apiBase() + "/videos?" + query.Encode()
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, apiURL, http.NoBody)
	if err != nil {
		return nil, err
	}
	req.Header.Set(twitchClientIDHeader, n.clientID())
	var resp videosResponse
	status, err := httputil.DoJSON(apiClient, req, &resp)
	if err != nil {
		if status == http.StatusUnauthorized || status == http.StatusForbidden {
			n.resetOAuthClient()
		}
		if status != 0 {
			return nil, &HTTPError{Operation: "videos API", StatusCode: status}
		}
		return nil, err
	}
	return resp.Data, nil
}

func (n *Notifier) apiBase() string {
	if n.apiBaseURL != "" {
		return strings.TrimRight(n.apiBaseURL, "/")
	}
	return defaultTwitchAPIBase
}

func (n *Notifier) clientID() string {
	if n.cfg != nil {
		return n.cfg.TwitchNotifier.ClientID
	}
	return ""
}

func (n *Notifier) currentTime() time.Time {
	if n.now != nil {
		return n.now()
	}
	return time.Now()
}

func (n *Notifier) saveNotifiedHistory() {
	if n.notifiedStateFile == "" {
		return
	}
	notifySet := notifyEnabledSet(n.channels)
	n.mu.RLock()
	filtered := make(map[string]channelNotifyHistory, len(notifySet))
	for login, history := range n.state.notifyHistory {
		if !notifySet[login] {
			continue
		}
		filtered[login] = channelNotifyHistory{
			BaselineAt:      history.BaselineAt,
			NotifiedStreams: slices.Clone(history.NotifiedStreams),
		}
	}
	path := n.notifiedStateFile
	n.mu.RUnlock()

	if err := saveNotifiedHistoryFile(path, filtered); err != nil {
		slog.Warn("Twitch Notifier: failed to save notified stream state", "path", path, "error", err)
	}
}

func notifyEnabledSet(channels []config.TwitchChannel) map[string]bool {
	set := make(map[string]bool)
	for _, ch := range channels {
		if ch.Notify {
			set[strings.ToLower(strings.TrimSpace(ch.Name))] = true
		}
	}
	return set
}

type notifiedStateDocument struct {
	top      map[string]json.RawMessage
	channels map[string]json.RawMessage
	revision uint64
	readOnly error
}

func parseNotifiedStateRevision(raw json.RawMessage, present bool) (uint64, bool) {
	if !present {
		return 0, true
	}
	trimmed := strings.TrimSpace(string(raw))
	if trimmed == "" {
		return ^uint64(0), false
	}
	for _, r := range trimmed {
		if r < '0' || r > '9' {
			return ^uint64(0), false
		}
	}
	revision, err := strconv.ParseUint(trimmed, 10, 64)
	if err != nil {
		return ^uint64(0), false
	}
	return revision, true
}

func readNotifiedStateDocument(path string) (*notifiedStateDocument, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	var top map[string]json.RawMessage
	if err := json.Unmarshal(data, &top); err != nil {
		return nil, fmt.Errorf("decode notified stream state %s: %w", path, err)
	}
	if top == nil {
		return nil, fmt.Errorf("decode notified stream state %s: expected JSON object", path)
	}
	rawRevision, hasRevision := top["data_revision"]
	revision, validRevision := parseNotifiedStateRevision(rawRevision, hasRevision)
	doc := &notifiedStateDocument{
		top:      top,
		channels: make(map[string]json.RawMessage),
		revision: revision,
	}
	switch {
	case !validRevision:
		doc.readOnly = fmt.Errorf("%w: invalid data_revision", errNotifiedStateReadOnly)
	case revision > notifiedStateRevision:
		doc.readOnly = fmt.Errorf("%w: data_revision %d is newer than supported %d", errNotifiedStateReadOnly, revision, notifiedStateRevision)
	}
	if rawChannels, ok := top["channels"]; ok && !bytes.Equal(bytes.TrimSpace(rawChannels), []byte("null")) {
		if err := json.Unmarshal(rawChannels, &doc.channels); err != nil {
			return nil, fmt.Errorf("decode channels in %s: %w", path, err)
		}
		if doc.channels == nil {
			doc.channels = make(map[string]json.RawMessage)
		}
	}
	return doc, nil
}

func decodeNotifiedChannelFields(raw json.RawMessage) (map[string]json.RawMessage, error) {
	trimmed := bytes.TrimSpace(raw)
	if len(trimmed) == 0 || trimmed[0] != '{' {
		return nil, errors.New("expected JSON object")
	}
	var fields map[string]json.RawMessage
	if err := json.Unmarshal(trimmed, &fields); err != nil {
		return nil, err
	}
	return fields, nil
}

func loadNotifiedHistory(path string, notifySet map[string]bool) (map[string]channelNotifyHistory, bool, error) {
	history := make(map[string]channelNotifyHistory)
	if path == "" {
		return history, false, nil
	}
	doc, err := readNotifiedStateDocument(path)
	if err != nil {
		if errors.Is(err, os.ErrNotExist) {
			return history, false, nil
		}
		return history, false, err
	}
	needsRewrite := doc.readOnly == nil && doc.revision < notifiedStateRevision
	loaded := make(map[string]channelNotifyHistory)
	for rawLogin, rawEntry := range doc.channels {
		if _, err := decodeNotifiedChannelFields(rawEntry); err != nil {
			return make(map[string]channelNotifyHistory), false, fmt.Errorf("decode channel %q in %s: %w", rawLogin, path, err)
		}
		var entry channelNotifyHistory
		if err := json.Unmarshal(rawEntry, &entry); err != nil {
			return make(map[string]channelNotifyHistory), false, fmt.Errorf("decode channel %q in %s: %w", rawLogin, path, err)
		}
		login := strings.ToLower(strings.TrimSpace(rawLogin))
		if login == "" || !notifySet[login] {
			if doc.readOnly == nil {
				needsRewrite = true
			}
			continue
		}
		if login != rawLogin && doc.readOnly == nil {
			needsRewrite = true
		}
		cleaned := channelNotifyHistory{BaselineAt: entry.BaselineAt.UTC()}
		trimmedIDs := make([]string, 0, len(entry.NotifiedStreams))
		for _, streamID := range entry.NotifiedStreams {
			trimmed := strings.TrimSpace(streamID)
			if trimmed == "" {
				continue
			}
			trimmedIDs = append(trimmedIDs, trimmed)
			cleaned.recordStream(trimmed)
		}
		if doc.readOnly == nil && !slices.Equal(cleaned.NotifiedStreams, trimmedIDs) {
			needsRewrite = true
		}
		if _, duplicate := loaded[login]; duplicate && doc.readOnly == nil {
			needsRewrite = true
		}
		loaded[login] = cleaned
	}
	if doc.readOnly != nil {
		return loaded, false, doc.readOnly
	}
	return loaded, needsRewrite, nil
}

func saveNotifiedHistoryFile(path string, channels map[string]channelNotifyHistory) error {
	if path == "" {
		return nil
	}
	release, err := filelock.LockPaths(path + ".lock")
	if err != nil {
		return fmt.Errorf("lock notified stream state: %w", err)
	}
	defer release()

	doc, err := readNotifiedStateDocument(path)
	if err != nil {
		if !errors.Is(err, os.ErrNotExist) {
			return err
		}
		doc = &notifiedStateDocument{
			top:      make(map[string]json.RawMessage),
			channels: make(map[string]json.RawMessage),
		}
	}
	if doc.readOnly != nil {
		return doc.readOnly
	}

	existingFields := make(map[string]map[string]json.RawMessage)
	for _, rawLogin := range slices.Sorted(maps.Keys(doc.channels)) {
		fields, err := decodeNotifiedChannelFields(doc.channels[rawLogin])
		if err != nil {
			return fmt.Errorf("decode channel %q in %s: %w", rawLogin, path, err)
		}
		login := strings.ToLower(strings.TrimSpace(rawLogin))
		if login == "" {
			continue
		}
		existingFields[login] = fields
	}

	newChannels := make(map[string]json.RawMessage, len(channels))
	for login, history := range channels {
		canonical := strings.ToLower(strings.TrimSpace(login))
		if canonical == "" {
			continue
		}
		fields := maps.Clone(existingFields[canonical])
		if fields == nil {
			fields = make(map[string]json.RawMessage)
		}
		baseline, err := json.Marshal(history.BaselineAt.UTC())
		if err != nil {
			return fmt.Errorf("marshal baseline for %q: %w", canonical, err)
		}
		fields["baseline_at"] = baseline
		cleaned := channelNotifyHistory{}
		for _, streamID := range history.NotifiedStreams {
			cleaned.recordStream(streamID)
		}
		if len(cleaned.NotifiedStreams) > 0 {
			streams, err := json.Marshal(cleaned.NotifiedStreams)
			if err != nil {
				return fmt.Errorf("marshal notified streams for %q: %w", canonical, err)
			}
			fields["notified_streams"] = streams
		} else {
			delete(fields, "notified_streams")
		}
		entry, err := json.Marshal(fields)
		if err != nil {
			return fmt.Errorf("marshal channel %q: %w", canonical, err)
		}
		newChannels[canonical] = entry
	}

	if len(newChannels) == 0 {
		hasUnknownTopLevel := false
		for key := range doc.top {
			if key != "data_revision" && key != "channels" {
				hasUnknownTopLevel = true
				break
			}
		}
		if !hasUnknownTopLevel {
			if err := os.Remove(path); err != nil && !errors.Is(err, os.ErrNotExist) {
				return err
			}
			if err := omnitray.SyncDir(filepath.Dir(path)); err != nil {
				return err
			}
			return nil
		}
	}

	top := maps.Clone(doc.top)
	if top == nil {
		top = make(map[string]json.RawMessage)
	}
	revision, err := json.Marshal(notifiedStateRevision)
	if err != nil {
		return err
	}
	encodedChannels, err := json.Marshal(newChannels)
	if err != nil {
		return fmt.Errorf("marshal channels: %w", err)
	}
	top["data_revision"] = revision
	top["channels"] = encodedChannels
	return omnitray.WriteJSONFile(path, top, 0o600)
}

func videoStreamKey(v videoData) string {
	if v.StreamID != nil {
		if id := strings.TrimSpace(*v.StreamID); id != "" {
			return id
		}
	}
	if id := strings.TrimSpace(v.ID); id != "" {
		return "vod:" + id
	}
	return ""
}

func parseVideoCreatedAt(raw string) (time.Time, bool) {
	trimmed := strings.TrimSpace(raw)
	if trimmed == "" {
		return time.Time{}, false
	}
	parsed, err := time.Parse(time.RFC3339, trimmed)
	if err != nil {
		return time.Time{}, false
	}
	return parsed.UTC(), true
}

type channelNotifyHistory struct {
	BaselineAt      time.Time `json:"baseline_at"`
	NotifiedStreams []string  `json:"notified_streams,omitempty"`
}

func (h channelNotifyHistory) hasStream(streamID string) bool {
	return streamID != "" && slices.Contains(h.NotifiedStreams, streamID)
}

func (h *channelNotifyHistory) recordStream(streamID string) {
	id := strings.TrimSpace(streamID)
	if id == "" || h.hasStream(id) {
		return
	}
	h.NotifiedStreams = append(h.NotifiedStreams, id)
	if len(h.NotifiedStreams) > maxNotifiedStreamsPerChannel {
		h.NotifiedStreams = slices.Clone(h.NotifiedStreams[len(h.NotifiedStreams)-maxNotifiedStreamsPerChannel:])
	}
}

func (n *Notifier) SimulateStreamUpdate(streams map[string]Stream) {
	n.processStreamResponse(context.Background(), lo.Map(lo.Values(streams), func(s Stream, _ int) streamData {
		return streamData{
			ID:        s.ID,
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
	ID        string `json:"id"`
	UserLogin string `json:"user_login"`
	UserName  string `json:"user_name"`
	Title     string `json:"title"`
	Category  string `json:"game_name"`
}

type usersResponse struct {
	Data []userData `json:"data"`
}

type userData struct {
	ID              string `json:"id"`
	Login           string `json:"login"`
	ProfileImageURL string `json:"profile_image_url"`
}

type videosResponse struct {
	Data []videoData `json:"data"`
}

type videoData struct {
	ID        string  `json:"id"`
	StreamID  *string `json:"stream_id"`
	UserID    string  `json:"user_id"`
	UserLogin string  `json:"user_login"`
	UserName  string  `json:"user_name"`
	Title     string  `json:"title"`
	URL       string  `json:"url"`
	CreatedAt string  `json:"created_at"`
	Type      string  `json:"type"`
}
