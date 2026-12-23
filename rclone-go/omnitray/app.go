// OmniTray application builder, tray icon controller and action dispatch.

package omnitray

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"log/slog"
	"os"
	"os/signal"
	"sync"
	"syscall"
	"time"

	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
	"github.com/godbus/dbus/v5"
	"github.com/knightpp/sni/pkg/sni"
	"github.com/knightpp/sni/pkg/tray"
	"github.com/samber/lo"
)

// IconTheme maps IconContribution severity levels to freedesktop icon names.
type IconTheme struct {
	Normal  string
	Paused  string
	Warning string
	Error   string
}

type trayIconController interface {
	SetIconName(string)
	SetStatus(sni.Status)
	SignalNewIcon() error
	SignalNewStatus() error
}

func DefaultIconTheme() IconTheme {
	return IconTheme{
		Normal:  "cloudstatus",
		Paused:  "media-playback-pause",
		Warning: "dialog-warning",
		Error:   "dialog-error",
	}
}

// AppBuilder constructs and runs the OmniTray app: chain With* methods,
// then call [AppBuilder.Run] to start the event loop.
type AppBuilder struct {
	title                 string
	plugins               []pluginapi.TrayPlugin
	utilityItems          []pluginapi.MenuItem
	widgetStatusPath      string
	lastWidgetStatus      []byte
	trayUpdateThrottle    time.Duration
	widgetRefreshInterval time.Duration
	onUtilityAction       func(string, string)
	iconTheme             IconTheme
	terminalEmulator      string
}

func NewAppBuilder(title string) *AppBuilder {
	return &AppBuilder{
		title:                 title,
		trayUpdateThrottle:    5 * time.Second,
		widgetRefreshInterval: 30 * time.Second,
		iconTheme:             DefaultIconTheme(),
	}
}

func (b *AppBuilder) WithPlugin(plugin pluginapi.TrayPlugin) *AppBuilder {
	b.plugins = append(b.plugins, plugin)
	return b
}

func (b *AppBuilder) WithUtilityItems(items []pluginapi.MenuItem, handler func(string, string)) *AppBuilder {
	b.utilityItems = items
	b.onUtilityAction = handler
	return b
}

func (b *AppBuilder) WidgetStatusPath(path string) *AppBuilder {
	b.widgetStatusPath = path
	return b
}

// TrayUpdateThrottle sets the minimum time between tray menu updates.
func (b *AppBuilder) TrayUpdateThrottle(d time.Duration) *AppBuilder {
	b.trayUpdateThrottle = d
	return b
}

func (b *AppBuilder) WidgetRefreshInterval(d time.Duration) *AppBuilder {
	b.widgetRefreshInterval = d
	return b
}

func (b *AppBuilder) WithIconTheme(theme IconTheme) *AppBuilder {
	b.iconTheme = theme
	return b
}

func (b *AppBuilder) WithTerminalEmulator(cmd string) *AppBuilder {
	b.terminalEmulator = cmd
	return b
}

