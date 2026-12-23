package omnitray

import (
	"context"
	"fmt"
	"io"
	"log"
	"os"
	"path/filepath"
	"sync"
	"testing"
	"time"

	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
	"github.com/godbus/dbus/v5"
	"github.com/knightpp/sni/pkg/sni"
)

type recordingTrayIconController struct {
	icon          string
	status        sni.Status
	iconSignals   int
	statusSignals int
}

func (c *recordingTrayIconController) SetIconName(icon string)     { c.icon = icon }
func (c *recordingTrayIconController) SetStatus(status sni.Status) { c.status = status }
func (c *recordingTrayIconController) SignalNewIcon() error        { c.iconSignals++; return nil }
func (c *recordingTrayIconController) SignalNewStatus() error      { c.statusSignals++; return nil }

type stubIconPlugin struct {
	pluginapi.BasePlugin
	contribution pluginapi.IconContribution
}

func (p *stubIconPlugin) ID() string                                   { return "stub_icon" }
func (p *stubIconPlugin) MenuItems() []pluginapi.MenuItem              { return nil }
func (p *stubIconPlugin) IconContribution() pluginapi.IconContribution { return p.contribution }
func (p *stubIconPlugin) WidgetData() pluginapi.WidgetData             { return nil }
func (p *stubIconPlugin) HandleAction(_ context.Context, _, _ string)  {}
func (p *stubIconPlugin) Run(ctx context.Context, _ func())            { <-ctx.Done() }
func (p *stubIconPlugin) ShutdownTimeout() time.Duration               { return time.Second }

type stubWidgetPlugin struct {
	pluginapi.BasePlugin
	data pluginapi.WidgetData
}

func (p *stubWidgetPlugin) ID() string                                   { return "stub_widget" }
func (p *stubWidgetPlugin) MenuItems() []pluginapi.MenuItem              { return nil }
func (p *stubWidgetPlugin) IconContribution() pluginapi.IconContribution { return pluginapi.IconNormal }
func (p *stubWidgetPlugin) WidgetData() pluginapi.WidgetData             { return p.data }
func (p *stubWidgetPlugin) HandleAction(_ context.Context, _, _ string)  {}
func (p *stubWidgetPlugin) Run(ctx context.Context, _ func())            { <-ctx.Done() }
func (p *stubWidgetPlugin) ShutdownTimeout() time.Duration               { return time.Second }

func TestWidgetStatusPublisherRefreshesUnchangedPayload(t *testing.T) {
	path := filepath.Join(t.TempDir(), "status.json")
	plugin := &stubWidgetPlugin{data: pluginapi.WidgetData{"count": 1}}
	b := NewAppBuilder("Test").WithPlugin(plugin).WidgetStatusPath(path)

	b.writeWidgetStatus()
	first, err := os.Stat(path)
	if err != nil {
		t.Fatalf("stat after first publish: %v", err)
	}

	// An unchanged payload does not need a rewrite, but the plasmoid reads the
	// file's modification time as the tray's liveness signal: a status file that
	// stops moving is reported as "MyToolbox is not running" after a minute.
	// WriteFileAtomic renames a fresh inode, so file identity separates a
	// timestamp refresh from a full publish.
	old := time.Now().Add(-time.Hour)
	if err := os.Chtimes(path, old, old); err != nil {
		t.Fatalf("backdate status file: %v", err)
	}
	b.writeWidgetStatus()
	second, err := os.Stat(path)
	if err != nil {
		t.Fatalf("stat after second publish: %v", err)
	}
	if !os.SameFile(first, second) {
		t.Fatal("unchanged widget status was rewritten")
	}
	if age := time.Since(second.ModTime()); age > time.Minute {
		t.Fatalf("unchanged widget status kept a stale timestamp (%v old)", age)
	}

	// A status file removed underneath the tray still has to come back: a touch
	// cannot reach a missing file, so the unchanged payload is published.
	if err := os.Remove(path); err != nil {
		t.Fatalf("remove status file: %v", err)
	}
	b.writeWidgetStatus()
	if _, err := os.Stat(path); err != nil {
		t.Fatalf("unchanged widget status was not restored: %v", err)
	}

	plugin.data = pluginapi.WidgetData{"count": 2}
	b.writeWidgetStatus()
	third, err := os.Stat(path)
	if err != nil {
		t.Fatalf("stat after changed publish: %v", err)
	}
	if os.SameFile(second, third) {
		t.Fatal("changed widget status was not published")
	}

	var published map[string]any
	if err := ReadJSONFile(path, &published); err != nil {
		t.Fatalf("read published status: %v", err)
	}
	if got := fmt.Sprint(published["count"]); got != "2" {
		t.Fatalf("published count = %q, want 2", got)
	}
}

