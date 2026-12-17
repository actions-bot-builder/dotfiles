import QtQuick
import QtQuick.Window
import QtTest

TestCase {
    id: testCase
    name: "CommonUiFilePreviewPane"
    when: windowShown

    Window {
        id: hostWindow
        visible: true
        width: 640
        height: 480

        Item {
            id: hostContent
            anchors.fill: parent
        }
    }

    function createPane(properties) {
        const component = Qt.createComponent(Qt.resolvedUrl("../CommonUi/FilePreviewPane.qml"))
        if (component.status === Component.Loading)
            tryVerify(() => component.status !== Component.Loading, 3000)
        verify(component.status === Component.Ready, component.errorString())
        const options = Object.assign({ width: 520, height: 340 }, properties || ({}))
        const pane = component.createObject(hostContent, options)
        verify(pane !== null, component.errorString())
        wait(20)
        return pane
    }

    function test_fileTextUsesBoundedProviderAndCopiesPreviewOnly() {
        let providerPath = ""
        let providerLimit = -1
        let copiedText = ""
        let copiedPath = ""
        const pane = createPane({
            textSampleLimit: 8192,
            textProvider: function(path, maxBytes, done) {
                providerPath = path
                providerLimit = maxBytes
                done({ kind: "text", text: "first line\nsecond line" })
            },
            copyProvider: function(value, path) {
                copiedText = value
                copiedPath = path
                return true
            }
        })

        pane.showFile("/virtual/notes.md")
        compare(providerPath, "/virtual/notes.md")
        compare(providerLimit, 8192)
        compare(pane.mode, "text")
        compare(pane.currentFilePath, "/virtual/notes.md")
        compare(pane.title, "notes.md")
        compare(pane.textEditor.text, "first line\nsecond line")
        verify(pane.textEditor.readOnly)
        verify(pane.textEditor.lineNumbersVisible)
        verify(pane.copyCurrentText())
        compare(copiedText, "first line\nsecond line")
        compare(copiedPath, "/virtual/notes.md")

        pane.showText("inline text", "JSON")
        compare(pane.currentFilePath, "")
        compare(pane.title, "")
        compare(pane.syntaxLanguage, "JSON")
        compare(pane.text, "inline text")
        pane.destroy()
    }

    function test_staleTextProviderCompletionIsIgnoredAndCancelled() {
        const completions = ({})
        let cancelCount = 0
        const pane = createPane({
            textProvider: function(path, maxBytes, done) {
                completions[path] = done
                return function() { ++cancelCount }
            }
        })

        pane.showFile("/virtual/first.txt")
        pane.showFile("/virtual/second.txt")
        compare(cancelCount, 1)
        completions["/virtual/first.txt"]({ kind: "text", text: "stale" })
        compare(pane.mode, "message")
        completions["/virtual/second.txt"]({ kind: "text", text: "current" })
        compare(pane.mode, "text")
        compare(pane.text, "current")
        pane.destroy()
    }

    function test_binaryFilesAndMissingTextProviderHaveVisibleMessages() {
        const pane = createPane({
            textProvider: function(path, maxBytes, done) {
                done({ kind: "binary" })
            }
        })
        pane.showFile("/virtual/archive.txt")
        compare(pane.mode, "message")
        compare(pane.message, "Binary file preview is not supported")
        pane.textProvider = null
        pane.nativeProvidersEnabled = false
        pane.showFile("/virtual/readme.txt")
        compare(pane.mode, "message")
        compare(pane.message, "Text preview needs a host text provider")
        pane.destroy()
    }

    function test_defaultNativeReaderLoadsBoundedTextFromLocalFile() {
        const pane = createPane({ textSampleLimit: 160 })
        const path = Qt.resolvedUrl("../README.md").toString()
        pane.showFile(path)
        compare(pane.mode, "text")
        compare(pane.currentFilePath, path)
        verify(pane.text.length > 0)
        verify(pane.text.length <= 160)
        verify(pane.textEditor.readOnly)
        pane.destroy()
    }

    function test_unknownSuffixUsesBoundedTextProviderWithoutImageGuessing() {
        let requestedPath = ""
        const pane = createPane({
            textProvider: function(path, maxBytes, done) {
                requestedPath = path
                done({ kind: "text", text: "unknown suffix content" })
            }
        })
        pane.showFile("/virtual/unknown.format")
        tryCompare(pane, "mode", "text", 3000)
        compare(requestedPath, "/virtual/unknown.format")
        compare(pane.text, "unknown suffix content")
        pane.destroy()
    }

    function test_imageCanOpenAndCloseFullscreen() {
        const pane = createPane()
        const svg = "data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='8' height='8'%3E%3Crect width='8' height='8' fill='red'/%3E%3C/svg%3E"
        pane.showImage(svg, "white")
        tryCompare(pane.previewImage, "status", Image.Ready, 3000)
        verify(pane.openFullscreen())
        verify(pane.fullscreenWindow.visible)
        pane.closeFullscreen()
        verify(!pane.fullscreenWindow.visible)
        pane.destroy()
    }

    function test_ambiguousTransportStreamUsesVideoFrameProviderContract() {
        let requestedPath = ""
        let requestedTime = -1
        let requestedSize = -1
        const pane = createPane({
            textProvider: function(path, maxBytes, done) {
                done({ kind: "video" })
            },
            videoFrameProvider: function(path, seconds, maxDimension, done) {
                requestedPath = path
                requestedTime = seconds
                requestedSize = maxDimension
                done({ imageSource: "data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='8' height='8'%3E%3Crect width='8' height='8' fill='red'/%3E%3C/svg%3E" })
            }
        })

        pane.showFile("/virtual/capture.ts")
        compare(requestedPath, "/virtual/capture.ts")
        compare(requestedTime, 5)
        compare(requestedSize, 1024)
        compare(pane.mode, "video")
        compare(String(pane.videoFrameSource), "data:image/svg+xml,%3Csvg xmlns='http://www.w3.org/2000/svg' width='8' height='8'%3E%3Crect width='8' height='8' fill='red'/%3E%3C/svg%3E")
        pane.destroy()
    }

    function test_directoryTreeAndFullscreenTextExposeHostActions() {
        let openedPath = ""
        const pane = createPane({
            directoryProvider: function(path) {
                if (path === "/virtual")
                    return [{ path: "/virtual/readme.txt", name: "readme.txt", isDirectory: false, isFile: true }]
                return []
            },
            openFileProvider: function(path) { openedPath = path },
            textProvider: function(path, maxBytes, done) {
                done({ kind: "text", text: "preview content" })
            }
        })

        pane.showDirectory("/virtual")
        compare(pane.mode, "directory")
        compare(pane.directoryTree.treeNodes.length, 1)
        compare(pane.directoryTree.treeNodes[0].children[0].path, "/virtual/readme.txt")
        pane.activateFile("/virtual/readme.txt")
        compare(openedPath, "/virtual/readme.txt")

        pane.showFile("/virtual/readme.txt")
        let fullscreenRequests = 0
        pane.openFullscreenRequested.connect(() => ++fullscreenRequests)
        verify(pane.openFullscreen())
        compare(fullscreenRequests, 1)
        verify(pane.fullscreenWindow.visible)
        pane.closeFullscreen()
        verify(!pane.fullscreenWindow.visible)
        pane.clear()
        compare(pane.mode, "message")
        compare(pane.message, pane.placeholderText)
        compare(pane.currentFilePath, "")
        pane.destroy()
    }

    function test_pdfLoadFailureIsVisibleAndClearResetsPath() {
        const pane = createPane()
        pane.showFile("/virtual/document.pdf")
        compare(pane.mode, "pdf")
        compare(pane.currentFilePath, "/virtual/document.pdf")
        compare(pane.title, "document.pdf")
        tryVerify(() => pane.message.length > 0, 3000)
        verify(pane.message.length > 0)
        pane.clear()
        compare(pane.currentFilePath, "")
        compare(pane.mode, "message")
        pane.destroy()
    }
}
