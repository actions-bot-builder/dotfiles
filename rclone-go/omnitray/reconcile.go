// Reconciles plugin menu changes against the live tray menu.

package omnitray

import (
	"maps"
	"reflect"
	"slices"
	"strings"
	"sync"

	pluginapi "github.com/actions-bot-builder/dotfiles/rclone-go/omnitray-plugin-api"
	"github.com/godbus/dbus/v5"
	"github.com/knightpp/sni/generated/d_bus_menu"
	"github.com/knightpp/sni/pkg/menu"
	"github.com/knightpp/sni/pkg/tray"
	"github.com/samber/lo"
)

type mutableMenuServer struct {
	mu       sync.RWMutex
	root     *menuNode
	index    map[int32]*menuNode
	revision uint32
	idSource *idGenerator
	// testHookEmit is called (in tests only) whenever the server would emit a
	// DBus notification to the panel. nil in production.
	testHookEmit func()
}

func newMutableMenuServer(actionCh chan<- appAction, plugins []pluginapi.TrayPlugin, utilityItems []pluginapi.MenuItem, title string) *mutableMenuServer {
	return newMutableMenuServerWithIDSource(newMenuIDGenerator(), actionCh, plugins, utilityItems, title)
}

func newMutableMenuServerWithIDSource(idSource *idGenerator, actionCh chan<- appAction, plugins []pluginapi.TrayPlugin, utilityItems []pluginapi.MenuItem, title string) *mutableMenuServer {
	if idSource == nil {
		idSource = newMenuIDGenerator()
	}
	server := &mutableMenuServer{idSource: idSource}
	root := buildRoot(actionCh, plugins, utilityItems, title)
	root.id = 0
	for _, child := range root.children {
		assignIDs(child, server.idSource)
	}
	server.root = root
	server.index = make(map[int32]*menuNode)
	indexNodes(root, server.index)
	return server
}

func buildRoot(actionCh chan<- appAction, plugins []pluginapi.TrayPlugin, utilityItems []pluginapi.MenuItem, title string) *menuNode {
	root := newMenuNode("__root__").set(dbusPropChildrenDisplay, dbusDisplaySubmenu)

	root.children = append(root.children, lo.FlatMap(plugins, func(plugin pluginapi.TrayPlugin, _ int) []*menuNode {
		items := plugin.MenuItems()
		if len(items) == 0 {
			return nil
		}
		nodes := lo.Map(items, func(item pluginapi.MenuItem, _ int) *menuNode {
			return pluginItemToNode(&item, plugin.ID(), actionCh)
		})
		return append(nodes, sepNode(plugin.ID()+":__sep__"))
	})...)

	for index := range utilityItems {
		root.children = append(root.children, pluginItemToNode(&utilityItems[index], utilityPluginID, actionCh))
	}
	if len(utilityItems) > 0 {
		root.children = append(root.children, sepNode(utilityPluginID+":__sep__"))
	}

	quitNode := newMenuNode("__builtin__:quit").
		set(dbusPropLabel, dbusMenuLabel("✕  Quit "+title)).
		set(dbusPropEnabled, true)
	quitNode.onClick = func() {
		actionCh <- appAction{typ: actionQuit}
	}
	root.children = append(root.children, quitNode)

	return root
}

func sepNode(key string) *menuNode {
	return newMenuNode(key).set(dbusPropType, dbusTypeSeparator)
}

func itemNodeKey(item *pluginapi.MenuItem, pluginID string) string {
	if item.Key != "" {
		return pluginID + ":" + item.Key
	}
	if item.Type == pluginapi.MenuItemAction {
		return pluginID + ":action:" + menuActionKey(item.Action)
	}
	switch item.Type {
	case pluginapi.MenuItemSeparator:
		return pluginID + ":sep"
	case pluginapi.MenuItemSubMenu:
		return pluginID + ":submenu:" + item.Label
	case pluginapi.MenuItemLabel:
		return pluginID + ":label:" + item.Label
	default:
		return pluginID + ":unknown"
	}
}

func menuActionKey(action pluginapi.MenuAction) string {
	if action.Type == pluginapi.ActionPlugin {
		return action.Action + "\x00" + action.Payload
	}
	return action.Value
}

func dbusMenuLabel(label string) string {
	return strings.ReplaceAll(label, "_", "__")
}

