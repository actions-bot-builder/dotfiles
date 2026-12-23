// Public OmniTray tray plugin, menu, widget and notification API.

package pluginapi

import (
	"context"
	"strings"
	"time"
)

// DefaultShutdownTimeout is the framework wait when a plugin does not override ShutdownTimeout.
const DefaultShutdownTimeout = 30 * time.Second

// ShutdownBudget returns the framework wait: DefaultShutdownTimeout unless a
// plugin asks for longer.
func ShutdownBudget(plugins []TrayPlugin) time.Duration {
	maxTimeout := DefaultShutdownTimeout
	for _, p := range plugins {
		if t := p.ShutdownTimeout(); t > maxTimeout {
			maxTimeout = t
		}
	}
	return maxTimeout
}

// MenuAction is triggered when the user activates a menu item.
type MenuAction struct {
	Type    MenuActionType
	Value   string
	Action  string
	Payload string
}

type MenuActionType int

const (
	ActionPlugin MenuActionType = iota
	ActionOpenURL
	ActionOpenPath
	ActionOpenInFileManager
	ActionRunInTerminal
	ActionRunCommand
)

// PluginAction routes the click back to TrayPlugin.HandleAction.
// Use an action verb plus an optional payload. The id stays a plain string:
// plugins type their own ids for the dispatch switch, and a typed field here
// would force a conversion at every menu row.
func PluginAction(action string, payload ...string) MenuAction {
	pluginPayload := ""
	if len(payload) > 0 {
		pluginPayload = payload[0]
	}
	return MenuAction{Type: ActionPlugin, Action: action, Payload: pluginPayload}
}

func OpenURL(url string) MenuAction {
	return MenuAction{Type: ActionOpenURL, Value: url}
}

func OpenPath(path string) MenuAction {
	return MenuAction{Type: ActionOpenPath, Value: path}
}

func OpenInFileManager(path string) MenuAction {
	return MenuAction{Type: ActionOpenInFileManager, Value: path}
}

func RunInTerminal(cmd string) MenuAction {
	return MenuAction{Type: ActionRunInTerminal, Value: cmd}
}

func RunCommand(cmd string) MenuAction {
	return MenuAction{Type: ActionRunCommand, Value: cmd}
}

type MenuItemType int

const (
	MenuItemAction MenuItemType = iota
	MenuItemLabel
	MenuItemSubMenu
	MenuItemSeparator
)

type MenuItem struct {
	Type     MenuItemType
	Label    string
	Enabled  bool
	Action   MenuAction
	IconName string
	Children []*MenuItem
	Key      string
}

type WidgetData map[string]any

type MenuItemOption func(*MenuItem)

func (m *MenuItem) Apply(opts ...MenuItemOption) *MenuItem {
	for _, opt := range opts {
		if opt != nil {
			opt(m)
		}
	}
	return m
}

func NewAction(label string, enabled bool, action MenuAction, opts ...MenuItemOption) MenuItem {
	item := MenuItem{Type: MenuItemAction, Label: label, Enabled: enabled, Action: action}
	return *item.Apply(opts...)
}

func NewLabel(label string, opts ...MenuItemOption) MenuItem {
	item := MenuItem{Type: MenuItemLabel, Label: label}
	return *item.Apply(opts...)
}

func NewSubMenu(label string, children []MenuItem, opts ...MenuItemOption) MenuItem {
	item := MenuItem{Type: MenuItemSubMenu, Label: label, Children: MenuChildren(children...)}
	return *item.Apply(opts...)
}

func Separator(opts ...MenuItemOption) MenuItem {
	item := MenuItem{Type: MenuItemSeparator}
	return *item.Apply(opts...)
}

func MenuChildren(items ...MenuItem) []*MenuItem {
	if len(items) == 0 {
		return nil
	}

	children := make([]*MenuItem, len(items))
	for i := range items {
		children[i] = &items[i]
	}
	return children
}

func (m MenuItem) WithIcon(icon string) MenuItem {
	m.IconName = icon
	return m
}

// WithKey attaches a stable reconciliation key to the item so the tray
// framework can preserve its DBus ID even when the label changes dynamically.
func (m MenuItem) WithKey(key string) MenuItem {
	m.Key = key
	return m
}

func WithEnabled(enabled bool) MenuItemOption {
	return func(item *MenuItem) {
		item.Enabled = enabled
	}
}

func WithIcon(icon string) MenuItemOption {
	return func(item *MenuItem) {
		item.IconName = icon
	}
}

func WithKey(key string) MenuItemOption {
	return func(item *MenuItem) {
		item.Key = key
	}
}

// IconContribution is a bitmask of tray icon states (resolved as error > warning > paused > normal).
type IconContribution uint8

const (
	IconNormal IconContribution = 0
	IconPaused IconContribution = 1 << iota
	IconWarning
	IconError
)

func (c IconContribution) String() string {
	if c == IconNormal {
		return "Normal"
	}
	var parts []string
	if c.Has(IconPaused) {
		parts = append(parts, "Paused")
	}
	if c.Has(IconWarning) {
		parts = append(parts, "Warning")
	}
	if c.Has(IconError) {
		parts = append(parts, "Error")
	}
	return strings.Join(parts, "|")
}

func MergeIconContributions(contributions ...IconContribution) IconContribution {
	var combined IconContribution
	for _, contribution := range contributions {
		combined |= contribution
	}
	return combined
}

func (c IconContribution) Has(flag IconContribution) bool {
	return c&flag != 0
}

func (c IconContribution) HighestSeverity() IconContribution {
	switch {
	case c.Has(IconError):
		return IconError
	case c.Has(IconWarning):
		return IconWarning
	case c.Has(IconPaused):
		return IconPaused
	default:
		return IconNormal
	}
}

type TrayPlugin interface {
	ID() string
	MenuItems() []MenuItem
	IconContribution() IconContribution
	WidgetData() WidgetData
	HandleAction(ctx context.Context, action string, payload string)
	Run(ctx context.Context, update func())
	ShutdownTimeout() time.Duration
}
