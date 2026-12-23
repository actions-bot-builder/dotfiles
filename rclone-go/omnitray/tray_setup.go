// SNI tray setup and icon controller implementation.

package omnitray

import (
	"context"
	"fmt"
	"log/slog"

	"github.com/godbus/dbus/v5"
	"github.com/godbus/dbus/v5/introspect"
	"github.com/godbus/dbus/v5/prop"
	"github.com/knightpp/sni/generated/d_bus_menu"
	"github.com/knightpp/sni/generated/status_notifier_item"
	"github.com/knightpp/sni/generated/status_notifier_watcher"
	"github.com/knightpp/sni/pkg/sni"
	"github.com/knightpp/sni/pkg/tray"
)

const (
	sniStatusActive        = sni.Status("Active")
	sniPropIconName        = "IconName"
	sniPropStatus          = "Status"
	sniPropMenu            = "Menu"
	sniWatcherService      = "org.kde.StatusNotifierWatcher"
	dbusInterface          = "org.freedesktop.DBus"
	dbusMemberNameOwnerChg = "NameOwnerChanged"
	dbusNameOwnerChgSignal = dbusInterface + "." + dbusMemberNameOwnerChg
)

// setupTray performs the same D-Bus setup as knightpp/sni's tray.Tray.Setup,
// but replaces its re-registration listener, which is fundamentally broken
// upstream: it matches every DBus.NameOwnerChanged signal on the session bus
// on an unbuffered channel and exits on the first name it does not care
// about, without ever calling conn.RemoveSignal. Every later NameOwnerChanged
// then spawns a godbus deferredDeliver goroutine that blocks on the dead
// channel forever.
//
// It also exports the SNI properties from sniProps instead of the Tray's
// unexported map, returning the property server so icon and status updates
// written through sniTrayIconController are what the panel reads.
func setupTray(ctx context.Context, conn *dbus.Conn, menuSrv d_bus_menu.Dbusmenuer, sniProps map[string]*prop.Prop, _, service string) (*prop.Properties, error) {
	reply, err := conn.RequestName(service,
		dbus.NameFlagReplaceExisting|dbus.NameFlagAllowReplacement)
	if err != nil {
		return nil, fmt.Errorf("request tray name %q: %w", service, err)
	}
	if reply != dbus.RequestNameReplyPrimaryOwner {
		return nil, fmt.Errorf("tray name %q already taken", service)
	}

	sniSrv := sni.NewSniServer()
	if err := status_notifier_item.ExportStatusNotifierItem(conn, tray.SNI_PATH, sniSrv); err != nil {
		return nil, fmt.Errorf("export status notifier item: %w", err)
	}
	if err := d_bus_menu.ExportDbusmenu(conn, tray.MENU_PATH, menuSrv); err != nil {
		return nil, fmt.Errorf("export dbusmenu: %w", err)
	}

	// prop.Export copies sniProps into its own mutex-protected map, so all
	// later updates must go through the returned *prop.Properties.
	propServer, err := prop.Export(conn, tray.SNI_PATH, map[string]map[string]*prop.Prop{
		tray.SNI_INTERFACE_NAME: sniProps,
	})
	if err != nil {
		return nil, fmt.Errorf("export SNI properties: %w", err)
	}
	if _, err := prop.Export(conn, tray.MENU_PATH, map[string]map[string]*prop.Prop{
		tray.DBUSMENU_INTERFACE_NAME: defaultMenuRules(),
	}); err != nil {
		return nil, fmt.Errorf("export dbusmenu properties: %w", err)
	}

	sniNode := introspect.Node{
		Name: tray.SNI_PATH,
		Interfaces: []introspect.Interface{
			introspect.IntrospectData,
			prop.IntrospectData,
			status_notifier_item.IntrospectDataStatusNotifierItem,
		},
	}
	if err := conn.Export(introspect.NewIntrospectable(&sniNode), tray.SNI_PATH,
		"org.freedesktop.DBus.Introspectable"); err != nil {
		return nil, fmt.Errorf("export SNI introspection: %w", err)
	}

	menuNode := introspect.Node{
		Name: tray.MENU_PATH,
		Interfaces: []introspect.Interface{
			introspect.IntrospectData,
			prop.IntrospectData,
			d_bus_menu.IntrospectDataDbusmenu,
		},
	}
	if err := conn.Export(introspect.NewIntrospectable(&menuNode), tray.MENU_PATH,
		"org.freedesktop.DBus.Introspectable"); err != nil {
		return nil, fmt.Errorf("export menu introspection: %w", err)
	}

	if err := registerWithWatcher(conn, service); err != nil {
		return nil, fmt.Errorf("register tray with StatusNotifierWatcher: %w", err)
	}

	go watchWatcherRestart(ctx, conn, service)
	return propServer, nil
}

// sniTrayIconController writes through the mutex-protected property server and
// emits NewIcon/NewStatus so the panel re-reads and re-renders the icon.
type sniTrayIconController struct {
	conn       *dbus.Conn
	propServer *prop.Properties
}

func (c *sniTrayIconController) SetIconName(name string) {
	// SetMust is used because SNI properties are exported read-only: Set would
	// reject the update with ErrReadOnly. The value's type matches the initial
	// one, so Store cannot fail here.
	c.propServer.SetMust(tray.SNI_INTERFACE_NAME, sniPropIconName, name)
}