func TestIconStateKeepsActiveStatusToPreventFlashing(t *testing.T) {
	for _, contribution := range []pluginapi.IconContribution{pluginapi.IconError, pluginapi.IconWarning} {
		b := NewAppBuilder("Test")
		b.WithPlugin(&stubIconPlugin{contribution: contribution})
		if _, status := b.iconState(); status != sniStatusActive {
			t.Fatalf("expected Active status for %v to prevent flashing, got %q", contribution, status)
		}
	}
}

func TestSetTrayIconStateSignalsRecoveryToKDE(t *testing.T) {
	controller := &recordingTrayIconController{}

	setTrayIconState(controller, "dialog-error", sni.Status("NeedsAttention"), true)
	setTrayIconState(controller, "cloudstatus", sniStatusActive, true)

	if controller.icon != "cloudstatus" {
		t.Fatalf("recovered icon = %q, want cloudstatus", controller.icon)
	}
	if controller.status != sniStatusActive {
		t.Fatalf("recovered SNI status = %q, want Active", controller.status)
	}
	if controller.iconSignals != 2 || controller.statusSignals != 2 {
		t.Fatalf("signals = icon:%d status:%d, want 2 each", controller.iconSignals, controller.statusSignals)
	}
}

func init() { log.SetOutput(io.Discard) }

func testServer(items ...pluginapi.MenuItem) (server *mutableMenuServer, actionCh chan appAction) {
	return testServerWithHook(nil, items...)
}

func testServerWithHook(hook func(), items ...pluginapi.MenuItem) (server *mutableMenuServer, actionCh chan appAction) {
	ch := make(chan appAction, 100)
	server = newMutableMenuServer(ch, nil, items, "Test")
	server.testHookEmit = hook
	return server, ch
}

func swapServer(s *mutableMenuServer, ch chan appAction, items ...pluginapi.MenuItem) {
	s.swap(ch, nil, items, "Test")
}

func action(label, value string) pluginapi.MenuItem {
	return pluginapi.NewAction(label, true, pluginapi.PluginAction(value))
}

func keyedAction(label, value, key string) pluginapi.MenuItem {
	return pluginapi.MenuItem{Type: pluginapi.MenuItemAction, Label: label, Enabled: true,
		Action: pluginapi.PluginAction(value), Key: key}
}

func keyedSubMenu(label, key string, children ...pluginapi.MenuItem) pluginapi.MenuItem {
	return pluginapi.MenuItem{Type: pluginapi.MenuItemSubMenu, Label: label, Key: key,
		Children: pluginapi.MenuChildren(children...)}
}

func TestMutableMenuServer(t *testing.T) {
	t.Run("layout reflects the updated tree", func(t *testing.T) {
		srv, ch := testServer(action("a", "a"))
		_, layout, _ := srv.GetLayout(0, -1, nil)
		if len(layout.V2) != 3 {
			t.Errorf("expected 3 root children (action+sep+quit), got %d", len(layout.V2))
		}
		swapServer(srv, ch, action("x", "x"), action("y", "y"), action("z", "z"))
		_, layout, _ = srv.GetLayout(0, -1, nil)
		if len(layout.V2) != 5 {
			t.Errorf("expected 5 root children after swap, got %d", len(layout.V2))
		}
	})

	t.Run("stale handlers are not called after swap", func(t *testing.T) {
		srv, ch := testServer(action("old", "old_action"))
		oldID := srv.root.children[0].id
		swapServer(srv, ch, action("new", "new_action"))
		newID := srv.root.children[0].id

		_ = srv.Event(oldID, DBusEventClicked, dbus.MakeVariant(""), 0)
		select {
		case got := <-ch:
			t.Fatalf("stale ID must not fire a handler, got %+v", got)
		default:
		}

		_ = srv.Event(newID, DBusEventClicked, dbus.MakeVariant(""), 0)
		select {
		case got := <-ch:
			if got.action != "new_action" || got.payload != "" {
				t.Fatalf("unexpected action %+v", got)
			}
		default:
			t.Fatal("expected the new handler to fire after swap")
		}
	})

	t.Run("concurrent clicks are not dropped", func(t *testing.T) {
		srv, ch := testServer(action("act", "burst"))
		id := srv.root.children[0].id
		const clicks = 128

		received := make(chan appAction, clicks)
		var readers sync.WaitGroup
		readers.Add(1)
		go func() {
			defer readers.Done()
			for range clicks {
				received <- <-ch
			}
			close(received)
		}()

		var wg sync.WaitGroup
		for range clicks {
			wg.Add(1)
			go func() {
				defer wg.Done()
				_ = srv.Event(id, DBusEventClicked, dbus.MakeVariant(""), 0)
			}()
		}
		wg.Wait()
		readers.Wait()

		count := 0
		for got := range received {
			if got.action != "burst" || got.payload != "" {
				t.Fatalf("unexpected action %+v", got)
			}
			count++
		}
		if count != clicks {
			t.Fatalf("expected %d actions, got %d", clicks, count)
		}
	})
}

