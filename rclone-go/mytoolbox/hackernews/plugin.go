// OmniTray plugin counting Hacker News top-list appearances and daily digest.

package hackernews

import (
	"context"
	"errors"
	"log/slog"
	"net/http"
	"path/filepath"
	"runtime"
	"runtime/debug"
	"sync"
	"sync/atomic"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	"github.com/actions-bot-builder/dotfiles/rclone-go/omnitray"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

const (
	pluginID            = "hackernews"
	fetchInterval       = 30 * time.Minute
	digestHour          = 8
	digestWindow        = 24 * time.Hour
	digestCheckInterval = time.Minute
	maxDigestStories    = 60
	digestHTMLFilename  = "digest.html"
)

// Plugin counts Hacker News top-list appearances every 30 minutes and notifies
// about the daily digest at 08:00, catching up later if it was missed.
type Plugin struct {
	pluginapi.BasePlugin

	cfg                     *config.AppConfig
	client                  *Client
	fetchTopStories         func(context.Context) ([]int, error)
	fetchStoryDetails       func(context.Context, []int) ([]Story, error)
	statePath               string
	now                     func() time.Time
	startDigestNotification func(context.Context, func()) error
	openDigestFile          func(string) error
	digestPath              string
	historyPath             string
	releaseMemory           func()

	mu            sync.Mutex
	state         DigestState
	stateReadOnly atomic.Bool
	// A failed top-stories fetch must not look like an intentionally empty
	// digest; the digest stays due and retries instead of advancing silently.
	lastTopFetchFailed atomic.Bool
}

func NewPlugin(cfg *config.AppConfig) *Plugin {
	p := &Plugin{
		cfg:                     cfg,
		client:                  NewClient(&http.Client{Timeout: 30 * time.Second}),
		statePath:               config.AppCachePath(filepath.Join("hackernews", digestStateFilename)),
		now:                     time.Now,
		startDigestNotification: notifyDigestAvailable,
		openDigestFile:          omnitray.OpenPath,
		digestPath:              config.AppCachePath(filepath.Join("hackernews", digestHTMLFilename)),
		historyPath:             config.AppCachePath(filepath.Join("hackernews", digestHistoryFilename)),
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
	pruned := p.removeDigestHistoryFromStories(p.now().UTC())
	if err != nil {
		p.stateReadOnly.Store(true)
		slog.Warn("Hacker News: refusing to overwrite unreadable digest state", "path", p.statePath, "error", err)
		return
	}
	if needsRewrite || pruned {
		if saveErr := saveDigestState(p.statePath, p.state); saveErr != nil {
			slog.Warn("Hacker News: failed to migrate digest state", "path", p.statePath, "error", saveErr)
		}
	}
}

func (p *Plugin) historyAt(now time.Time) map[int]time.Time {
	p.mu.Lock()
	stored := make(map[int]time.Time, len(p.state.DigestHistory))
	for id, at := range p.state.DigestHistory {
		stored[id] = at
	}
	p.mu.Unlock()
	return readDigestHistory(p.digestHistoryPath(), stored, now)
}

func (p *Plugin) removeDigestHistoryFromStories(now time.Time) bool {
	history := p.historyAt(now)
	if len(history) == 0 {
		return false
	}
	p.mu.Lock()
	defer p.mu.Unlock()
	removed := false
	for id := range history {
		if _, ok := p.state.Stories[id]; ok {
			delete(p.state.Stories, id)
			removed = true
		}
	}
	return removed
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
			p.runDigestIfDue(ctx, p.now())
		}
	}
}

