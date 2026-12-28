package twitch

import (
	"context"
	"os"
	"slices"
	"testing"
	"time"

	"github.com/actions-bot-builder/dotfiles/rclone-go/mytoolbox/config"
	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
)

// enabledCfg returns an AppConfig with Twitch enabled.
func enabledCfg() *config.AppConfig {
	return &config.AppConfig{
		TwitchNotifier: config.TwitchNotifierConfig{Enabled: true},
	}
}

// menuRoot returns the single root submenu from MenuItems or fails the test.
func menuRoot(t *testing.T, items []pluginapi.MenuItem) pluginapi.MenuItem {
	t.Helper()
	if len(items) != 1 {
		t.Fatalf("expected 1 root menu item, got %d", len(items))
	}
	if items[0].Type != pluginapi.MenuItemSubMenu {
		t.Fatalf("expected root item to be a submenu, got %v", items[0].Type)
	}
	return items[0]
}

// streamURLs returns the URLs of the OpenURL children, i.e. the live stream
// entries the menu exposes.
func streamURLs(parent pluginapi.MenuItem) []string {
	var urls []string
	for _, child := range parent.Children {
		if child != nil && child.Type == pluginapi.MenuItemAction && child.Action.Type == pluginapi.ActionOpenURL {
			urls = append(urls, child.Action.Value)
		}
	}
	return urls
}

func TestTwitchPluginMenuItemsHiddenWhenConfigDisabled(t *testing.T) {
	cfg := &config.AppConfig{
		TwitchNotifier: config.TwitchNotifierConfig{Enabled: false},
	}
	p := NewTwitchPlugin(cfg)
	if items := p.MenuItems(); items != nil {
		t.Errorf("expected nil MenuItems when Twitch is config-disabled, got %v", items)
	}
}

func TestTwitchPluginRunPropagatesStateUpdateAndNotifies(t *testing.T) {
	// Use NewTestNotifier to avoid all real network calls and OAuth setup.
	// cfg must be set to prevent a nil dereference in notifier.Run().
	notifier := NewTestNotifier(nil)
	notifier.cfg = enabledCfg()
	// Ensure the test marker file is absent so notifier.Enabled()=false →
	// notifier.Run() emits "Disabled" without calling CheckStreams().
	os.Remove(notifier.markerFile)

	p := NewTwitchPlugin(enabledCfg())
	p.notifier = notifier // replace with test notifier

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	updateCh := make(chan struct{}, 8)
	go p.Run(ctx, func() {
		select {
		case updateCh <- struct{}{}:
		default:
		}
	})

	// Drain all initial pings from notifier.Run() (at most one "Disabled").
	drainDeadline := time.After(300 * time.Millisecond)
draining:
	for {
		select {
		case <-updateCh:
		case <-drainDeadline:
			break draining
		}
	}

	// Create the marker file so notifier.Enabled()=true when we inject the
	// status update.  This ensures p.state.enabled=true after the ping and
	// MenuItems() renders the live streams rather than "Disabled".
	if err := os.WriteFile(notifier.markerFile, []byte{}, 0o644); err != nil {
		t.Fatalf("failed to create test marker file: %v", err)
	}
	defer os.Remove(notifier.markerFile)

	// Simulate streams going live: set liveStreams directly, then emit a
	// StatusCh ping as the notifier itself would after CheckStreams().
	now := time.Now()
	p.notifier.mu.Lock()
	p.notifier.state.liveStreams = map[string]Stream{
		"streamer1": {UserName: "Streamer1", Title: "Epic stream"},
	}
	p.notifier.mu.Unlock()
	p.notifier.emitStatus(notifierStatusOK, &now)

	select {
	case <-updateCh:
	case <-time.After(500 * time.Millisecond):
		t.Fatal("Run() did not call NotifyUpdate() after a notifier status change")
	}

	p.mu.RLock()
	gotStatus := p.state.status
	gotLen := len(p.state.streams)
	p.mu.RUnlock()

	if gotStatus != notifierStatusOK {
		t.Errorf("expected status %q after update, got %q", notifierStatusOK, gotStatus)
	}
	if gotLen != 1 {
		t.Errorf("expected 1 stream after update, got %d", gotLen)
	}

	root := menuRoot(t, p.MenuItems())
	if urls := streamURLs(root); !slices.Equal(urls, []string{"https://www.twitch.tv/streamer1"}) {
		t.Errorf("MenuItems() must expose the live stream after Run() state update, got %v", urls)
	}
}