func (b *AppBuilder) Run() {
	if b.terminalEmulator != "" {
		SetPreferredTerminal(b.terminalEmulator)
	}

	ctx, cancel := context.WithCancel(context.Background())
	defer cancel()

	actionCh := make(chan appAction, 64)
	updateCh := make(chan struct{}, 1)

	updateFn := func() { Signal(updateCh) }

	var wg sync.WaitGroup
	for _, p := range b.plugins {
		wg.Add(1)
		go func(plugin pluginapi.TrayPlugin) {
			defer wg.Done()
			plugin.Run(ctx, updateFn)
		}(p)
	}

	menuSrv := newMutableMenuServerWithIDSource(newMenuIDGenerator(), actionCh, b.plugins, b.utilityItems, b.title)

	lastIcon, lastStatus := b.iconState()
	sniProps := defaultSNIRules(b.title, lastIcon, lastStatus)

	// tray.Tray is not used: its Setup leaks one blocked godbus
	// deferredDeliver goroutine per unrelated name change on the session bus,
	// and its icon/status setters write to an unexported property map the
	// panel never reads. setupTray replicates it with a filtered, cleaned-up
	// listener and exports our own property map.
	conn, err := dbus.SessionBus()
	if err != nil {
		slog.Error("Failed to connect to session bus", "error", err)
		return
	}
	service := tray.NameBySpec(1)
	propServer, err := setupTray(ctx, conn, menuSrv, sniProps, b.title, service)
	if err != nil {
		slog.Error("Failed to setup tray", "error", err)
		return
	}

	iconController := &sniTrayIconController{conn: conn, propServer: propServer}
	setTrayIconState(iconController, lastIcon, lastStatus, false)

	slog.Info("Tray started", "title", b.title)

	if b.widgetStatusPath != "" {
		b.writeWidgetStatus()
	}

	sigCh := make(chan os.Signal, 1)
	// SIGHUP fires when the controlling terminal closes; treat it as a normal
	// quit so plugins can drain their work.
	signal.Notify(sigCh, syscall.SIGTERM, syscall.SIGINT, syscall.SIGHUP)
	defer signal.Stop(sigCh)
	go func() {
		if _, ok := RecvOrDone(ctx, sigCh); !ok {
			return
		}
		slog.Info("Signal received, shutting down")
		actionCh <- appAction{typ: actionQuit}
	}()

	var widgetTicker *time.Ticker
	var widgetTickerCh <-chan time.Time
	if b.widgetStatusPath != "" && b.widgetRefreshInterval > 0 {
		widgetTicker = time.NewTicker(b.widgetRefreshInterval)
		widgetTickerCh = widgetTicker.C
		defer widgetTicker.Stop()
	}

	// FIFO listener: external IPC triggers (e.g. from shell scripts).
	fifoTrigger := make(chan struct{}, 1)
	// /dev/shm (RAM) avoids ext4/NVMe overhead for the FIFO.
	fifoPath := "/tmp/omnitray.fifo"
	if info, err := os.Stat("/dev/shm"); err == nil && info.IsDir() {
		fifoPath = "/dev/shm/omnitray.fifo"
	}
	fifoL := NewFIFOListener(fifoPath, fifoTrigger)
	go fifoL.Run(ctx)

	var lastTrayUpdate time.Time
	var trayTimer *time.Timer
	var trayTimerCh <-chan time.Time

	stopTrayTimer := func() {
		if trayTimer == nil {
			return
		}
		StopTimer(trayTimer)
		trayTimer = nil
		trayTimerCh = nil
	}
	defer stopTrayTimer()

	// Plugins drain in-flight work after Quit (an rclone bisync can take
	// minutes), and the menu must keep answering while they do — otherwise a
	// `systemctl --user stop` looks hung and tray actions do nothing.
	shutdown := newShutdownDrain(pluginapi.ShutdownBudget(b.plugins))

	removeWidgetStatus := func() {
		if b.widgetStatusPath == "" {
			return
		}
		if removeErr := os.Remove(b.widgetStatusPath); removeErr != nil && !os.IsNotExist(removeErr) {
			slog.Warn("Failed to remove widget status file", "path", b.widgetStatusPath, "error", removeErr)
		}
	}

	refreshTray := func() {
		// Menu items are built from live plugin state; once shutdown began the
		// tree stays as-is instead of querying plugins that are tearing down.
		if shutdown.Begun() {
			return
		}
		menuSrv.swap(actionCh, b.plugins, b.utilityItems, b.title)
		if icon, status := b.iconState(); icon != lastIcon || status != lastStatus {
			lastIcon = icon
			lastStatus = status
			setTrayIconState(iconController, icon, status, true)
		}
		lastTrayUpdate = time.Now()
		stopTrayTimer()
	}

	requestTrayRefresh := func() {
		if b.trayUpdateThrottle <= 0 {
			refreshTray()
			return
		}

		elapsed := time.Since(lastTrayUpdate)
		if elapsed >= b.trayUpdateThrottle {
			refreshTray()
			return
		}
		if trayTimerCh != nil {
			return
		}

		delay := b.trayUpdateThrottle - elapsed
		trayTimer = time.NewTimer(delay)
		trayTimerCh = trayTimer.C
	}

	for {
		select {
		case <-shutdown.Done():
			slog.Info("All plugins stopped")
			removeWidgetStatus()
			return

		case <-shutdown.Deadline():
			slog.Warn("Shutdown timeout, force exiting", "timeout", shutdown.budget)
			removeWidgetStatus()
			return

		case <-updateCh:
			requestTrayRefresh()

		case <-fifoTrigger:
			requestTrayRefresh()

		case <-trayTimerCh:
			refreshTray()

		case <-widgetTickerCh:
			if !shutdown.Begun() {
				b.writeWidgetStatus()
			}

		case action := <-actionCh:
			switch action.typ {
			case actionQuit:
				if !shutdown.Begun() {
					shutdown.begin(cancel, &wg)
					slog.Info("Waiting for plugins to finish in-flight work before exiting",
						"timeout", shutdown.budget)
				}

			case actionPluginAction:
				if action.pluginID == utilityPluginID {
					if b.onUtilityAction != nil {
						b.onUtilityAction(action.action, action.payload)
					}
				} else {
					for _, p := range b.plugins {
						if p.ID() == action.pluginID {
							go p.HandleAction(ctx, action.action, action.payload)
							break
						}
					}
				}

			case actionOpenURL:
				if err := OpenURL(action.value); err != nil {
					slog.Warn("Failed to open URL", "value", action.value, "error", err)
				}
			case actionOpenPath:
				if err := OpenPath(action.value); err != nil {
					slog.Warn("Failed to open path", "value", action.value, "error", err)
				}
			case actionOpenInFileManager:
				OpenInFileManager(action.value)
			case actionRunInTerminal:
				if err := RunTerminal(action.value); err != nil {
					slog.Warn("Failed to run terminal action", "value", action.value, "error", err)
				}
			case actionRunCommand:
				if err := RunSystemCommand(ctx, action.value); err != nil {
					slog.Warn("Failed to run command action", "value", action.value, "error", err)
				}
			}

			requestTrayRefresh()
		}
	}
}