func (p *Plugin) fetchOnce(ctx context.Context) bool {
	var (
		ids []int
		err error
	)
	if p.fetchTopStories != nil {
		ids, err = p.fetchTopStories(ctx)
	} else {
		ids, err = p.client.TopStoryIDs(ctx)
	}
	if err != nil {
		p.lastTopFetchFailed.Store(true)
		if ctx.Err() == nil {
			slog.Warn("Hacker News: top-stories fetch failed", "error", err)
		}
		return false
	}
	now := p.now().UTC()
	cutoff := now.Add(-digestWindow)
	history := p.historyAt(now)
	p.mu.Lock()
	if p.state.Stories == nil {
		p.state.Stories = make(map[int]Story)
	}
	for id := range history {
		delete(p.state.Stories, id)
	}
	seenThisPoll := make(map[int]struct{}, len(ids))
	for _, id := range ids {
		if id <= 0 {
			continue
		}
		if _, seen := history[id]; seen {
			continue
		}
		if _, duplicate := seenThisPoll[id]; duplicate {
			continue
		}
		seenThisPoll[id] = struct{}{}
		story := p.state.Stories[id]
		story.ID = id
		story.Title = ""
		story.URL = ""
		story.PubDate = time.Time{}
		story.Count++
		story.SeenAt = now
		p.state.Stories[id] = story
	}
	for id, story := range p.state.Stories {
		if !story.SeenAt.IsZero() && story.SeenAt.Before(cutoff) {
			delete(p.state.Stories, id)
		}
	}
	p.mu.Unlock()
	p.lastTopFetchFailed.Store(false)
	p.persistState()
	return true
}

