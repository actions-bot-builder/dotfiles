// Desktop notification sender and action registry.

package omnitray

import (
	"context"
	"fmt"
	"log/slog"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync"
	"time"

	"github.com/esiqveland/notify"
	"github.com/godbus/dbus/v5"
)

const notificationActionView = "view"

// filteredLogger pipes the notify library's Printf logs into slog, dropping
// high-frequency D-Bus housekeeping signals that are not actionable.
type filteredLogger struct{}

func (filteredLogger) Printf(format string, v ...any) {
	if !slog.Default().Enabled(context.Background(), traceLevel) {
		return
	}
	msg := fmt.Sprintf(format, v...)
	if strings.Contains(msg, dbusMemberNameOwnerChg) {
		return
	}
	logTrace("notify trace", "message", msg)
}

var (
	globalNotifier     notify.Notifier
	globalNotifierOnce sync.Once
	actionRegistry     = newNotificationActionRegistry()

	defaultAppNameMu sync.RWMutex
	defaultAppName   string
)

func SetDefaultNotificationAppName(name string) {
	defaultAppNameMu.Lock()
	defaultAppName = name
	defaultAppNameMu.Unlock()
}

func resolveDefaultAppName() string {
	defaultAppNameMu.RLock()
	name := defaultAppName
	defaultAppNameMu.RUnlock()
	if name != "" {
		return name
	}
	return filepath.Base(os.Args[0])
}

// NotificationAction describes a clickable button on a desktop notification.
type NotificationAction struct {
	Key     string
	Label   string
	OnClick func()
}

type actionEntry struct {
	URL       string
	Callbacks map[string]func()
}

type notificationActionRegistry struct {
	mu      sync.Mutex
	entries map[uint32]actionEntry
}

func newNotificationActionRegistry() *notificationActionRegistry {
	return &notificationActionRegistry{entries: make(map[uint32]actionEntry)}
}

func (r *notificationActionRegistry) Put(id uint32, url string, ttl time.Duration) {
	r.mu.Lock()
	r.entries[id] = actionEntry{URL: url}
	r.mu.Unlock()

	time.AfterFunc(ttl, func() {
		r.Delete(id)
	})
}

func (r *notificationActionRegistry) PutActions(id uint32, actions []NotificationAction, ttl time.Duration) {
	callbacks := make(map[string]func(), len(actions))
	for _, action := range actions {
		if action.Key != "" && action.OnClick != nil {
			callbacks[action.Key] = action.OnClick
		}
	}
	if len(callbacks) == 0 {
		return
	}
	r.mu.Lock()
	r.entries[id] = actionEntry{Callbacks: callbacks}
	r.mu.Unlock()

	time.AfterFunc(ttl, func() {
		r.Delete(id)
	})
}

func (r *notificationActionRegistry) Callback(id uint32, actionKey string) (func(), bool) {
	r.mu.Lock()
	defer r.mu.Unlock()
	entry, ok := r.entries[id]
	if !ok || entry.Callbacks == nil {
		return nil, false
	}
	cb, ok := entry.Callbacks[actionKey]
	return cb, ok && cb != nil
}

func (r *notificationActionRegistry) Take(id uint32) (actionEntry, bool) {
	r.mu.Lock()
	defer r.mu.Unlock()
	entry, ok := r.entries[id]
	if ok {
		delete(r.entries, id)
	}
	return entry, ok
}

func (r *notificationActionRegistry) Delete(id uint32) {
	r.mu.Lock()
	delete(r.entries, id)
	r.mu.Unlock()
}

func getGlobalNotifier() notify.Notifier {
	globalNotifierOnce.Do(func() {
		conn, err := dbus.SessionBus()
		if err != nil {
			slog.Error("Failed to connect to D-Bus for notification", "error", err)
			return
		}

		globalNotifier, err = notify.New(conn,
			notify.WithLogger(filteredLogger{}),
			notify.WithOnAction(func(action *notify.ActionInvokedSignal) {
				if cb, ok := actionRegistry.Callback(action.ID, action.ActionKey); ok {
					go cb()
					return
				}
				if action.ActionKey != notificationActionView {
					return
				}
				entry, ok := actionRegistry.Take(action.ID)
				if !ok || entry.URL == "" {
					return
				}
				cmd := exec.CommandContext(context.Background(), "xdg-open", entry.URL)
				if err := cmd.Start(); err != nil {
					slog.Warn("Failed to open notification action URL", "url", entry.URL, "error", err)
				} else {
					_ = releaseStartedProcess(cmd)
				}
			}),
		)
		if err != nil {
			slog.Error("Failed to create notifier", "error", err)
			return
		}
	})
	return globalNotifier
}