type actionType int

const (
	actionQuit actionType = iota
	actionPluginAction
	actionOpenURL
	actionOpenPath
	actionOpenInFileManager
	actionRunInTerminal
	actionRunCommand
)

type appAction struct {
	typ      actionType
	pluginID string
	action   string
	payload  string
	value    string
}

func (b *AppBuilder) iconState() (string, sni.Status) {
	combined := pluginapi.IconNormal
	for _, p := range b.plugins {
		combined |= p.IconContribution()
	}
	switch combined.HighestSeverity() {
	case pluginapi.IconError:
		return b.iconTheme.Error, sniStatusActive
	case pluginapi.IconWarning:
		return b.iconTheme.Warning, sniStatusActive
	case pluginapi.IconPaused:
		return b.iconTheme.Paused, sniStatusActive
	default:
		return b.iconTheme.Normal, sniStatusActive
	}
}

func setTrayIconState(controller trayIconController, icon string, status sni.Status, signal bool) {
	controller.SetIconName(icon)
	controller.SetStatus(status)
	if !signal {
		return
	}
	if err := controller.SignalNewIcon(); err != nil {
		slog.Warn("Failed to signal tray icon change", "error", err)
	}
	if err := controller.SignalNewStatus(); err != nil {
		slog.Warn("Failed to signal tray status change", "error", err)
	}
}

// touchWidgetStatus refreshes the freshness stamp of an already published status
// file without rewriting its bytes. It reports whether the file was there: a
// missing file falls through to a full publish.
func (b *AppBuilder) touchWidgetStatus() bool {
	now := time.Now()
	if err := os.Chtimes(b.widgetStatusPath, now, now); err != nil {
		if !errors.Is(err, os.ErrNotExist) {
			slog.Debug("Failed to refresh widget status timestamp", "path", b.widgetStatusPath, "error", err)
		}
		return false
	}
	return true
}

func (b *AppBuilder) writeWidgetStatus() {
	data := lo.Assign(lo.Map(b.plugins, func(p pluginapi.TrayPlugin, _ int) map[string]any { return p.WidgetData() })...)
	encoded, err := json.Marshal(data)
	if err != nil {
		slog.Warn("Failed to encode widget status", "path", b.widgetStatusPath, "error", err)
		return
	}
	// The publisher runs on a fixed interval for the whole session. An unchanged
	// payload does not need a rewrite, but the file still has to look alive: the
	// plasmoid adapter reads its modification time as "MyToolbox is running" and
	// reports the tray dead after a minute without a change.
	if bytes.Equal(encoded, b.lastWidgetStatus) {
		if b.touchWidgetStatus() {
			return
		}
	}
	if err := WriteJSONFile(b.widgetStatusPath, data, 0o644); err != nil {
		slog.Warn("Failed to atomically publish widget status", "path", b.widgetStatusPath, "error", err)
		return
	}
	b.lastWidgetStatus = encoded
}