func (p *Plugin) persistState() {
	if p.stateReadOnly.Load() || p.statePath == "" {
		return
	}
	p.mu.Lock()
	snapshot := DigestState{
		LastDigestAt:  p.state.LastDigestAt,
		Stories:       make(map[int]Story, len(p.state.Stories)),
		DigestHistory: make(map[int]time.Time, len(p.state.DigestHistory)),
	}
	for id, story := range p.state.Stories {
		snapshot.Stories[id] = story
	}
	for id, at := range p.state.DigestHistory {
		snapshot.DigestHistory[id] = at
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
		// Capped re-checks so waking the machine or a clock jump past the
		// digest hour still shows the ready notification promptly.
		delay := next.Sub(now)
		if delay > digestCheckInterval {
			delay = digestCheckInterval
		}
		timer := time.NewTimer(delay)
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
			now := p.now()
			// A missed digest whose startup fetch failed should retry promptly
			// rather than waiting for the next 30-minute fetch tick.
			if p.digestDue(now) && p.lastTopFetchFailed.Load() {
				p.fetchOnce(ctx)
			}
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

func (p *Plugin) fetchDetails(ctx context.Context, ids []int) ([]Story, error) {
	if len(ids) == 0 {
		return nil, nil
	}
	if p.fetchStoryDetails != nil {
		return p.fetchStoryDetails(ctx, ids)
	}
	return p.client.Details(ctx, ids)
}

func (p *Plugin) runDigestIfDue(ctx context.Context, now time.Time) {
	if !p.digestDue(now) {
		return
	}
	digestAt := now.UTC()
	cutoff := digestAt.Add(-digestWindow)
	history := p.historyAt(digestAt)
	p.mu.Lock()
	for id := range history {
		delete(p.state.Stories, id)
	}
	for id, story := range p.state.Stories {
		if !story.SeenAt.IsZero() && story.SeenAt.Before(cutoff) {
			delete(p.state.Stories, id)
		}
	}
	top := topStories(p.state.Stories, cutoff, 0)
	p.mu.Unlock()

	filteredTop := top[:0]
	for _, story := range top {
		if _, seen := history[story.ID]; seen {
			continue
		}
		filteredTop = append(filteredTop, story)
	}
	top = filteredTop

	missingDetails := make([]int, 0, len(top))
	for _, story := range top {
		if story.Title == "" {
			missingDetails = append(missingDetails, story.ID)
		}
	}
	var detailErr error
	if len(missingDetails) > 0 {
		details, err := p.fetchDetails(ctx, missingDetails)
		if ctx.Err() != nil {
			return
		}
		if err != nil {
			detailErr = err
			slog.Warn("Hacker News: story detail fetch failed", "error", err)
		}
		byID := make(map[int]Story, len(details))
		for _, detail := range details {
			if detail.Title != "" {
				byID[detail.ID] = detail
			}
		}
		for index := range top {
			if detail, ok := byID[top[index].ID]; ok {
				top[index].Title = detail.Title
				top[index].PubDate = detail.PubDate
			}
		}
	}
	filtered := top[:0]
	for _, story := range top {
		if story.Title != "" {
			filtered = append(filtered, story)
		}
	}
	top = filtered
	sortDigestStories(top)
	top, duplicateIDs := dedupeStoriesByTitle(top)
	if len(top) > maxDigestStories {
		top = top[:maxDigestStories]
	}
	for _, id := range duplicateIDs {
		history[id] = digestAt.UTC()
	}

	if len(top) == 0 {
		if ctx.Err() != nil {
			return
		}
		if detailErr != nil || p.lastTopFetchFailed.Load() {
			// Keep the counted stories (or the empty due state) so the next
			// fetch retry or startup can show the digest instead of losing the
			// day's list to a transient offline fetch.
			return
		}
		slog.Info("Hacker News: no stories collected for digest")
		p.completeDigest(digestAt, nil, history)
		return
	}

	if ctx.Err() != nil {
		return
	}
	stories := append([]Story(nil), top...)
	onOpen := func() {
		if err := p.showDigest(ctx, stories, digestAt); err != nil {
			slog.Warn("Hacker News: failed to open digest", "error", err)
		}
	}
	if p.startDigestNotification != nil {
		if err := p.startDigestNotification(ctx, onOpen); err != nil {
			if ctx.Err() != nil {
				return
			}
			slog.Warn("Hacker News: digest notification failed", "error", err)
		}
	}
	if ctx.Err() != nil {
		return
	}
	p.completeDigest(digestAt, stories, history)
}

func (p *Plugin) showDigest(ctx context.Context, stories []Story, digestAt time.Time) error {
	if err := ctx.Err(); err != nil {
		return err
	}
	path := p.digestPath
	if path == "" {
		path = config.AppCachePath(filepath.Join("hackernews", digestHTMLFilename))
	}
	if err := writeDigestHTML(path, stories, digestAt); err != nil {
		return err
	}
	if p.openDigestFile != nil {
		return p.openDigestFile(path)
	}
	return omnitray.OpenPath(path)
}

func (p *Plugin) digestHistoryPath() string {
	if p.historyPath != "" {
		return p.historyPath
	}
	if p.statePath != "" {
		return filepath.Join(filepath.Dir(p.statePath), digestHistoryFilename)
	}
	return config.AppCachePath(filepath.Join("hackernews", digestHistoryFilename))
}

func (p *Plugin) completeDigest(digestAt time.Time, stories []Story, history map[int]time.Time) {
	completedAt := p.now().UTC()
	historyCutoff := digestAt.UTC().Add(-digestHistoryWindow)
	nextHistory := make(map[int]time.Time, len(history)+len(stories))
	for id, at := range history {
		if id <= 0 || at.IsZero() || at.UTC().Before(historyCutoff) {
			continue
		}
		nextHistory[id] = at.UTC()
	}
	for _, story := range stories {
		if story.ID > 0 {
			nextHistory[story.ID] = digestAt.UTC()
		}
	}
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
	p.state.DigestHistory = nextHistory
	p.mu.Unlock()
	p.persistState()
	historyPath := p.digestHistoryPath()
	if err := writeDigestHistory(historyPath, nextHistory); err != nil {
		slog.Warn("Hacker News: failed to save digest history", "path", historyPath, "error", err)
	}
	if p.releaseMemory != nil {
		p.releaseMemory()
	}
}

func topStories(stories map[int]Story, cutoff time.Time, limit int) []Story {
	ordered := make([]Story, 0, len(stories))
	for _, story := range stories {
		if story.Count <= 0 || (!story.SeenAt.IsZero() && story.SeenAt.Before(cutoff)) {
			continue
		}
		ordered = append(ordered, story)
	}
	sortDigestStories(ordered)
	if limit > 0 && len(ordered) > limit {
		ordered = ordered[:limit]
	}
	return ordered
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