func TestWidgetDataExportsSortedLiveStreamsWithAvatars(t *testing.T) {
	p := NewTwitchPlugin(enabledCfg())
	p.state.streams = map[string]Stream{
		"second": {UserLogin: "second", UserName: "Second", Title: "Later", Category: "GTA VI", AvatarURL: "https://cdn/second.png"},
		"first":  {UserLogin: "first", UserName: "First", Title: "Sooner", Category: "Just Chatting", AvatarURL: "https://cdn/first.png"},
	}

	data := p.WidgetData()
	streams, ok := data[widgetKeyStreams].([]map[string]string)
	if !ok {
		t.Fatalf("expected []map[string]string under %q, got %T", widgetKeyStreams, data[widgetKeyStreams])
	}
	if len(streams) != 2 {
		t.Fatalf("expected 2 live streams, got %d", len(streams))
	}
	if streams[0]["login"] != "first" || streams[1]["login"] != "second" {
		t.Errorf("expected streams sorted by login, got %v", streams)
	}
	if streams[0]["title"] != "Sooner" ||
		streams[0]["category"] != "Just Chatting" ||
		streams[0]["avatar_url"] != "https://cdn/first.png" {
		t.Errorf("expected the title, category and avatar URL to be exported, got %v", streams[0])
	}
}

func TestWidgetDataIsAnEmptyArrayWhenNobodyIsLive(t *testing.T) {
	data := NewTwitchPlugin(enabledCfg()).WidgetData()
	streams, ok := data[widgetKeyStreams].([]map[string]string)
	if !ok || streams == nil || len(streams) != 0 {
		t.Fatalf("expected an empty non-nil slice, got %T %v", data[widgetKeyStreams], data[widgetKeyStreams])
	}
}

func TestWidgetDataHiddenWhenTwitchDisabled(t *testing.T) {
	p := NewTwitchPlugin(&config.AppConfig{})
	if data := p.WidgetData(); data != nil {
		t.Fatalf("expected nil widget data when Twitch is disabled, got %v", data)
	}
}

func TestTwitchPluginRunWiresLiveAndPastStreamNotificationURLs(t *testing.T) {
	notifier := NewTestNotifier(nil)
	notifier.cfg = enabledCfg()
	os.Remove(notifier.markerFile)

	p := NewTwitchPlugin(enabledCfg())
	p.notifier = notifier

	type captured struct {
		title string
		body  string
		url   string
	}
	var got []captured
	p.notifyFunc = func(title, body, _ string, url *string) {
		u := ""
		if url != nil {
			u = *url
		}
		got = append(got, captured{title: title, body: body, url: u})
	}

	ctx, cancel := context.WithCancel(context.Background())
	done := make(chan struct{})
	go func() {
		defer close(done)
		p.Run(ctx, func() {})
	}()

	deadline := time.Now().Add(time.Second)
	for p.notifier.OnPastNotification == nil {
		if time.Now().After(deadline) {
			cancel()
			<-done
			t.Fatal("timed out waiting for Run to wire notification callbacks")
		}
		time.Sleep(5 * time.Millisecond)
	}

	p.notifier.OnNotification("streamer1 is now live!", "Live title", "", "streamer1", "")
	p.notifier.OnPastNotification("streamer1 streamed earlier", "VOD title", "", "streamer1", "https://www.twitch.tv/videos/999", "")

	cancel()
	<-done

	if len(got) != 2 {
		t.Fatalf("got %d notifications, want 2: %+v", len(got), got)
	}
	if got[0].url != "https://www.twitch.tv/streamer1" || got[0].body != "Live title" {
		t.Errorf("live notification = %+v", got[0])
	}
	if got[1].url != "https://www.twitch.tv/videos/999" || got[1].body != "VOD title" {
		t.Errorf("past notification = %+v", got[1])
	}
}