func TestGetLayout(t *testing.T) {
	cases := []struct {
		name     string
		request  int32
		depth    int32
		wantRoot func(srv *mutableMenuServer) int32
		wantKids int
	}{
		{"respects parent id", -1, -1, func(srv *mutableMenuServer) int32 { return srv.root.children[0].id }, 2},
		{"depth zero returns no children", 0, 0, func(*mutableMenuServer) int32 { return 0 }, 0},
		{"unknown id falls back to root", 9999, -1, func(*mutableMenuServer) int32 { return 0 }, 4},
		{"root is always id zero", 0, -1, func(*mutableMenuServer) int32 { return 0 }, 4},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			srv, _ := testServer(
				pluginapi.NewSubMenu("A", []pluginapi.MenuItem{action("A1", "a1"), action("A2", "a2")}),
				action("B", "b"),
			)
			id := test.request
			if test.request == -1 {
				id = srv.root.children[0].id
			}
			_, layout, err := srv.GetLayout(id, test.depth, nil)
			if err != nil {
				t.Fatalf("unexpected error: %v", err)
			}
			if layout.V0 != test.wantRoot(srv) {
				t.Errorf("layout root = %d, want %d", layout.V0, test.wantRoot(srv))
			}
			if len(layout.V2) != test.wantKids {
				t.Errorf("layout children = %d, want %d", len(layout.V2), test.wantKids)
			}
		})
	}
}

func TestGetGroupProperties(t *testing.T) {
	srv, _ := testServer(action("item-a", "a"), action("item-b", "b"))
	ids := make([]int32, 0, len(srv.index))
	for id := range srv.index {
		if id != 0 {
			ids = append(ids, id)
		}
	}
	if len(ids) == 0 {
		t.Fatal("expected at least one non-root ID in index")
	}

	res, err := srv.GetGroupProperties(ids, nil)
	if err != nil {
		t.Fatalf("unexpected D-Bus error: %v", err)
	}
	if len(res) != len(ids) {
		t.Errorf("expected %d results, got %d", len(ids), len(res))
	}
	for _, entry := range res {
		if entry.V1 == nil {
			t.Errorf("properties map for ID %d is nil", entry.V0)
		}
	}

	unknown, err := srv.GetGroupProperties([]int32{99999, 88888}, nil)
	if err != nil {
		t.Fatalf("unexpected D-Bus error: %v", err)
	}
	if len(unknown) != 0 {
		t.Errorf("expected 0 results for unknown IDs, got %d", len(unknown))
	}
}

func TestGetLayoutReturnsPropertySnapshotsAndFilters(t *testing.T) {
	srv, _ := testServer(action("item", "a"))
	id := srv.root.children[0].id

	_, layout, err := srv.GetLayout(id, 0, nil)
	if err != nil {
		t.Fatalf("unexpected D-Bus error: %v", err)
	}
	layout.V1[dbusPropLabel] = dbus.MakeVariant("mutated-layout")
	got, err := srv.GetProperty(id, dbusPropLabel)
	if err != nil {
		t.Fatalf("unexpected D-Bus error: %v", err)
	}
	if got.Value() != "item" {
		t.Fatalf("layout property mutation leaked into server state: %v", got.Value())
	}

	res, err := srv.GetGroupProperties([]int32{id}, nil)
	if err != nil {
		t.Fatalf("unexpected D-Bus error: %v", err)
	}
	res[0].V1[dbusPropLabel] = dbus.MakeVariant("mutated-group")
	got, err = srv.GetProperty(id, dbusPropLabel)
	if err != nil {
		t.Fatalf("unexpected D-Bus error: %v", err)
	}
	if got.Value() != "item" {
		t.Fatalf("group property mutation leaked into server state: %v", got.Value())
	}

	_, filtered, err := srv.GetLayout(id, 0, []string{dbusPropLabel})
	if err != nil {
		t.Fatalf("unexpected D-Bus error: %v", err)
	}
	if _, ok := filtered.V1[dbusPropLabel]; !ok {
		t.Fatal("expected the requested label property")
	}
	if _, ok := filtered.V1[dbusPropEnabled]; ok {
		t.Fatal("did not expect the unrequested enabled property")
	}
}

