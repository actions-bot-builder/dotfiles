package telegramfilter

import (
	"context"
	"fmt"
	"log/slog"
	"maps"
	"net/http"
	"os"
	"sort"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/libs/go-common/election"
	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
)

const (
	initialLookback  = 24 * time.Hour
	maxPreviewPages  = 10
	maxRecentMatches = 5
	stateFilename    = "telegram_filter_state.json"
	filterMarkerName = "telegram_filter"
	monitorName      = "Telegram Filter"
)

type MonitorStatus string

const (
	statusDisabled      MonitorStatus = omnitray.PollerStatusDisabled
	statusInitializing  MonitorStatus = omnitray.PollerStatusInitializing
	statusOK            MonitorStatus = omnitray.PollerStatusOK
	statusStandby       MonitorStatus = "Standby"
	statusFetchError    MonitorStatus = "Fetch Error"
	statusSendError     MonitorStatus = "Send Error"
	statusNotConfigured MonitorStatus = "Not Configured"
)

// Monitor polls public channel previews and sends matching posts from the node
// that won the LAN election. Other machines stay in standby, so running the
// plugin on several PCs cannot produce duplicate chat messages.
type Monitor struct {
	cfg       config.TelegramFilterConfig
	preview   *PreviewClient
	telegram  *TelegramClient
	hostname  string
	statePath string
	marker    string
	now       func() time.Time
	election  lanElection

	mu     sync.RWMutex
	state  persistedState
	recent []Post

	poller   *omnitray.Poller[struct{}]
	StatusCh chan struct{}
}

// lanElection is the master/slave election guarding Telegram delivery.
type lanElection interface {
	Run(ctx context.Context)
	IsMaster() bool
	Master() string
}

func NewMonitor(cfg *config.AppConfig) *Monitor {
	client := &http.Client{Timeout: 30 * time.Second}
	hostname := strings.TrimSpace(localHostname())
	if hostname == "" {
		hostname = "unknown"
	}
	m := &Monitor{
		cfg:       cfg.TelegramFilter,
		preview:   NewPreviewClient(client),
		telegram:  NewTelegramClient(client, cfg.TwitchNotifier.TelegramBotToken, cfg.TwitchNotifier.TelegramChatID),
		hostname:  hostname,
		statePath: config.AppCachePath(stateFilename),
		marker:    config.AppConfigPath(filterMarkerName),
		now:       time.Now,
	}
	m.election = election.NewLAN(election.LANConfig{
		NodeID: hostname,
		// A machine whose filter is switched off, by config or by the tray
		// toggle, must not hold the election: the other machines would wait on
		// a node that never sends.
		Enabled: func() bool { return m.cfg.Enabled && m.ensurePoller().Enabled() },
	})
	m.state = loadPersistedState(m.statePath)
	m.ensurePoller()
	return m
}

func localHostname() string {
	hostname, err := os.Hostname()
	if err != nil {
		slog.Warn("Telegram Filter: failed to read hostname", "error", err)
		return ""
	}
	return hostname
}

func (m *Monitor) ensurePoller() *omnitray.Poller[struct{}] {
	if m.poller != nil {
		return m.poller
	}
	m.poller = omnitray.NewPoller(omnitray.PollerConfig[struct{}]{
		Name:          monitorName,
		GetMarkerFile: func() string { return m.marker },
		GetInterval: func() time.Duration {
			if m.cfg.PollingInterval > 0 {
				return m.cfg.PollingInterval
			}
			return config.DefaultTelegramFilterPollingInterval
		},
		IsConfigEnabled: func() bool { return m.cfg.Enabled },
		OnInit: func() {
			if m.cfg.Enabled {
				slog.Debug("Telegram Filter: Monitoring public channels",
					"channels", strings.Join(m.cfg.Channels, ", "),
					"node", m.hostname)
			}
		},
		OnCheck: m.check,
		OnDisable: func() {
			m.mu.Lock()
			m.recent = nil
			m.mu.Unlock()
		},
	})
	m.StatusCh = m.poller.StatusCh
	return m.poller
}

func (m *Monitor) Enabled() bool {
	return m.ensurePoller().Enabled()
}

func (m *Monitor) CurrentStatus() MonitorStatus {
	return MonitorStatus(m.ensurePoller().CurrentStatus())
}

func (m *Monitor) LastCheckTime() *time.Time {
	return m.ensurePoller().LastCheckTime()
}

// IsSender reports whether this machine won the election that picks the one
// node sending messages.
func (m *Monitor) IsSender() bool {
	return m.election != nil && m.election.IsMaster()
}

// MasterNode names the elected sender, or "" before the election has a winner.
func (m *Monitor) MasterNode() string {
	if m.election == nil {
		return ""
	}
	return m.election.Master()
}

func (m *Monitor) Toggle(ctx context.Context) {
	m.ensurePoller().Toggle(ctx)
}

func (m *Monitor) Run(ctx context.Context) {
	if m.election != nil {
		go m.election.Run(ctx)
	}
	m.ensurePoller().Run(ctx)
}

func (m *Monitor) RecentMatches() []Post {
	m.mu.RLock()
	defer m.mu.RUnlock()
	return append([]Post(nil), m.recent...)
}