func (c *sniTrayIconController) SetStatus(status sni.Status) {
	c.propServer.SetMust(tray.SNI_INTERFACE_NAME, sniPropStatus, status)
}

func (c *sniTrayIconController) SignalNewIcon() error {
	return status_notifier_item.Emit(c.conn, &status_notifier_item.StatusNotifierItem_NewIconSignal{
		Path: tray.SNI_PATH,
		Body: &status_notifier_item.StatusNotifierItem_NewIconSignalBody{},
	})
}

func (c *sniTrayIconController) SignalNewStatus() error {
	status := sniStatusActive
	if v, err := c.propServer.Get(tray.SNI_INTERFACE_NAME, sniPropStatus); err == nil {
		if s, ok := v.Value().(sni.Status); ok {
			status = s
		}
	}
	return status_notifier_item.Emit(c.conn, &status_notifier_item.StatusNotifierItem_NewStatusSignal{
		Path: tray.SNI_PATH,
		Body: &status_notifier_item.StatusNotifierItem_NewStatusSignalBody{Status: string(status)},
	})
}

// watchWatcherRestart re-registers the tray whenever a StatusNotifierWatcher
// (re-)appears on the bus, e.g. after a panel restart. The match rule is
// filtered to arg0 so only watcher name changes reach the channel, and the
// channel is drained until ctx is done, then unregistered — preventing the
// unbounded deferredDeliver goroutine growth tray.Tray.Setup causes.
func watchWatcherRestart(ctx context.Context, conn *dbus.Conn, service string) {
	opts := []dbus.MatchOption{
		dbus.WithMatchInterface(dbusInterface),
		dbus.WithMatchMember(dbusMemberNameOwnerChg),
		dbus.WithMatchSender(dbusInterface),
		dbus.WithMatchObjectPath("/org/freedesktop/DBus"),
		dbus.WithMatchArg(0, sniWatcherService),
	}
	// godbus delivers DBus signals from a dedicated sender-side connection; it
	// strips the sender option from the rule it installs and from the exact
	// match it expects on removal, so removal must pass the same options.
	if err := conn.AddMatchSignal(opts...); err != nil {
		slog.Error("Failed to add watcher match rule, tray will not re-register on panel restart", "error", err)
		return
	}
	defer func() {
		if err := conn.RemoveMatchSignal(opts...); err != nil {
			slog.Warn("Failed to remove watcher match rule", "error", err)
		}
	}()

	sigChan := make(chan *dbus.Signal, 16)
	conn.Signal(sigChan)
	defer conn.RemoveSignal(sigChan)

	for {
		select {
		case <-ctx.Done():
			return
		case sig, ok := <-sigChan:
			if !ok {
				return
			}
			if !isWatcherNameChange(sig) {
				continue
			}
			newOwner, ok := sig.Body[2].(string)
			if !ok || newOwner == "" {
				continue
			}
			if err := registerWithWatcher(conn, service); err != nil {
				slog.Warn("Failed to re-register tray with StatusNotifierWatcher", "error", err)
				continue
			}
			slog.Info("Re-registered tray with StatusNotifierWatcher")
		}
	}
}

func isWatcherNameChange(sig *dbus.Signal) bool {
	return sig != nil &&
		sig.Name == dbusNameOwnerChgSignal &&
		len(sig.Body) >= 3 &&
		sig.Body[0] == sniWatcherService
}

func registerWithWatcher(conn *dbus.Conn, service string) error {
	obj := conn.Object(status_notifier_watcher.InterfaceStatusNotifierWatcher,
		"/StatusNotifierWatcher")
	watcher := status_notifier_watcher.NewStatusNotifierWatcher(obj)
	return watcher.RegisterStatusNotifierItem(context.Background(), service)
}

// defaultSNIRules mirrors knightpp/sni's unexported tray defaults, with the
// initial icon and status provided by the caller so the panel renders a real
// icon at registration time.
func defaultSNIRules(id, icon string, status sni.Status) map[string]*prop.Prop {
	return map[string]*prop.Prop{
		"Category":            {Value: sni.CategoryApplicationStatus},
		"Id":                  {Value: id},
		"Title":               {Value: id},
		sniPropStatus:         {Value: status},
		"WindowId":            {Value: int32(0)},
		sniPropIconName:       {Value: icon},
		"IconPixmap":          {Value: []tray.Pixmap{}},
		"OverlayIconName":     {Value: ""},
		"OverlayIconPixmap":   {Value: []tray.Pixmap{}},
		"AttentionIconName":   {Value: ""},
		"AttentionIconPixmap": {Value: []tray.Pixmap{}},
		"AttentionMovieName":  {Value: ""},
		"ToolTip":             {Value: tray.ToolTip{}},
		"ItemIsMenu":          {Value: false},
		sniPropMenu:           {Value: dbus.ObjectPath(tray.MENU_PATH)},
		"IconThemePath":       {Value: ""},
	}
}

func defaultMenuRules() map[string]*prop.Prop {
	return map[string]*prop.Prop{
		"Version":       {Value: uint32(3)},
		"TextDirection": {Value: "ltr"},
		"Status":        {Value: "normal"},
		"IconThemePath": {Value: []string{}},
	}
}