// reconcileAgainst builds a new tree from items and reconciles it against
// srv.root without modifying the server.
func reconcileAgainst(srv *mutableMenuServer, items ...pluginapi.MenuItem) reconcileResult {
	ch := make(chan appAction, 100)
	newRoot := buildRoot(ch, nil, items, "Test")
	newRoot.id = 0
	var result reconcileResult
	counter := &idGenerator{}
	counter.next.Store(srv.idSource.Current())
	reconcileChildren(srv.root, newRoot, &result, counter)
	return result
}

func nodeAt(root *menuNode, path ...int) *menuNode {
	node := root
	for _, index := range path {
		node = node.children[index]
	}
	return node
}

func TestReconcilePreservesIDs(t *testing.T) {
	sep := pluginapi.Separator()
	cases := []struct {
		name     string
		initial  []pluginapi.MenuItem
		next     []pluginapi.MenuItem
		path     []int
		wantSame bool
	}{
		{
			"label change keeps the id",
			[]pluginapi.MenuItem{keyedAction("Old label", "stable", "stable")},
			[]pluginapi.MenuItem{keyedAction("New label", "stable", "stable")},
			[]int{0}, true,
		},
		{
			"action value change gets a new id",
			[]pluginapi.MenuItem{action("label", "v1")},
			[]pluginapi.MenuItem{action("label", "v2")},
			[]int{0}, false,
		},
		{
			"explicit key overrides the action value",
			[]pluginapi.MenuItem{{Type: pluginapi.MenuItemAction, Label: "v1", Enabled: true,
				Action: pluginapi.PluginAction("v1"), Key: "shared"}},
			[]pluginapi.MenuItem{{Type: pluginapi.MenuItemAction, Label: "v2", Enabled: true,
				Action: pluginapi.PluginAction("v2"), Key: "shared"}},
			[]int{0}, true,
		},
		{
			"submenu label change keeps the id",
			[]pluginapi.MenuItem{keyedSubMenu("Remote [Idle]", "remote-foo", action("Open", "open"))},
			[]pluginapi.MenuItem{keyedSubMenu("Remote [Syncing 5s]", "remote-foo", action("Open", "open"))},
			[]int{0}, true,
		},
		{
			"submenu child label change keeps the child id",
			[]pluginapi.MenuItem{keyedSubMenu("Menu", "menu", action("Item (5s)", "action"))},
			[]pluginapi.MenuItem{keyedSubMenu("Menu", "menu", action("Item (10s)", "action"))},
			[]int{0, 0}, true,
		},
		{
			"separators keep positional ids",
			[]pluginapi.MenuItem{sep, sep},
			[]pluginapi.MenuItem{sep, sep},
			[]int{1}, true,
		},
		{
			"builtin quit keeps its id",
			[]pluginapi.MenuItem{action("a", "a")},
			[]pluginapi.MenuItem{action("b", "b")},
			[]int{2}, true,
		},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			srv, ch := testServer(test.initial...)
			oldID := nodeAt(srv.root, test.path...).id
			swapServer(srv, ch, test.next...)
			newID := nodeAt(srv.root, test.path...).id
			if test.wantSame != (newID == oldID) {
				t.Fatalf("id preservation = %v (old=%d new=%d), want %v", newID == oldID, oldID, newID, test.wantSame)
			}
		})
	}

	t.Run("new items get an unused id", func(t *testing.T) {
		srv, ch := testServer(action("a", "a"))
		oldIDs := map[int32]bool{}
		for id := range srv.index {
			oldIDs[id] = true
		}
		swapServer(srv, ch, action("a", "a"), action("b", "b"))
		if oldIDs[srv.root.children[1].id] {
			t.Fatalf("new item received existing id %d", srv.root.children[1].id)
		}
	})

	t.Run("preserved ids keep a working click handler", func(t *testing.T) {
		srv, ch := testServer(action("Label (5s)", "stable"))
		id := srv.root.children[0].id
		swapServer(srv, ch, action("Label (10s)", "stable"))
		if srv.root.children[0].id != id {
			t.Fatal("id not preserved, test precondition failed")
		}
		_ = srv.Event(id, DBusEventClicked, dbus.MakeVariant(""), 0)
		select {
		case got := <-ch:
			if got.action != "stable" {
				t.Errorf("expected action=stable, got %q", got.action)
			}
		default:
			t.Error("expected the handler to fire after an id-preserving swap")
		}
	})
}

