// OmniTray plugin for hourly Hacker News fetching and the daily digest.

package hackernews

import (
	"context"
	"errors"
	"fmt"
	"log/slog"
	"net/http"
	"path/filepath"
	"runtime"
	"runtime/debug"
	"sort"
	"strings"
	"sync"
	"sync/atomic"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

const (
	pluginID         = "hackernews"
	fetchInterval    = time.Hour
	digestHour       = 14
	digestWindow     = 24 * time.Hour
	maxDigestStories = 50
)

// Plugin polls the Hacker News front page every hour and shows a daily digest at 14:00.
type Plugin struct {
	pluginapi.BasePlugin

	cfg            *config.AppConfig
	client         *Client
	fetchFrontPage func(context.Context) ([]Story, error)
	statePath      string
	now            func() time.Time
	runDialog      func(context.Context, string) error
	releaseMemory  func()

	mu            sync.Mutex
	state         DigestState
	stateReadOnly atomic.Bool
}

func NewPlugin(cfg *config.AppConfig) *Plugin {
	p := &Plugin{
		cfg:       cfg,
		client:    NewClient(&http.Client{Timeout: 30 * time.Second}),
		statePath: config.AppCachePath(filepath.Join("hackernews", digestStateFilename)),
		now:       time.Now,
		runDialog: showKDialog,
		releaseMemory: func() {
			runtime.GC()
			debug.FreeOSMemory()
		},
	}
	p.loadState()
	return p
}

func (p *Plugin) ID() string { return pluginID }

func (p *Plugin) MenuItems() []pluginapi.MenuItem { return nil }

func (p *Plugin) IconContribution() pluginapi.IconContribution { return pluginapi.IconNormal }

func (p *Plugin) WidgetData() pluginapi.WidgetData { return nil }

func (p *Plugin) HandleAction(context.Context, string, string) {}

func (p *Plugin) ShutdownTimeout() time.Duration { return 5 * time.Second }

func (p *Plugin) enabled() bool {
	return p.cfg == nil || p.cfg.HackerNews.Enabled
}

func (p *Plugin) loadState() {
	state, needsRewrite, err := loadDigestState(p.statePath)
	p.state = state
	if p.state.Stories == nil {
		p.state.Stories = make(map[int]Story)
	}
	if err != nil {
		p.stateReadOnly.Store(true)
		slog.Warn("Hacker News: refusing to overwrite unreadable digest state", "path", p.statePath, "error", err)
		return
	}
	if needsRewrite {
		if saveErr := saveDigestState(p.statePath, p.state); saveErr != nil {
			slog.Warn("Hacker News: failed to migrate digest state", "path", p.statePath, "error", saveErr)
		}
	}
}

func (p *Plugin) Run(ctx context.Context, update func()) {
	if !p.enabled() {
		<-ctx.Done()
		return
	}
	p.SetUpdateFunc(update)
	defer p.ClearUpdateFunc()

	p.ensureBaseline()
	p.fetchOnce(ctx)
	p.runDigestIfDue(ctx, p.now())

	var wg sync.WaitGroup
	wg.Add(2)
	go func() {
		defer wg.Done()
		p.fetchLoop(ctx)
	}()
	go func() {
		defer wg.Done()
		p.digestLoop(ctx)
	}()
	wg.Wait()
}

func (p *Plugin) ensureBaseline() {
	p.mu.Lock()
	changed := false
	if p.state.LastDigestAt.IsZero() {
		p.state.LastDigestAt = p.now().UTC()
		changed = true
	}
	p.mu.Unlock()
	if changed {
		p.persistState()
	}
}

func (p *Plugin) fetchLoop(ctx context.Context) {
	ticker := time.NewTicker(fetchInterval)
	defer ticker.Stop()
	for {
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
			p.fetchOnce(ctx)
		}
	}
}

func (p *Plugin) fetchOnce(ctx context.Context) {
	var (
		stories []Story
		err     error
	)
	if p.fetchFrontPage != nil {
		stories, err = p.fetchFrontPage(ctx)
	} else {
		stories, err = p.client.FrontPage(ctx)
	}
	if err != nil {
		if ctx.Err() == nil {
			slog.Warn("Hacker News: front-page fetch failed", "error", err)
		}
		return
	}
	now := p.now().UTC()
	cutoff := now.Add(-digestWindow)
	p.mu.Lock()
	if p.state.Stories == nil {
		p.state.Stories = make(map[int]Story)
	}
	for _, story := range stories {
		story.SeenAt = now
		p.state.Stories[story.ID] = story
	}
	for id, story := range p.state.Stories {
		if story.SeenAt.Before(cutoff) {
			delete(p.state.Stories, id)
		}
	}
	p.mu.Unlock()
	p.persistState()
}

