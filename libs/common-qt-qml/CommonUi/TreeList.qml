pragma ComponentBehavior: Bound

import QtQuick

// Nested-object tree view. Each node is an object with a stable `key`, `path`
// or `id`, a `title`/`name`, and an optional `children` array. Filesystem access
// belongs to the host or FileTree; this component only presents the supplied
// tree and emits selection, expansion and activation events.
Item {
    id: root

    property var nodes: []
    property var expandedKeys: ({})
    property var checkedKeys: ({})
    property string selectedKey: ""
    property int rowHeight: Theme.listRowHeightMedium
    property int indentWidth: Theme.space16
    property bool checkboxesEnabled: false
    property bool defaultChecked: false
    property bool deleteEnabled: false
    property var labelProvider: null
    property var rowColorProvider: null

    readonly property int count: list.count
    readonly property int currentIndex: list.currentIndex
    readonly property var selectedNode: {
        const index = list.currentIndex
        return index >= 0 && index < visibleNodes.length ? visibleNodes[index].node : null
    }
    readonly property var visibleNodes: flattenNodes(nodes)

    signal nodeClicked(var node, int index)
    signal nodeActivated(var node)
    signal expandedChanged(string key, var node, bool expanded)
    signal checkedChanged(string key, var node, bool checked)
    signal deleteRequested(var node)

    implicitWidth: 240
    implicitHeight: Math.min(visibleNodes.length * rowHeight, 360)
    activeFocusOnTab: true

    function nodeKey(node, parentKey, index) {
        if (node.key !== undefined && node.key !== null)
            return String(node.key)
        if (node.path !== undefined && node.path !== null)
            return String(node.path)
        if (node.id !== undefined && node.id !== null)
            return String(node.id)
        return parentKey.length > 0 ? parentKey + "/" + index : String(index)
    }

    function flattenNodes(source) {
        const result = []
        const expanded = root.expandedKeys || ({})

        function visit(items, depth, parentKey, ancestorLast) {
            if (!items || typeof items.length !== "number")
                return
            for (let i = 0; i < items.length; ++i) {
                const node = items[i]
                if (!node)
                    continue
                const key = root.nodeKey(node, parentKey, i)
                const children = node.children || []
                const hasChildren = children.length > 0 || node.hasChildren === true
                const isExpanded = expanded[key] === undefined ? !!node.expanded : !!expanded[key]
                result.push({
                    node: node,
                    key: key,
                    depth: depth,
                    index: i,
                    isLast: i === items.length - 1,
                    ancestorsLast: ancestorLast.slice(),
                    hasChildren: hasChildren,
                    expanded: isExpanded
                })
                if (isExpanded && children.length > 0)
                    visit(children, depth + 1, key, ancestorLast.concat([i === items.length - 1]))
            }
        }

        visit(source, 0, "", [])
        return result
    }

    function isChecked(key, node) {
        const checked = root.checkedKeys || ({})
        if (checked[key] !== undefined)
            return !!checked[key]
        return node.checked === undefined ? root.defaultChecked : !!node.checked
    }

    function toggleExpanded(entry) {
        const next = Object.assign({}, root.expandedKeys || ({}))
        const expanded = !entry.expanded
        next[entry.key] = expanded
        root.expandedKeys = next
        root.expandedChanged(entry.key, entry.node, expanded)
    }

    function toggleChecked(entry, checked) {
        const next = Object.assign({}, root.checkedKeys || ({}))
        next[entry.key] = checked
        root.checkedKeys = next
        root.checkedChanged(entry.key, entry.node, checked)
    }

    function indexOfKey(key) {
        for (let i = 0; i < visibleNodes.length; ++i) {
            if (visibleNodes[i].key === key)
                return i
        }
        return -1
    }

    onSelectedKeyChanged: {
        const index = indexOfKey(selectedKey)
        if (index >= 0 && list.currentIndex !== index)
            list.currentIndex = index
    }

    ListView {
        id: list
        anchors.fill: parent
        clip: true
        model: root.visibleNodes
        boundsBehavior: Flickable.StopAtBounds
        keyNavigationEnabled: true
        keyNavigationWraps: false
        currentIndex: root.indexOfKey(root.selectedKey)
        ScrollBar.vertical: ScrollBar {}

        delegate: Rectangle {
            id: row
            required property int index
            required property var modelData

            readonly property var entry: modelData
            readonly property var node: entry.node
            readonly property string key: entry.key
            readonly property string title: root.labelProvider
                                                  ? root.labelProvider(node)
                                                  : (node.displayName !== undefined ? String(node.displayName)
                                                     : (node.title !== undefined ? String(node.title)
                                                        : (node.name !== undefined ? String(node.name) : "")))

            width: list.width
            height: root.rowHeight
            color: index === list.currentIndex ? Theme.selection
                 : (rowHover.hovered ? Theme.rowHover
                                     : (root.rowColorProvider ? root.rowColorProvider(node) : "transparent"))

            Row {
                anchors.fill: parent
                spacing: Theme.space2

                Canvas {
                    width: row.entry.depth * root.indentWidth + root.indentWidth
                    height: parent.height
                    visible: row.entry.depth > 0

                    onPaint: {
                        const ctx = getContext("2d")
                        ctx.reset()
                        ctx.strokeStyle = Theme.borderSubtle
                        ctx.lineWidth = 1
                        for (let depth = 0; depth < row.entry.depth; ++depth) {
                            const x = depth * root.indentWidth + root.indentWidth / 2
                            if (!row.entry.ancestorsLast[depth]) {
                                ctx.beginPath()
                                ctx.moveTo(x, 0)
                                ctx.lineTo(x, height)
                                ctx.stroke()
                            }
                        }
                        const branchX = row.entry.depth * root.indentWidth + root.indentWidth / 2
                        ctx.beginPath()
                        ctx.moveTo(branchX, 0)
                        ctx.lineTo(branchX, height / 2)
                        ctx.lineTo(branchX + root.indentWidth / 2, height / 2)
                        ctx.stroke()
                    }
                }

                Item {
                    width: Theme.space16
                    height: parent.height

                    Text {
                        renderType: Text.NativeRendering
                        anchors.centerIn: parent
                        text: "›"
                        color: row.entry.hasChildren ? Theme.accentHover : "transparent"
                        font.family: Theme.fontFamily
                        font.pixelSize: Theme.fontSize
                        rotation: row.entry.expanded ? 90 : 0
                        visible: row.entry.hasChildren
                        Behavior on rotation { NumberAnimation { duration: 100 } }
                    }

                    HoverHandler {
                        cursorShape: row.entry.hasChildren ? Qt.PointingHandCursor : Qt.ArrowCursor
                    }

                    TapHandler {
                        enabled: row.entry.hasChildren
                        onTapped: root.toggleExpanded(row.entry)
                    }
                }

                CheckBox {
                    visible: root.checkboxesEnabled
                    anchors.verticalCenter: parent.verticalCenter
                    checked: root.isChecked(row.key, row.node)
                    implicitWidth: Theme.controlHeight
                    onToggled: root.toggleChecked(row.entry, checked)
                }

                Text {
                    renderType: Text.NativeRendering
                    anchors.verticalCenter: parent.verticalCenter
                    width: Math.max(0, parent.width - x - Theme.space8
                                    - (root.deleteEnabled ? Tokens.listActionButtonSize + Theme.space2 : 0))
                    text: row.title
                    color: index === list.currentIndex ? Theme.text : Theme.muted
                    font.family: Theme.fontFamily
                    font.pixelSize: Theme.fontSize
                    font.weight: Theme.fontWeight
                    elide: Text.ElideRight
                }

                Button {
                    width: Tokens.listActionButtonSize
                    height: width
                    visible: root.deleteEnabled && (rowHover.hovered || index === list.currentIndex)
                    compact: true
                    variant: "flat"
                    icon.name: "edit-delete"
                    Accessible.name: qsTr("Delete %1").arg(row.title)
                    onClicked: root.deleteRequested(row.node)
                }
            }

            HoverHandler { id: rowHover }

            // Row selection keeps the arrow cursor, matching QTreeView.
            // click-cursor: exempt
            TapHandler {
                onTapped: {
                    list.currentIndex = row.index
                    root.selectedKey = row.key
                    root.nodeClicked(row.node, row.index)
                }
                onDoubleTapped: root.nodeActivated(row.node)
            }

            Rectangle {
                anchors.left: parent.left
                anchors.right: parent.right
                anchors.bottom: parent.bottom
                height: 1
                color: Theme.borderSubtle
            }
        }

        Keys.onPressed: (event) => {
            if (list.currentIndex < 0 || list.currentIndex >= root.visibleNodes.length)
                return
            const entry = root.visibleNodes[list.currentIndex]
            if (event.key === Qt.Key_Right && entry.hasChildren && !entry.expanded) {
                root.toggleExpanded(entry)
                event.accepted = true
            } else if (event.key === Qt.Key_Left && entry.expanded) {
                root.toggleExpanded(entry)
                event.accepted = true
            } else if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                root.nodeActivated(entry.node)
                event.accepted = true
            } else if (event.key === Qt.Key_Delete && root.deleteEnabled) {
                root.deleteRequested(entry.node)
                event.accepted = true
            }
        }

        onCurrentIndexChanged: {
            if (currentIndex >= 0 && currentIndex < root.visibleNodes.length)
                root.selectedKey = root.visibleNodes[currentIndex].key
        }
    }
}