func TestReconcileDetectsChanges(t *testing.T) {
	subMenu := func(label string) pluginapi.MenuItem {
		return keyedSubMenu("Menu", "menu", action(label, "action"))
	}
	cases := []struct {
		name          string
		initial       []pluginapi.MenuItem
		next          []pluginapi.MenuItem
		layoutChanged bool
		propsUpdated  bool
		changedParent bool
	}{
		{"property-only label change", []pluginapi.MenuItem{action("Old label", "key")}, []pluginapi.MenuItem{action("New label", "key")}, false, true, false},
		{"no change", []pluginapi.MenuItem{action("Same", "key")}, []pluginapi.MenuItem{action("Same", "key")}, false, false, false},
		{"added item", []pluginapi.MenuItem{action("a", "a")}, []pluginapi.MenuItem{action("a", "a"), action("b", "b")}, true, false, false},
		{"removed item", []pluginapi.MenuItem{action("a", "a"), action("b", "b")}, []pluginapi.MenuItem{action("a", "a")}, true, false, false},
		{"reordered items", []pluginapi.MenuItem{action("a", "a"), action("b", "b")}, []pluginapi.MenuItem{action("b", "b"), action("a", "a")}, true, false, false},
		{"submenu child label change", []pluginapi.MenuItem{subMenu("Item (5s)")}, []pluginapi.MenuItem{subMenu("Item (10s)")}, false, true, true},
		{"enabled toggle", []pluginapi.MenuItem{action("item", "a")}, []pluginapi.MenuItem{pluginapi.NewAction("item", false, pluginapi.PluginAction("a"))}, false, true, false},
		{"icon change", []pluginapi.MenuItem{action("item", "a")}, []pluginapi.MenuItem{action("item", "a").WithIcon("dialog-warning-symbolic")}, false, true, false},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			srv, _ := testServer(test.initial...)
			var subMenuID int32
			if test.changedParent {
				subMenuID = srv.root.children[0].id
			}
			result := reconcileAgainst(srv, test.next...)
			if result.layoutChanged != test.layoutChanged {
				t.Errorf("layoutChanged = %v, want %v", result.layoutChanged, test.layoutChanged)
			}
			if (len(result.updatedProps) > 0) != test.propsUpdated {
				t.Errorf("updatedProps = %d, want any=%v", len(result.updatedProps), test.propsUpdated)
			}
			if test.changedParent && (len(result.changedParents) != 1 || result.changedParents[0] != subMenuID) {
				t.Errorf("changedParents = %v, want [%d]", result.changedParents, subMenuID)
			}
		})
	}
}

func TestPropertiesEqual(t *testing.T) {
	m := func(key string, value any) map[string]dbus.Variant {
		return map[string]dbus.Variant{key: dbus.MakeVariant(value)}
	}
	cases := []struct {
		name  string
		a, b  map[string]dbus.Variant
		equal bool
	}{
		{"order independent", map[string]dbus.Variant{
			"label": dbus.MakeVariant("hello"), "enabled": dbus.MakeVariant(true),
		}, map[string]dbus.Variant{
			"enabled": dbus.MakeVariant(true), "label": dbus.MakeVariant("hello"),
		}, true},
		{"value difference", m("label", "hello"), m("label", "world"), false},
		{"extra key", m("label", "x"), map[string]dbus.Variant{"label": dbus.MakeVariant("x"), "enabled": dbus.MakeVariant(true)}, false},
		{"different keys, same length", m("label", "x"), m("unknown", "x"), false},
		{"bool equal", m("k", true), m("k", true), true},
		{"int32 equal", m("k", int32(42)), m("k", int32(42)), true},
		{"string slice equal", m("k", []string{"x", "y"}), m("k", []string{"x", "y"}), true},
		{"string slice length", m("k", []string{"x", "y"}), m("k", []string{"x"}), false},
		{"string slice content", m("k", []string{"x", "y"}), m("k", []string{"x", "z"}), false},
		{"nested fallback equal", m("k", map[string]string{"foo": "bar"}), m("k", map[string]string{"foo": "bar"}), true},
		{"nested fallback differs", m("k", map[string]string{"foo": "bar"}), m("k", map[string]string{"foo": "baz"}), false},
		{"type mismatch", m("k", "42"), m("k", int32(42)), false},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			if got := propertiesEqual(test.a, test.b); got != test.equal {
				t.Errorf("propertiesEqual() = %v, want %v", got, test.equal)
			}
		})
	}
}

