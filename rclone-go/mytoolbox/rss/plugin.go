// OmniTray plugin aggregating configured RSS/Atom feeds for widget and tray.

package rss

import (
	"context"
	"log/slog"
	"net/http"
	"path/filepath"
	"strings"
	"sync"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

const (
	pluginID      = "rss"
	actionSeeFeed = "see_feed"
	widgetKeyNews = "rss_news"
	feedTextName  = "feed.txt"
)

// Plugin polls configured RSS/Atom sources and keeps only the latest 60 news
// items in memory for the tray dialog and widget.
type Plugin struct {
	pluginapi.BasePlugin

	cfg         *config.AppConfig
	client      *Client
	fetchSource func(context.Context, config.RSSSource) ([]News, error)
	showFeed    func(context.Context, []News) error
	dialogPath  string

	mu       sync.RWMutex
	bySource map[string][]News
	items    []News
}

func NewPlugin(cfg *config.AppConfig) *Plugin {
	p := &Plugin{
		cfg:        cfg,
		client:     NewClient(&http.Client{Timeout: 30 * time.Second}),
		dialogPath: config.AppCachePath(filepath.Join("rss", feedTextName)),
		bySource:   make(map[string][]News),
		items:      []News{},
	}
	p.showFeed = func(ctx context.Context, items []News) error {
		return showFeedKDialog(ctx, p.dialogPath, items)
	}
	return p
}

func (p *Plugin) ID() string { return pluginID }

func (p *Plugin) enabled() bool {
	return p.cfg == nil || p.cfg.RSS.Enabled
}

func (p *Plugin) sources() []config.RSSSource {
	if p.cfg == nil {
		return nil
	}
	return p.cfg.RSS.Sources
}

func (p *Plugin) active() bool {
	return p.enabled() && len(p.sources()) > 0
}

func (p *Plugin) MenuItems() []pluginapi.MenuItem {
	if !p.active() {
		return nil
	}
	return []pluginapi.MenuItem{
		pluginapi.NewAction("See RSS feed", true, pluginapi.PluginAction(actionSeeFeed)).WithKey("rss_see_feed"),
	}
}

func (p *Plugin) IconContribution() pluginapi.IconContribution { return pluginapi.IconNormal }

// WidgetData exposes the bounded newest-first news list below the remotes card.
func (p *Plugin) WidgetData() pluginapi.WidgetData {
	if !p.active() {
		return nil
	}
	p.mu.RLock()
	items := append([]News{}, p.items...)
	p.mu.RUnlock()
	for index := range items {
		items[index].Highlighted = containsConfiguredTerm(items[index].Title, p.cfg.RSS.HighlightWords)
	}
	if items == nil {
		items = []News{}
	}
	return pluginapi.WidgetData{widgetKeyNews: items}
}

func (p *Plugin) HandleAction(ctx context.Context, action string, payload string) {
	_ = payload
	if action != actionSeeFeed {
		return
	}
	items := p.snapshot()
	if ctx == nil {
		ctx = context.Background()
	}
	if p.showFeed != nil {
		if err := p.showFeed(ctx, items); err != nil {
			slog.Warn("RSS: failed to open feed dialog", "error", err)
		}
	}
}

func (p *Plugin) snapshot() []News {
	p.mu.RLock()
	defer p.mu.RUnlock()
	return append([]News{}, p.items...)
}

func (p *Plugin) fetch(ctx context.Context, source config.RSSSource) ([]News, error) {
	if p.fetchSource != nil {
		return p.fetchSource(ctx, source)
	}
	return p.client.Fetch(ctx, source)
}

func (p *Plugin) fetchOnce(ctx context.Context) {
	sources := p.sources()
	active := make(map[string]struct{}, len(sources))
	for _, source := range sources {
		active[source.URL] = struct{}{}
		items, err := p.fetch(ctx, source)
		if err != nil {
			if ctx.Err() == nil {
				slog.Warn("RSS: feed fetch failed", "source", source.URL, "error", err)
			}
			continue
		}
		items = excludeMatchingTitles(items, p.cfg.RSS.ExcludeWords)
		// Keep each successful source bounded too, not just the merged list.
		sortNews(items)
		if len(items) > maxNewsItems {
			items = items[:maxNewsItems]
		}
		p.mu.Lock()
		p.bySource[source.URL] = items
		p.mu.Unlock()
	}

	p.mu.Lock()
	for key := range p.bySource {
		if _, ok := active[key]; !ok {
			delete(p.bySource, key)
		}
	}
	combined := combineNews(p.bySource, maxNewsItems)
	// Keep only the globally retained 60 items across the per-source cache so
	// the plugin never holds more than 60 news entries in memory.
	keep := make(map[string]struct{}, len(combined))
	for _, item := range combined {
		keep[newsKey(item)] = struct{}{}
	}
	keptKeys := make(map[string]struct{}, len(keep))
	for url, sourceItems := range p.bySource {
		kept := make([]News, 0, len(sourceItems))
		for _, item := range sourceItems {
			key := newsKey(item)
			if _, ok := keep[key]; !ok {
				continue
			}
			if _, duplicate := keptKeys[key]; duplicate {
				continue
			}
			keptKeys[key] = struct{}{}
			kept = append(kept, item)
		}
		if len(kept) == 0 {
			delete(p.bySource, url)
		} else {
			p.bySource[url] = kept
		}
	}
	p.items = combined
	p.mu.Unlock()
}

func excludeMatchingTitles(items []News, terms []string) []News {
	if len(terms) == 0 {
		return items
	}
	kept := items[:0]
	for _, item := range items {
		if !containsConfiguredTerm(item.Title, terms) {
			kept = append(kept, item)
		}
	}
	return kept
}

func containsConfiguredTerm(text string, terms []string) bool {
	text = strings.ToLower(text)
	for _, term := range terms {
		if term = strings.ToLower(strings.TrimSpace(term)); term != "" && strings.Contains(text, term) {
			return true
		}
	}
	return false
}

// combineNews flattens per-source lists, removes duplicate URLs across sources,
// sorts newest first, and caps the result at limit.
func combineNews(bySource map[string][]News, limit int) []News {
	seen := make(map[string]struct{})
	combined := make([]News, 0)
	for _, sourceItems := range bySource {
		for _, item := range sourceItems {
			if item.Title == "" || item.URL == "" {
				continue
			}
			key := newsKey(item)
			if _, duplicate := seen[key]; duplicate {
				continue
			}
			seen[key] = struct{}{}
			combined = append(combined, item)
		}
	}
	sortNews(combined)
	if limit > 0 && len(combined) > limit {
		combined = combined[:limit]
	}
	if combined == nil {
		return []News{}
	}
	return combined
}

func (p *Plugin) Run(ctx context.Context, update func()) {
	if !p.active() {
		<-ctx.Done()
		return
	}
	p.SetUpdateFunc(update)
	defer p.ClearUpdateFunc()

	p.fetchOnce(ctx)
	p.NotifyUpdate()

	ticker := time.NewTicker(p.cfg.RSS.EffectivePollingInterval())
	defer ticker.Stop()
	for {
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
			p.fetchOnce(ctx)
			p.NotifyUpdate()
		}
	}
}

func (p *Plugin) ShutdownTimeout() time.Duration { return 5 * time.Second }
