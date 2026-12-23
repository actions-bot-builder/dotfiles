import QtQuick
import Watchers.Native 1.0 as Native
import "PathUtils.js" as PathUtils

// Lazy, multi-root filesystem tree. The NativeShell bridge reads one directory
// only when it is expanded; hosts can replace directoryProvider for tests or
// sandboxed filesystems. Nodes use the `{ name, path, isDirectory, isFile,
// isSymbolicLink }` records returned by NativeShell.listDirectory().
Item {
    id: root

    property var rootPaths: []
    property var treeNodes: []
    property var expandedKeys: ({})
    property string filter: ""
    property bool singleClickExpands: true
    property bool checkboxesEnabled: false
    property bool deleteEnabled: false
    property var uncheckedPaths: []
    property string selectedPath: ""
    property var labelForPath: null
    property var colorForPath: null
    property var directoryProvider: null
    property bool ready: false
    property string pendingClickPath: ""
    property bool pendingClickExpansionHandled: false

    readonly property string currentPath: selectedPath
    readonly property int count: tree.count
    readonly property var checkedPaths: collectCheckedPaths(treeNodes)

    signal fileActivated(string path)
    signal pathChecked(string path, bool checked)
    signal pathSelected(string path)
    signal deleteRequested(string path)
    signal deleteFinished(string path, var result)
    signal directoryLoadFailed(string path, string error)

    implicitWidth: 260
    implicitHeight: 320

    function nodeForPath(path, name, isDirectory, isFile) {
        path = cleanPath(path)
        return {
            key: path,
            path: path,
            name: name,
            displayName: root.labelForPath ? root.labelForPath(path, isDirectory) : name,
            isDirectory: isDirectory,
            isFile: isFile,
            hasChildren: isDirectory,
            loaded: false,
            children: []
        }
    }

    function cleanPath(path) {
        return PathUtils.cleanPath(String(path || "").replace(/\\/g, "/"))
    }

    function pathIsWithin(path, parentPath) {
        const child = cleanPath(path)
        const parent = cleanPath(parentPath)
        if (child === parent)
            return true
        const prefix = parent.endsWith("/") ? parent : parent + "/"
        return child.startsWith(prefix)
    }

    function rootsFromPaths(paths) {
        const roots = []
        paths = paths || []
        for (let i = 0; i < paths.length; ++i) {
            const path = cleanPath(paths[i])
            const name = path.replace(/\/+$/, "").split("/").pop() || path
            roots.push(nodeForPath(path, name, true, false))
        }
        return roots
    }

    function cloneWithChildren(items, path, children) {
        const next = []
        for (let i = 0; i < items.length; ++i) {
            const node = items[i]
            if (cleanPath(node.path) === cleanPath(path)) {
                const replacement = Object.assign({}, node, { loaded: true, children: children })
                next.push(replacement)
            } else {
                const nested = node.children || []
                next.push(Object.assign({}, node, {
                    children: nested.length > 0 ? cloneWithChildren(nested, path, children) : nested
                }))
            }
        }
        return next
    }

    function collectCheckedPaths(items) {
        const checked = []
        function visit(nodes) {
            for (let i = 0; nodes && i < nodes.length; ++i) {
                const node = nodes[i]
                if (root.uncheckedPaths.indexOf(node.path) < 0)
                    checked.push(node.path)
                visit(node.children || [])
            }
        }
        visit(items)
        return checked
    }

    function checkedKeyMap() {
        const result = ({})
        for (let i = 0; i < uncheckedPaths.length; ++i)
            result[uncheckedPaths[i]] = false
        return result
    }

    function updatePathCheck(path, checked) {
        const affected = []
        function visit(nodes) {
            for (let i = 0; nodes && i < nodes.length; ++i) {
                const node = nodes[i]
                if (cleanPath(node.path) === cleanPath(path)) {
                    function collect(subtree) {
                        for (let j = 0; subtree && j < subtree.length; ++j) {
                            affected.push(subtree[j].path)
                            collect(subtree[j].children || [])
                        }
                    }
                    affected.push(node.path)
                    collect(node.children || [])
                    return true
                }
                if (visit(node.children || []))
                    return true
            }
            return false
        }
        visit(treeNodes)
        if (affected.length === 0)
            affected.push(path)

        const next = uncheckedPaths.filter((item) => affected.indexOf(item) < 0)
        if (!checked)
            Array.prototype.push.apply(next, affected)
        uncheckedPaths = next
    }

    function setUncheckedPaths(paths) {
        uncheckedPaths = Array.prototype.slice.call(paths || [])
    }

    function setPathChecked(path, checked) {
        updatePathCheck(path, checked)
    }

    function findNode(path, nodes) {
        for (let i = 0; nodes && i < nodes.length; ++i) {
            if (cleanPath(nodes[i].path) === cleanPath(path))
                return nodes[i]
            const child = findNode(path, nodes[i].children || [])
            if (child)
                return child
        }
        return null
    }

    function removePath(items, path) {
        const next = []
        for (let i = 0; i < items.length; ++i) {
            const node = items[i]
            if (cleanPath(node.path) === cleanPath(path))
                continue
            next.push(Object.assign({}, node, { children: removePath(node.children || [], path) }))
        }
        return next
    }

    function directoryRecords(path) {
        try {
            const records = directoryProvider
                    ? directoryProvider(path)
                    : Native.NativeShell.listDirectory(path)
            const nodes = []
            for (let i = 0; records && i < records.length; ++i) {
                const record = records[i]
                const node = nodeForPath(String(record.path), String(record.name),
                                         !!record.isDirectory, !!record.isFile)
                node.isSymbolicLink = !!record.isSymbolicLink || !!record.isSymLink
                if (node.isSymbolicLink) {
                    node.loaded = true
                    node.hasChildren = false
                }
                nodes.push(node)
            }
            return nodes
        } catch (error) {
            directoryLoadFailed(path, String(error))
            return null
        }
    }

    function markUncheckedSubtree(nodes) {
        const next = uncheckedPaths.slice()
        function visit(items) {
            for (let i = 0; items && i < items.length; ++i) {
                if (next.indexOf(items[i].path) < 0)
                    next.push(items[i].path)
                visit(items[i].children || [])
            }
        }
        visit(nodes)
        uncheckedPaths = next
    }

    function filteredDirectoryNodes(path, needle, ancestors, depth) {
        // The native tree excludes symlinks while walking for filter matches.
        // Providers can report that fact too. The depth guard also protects
        // unusual filesystems and test providers from recursive cycles.
        if (depth > 64)
            return []
        const clean = cleanPath(path)
        ancestors = ancestors || ({})
        if (ancestors[clean])
            return []
        const nextAncestors = Object.assign({}, ancestors)
        nextAncestors[clean] = true
        const records = directoryRecords(clean)
        if (records === null)
            return []

        const matches = []
        const foldedNeedle = String(needle).toLocaleLowerCase()
        for (let i = 0; i < records.length; ++i) {
            const node = records[i]
            const nameMatches = node.name.toLocaleLowerCase().indexOf(foldedNeedle) >= 0
            let children = []
            if (node.isDirectory && !node.isSymbolicLink && !node.isSymLink)
                children = filteredDirectoryNodes(node.path, foldedNeedle, nextAncestors, depth + 1)
            if (!nameMatches && children.length === 0)
                continue

            node.loaded = node.isDirectory ? !node.isSymbolicLink : true
            node.children = children
            node.hasChildren = node.isDirectory && !node.isSymbolicLink && children.length > 0
            if (node.isDirectory && uncheckedPaths.indexOf(node.path) >= 0)
                markUncheckedSubtree(children)
            matches.push(node)
        }
        return matches
    }

    function collectExpandedDirectories(nodes, expanded) {
        for (let i = 0; nodes && i < nodes.length; ++i) {
            const node = nodes[i]
            if (!node.isDirectory)
                continue
            if ((node.children || []).length > 0)
                expanded[node.path] = true
            collectExpandedDirectories(node.children || [], expanded)
        }
    }

    function refreshExpandedDirectories(nodes) {
        for (let i = 0; nodes && i < nodes.length; ++i) {
            const node = nodes[i]
            if (!node.isDirectory || node.isSymbolicLink || !expandedKeys[node.path])
                continue
            if (!node.loaded)
                loadDirectory(node)
            const current = findNode(node.path, treeNodes)
            if (current)
                refreshExpandedDirectories(current.children || [])
        }
    }

    function refresh() {
        if (!ready)
            return

        const previousExpanded = Object.assign({}, expandedKeys || ({}))
        const previousSelection = selectedPath
        const roots = rootsFromPaths(rootPaths)
        const nextExpanded = ({})
        for (const key in previousExpanded) {
            if (!previousExpanded[key])
                continue
            for (let i = 0; i < roots.length; ++i) {
                if (pathIsWithin(key, roots[i].path)) {
                    nextExpanded[cleanPath(key)] = true
                    break
                }
            }
        }

        const needle = String(filter || "").trim()
        if (needle.length > 0) {
            const filteredRoots = []
            for (let i = 0; i < roots.length; ++i) {
                const rootNode = roots[i]
                const children = filteredDirectoryNodes(rootNode.path, needle, ({}), 0)
                // Like LazyFileTreeWidget, a root is shown only when one of
                // its descendants matches the filter.
                if (children.length === 0)
                    continue
                rootNode.loaded = true
                rootNode.children = children
                rootNode.hasChildren = true
                if (uncheckedPaths.indexOf(rootNode.path) >= 0)
                    markUncheckedSubtree(children)
                filteredRoots.push(rootNode)
                nextExpanded[rootNode.path] = true
                collectExpandedDirectories(children, nextExpanded)
            }
            treeNodes = filteredRoots
        } else {
            treeNodes = roots
            if (Object.keys(nextExpanded).length === 0 && roots.length > 0)
                nextExpanded[roots[0].path] = true
            expandedKeys = nextExpanded
            syncTreeState()
            refreshExpandedDirectories(treeNodes)
        }

        expandedKeys = nextExpanded
        syncTreeState()
        if (previousSelection.length > 0) {
            if (!focusPath(previousSelection, true))
                selectedPath = ""
        } else if (selectedPath.length > 0) {
            selectedPath = ""
        }
        syncTreeState()
    }

    function setFilter(query) {
        const normalized = String(query || "").trim()
        if (filter === normalized)
            refresh()
        else
            filter = normalized
    }

    function toggleExpandedPath(path) {
        const clean = cleanPath(path)
        const node = findNode(clean, treeNodes)
        if (!node || !node.isDirectory || node.isSymbolicLink)
            return
        const next = Object.assign({}, expandedKeys || ({}))
        next[clean] = !next[clean]
        expandedKeys = next
        syncTreeState()
        if (next[clean])
            loadDirectory(findNode(clean, treeNodes))
    }

    function focusPath(path, select) {
        const target = cleanPath(path)
        if (!target || !rootPaths || rootPaths.length === 0)
            return false

        let matchingRoot = ""
        for (let i = 0; i < rootPaths.length; ++i) {
            const candidate = cleanPath(rootPaths[i])
            if (pathIsWithin(target, candidate) && candidate.length > matchingRoot.length)
                matchingRoot = candidate
        }
        if (!matchingRoot)
            return false

        const segments = target.slice(matchingRoot.length).split("/").filter((part) => part.length > 0)
        let current = findNode(matchingRoot, treeNodes)
        if (!current)
            return false
        if (!current.loaded)
            loadDirectory(current)

        let nearest = findNode(matchingRoot, treeNodes)
        let traversed = matchingRoot
        for (let i = 0; i < segments.length; ++i) {
            const parent = findNode(traversed, treeNodes)
            if (!parent)
                break
            if (parent.isSymbolicLink) {
                nearest = parent
                break
            }
            if (!parent.loaded)
                loadDirectory(parent)
            const refreshedParent = findNode(traversed, treeNodes)
            if (!refreshedParent)
                break
            if (refreshedParent.isSymbolicLink) {
                nearest = refreshedParent
                break
            }
            const nextExpanded = Object.assign({}, expandedKeys || ({}))
            nextExpanded[traversed] = true
            expandedKeys = nextExpanded
            nearest = refreshedParent
            const childPath = cleanPath(traversed + "/" + segments[i])
            let child = findNode(childPath, refreshedParent.children || [])
            if (!child) {
                child = (refreshedParent.children || []).find((item) =>
                    String(item.name).toLocaleLowerCase() === segments[i].toLocaleLowerCase()) || null
            }
            if (!child)
                break
            traversed = cleanPath(child.path)
            nearest = child
        }

        if (nearest.isDirectory && !nearest.loaded) {
            loadDirectory(nearest)
            nearest = findNode(nearest.path, treeNodes) || nearest
        }
        if (nearest.isDirectory && (nearest.children || []).length > 0) {
            const nextExpanded = Object.assign({}, expandedKeys || ({}))
            nextExpanded[nearest.path] = true
            expandedKeys = nextExpanded
        }
        if (select !== false)
            selectedPath = nearest.path
        syncTreeState()
        return true
    }

    function refreshStyles() {
        // Delegate callbacks are evaluated during a binding pass; replacing
        // the array causes rows to re-read caller-owned labels and colours.
        treeNodes = treeNodes.slice()
    }

    function syncTreeState() {
        if (!tree)
            return
        tree.expandedKeys = expandedKeys
        tree.checkedKeys = checkedKeyMap()
        tree.selectedKey = selectedPath
    }

    /// Moves a known file to Trash. Call only after the host has completed any
    /// confirmation flow; the result mirrors NativeShell.moveToTrash().
    function deletePath(path) {
        const node = findNode(path, treeNodes)
        let result
        if (!node || !node.isFile) {
            result = { trashed: [], failures: [String(path) + ": file is not present in the tree"] }
        } else {
            try {
                result = JSON.parse(JSON.stringify(Native.NativeShell.moveToTrash([path])))
            } catch (error) {
                result = { trashed: [], failures: [String(path) + ": " + String(error)] }
            }
        }

        if (result.trashed && result.trashed.indexOf(path) >= 0) {
            treeNodes = removePath(treeNodes, path)
            uncheckedPaths = uncheckedPaths.filter((item) => item !== path)
            if (selectedPath === path)
                selectedPath = ""
        }
        deleteFinished(path, result)
        return result
    }

    function loadDirectory(node) {
        if (!node || !node.isDirectory || node.isSymbolicLink || node.loaded)
            return
        const children = directoryRecords(node.path)
        if (children === null)
            return
        try {
            if (root.uncheckedPaths.indexOf(node.path) >= 0) {
                markUncheckedSubtree(children)
            }
            treeNodes = cloneWithChildren(treeNodes, node.path, children)
        } catch (error) {
            root.directoryLoadFailed(node.path, String(error))
        }
    }

    function resetRoots() {
        if (ready) {
            refresh()
            return
        }
        treeNodes = rootsFromPaths(rootPaths)
        const nextExpanded = ({})
        if (treeNodes.length > 0)
            nextExpanded[treeNodes[0].path] = true
        expandedKeys = nextExpanded
    }

    onRootPathsChanged: resetRoots()
    onFilterChanged: {
        const normalized = String(filter || "").trim()
        if (normalized !== filter) {
            filter = normalized
            return
        }
        if (ready)
            refresh()
    }
    onExpandedKeysChanged: syncTreeState()
    onSelectedPathChanged: syncTreeState()
    onUncheckedPathsChanged: syncTreeState()
    Component.onCompleted: {
        ready = true
        refresh()
    }

    TreeList {
        id: tree
        anchors.fill: parent
        nodes: root.treeNodes
        expandedKeys: root.expandedKeys
        checkboxesEnabled: root.checkboxesEnabled
        defaultChecked: true
        checkedKeys: root.checkedKeyMap()
        selectedKey: root.selectedPath
        deleteEnabled: root.deleteEnabled
        labelProvider: function(node) {
            return root.labelForPath ? root.labelForPath(node.path, node.isDirectory) : node.name
        }
        rowColorProvider: function(node) {
            return root.colorForPath ? root.colorForPath(node.path, node.isDirectory,
                                                        root.uncheckedPaths.indexOf(node.path) < 0)
                                     : "transparent"
        }

        onExpandedChanged: (key, node, expanded) => {
            if (node.isSymbolicLink)
                return
            const next = Object.assign({}, root.expandedKeys || ({}), tree.expandedKeys || ({}))
            next[key] = expanded
            root.expandedKeys = next
            tree.expandedKeys = next
            if (root.pendingClickPath === key)
                root.pendingClickExpansionHandled = true
            if (expanded)
                root.loadDirectory(node)
        }
        onSelectedKeyChanged: {
            if (selectedKey !== root.selectedPath)
                root.selectedPath = selectedKey
        }
        onNodeClicked: (node) => {
            root.selectedPath = node.path
            root.pathSelected(node.path)
            if (root.singleClickExpands && node.isDirectory) {
                const path = node.path
                root.pendingClickPath = path
                root.pendingClickExpansionHandled = false
                Qt.callLater(() => {
                    if (root.pendingClickPath !== path)
                        return
                    const handled = root.pendingClickExpansionHandled
                    root.pendingClickPath = ""
                    root.pendingClickExpansionHandled = false
                    if (!handled)
                        root.toggleExpandedPath(path)
                })
            }
        }
        onNodeActivated: (node) => {
            if (node.isFile || node.isSymbolicLink)
                root.fileActivated(node.path)
        }
        onCheckedChanged: (key, node, checked) => {
            root.setPathChecked(node.path, checked)
            root.pathChecked(node.path, checked)
        }
        onDeleteRequested: (node) => {
            root.deleteRequested(node.path)
        }
    }
}