func TestPluginItemToNodeEscapesLiteralUnderscoresInDBusLabel(t *testing.T) {
	item := action("~_Dropbox_sync.conf", "open")
	node := pluginItemToNode(&item, "test", make(chan appAction, 1))
	got, ok := node.properties[dbusPropLabel].Value().(string)
	if !ok {
		t.Fatalf("label property has type %T, want string", node.properties[dbusPropLabel].Value())
	}
	if want := "~__Dropbox__sync.conf"; got != want {
		t.Fatalf("DBus label = %q, want %q", got, want)
	}
}

// A property-only change must still emit a LayoutUpdated signal so KDE
// re-fetches the menu; nested submenu status labels used to be missed.
func TestSwapNotifiesMenuUpdates(t *testing.T) {
	subMenu := func(label, verb string) pluginapi.MenuItem {
		return keyedSubMenu(label, "plugin_root",
			pluginapi.NewAction(verb, true, pluginapi.PluginAction("toggle")))
	}
	cases := []struct {
		name    string
		initial []pluginapi.MenuItem
		next    []pluginapi.MenuItem
		emit    bool
	}{
		{"property-only label change", []pluginapi.MenuItem{action("Old label", "key")}, []pluginapi.MenuItem{action("New label", "key")}, true},
		{"structural change", []pluginapi.MenuItem{action("a", "a")}, []pluginapi.MenuItem{action("a", "a"), action("b", "b")}, true},
		{"identical swap", []pluginapi.MenuItem{action("Same", "key")}, []pluginapi.MenuItem{action("Same", "key")}, false},
		{"submenu label change", []pluginapi.MenuItem{subMenu("○  Plugin: Disabled", "▶  Enable")}, []pluginapi.MenuItem{subMenu("●  Plugin: OK (12:34:56)", "⏹  Disable")}, true},
	}
	for _, test := range cases {
		t.Run(test.name, func(t *testing.T) {
			emitted := false
			srv, ch := testServerWithHook(func() { emitted = true }, test.initial...)
			swapServer(srv, ch, test.next...)
			if emitted != test.emit {
				t.Errorf("menu update emitted = %v, want %v", emitted, test.emit)
			}
		})
	}
}

func benchmarkMenuItems(labelSuffix string, count int) []pluginapi.MenuItem {
	items := make([]pluginapi.MenuItem, 0, count)
	for index := 0; index < count; index++ {
		items = append(items, pluginapi.NewAction(
			fmt.Sprintf("Item %d %s", index, labelSuffix),
			true,
			pluginapi.PluginAction(fmt.Sprintf("benchmark:%d", index)),
			pluginapi.WithKey(fmt.Sprintf("benchmark:%d", index)),
		))
	}
	return items
}

func BenchmarkReconcileChildrenStableUpdates(b *testing.B) {
	ch := make(chan appAction, 1)
	idSource := newMenuIDGenerator()
	oldRoot := buildRoot(ch, nil, benchmarkMenuItems("old", 64), "Bench")
	oldRoot.id = 0
	for _, child := range oldRoot.children {
		assignIDs(child, idSource)
	}
	defer releaseMenuTree(oldRoot)

	b.ReportAllocs()
	b.ResetTimer()
	for index := 0; index < b.N; index++ {
		newRoot := buildRoot(ch, nil, benchmarkMenuItems("new", 64), "Bench")
		newRoot.id = 0
		counter := &idGenerator{}
		counter.next.Store(idSource.Current())
		var result reconcileResult
		reconcileChildren(oldRoot, newRoot, &result, counter)
		releaseMenuTree(newRoot)
	}
}