func (m *Monitor) emitStatus(status MonitorStatus, at *time.Time) {
	m.ensurePoller().EmitStatus(string(status), at)
}

func (m *Monitor) check(ctx context.Context) {
	if !m.ensurePoller().StartCheck() {
		return
	}
	defer m.ensurePoller().FinishCheck()

	now := m.now().UTC()
	lastCheck := &now

	if !m.IsSender() {
		m.emitStatus(statusStandby, lastCheck)
		return
	}
	if m.telegram == nil {
		slog.Warn("Telegram Filter: bot credentials are not configured")
		m.emitStatus(statusNotConfigured, lastCheck)
		return
	}

	var (
		matches    []Post
		fetchErr   error
		sendFailed bool
	)

	for _, channel := range m.cfg.Channels {
		posts, err := m.fetchChannelPosts(ctx, channel)
		if err != nil {
			slog.Warn("Telegram Filter: failed to fetch channel preview", "channel", channel, "error", err)
			fetchErr = err
			continue
		}

		lastID := m.lastPostID(channel)
		advanced := false
		for _, post := range posts {
			if post.ID <= lastID {
				continue
			}
			if Matches(post.Text, m.cfg.Queries) {
				if err := m.telegram.SendPost(ctx, post); err != nil {
					slog.Warn("Telegram Filter: failed to send match", "channel", post.Channel, "post", post.ID, "error", err)
					sendFailed = true
					break
				}
				matches = append(matches, post)
				slog.Info("Telegram Filter: match sent", "channel", post.Channel, "post", post.ID, "url", post.URL)
			}
			m.advanceChannel(channel, post.ID)
			lastID = post.ID
			advanced = true
		}
		if advanced {
			if err := m.persistState(); err != nil {
				slog.Warn("Telegram Filter: failed to persist state", "path", m.statePath, "error", err)
				fetchErr = err
			}
		}
	}

	if len(matches) > 0 {
		m.addRecent(matches)
	}

	switch {
	case sendFailed:
		m.emitStatus(statusSendError, lastCheck)
	case fetchErr != nil:
		m.emitStatus(statusFetchError, lastCheck)
	default:
		m.emitStatus(statusOK, lastCheck)
	}
}

func (m *Monitor) fetchChannelPosts(ctx context.Context, channel string) ([]Post, error) {
	lastID := m.lastPostID(channel)
	cutoff := time.Time{}
	if lastID == 0 {
		cutoff = m.now().UTC().Add(-initialLookback)
	}

	var (
		all      []Post
		seen     = make(map[int]struct{})
		beforeID int
	)

	for page := 0; page < maxPreviewPages; page++ {
		posts, err := m.preview.Posts(ctx, channel, beforeID)
		if err != nil {
			return nil, fmt.Errorf("fetch %s: %w", channel, err)
		}
		if len(posts) == 0 {
			break
		}

		minID := 0
		oldest := time.Time{}
		added := false
		for _, post := range posts {
			if !strings.EqualFold(post.Channel, channel) {
				continue
			}
			if _, exists := seen[post.ID]; exists {
				continue
			}
			seen[post.ID] = struct{}{}
			all = append(all, post)
			added = true
			if minID == 0 || post.ID < minID {
				minID = post.ID
			}
			if !post.PublishedAt.IsZero() && (oldest.IsZero() || post.PublishedAt.Before(oldest)) {
				oldest = post.PublishedAt
			}
		}
		if !added || minID == 0 {
			break
		}

		if lastID > 0 {
			// Catch up until the page overlaps the last processed message.
			if minID <= lastID {
				break
			}
		} else if oldest.IsZero() || oldest.Before(cutoff) {
			// The first run pages back through the lookback window.
			break
		}
		beforeID = minID
	}

	sort.Slice(all, func(i, j int) bool { return all[i].ID < all[j].ID })

	if lastID == 0 {
		cutoff := m.now().UTC().Add(-initialLookback)
		filtered := all[:0]
		for _, post := range all {
			if post.PublishedAt.IsZero() || !post.PublishedAt.Before(cutoff) {
				filtered = append(filtered, post)
			}
		}
		return filtered, nil
	}

	filtered := all[:0]
	for _, post := range all {
		if post.ID > lastID {
			filtered = append(filtered, post)
		}
	}
	return filtered, nil
}

func (m *Monitor) lastPostID(channel string) int {
	m.mu.RLock()
	defer m.mu.RUnlock()
	return m.state.LastPostIDs[strings.ToLower(channel)]
}

func (m *Monitor) advanceChannel(channel string, postID int) {
	m.mu.Lock()
	defer m.mu.Unlock()
	m.state.LastPostIDs[strings.ToLower(channel)] = postID
}

func (m *Monitor) persistState() error {
	m.mu.RLock()
	state := persistedState{LastPostIDs: maps.Clone(m.state.LastPostIDs)}
	m.mu.RUnlock()
	return savePersistedState(m.statePath, state)
}

func (m *Monitor) addRecent(matches []Post) {
	m.mu.Lock()
	defer m.mu.Unlock()
	m.recent = append(m.recent, matches...)
	if len(m.recent) > maxRecentMatches {
		m.recent = m.recent[len(m.recent)-maxRecentMatches:]
	}
}