func (p *Plugin) persistState() {
	if p.stateReadOnly.Load() || p.statePath == "" {
		return
	}
	p.mu.Lock()
	snapshot := DigestState{
		LastDigestAt: p.state.LastDigestAt,
		Stories:      make(map[int]Story, len(p.state.Stories)),
	}
	for id, story := range p.state.Stories {
		snapshot.Stories[id] = story
	}
	p.mu.Unlock()
	if err := saveDigestState(p.statePath, snapshot); err != nil {
		if errors.Is(err, errDigestStateReadOnly) {
			p.stateReadOnly.Store(true)
		}
		slog.Warn("Hacker News: failed to save digest state", "path", p.statePath, "error", err)
	}
}

func (p *Plugin) digestLoop(ctx context.Context) {
	for {
		now := p.now()
		next := nextDigestTime(now)
		timer := time.NewTimer(next.Sub(now))
		select {
		case <-ctx.Done():
			if !timer.Stop() {
				select {
				case <-timer.C:
				default:
				}
			}
			return
		case <-timer.C:
			p.runDigestIfDue(ctx, p.now())
		}
	}
}

func (p *Plugin) digestDue(now time.Time) bool {
	boundary := latestScheduledDigest(now)
	p.mu.Lock()
	last := p.state.LastDigestAt
	p.mu.Unlock()
	if last.IsZero() {
		return false
	}
	return last.Before(boundary)
}

func (p *Plugin) runDigestIfDue(ctx context.Context, now time.Time) {
	if !p.digestDue(now) {
		return
	}
	digestAt := now.UTC()
	cutoff := digestAt.Add(-digestWindow)
	p.mu.Lock()
	for id, story := range p.state.Stories {
		if story.SeenAt.Before(cutoff) {
			delete(p.state.Stories, id)
		}
	}
	top := topStories(p.state.Stories, cutoff, maxDigestStories)
	p.mu.Unlock()

	if len(top) == 0 {
		if ctx.Err() != nil {
			return
		}
		slog.Info("Hacker News: no stories collected for digest")
		p.completeDigest(digestAt)
		return
	}

	text := formatDigest(top, digestAt)
	if p.runDialog != nil {
		if err := p.runDialog(ctx, text); err != nil {
			if ctx.Err() != nil {
				return
			}
			slog.Warn("Hacker News: digest dialog failed", "error", err)
		}
	}
	if ctx.Err() != nil {
		return
	}
	p.completeDigest(digestAt)
}

func (p *Plugin) completeDigest(digestAt time.Time) {
	completedAt := p.now().UTC()
	p.mu.Lock()
	for id, story := range p.state.Stories {
		if !story.SeenAt.After(digestAt) {
			delete(p.state.Stories, id)
		}
	}
	if len(p.state.Stories) == 0 {
		p.state.Stories = nil
	}
	p.state.LastDigestAt = completedAt
	p.mu.Unlock()
	p.persistState()
	if p.releaseMemory != nil {
		p.releaseMemory()
	}
}

func topStories(stories map[int]Story, cutoff time.Time, limit int) []Story {
	ordered := make([]Story, 0, len(stories))
	for _, story := range stories {
		if story.Title == "" || story.SeenAt.Before(cutoff) {
			continue
		}
		ordered = append(ordered, story)
	}
	sort.Slice(ordered, func(i, j int) bool {
		if ordered[i].Points != ordered[j].Points {
			return ordered[i].Points > ordered[j].Points
		}
		return ordered[i].ID < ordered[j].ID
	})
	if limit > 0 && len(ordered) > limit {
		ordered = ordered[:limit]
	}
	return ordered
}

func formatDigest(stories []Story, now time.Time) string {
	var b strings.Builder
	fmt.Fprintf(&b, "Hacker News — top %d of the last 24h (%s)\n\n", len(stories), now.Local().Format("2006-01-02"))
	for index, story := range stories {
		fmt.Fprintf(&b, "%2d. %4d pts  %s\n", index+1, story.Points, story.Title)
	}
	return b.String()
}

func scheduledDigestOn(day time.Time) time.Time {
	return time.Date(day.Year(), day.Month(), day.Day(), digestHour, 0, 0, 0, day.Location())
}

func latestScheduledDigest(now time.Time) time.Time {
	candidate := scheduledDigestOn(now)
	if candidate.After(now) {
		candidate = candidate.AddDate(0, 0, -1)
	}
	return candidate
}

func nextDigestTime(now time.Time) time.Time {
	candidate := scheduledDigestOn(now)
	if !candidate.After(now) {
		candidate = candidate.AddDate(0, 0, 1)
	}
	return candidate
}