func pluginItemToNode(item *pluginapi.MenuItem, pluginID string, actionCh chan<- appAction) *menuNode {
	key := itemNodeKey(item, pluginID)
	if item.Type == pluginapi.MenuItemSeparator {
		return sepNode(key)
	}

	node := newMenuNode(key).set(dbusPropLabel, dbusMenuLabel(item.Label)).withIcon(item.IconName)
	switch item.Type {
	case pluginapi.MenuItemLabel:
		return node.set(dbusPropEnabled, false)
	case pluginapi.MenuItemSubMenu:
		node.set(dbusPropChildrenDisplay, dbusDisplaySubmenu)
		for _, child := range item.Children {
			if child != nil {
				node.children = append(node.children, pluginItemToNode(child, pluginID, actionCh))
			}
		}
		return node
	case pluginapi.MenuItemAction:
		action := menuActionToAppAction(&item.Action, pluginID)
		node.set(dbusPropEnabled, item.Enabled)
		node.onClick = func() { actionCh <- action }
		return node
	default:
		return newMenuNode(key).set(dbusPropLabel, dbusMenuLabel("???"))
	}
}

func variantValueEqual(a, b any) bool {
	if a == nil || b == nil {
		return a == b
	}

	switch valA := a.(type) {
	case string:
		valB, ok := b.(string)
		return ok && valA == valB
	case bool:
		valB, ok := b.(bool)
		return ok && valA == valB
	case int32:
		valB, ok := b.(int32)
		return ok && valA == valB
	case []string:
		valB, ok := b.([]string)
		return ok && slices.Equal(valA, valB)
	default:
		return reflect.DeepEqual(a, b)
	}
}

func propertiesEqual(a, b map[string]dbus.Variant) bool {
	return maps.EqualFunc(a, b, func(left, right dbus.Variant) bool {
		return variantValueEqual(left.Value(), right.Value())
	})
}

func reconcileMatchedNode(oldChild, newChild *menuNode, result *reconcileResult, counter *idGenerator) {
	newChild.id = oldChild.id
	if !propertiesEqual(oldChild.properties, newChild.properties) {
		result.updatedProps = append(result.updatedProps, propUpdate{V0: newChild.id, V1: cloneProperties(newChild.properties, nil)})
	}
	if len(oldChild.children) > 0 || len(newChild.children) > 0 {
		reconcileChildren(oldChild, newChild, result, counter)
	}
}

func reconcileChildren(oldParent, newParent *menuNode, result *reconcileResult, counter *idGenerator) {
	parentLayoutChanged := false
	if len(oldParent.children) != len(newParent.children) {
		result.layoutChanged = true
		parentLayoutChanged = true
	}

	oldByKey := make(map[string][]*menuNode, len(oldParent.children))
	for _, child := range oldParent.children {
		oldByKey[child.key] = append(oldByKey[child.key], child)
	}

	for index, newChild := range newParent.children {
		candidates := oldByKey[newChild.key]
		if len(candidates) == 0 {
			assignIDs(newChild, counter)
			result.layoutChanged = true
			parentLayoutChanged = true
		} else {
			oldProps := candidates[0].properties
			reconcileMatchedNode(candidates[0], newChild, result, counter)
			oldByKey[newChild.key] = candidates[1:]
			if !propertiesEqual(oldProps, newChild.properties) {
				parentLayoutChanged = true
			}
		}
		if index < len(oldParent.children) && oldParent.children[index].key != newChild.key {
			result.layoutChanged = true
			parentLayoutChanged = true
		}
	}
	if parentLayoutChanged {
		result.changedParents = append(result.changedParents, oldParent.id)
	}
}

func (s *mutableMenuServer) swap(actionCh chan<- appAction, plugins []pluginapi.TrayPlugin, utilityItems []pluginapi.MenuItem, title string) {
	s.mu.Lock()

	newRoot := buildRoot(actionCh, plugins, utilityItems, title)
	newRoot.id = 0

	var result reconcileResult
	reconcileChildren(s.root, newRoot, &result, s.idSource)

	oldRoot := s.root
	s.root = newRoot
	s.revision++
	revision := s.revision
	s.index = make(map[int32]*menuNode)
	indexNodes(s.root, s.index)

	s.mu.Unlock()
	defer releaseMenuTree(oldRoot)

	if !result.layoutChanged && len(result.updatedProps) == 0 {
		logTrace("dbus menu swap produced no changes", "revision", revision)
		return
	}

	if s.testHookEmit != nil {
		s.testHookEmit()
	}

	conn, err := dbus.SessionBus()
	if err != nil {
		return
	}

	// LayoutUpdated forces panel to re-fetch via GetLayout; ItemsPropertiesUpdated is unreliable on KDE.
	logTrace("emitting dbus layout update", "revision", revision)
	_ = d_bus_menu.Emit(conn, &d_bus_menu.Dbusmenu_LayoutUpdatedSignal{
		Path: tray.MENU_PATH,
		Body: &d_bus_menu.Dbusmenu_LayoutUpdatedSignalBody{Revision: revision, Parent: 0},
	})

	for _, parentID := range lo.Uniq(result.changedParents) {
		if parentID == 0 {
			continue
		}
		logTrace("emitting dbus layout update for parent", "revision", revision, "parentID", parentID)
		_ = d_bus_menu.Emit(conn, &d_bus_menu.Dbusmenu_LayoutUpdatedSignal{
			Path: tray.MENU_PATH,
			Body: &d_bus_menu.Dbusmenu_LayoutUpdatedSignalBody{Revision: revision, Parent: parentID},
		})
	}
}