func SendNotification(title, body string) {
	NewNotificationSender(resolveDefaultAppName()).Send(title, body)
}

func SendNotificationCustom(title, body string, urgency byte, timeout time.Duration) {
	NewNotificationSender(resolveDefaultAppName()).SendCustom(title, body, urgency, timeout)
}

func SendNotificationWithIcon(title, body, iconPath string, url *string) {
	NewNotificationSender(resolveDefaultAppName()).SendWithIcon(title, body, iconPath, url)
}

func SendNotificationWithActions(title, body, iconPath string, urgency byte, timeout time.Duration, actions []NotificationAction) {
	NewNotificationSender(resolveDefaultAppName()).SendWithActions(title, body, iconPath, urgency, timeout, actions)
}

// NotificationSender sends desktop notifications under a custom app name.
type NotificationSender struct {
	appName string
}

func NewNotificationSender(appName string) *NotificationSender {
	return &NotificationSender{appName: appName}
}

func (ns *NotificationSender) Send(title, body string) {
	ns.SendWithIcon(title, body, "", nil)
}

func (ns *NotificationSender) SendCustom(title, body string, urgency byte, timeout time.Duration) {
	notifier := getGlobalNotifier()
	if notifier == nil {
		return
	}

	n := notify.Notification{
		AppName: ns.appName,
		Summary: title,
		Body:    body,
		Hints: map[string]dbus.Variant{
			"desktop-entry": dbus.MakeVariant(ns.appName),
			"urgency":       dbus.MakeVariant(urgency),
		},
		ExpireTimeout: timeout,
	}

	_, err := notifier.SendNotification(n)
	if err != nil {
		slog.Warn("Failed to show notification", "error", err)
	}
}

func (ns *NotificationSender) SendWithIcon(title, body, iconPath string, url *string) {
	notifier := getGlobalNotifier()
	if notifier == nil {
		return
	}

	n := notify.Notification{
		AppName: ns.appName,
		Summary: title,
		Body:    body,
		Hints: map[string]dbus.Variant{
			"desktop-entry": dbus.MakeVariant(ns.appName),
			"urgency":       dbus.MakeVariant(byte(1)), // Normal
		},
	}

	if iconPath != "" {
		n.AppIcon = iconPath
	}

	if url != nil && *url != "" {
		n.Actions = []notify.Action{
			{Key: notificationActionView, Label: "View"},
		}
	}

	id, err := notifier.SendNotification(n)
	if err != nil {
		slog.Warn("Failed to show notification", "error", err)
		return
	}

	if url != nil && *url != "" {
		actionRegistry.Put(id, *url, 10*time.Hour)
	}
}

// SendWithActions displays a notification with custom clickable button callbacks.
func (ns *NotificationSender) SendWithActions(title, body, iconPath string, urgency byte, timeout time.Duration, actions []NotificationAction) {
	notifier := getGlobalNotifier()
	if notifier == nil {
		return
	}

	notifyActions := make([]notify.Action, 0, len(actions))
	for _, action := range actions {
		if action.Key == "" || action.Label == "" {
			continue
		}
		notifyActions = append(notifyActions, notify.Action{
			Key:   action.Key,
			Label: action.Label,
		})
	}

	n := notify.Notification{
		AppName: ns.appName,
		Summary: title,
		Body:    body,
		AppIcon: iconPath,
		Actions: notifyActions,
		Hints: map[string]dbus.Variant{
			"desktop-entry": dbus.MakeVariant(ns.appName),
			"urgency":       dbus.MakeVariant(urgency),
		},
		ExpireTimeout: timeout,
	}

	id, err := notifier.SendNotification(n)
	if err != nil {
		slog.Warn("Failed to show notification", "error", err)
		return
	}

	actionRegistry.PutActions(id, actions, 10*time.Hour)
}
