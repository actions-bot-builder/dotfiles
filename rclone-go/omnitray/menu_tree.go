// Menu tree node types and reconciliation helpers.

package omnitray

import (
	"maps"
	"sync/atomic"
	"time"

	"github.com/godbus/dbus/v5"
	"github.com/knightpp/sni/pkg/menu"
)

type menuNode struct {
	id         int32
	key        string
	properties map[string]dbus.Variant
	children   []*menuNode
	onClick    func()
}

type propUpdate = struct {
	V0 int32
	V1 map[string]dbus.Variant
}

type reconcileResult struct {
	updatedProps   []propUpdate
	layoutChanged  bool
	changedParents []int32
}

type idGenerator struct {
	next atomic.Int32
}

const (
	DBusEventClicked        = "clicked"
	utilityPluginID         = "__utility__"
	dbusPropLabel           = "label"
	dbusPropEnabled         = "enabled"
	dbusPropIconName        = "icon-name"
	dbusPropType            = "type"
	dbusPropChildrenDisplay = "children-display"
	dbusTypeSeparator       = "separator"
	dbusDisplaySubmenu      = "submenu"
)

func newMenuIDGenerator() *idGenerator {
	seed := int32(time.Now().Unix() & 0x7FFFFFFF)
	gen := &idGenerator{}
	gen.next.Store(seed)
	return gen
}

func (g *idGenerator) Next() int32 {
	return g.next.Add(1)
}

func (g *idGenerator) Current() int32 {
	return g.next.Load()
}

func newMenuNode(key string) *menuNode {
	return &menuNode{
		key:        key,
		properties: make(map[string]dbus.Variant, 5),
	}
}

func (n *menuNode) set(key string, val any) *menuNode {
	n.properties[key] = dbus.MakeVariant(val)
	return n
}

func (n *menuNode) withIcon(icon string) *menuNode {
	if icon != "" {
		n.set(dbusPropIconName, icon)
	}
	return n
}

func releaseMenuTree(node *menuNode) {
	if node == nil {
		return
	}
	for _, child := range node.children {
		releaseMenuTree(child)
	}
	node.children = nil
	node.properties = nil
	node.onClick = nil
}

func assignIDs(node *menuNode, counter *idGenerator) {
	node.id = counter.Next()
	for _, child := range node.children {
		assignIDs(child, counter)
	}
}

func indexNodes(node *menuNode, index map[int32]*menuNode) {
	index[node.id] = node
	for _, child := range node.children {
		indexNodes(child, index)
	}
}

func cloneProperties(properties map[string]dbus.Variant, propertyNames []string) map[string]dbus.Variant {
	if len(properties) == 0 {
		return nil
	}
	if len(propertyNames) == 0 {
		return maps.Clone(properties)
	}

	cloned := make(map[string]dbus.Variant, len(propertyNames))
	for _, key := range propertyNames {
		if value, ok := properties[key]; ok {
			cloned[key] = value
		}
	}
	if len(cloned) == 0 {
		return nil
	}
	return cloned
}

func nodeToLayout(node *menuNode, depth int32, propertyNames []string) menu.Layout {
	layout := menu.Layout{V0: node.id, V1: cloneProperties(node.properties, propertyNames)}
	if depth == 0 {
		return layout
	}
	nextDepth := depth
	if nextDepth > 0 {
		nextDepth--
	}
	for _, child := range node.children {
		layout.V2 = append(layout.V2, dbus.MakeVariant(nodeToLayout(child, nextDepth, propertyNames)))
	}
	return layout
}