func (s *mutableMenuServer) GetLayout(parentID, recursionDepth int32, propertyNames []string) (revision uint32, layout menu.Layout, dbusErr *dbus.Error) {
	s.mu.RLock()
	defer s.mu.RUnlock()
	node, ok := s.index[parentID]
	if !ok {
		node = s.root
	}
	return s.revision, nodeToLayout(node, recursionDepth, propertyNames), nil
}

func (s *mutableMenuServer) GetGroupProperties(ids []int32, propertyNames []string) ([]struct {
	V0 int32
	V1 map[string]dbus.Variant
}, *dbus.Error) {
	s.mu.RLock()
	defer s.mu.RUnlock()

	properties := make([]struct {
		V0 int32
		V1 map[string]dbus.Variant
	}, 0, len(ids))
	for _, id := range ids {
		node, ok := s.index[id]
		if !ok {
			continue
		}
		properties = append(properties, struct {
			V0 int32
			V1 map[string]dbus.Variant
		}{V0: id, V1: cloneProperties(node.properties, propertyNames)})
	}
	return properties, nil
}

func (s *mutableMenuServer) GetProperty(id int32, name string) (dbus.Variant, *dbus.Error) {
	s.mu.RLock()
	defer s.mu.RUnlock()
	node, ok := s.index[id]
	if !ok {
		return dbus.Variant{}, nil
	}
	value, ok := node.properties[name]
	if !ok {
		return dbus.Variant{}, nil
	}
	return value, nil
}

func (s *mutableMenuServer) Event(id int32, eventID string, data dbus.Variant, timestamp uint32) *dbus.Error {
	_ = data
	_ = timestamp
	if eventID != DBusEventClicked {
		return nil
	}

	s.mu.RLock()
	node, ok := s.index[id]
	var onClick func()
	if ok {
		onClick = node.onClick
	}
	s.mu.RUnlock()

	if onClick != nil {
		onClick()
	}
	return nil
}

func (s *mutableMenuServer) EventGroup(events []struct {
	V0 int32
	V1 string
	V2 dbus.Variant
	V3 uint32
}) ([]int32, *dbus.Error) {
	handlers := make([]func(), 0, len(events))

	s.mu.RLock()
	for _, event := range events {
		if event.V1 != DBusEventClicked {
			continue
		}
		node, ok := s.index[event.V0]
		if ok && node.onClick != nil {
			handlers = append(handlers, node.onClick)
		}
	}
	s.mu.RUnlock()

	for _, handler := range handlers {
		handler()
	}
	return nil, nil
}

func (s *mutableMenuServer) AboutToShow(_ int32) (bool, *dbus.Error) {
	return false, nil
}

func (s *mutableMenuServer) AboutToShowGroup(_ []int32) (updated, remaining []int32, dbusErr *dbus.Error) {
	return updated, remaining, dbusErr
}

func menuActionToAppAction(action *pluginapi.MenuAction, pluginID string) appAction {
	switch action.Type {
	case pluginapi.ActionPlugin:
		return appAction{typ: actionPluginAction, pluginID: pluginID, action: action.Action, payload: action.Payload}
	case pluginapi.ActionOpenURL:
		return appAction{typ: actionOpenURL, value: action.Value}
	case pluginapi.ActionOpenPath:
		return appAction{typ: actionOpenPath, value: action.Value}
	case pluginapi.ActionOpenInFileManager:
		return appAction{typ: actionOpenInFileManager, value: action.Value}
	case pluginapi.ActionRunInTerminal:
		return appAction{typ: actionRunInTerminal, value: action.Value}
	case pluginapi.ActionRunCommand:
		return appAction{typ: actionRunCommand, value: action.Value}
	default:
		return appAction{}
	}
}
