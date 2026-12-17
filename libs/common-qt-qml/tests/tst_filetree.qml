import QtQuick
import QtQuick.Window
import QtTest
import CommonUi

TestCase {
    id: testCase
    name: "CommonUiFileTree"

    function create(source) {
        const object = Qt.createQmlObject(source, testCase, "tst_filetree")
        verify(object !== null, "did not instantiate: " + source)
        return object
    }

    function findNode(path, nodes) {
        for (let i = 0; nodes && i < nodes.length; ++i) {
            if (nodes[i].path === path)
                return nodes[i]
            const nested = findNode(path, nodes[i].children || [])
            if (nested)
                return nested
        }
        return null
    }

    function findListView(item) {
        if (!item || item.children === undefined)
            return null
        if (item.model !== undefined && item.currentIndex !== undefined && item.contentY !== undefined)
            return item
        for (let i = 0; i < item.children.length; ++i) {
            const found = findListView(item.children[i])
            if (found)
                return found
        }
        return null
    }

    function test_focusPathLoadsAncestorsAndFallsBackToNearestExistingPath() {
        const tree = create("import CommonUi\nFileTree { width: 320; height: 220; "
                            + "rootPaths: ['/virtual']; "
                            + "directoryProvider: function(path) { "
                            + "if (path === '/virtual') return [{ path: '/virtual/folder', name: 'folder', isDirectory: true, isFile: false }]; "
                            + "if (path === '/virtual/folder') return [{ path: '/virtual/folder/nested', name: 'nested', isDirectory: true, isFile: false }]; "
                            + "return [{ path: '/virtual/folder/nested/present.txt', name: 'present.txt', isDirectory: false, isFile: true }]; } }")
        compare(tree.treeNodes[0].loaded, true)
        let currentPathSignal = ""
        tree.currentPathChanged.connect(() => currentPathSignal = tree.currentPath)
        verify(tree.focusPath("/virtual/folder"))
        compare(tree.currentPath, "/virtual/folder")
        verify(tree.expandedKeys["/virtual/folder"])
        verify(findNode("/virtual/folder", tree.treeNodes).loaded)
        verify(tree.focusPath("/virtual/folder/nested/missing.txt"))
        compare(tree.selectedPath, "/virtual/folder/nested")
        compare(currentPathSignal, "/virtual/folder/nested")
        verify(tree.expandedKeys["/virtual"])
        verify(tree.expandedKeys["/virtual/folder"])
        verify(tree.expandedKeys["/virtual/folder/nested"])
        verify(findNode("/virtual/folder/nested/present.txt", tree.treeNodes) !== null)
        verify(tree.focusPath("/virtual/folder/nested/present.txt", false))
        compare(tree.selectedPath, "/virtual/folder/nested")
        verify(!tree.focusPath("/outside/file.txt"))
        tree.destroy()
    }

    function test_refreshReloadsExpandedDirectoriesAndKeepsCurrentPath() {
        const host = create("import QtQuick\nimport CommonUi\n"
                            + "Item { id: host; property bool includeNew: false; "
                            + "FileTree { id: tree; width: 320; height: 220; "
                            + "rootPaths: ['/virtual']; "
                            + "directoryProvider: function(path) { "
                            + "if (path === '/virtual') return [{ path: '/virtual/folder', name: 'folder', isDirectory: true, isFile: false }]; "
                            + "let rows = [{ path: '/virtual/folder/current.txt', name: 'current.txt', isDirectory: false, isFile: true }]; "
                            + "if (host.includeNew) rows.push({ path: '/virtual/folder/new.txt', name: 'new.txt', isDirectory: false, isFile: true }); "
                            + "return rows; } } property alias fileTree: tree }")
        const tree = host.fileTree
        verify(tree.focusPath("/virtual/folder/current.txt"))
        compare(tree.currentPath, "/virtual/folder/current.txt")
        host.includeNew = true
        tree.refresh()
        compare(tree.currentPath, "/virtual/folder/current.txt")
        verify(findNode("/virtual/folder/new.txt", tree.treeNodes) !== null)
        verify(tree.expandedKeys["/virtual"])
        verify(tree.expandedKeys["/virtual/folder"])
        host.destroy()
    }

    function test_filterIncludesMatchingDescendantsAndTheirAncestors() {
        const tree = create("import CommonUi\nFileTree { width: 320; height: 220; "
                            + "rootPaths: ['/virtual']; "
                            + "directoryProvider: function(path) { "
                            + "if (path === '/virtual') return ["
                            + "{ path: '/virtual/Parent', name: 'Parent', isDirectory: true, isFile: false },"
                            + "{ path: '/virtual/Link', name: 'Link', isDirectory: true, isFile: false, isSymbolicLink: true },"
                            + "{ path: '/virtual/unrelated.txt', name: 'unrelated.txt', isDirectory: false, isFile: true }]; "
                            + "if (path === '/virtual/Link') throw new Error('symlink target must not be enumerated'); "
                            + "if (path === '/virtual/Parent') return [{ path: '/virtual/Parent/Child', name: 'Child', isDirectory: true, isFile: false }]; "
                            + "return [{ path: '/virtual/Parent/Child/Needle.txt', name: 'Needle.txt', isDirectory: false, isFile: true },"
                            + "{ path: '/virtual/Parent/Child/other.txt', name: 'other.txt', isDirectory: false, isFile: true }]; } }")
        let loadFailures = 0
        tree.directoryLoadFailed.connect(() => loadFailures += 1)
        tree.setFilter(" NEEDLE ")
        compare(tree.filter, "NEEDLE")
        compare(tree.treeNodes.length, 1)
        compare(tree.treeNodes[0].children.length, 1)
        compare(tree.treeNodes[0].children[0].name, "Parent")
        compare(tree.treeNodes[0].children[0].children[0].name, "Child")
        compare(tree.treeNodes[0].children[0].children[0].children[0].name, "Needle.txt")
        compare(tree.treeNodes[0].children[0].children[0].children.length, 1)
        compare(loadFailures, 0)

        tree.filter = "not-present"
        compare(tree.treeNodes.length, 0)
        tree.setFilter("")
        compare(tree.treeNodes.length, 1)
        compare(tree.treeNodes[0].children.length, 3)
        const symlink = findNode("/virtual/Link", tree.treeNodes)
        verify(symlink !== null)
        verify(symlink.isDirectory)
        verify(symlink.isSymbolicLink)
        verify(symlink.loaded)
        verify(!symlink.hasChildren)
        verify(tree.focusPath("/virtual/Link/Needle.txt"))
        compare(tree.selectedPath, "/virtual/Link")
        verify(!tree.expandedKeys["/virtual/Link"])
        compare(loadFailures, 0)
        tree.destroy()
    }

    function test_singleClickExpansionMatchesTheNativeTreeOption() {
        const host = create("import QtQuick.Window\nimport CommonUi\n"
                            + "Window { width: 360; height: 220; visible: true; "
                            + "FileTree { id: tree; anchors.fill: parent; rootPaths: ['/virtual']; "
                            + "directoryProvider: function(path) { "
                            + "if (path === '/virtual') return [{ path: '/virtual/folder', name: 'folder', isDirectory: true, isFile: false }]; "
                            + "return [{ path: '/virtual/folder/item.txt', name: 'item.txt', isDirectory: false, isFile: true }]; } } "
                            + "property alias fileTree: tree }")
        const tree = host.fileTree
        wait(30)
        const list = findListView(tree)
        verify(list !== null, "FileTree should contain its TreeList view")
        verify(tree.singleClickExpands, "single-click expansion follows LazyFileTreeWidget's default")

        mouseClick(list, list.width * 0.8, Theme.listRowHeightMedium * 1.5)
        wait(20)
        verify(tree.expandedKeys["/virtual/folder"])
        verify(findNode("/virtual/folder/item.txt", tree.treeNodes) !== null)

        tree.singleClickExpands = false
        tree.toggleExpandedPath("/virtual/folder")
        verify(!tree.expandedKeys["/virtual/folder"])
        mouseClick(list, list.width * 0.8, Theme.listRowHeightMedium * 1.5)
        wait(20)
        verify(!tree.expandedKeys["/virtual/folder"])
        host.destroy()
    }
}
