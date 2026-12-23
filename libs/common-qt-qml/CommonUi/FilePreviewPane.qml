import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts
import QtQuick.Window
import QtQuick.Pdf as Pdf
import CommonUi
import Watchers.Native 1.0 as Native

// QML port of CommonUi::FilePreviewPane. File access is supplied by the host:
// textProvider(path, maxBytes, callback) must return
// { kind: "text"|"binary"|"video"|"error", text?, syntaxDefinition?, message? }
// and may return a cancellation function. In particular, kind="video" lets a
// host distinguish a transport stream from TypeScript with the same suffix.
// videoFrameProvider(path, seconds, maxDimension, callback) returns
// { imageSource?, canvasColor?, error? } and may also return a cancellation
// function. Both providers may instead return a Promise for the same result.
// The bounded text and video-frame providers are host responsibilities; this
// component does not pretend that QML can read bounded local files or decode
// video frames without a bridge.
Item {
    id: control

    property string mode: "message" // message | text | image | video | pdf | directory
    property string title: ""
    property string text: ""
    property url imageSource: ""
    property string message: ""
    property var directoryNodes: []
    property string currentFilePath: ""
    property string placeholderText: qsTr("Select a file to preview")
    property bool headerVisible: true
    property bool lineNumbersVisible: true
    property int textSampleLimit: 256 * 1024
    property var textProvider: null
    property var videoFrameProvider: null
    property bool nativeProvidersEnabled: true
    property var directoryProvider: null
    property var openFileProvider: null
    // Optional host override: copyProvider(previewText, currentFilePath) returns
    // false on failure. Otherwise the bounded text sample is copied through
    // NativeClipboard; copying an entire source file needs a host implementation.
    property var copyProvider: null
    property color imageCanvasColor: "transparent"
    property string copyTooltip: ""

    readonly property bool loading: mode === "message"
            && (message === qsTr("Loading text preview…")
                || message === qsTr("Loading image…")
                || message === qsTr("Loading PDF preview…")
                || message === qsTr("Loading video preview…"))
            || (mode === "pdf" && previewPdfDocument
                && previewPdfDocument.status === Pdf.PdfDocument.Loading)
    readonly property alias textEditor: editor
    readonly property alias directoryTree: fileTree
    readonly property alias staticDirectoryTree: staticTree
    readonly property alias copyButton: copyAction
    readonly property var previewPdfDocument: previewPdfLoader.item ? previewPdfLoader.item.document : null
    readonly property alias previewImage: previewImageItem
    readonly property alias fullscreenWindow: previewFullscreenWindow

    property string syntaxLanguage: ""
    property url videoFrameSource: ""
    property string _textForCopy: ""
    property string _directoryRoot: ""
    property string _nativeVideoRequestId: ""
    property int _requestSerial: 0
    property var _cancelRequest: null
    property url _pdfSource: ""
    property bool _tryTextFallback: false
    property string _fallbackPath: ""
    property bool _fullscreenOpen: false
    property string _fullscreenMode: ""
    property string _fullscreenText: ""
    property string _fullscreenSyntax: ""
    property url _fullscreenImageSource: ""
    property url _fullscreenPdfSource: ""

    signal openFullscreenRequested()
    signal copySucceeded(string copiedText)
    signal copyFailed(string reason)
    signal fileActivated(string path)
    signal providerError(string path, string reason)

    implicitWidth: 280
    implicitHeight: 240
    clip: true

    function fileName(path) {
        const parts = String(path || "").replace(/\\/g, "/").split("/")
        return parts.length > 0 ? parts[parts.length - 1] : String(path || "")
    }

    function suffix(path) {
        let value = String(path || "").split(/[?#]/)[0].replace(/\\/g, "/")
        value = value.replace(/\.!qB$/i, "")
        const dot = value.lastIndexOf(".")
        return dot < 0 ? "" : value.slice(dot + 1).toLowerCase()
    }

    function localUrl(path) {
        const value = String(path || "")
        if (/^(file|qrc|https?|data):/i.test(value))
            return value
        if (value.startsWith("/"))
            return Qt.url("file://" + encodeURI(value))
        return Qt.resolvedUrl(value)
    }

    function cancelPendingRequest() {
        ++_requestSerial
        _nativeVideoRequestId = ""
        if (typeof _cancelRequest === "function") {
            try {
                _cancelRequest()
            } catch (error) {
                console.warn("FilePreviewPane provider cancellation failed:", error)
            }
        }
        _cancelRequest = null
    }

    function resetCopyFeedback() {
        copyTooltip = ""
        copyButton.reset()
    }

    function invokeProvider(provider, args, requestId, onResult) {
        let finished = false
        const finish = function(result) {
            if (finished || requestId !== _requestSerial)
                return
            finished = true
            _cancelRequest = null
            onResult(result || ({}))
        }

        try {
            const returned = provider.apply(null, args.concat([finish]))
            if (returned && typeof returned.then === "function") {
                returned.then(finish).catch(function(error) {
                    finish({ kind: "error", error: String(error), message: String(error) })
                })
            } else if (!finished && typeof returned === "function") {
                _cancelRequest = returned
            } else if (returned !== undefined) {
                finish(returned)
            }
        } catch (error) {
            finish({ kind: "error", error: String(error), message: String(error) })
        }
    }

    function clear() {
        cancelPendingRequest()
        currentFilePath = ""
        title = ""
        text = ""
        syntaxLanguage = ""
        imageSource = ""
        videoFrameSource = ""
        _pdfSource = ""
        _textForCopy = ""
        _directoryRoot = ""
        directoryNodes = []
        _tryTextFallback = false
        _fallbackPath = ""
        mode = "message"
        message = placeholderText
        resetCopyFeedback()
    }

    function showMessage(value) {
        cancelPendingRequest()
        _tryTextFallback = false
        _fallbackPath = ""
        text = ""
        syntaxLanguage = ""
        imageSource = ""
        videoFrameSource = ""
        _textForCopy = ""
        directoryNodes = []
        _directoryRoot = ""
        message = String(value || "")
        mode = "message"
        resetCopyFeedback()
    }

    function showText(value, definition) {
        cancelPendingRequest()
        currentFilePath = ""
        title = ""
        text = String(value || "")
        syntaxLanguage = String(definition || "")
        _textForCopy = text
        imageSource = ""
        videoFrameSource = ""
        _pdfSource = ""
        directoryNodes = []
        _directoryRoot = ""
        message = ""
        mode = "text"
        resetCopyFeedback()
    }

    function showImage(source, canvasColor) {
        cancelPendingRequest()
        _tryTextFallback = false
        _fallbackPath = ""
        imageCanvasColor = canvasColor === undefined ? "transparent" : canvasColor
        imageSource = localUrl(source)
        videoFrameSource = ""
        _pdfSource = ""
        text = ""
        syntaxLanguage = ""
        _textForCopy = ""
        directoryNodes = []
        _directoryRoot = ""
        message = ""
        mode = "image"
        resetCopyFeedback()
    }

    function showDirectory(path, nodes) {
        cancelPendingRequest()
        currentFilePath = String(path || "")
        title = fileName(currentFilePath)
        text = ""
        syntaxLanguage = ""
        imageSource = ""
        videoFrameSource = ""
        _pdfSource = ""
        _textForCopy = ""
        message = ""
        _directoryRoot = currentFilePath
        directoryNodes = nodes || []
        mode = "directory"
        resetCopyFeedback()
    }

    function showFile(path) {
        const filePath = String(path || "")
        if (filePath.length === 0) {
            clear()
            return
        }

        cancelPendingRequest()
        currentFilePath = filePath
        title = fileName(filePath)
        text = ""
        syntaxLanguage = ""
        imageSource = ""
        videoFrameSource = ""
        _pdfSource = ""
        _textForCopy = ""
        directoryNodes = []
        _directoryRoot = ""
        message = ""
        _tryTextFallback = false
        _fallbackPath = ""
        resetCopyFeedback()

        const extension = suffix(filePath)
        if (extension === "pdf") {
            mode = "pdf"
            _pdfSource = localUrl(filePath)
            return
        }

        const videos = ["mp4", "mkv", "avi", "mov", "webm", "flv", "wmv",
                        "m4v", "ts", "m2ts", "mts", "mpg", "mpeg", "vob", "ogv", "3gp"]
        if (videos.indexOf(extension) >= 0 && extension !== "ts" && extension !== "mts") {
            startVideoPreview(filePath)
            return
        }

        // Cover the built-in Qt image formats and common KDE image-format
        // plugins. Unsupported or unknown suffixes go straight to the bounded
        // text provider so ordinary documents do not produce image-loader errors.
        const images = ["png", "jpg", "jpeg", "gif", "bmp", "webp", "svg", "svgz", "tif", "tiff",
                        "ico", "icns", "wbmp", "pbm", "pgm", "ppm", "xbm", "xpm", "ani", "avif",
                        "dds", "eps", "exr", "fits", "heif", "heic", "jp2", "j2k", "jxl", "jxr",
                        "kra", "ora", "pcx", "pfm", "pic", "psd", "pxr", "qoi", "ras", "raw",
                        "rgb", "sgi", "sct", "tga", "tim", "xcf"]
        if (images.indexOf(extension) >= 0) {
            _tryTextFallback = true
            _fallbackPath = filePath
            imageCanvasColor = "transparent"
            imageSource = localUrl(filePath)
            mode = "image"
            message = ""
            return
        }

        const texts = ["txt", "md", "markdown", "rst", "log", "csv", "tsv", "json", "jsonc",
                       "yaml", "yml", "toml", "ini", "conf", "cfg", "xml", "html", "htm",
                       "css", "scss", "less", "js", "mjs", "cjs", "jsx", "ts", "mts", "tsx",
                       "qml", "py", "pyi", "pyw", "rs", "go", "c", "h", "cc", "cpp", "cxx",
                       "hpp", "hh", "hxx", "java", "kt", "kts", "swift", "cs", "fs", "fsi",
                       "fsx", "vb", "sql", "sh", "bash", "zsh", "fish", "rb", "php", "lua",
                       "pl", "r", "m", "mm", "cmake", "make", "pro", "pri", "diff", "patch",
                       "desktop", "service", "properties", "po", "pot", "gradle", "vue", "svelte",
                       "dart", "ex", "exs", "erl", "hrl", "hs", "lhs", "elm", "clj", "cljs",
                       "cljc", "edn", "tex", "bib", "dockerfile"]
        if (texts.indexOf(extension) >= 0) {
            startTextPreview(filePath)
            return
        }
        startTextPreview(filePath)
    }

    function startTextPreview(path) {
        cancelPendingRequest()
        const requestId = _requestSerial
        message = qsTr("Loading text preview…")
        mode = "message"
        if (typeof textProvider !== "function" && !nativeProvidersEnabled) {
            showMessage(qsTr("Text preview needs a host text provider"))
            providerError(path, "No bounded text provider is configured")
            return
        }
        const limit = Math.max(0, Math.floor(textSampleLimit))
        const applyResult = function(result) {
            const kind = String(result.kind || "")
            if (kind === "video") {
                startVideoPreview(path)
            } else if (kind === "binary") {
                showMessage(result.message || qsTr("Binary file preview is not supported"))
            } else if (kind === "error") {
                const reason = String(result.message || result.error || qsTr("Cannot read file"))
                showMessage(reason)
                providerError(path, reason)
            } else if (kind === "text") {
                text = String(result.text || "")
                _textForCopy = text
                syntaxLanguage = String(result.syntaxDefinition || "")
                mode = "text"
                message = ""
            } else {
                const reason = qsTr("Text preview provider returned an unsupported result")
                showMessage(reason)
                providerError(path, reason)
            }
        }

        if (typeof textProvider === "function") {
            invokeProvider(textProvider, [path, limit], requestId, applyResult)
            return
        }

        let result = {}
        try {
            result = nativePreviewReader.readTextFile(path, limit)
        } catch (error) {
            result = { kind: "error", message: qsTr("Cannot read file"), error: String(error) }
        }
        if (requestId === _requestSerial)
            applyResult(result)
    }

    function startVideoPreview(path) {
        cancelPendingRequest()
        const requestId = _requestSerial
        mode = "message"
        message = qsTr("Loading video preview…")
        if (typeof videoFrameProvider !== "function" && !nativeProvidersEnabled) {
            showMessage(qsTr("Video preview needs a host video-frame provider"))
            providerError(path, "No video-frame provider is configured")
            return
        }
        const applyResult = function(result) {
            if (result.error || !result.imageSource) {
                const reason = String(result.error || qsTr("Could not load video preview"))
                showMessage(reason)
                providerError(path, reason)
                return
            }
            imageCanvasColor = result.canvasColor === undefined ? "transparent" : result.canvasColor
            videoFrameSource = localUrl(result.imageSource)
            mode = "video"
            message = ""
        }

        if (typeof videoFrameProvider === "function") {
            invokeProvider(videoFrameProvider, [path, 5, 1024], requestId, applyResult)
            return
        }

        const nativeRequestId = nativePreviewReader.requestVideoFrame(path, 5, 1024)
        if (!nativeRequestId) {
            showMessage(qsTr("Could not load video preview"))
            providerError(path, "Native video frame request could not be started")
            return
        }
        _nativeVideoRequestId = nativeRequestId
        _cancelRequest = function() { nativePreviewReader.cancelVideoFrame(nativeRequestId) }
    }

    function activateFile(path) {
        const filePath = String(path || "")
        fileActivated(filePath)
        if (typeof openFileProvider === "function")
            openFileProvider(filePath)
        else
            Native.NativeShell.openFile(filePath)
    }

    function copyCurrentText() {
        if (mode !== "text")
            return false
        const copied = currentFilePath.length > 0 ? _textForCopy : text
        let success = false
        let failureReason = ""
        try {
            if (typeof copyProvider === "function") {
                success = copyProvider(copied, currentFilePath) !== false
            } else {
                success = Native.NativeClipboard.copyText(copied, "text/plain;charset=utf-8")
            }
        } catch (error) {
            success = false
            failureReason = String(error)
        }
        if (success) {
            copyTooltip = ""
            copyButton.showFeedback(qsTr("Copied!"), 1500)
            copySucceeded(copied)
            return true
        }
        copyButton.showFeedback(qsTr("Copy failed"), 1500)
        copyTooltip = failureReason || qsTr("Clipboard copy failed")
        copyFailed(copyTooltip)
        return false
    }

    function openFullscreen(overrideText, definition) {
        if (mode === "text") {
            const selectedText = overrideText === undefined || overrideText === "" ? text : String(overrideText)
            if (selectedText.length === 0)
                return false
            _fullscreenMode = "text"
            _fullscreenText = selectedText
            _fullscreenSyntax = definition || (selectedText === text ? syntaxLanguage : "")
        } else if (mode === "image" || mode === "video") {
            if (!previewImageItem.source || previewImageItem.status !== Image.Ready)
                return false
            _fullscreenMode = "image"
            _fullscreenImageSource = previewImageItem.source
        } else if (mode === "pdf") {
            _fullscreenMode = "pdf"
            _fullscreenPdfSource = _pdfSource
        } else {
            return false
        }
        _fullscreenOpen = true
        fullscreenWindow.showFullScreen()
        fullscreenWindow.requestActivate()
        openFullscreenRequested()
        return true
    }

    function closeFullscreen() {
        _fullscreenOpen = false
        fullscreenWindow.close()
    }

    function handlePreviewImageError() {
        if (_tryTextFallback && _fallbackPath.length > 0) {
            const path = _fallbackPath
            _tryTextFallback = false
            _fallbackPath = ""
            startTextPreview(path)
        } else if (mode === "image" || mode === "video") {
            showMessage(mode === "video" ? qsTr("Could not load video preview")
                                           : qsTr("Could not load image"))
        }
    }

    Component.onDestruction: cancelPendingRequest()

    Native.NativePreviewReader {
        id: nativePreviewReader
    }

    Connections {
        target: nativePreviewReader

        function onVideoFrameReady(requestId, path, positionSeconds, result) {
            if (requestId !== control._nativeVideoRequestId)
                return
            control._nativeVideoRequestId = ""
            control._cancelRequest = null
            if (path !== control.currentFilePath)
                return
            if (result.error || !result.imageSource) {
                const reason = String(result.error || qsTr("Could not load video preview"))
                control.showMessage(reason)
                control.providerError(path, reason)
                return
            }
            control.imageCanvasColor = result.canvasColor === undefined
                    ? "transparent" : result.canvasColor
            control.videoFrameSource = control.localUrl(result.imageSource)
            control.mode = "video"
            control.message = ""
        }
    }

    Rectangle {
        anchors.fill: parent
        radius: Theme.cardRadius
        color: Theme.surface
        border.width: 1
        border.color: Theme.borderSubtle
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.smallPadding
        spacing: 6

        RowLayout {
            objectName: "previewHeader"
            Layout.fillWidth: true
            visible: control.headerVisible
            spacing: Theme.space4

            Text {
                renderType: Text.NativeRendering
                objectName: "previewTitle"
                Layout.fillWidth: true
                text: control.title
                color: Theme.accentText
                font.family: Theme.fontFamily
                font.pixelSize: Theme.xsFontSize
                font.weight: Font.DemiBold
                elide: Text.ElideMiddle
                textFormat: Text.PlainText
                QQC.ToolTip.visible: titleHover.hovered && control.currentFilePath.length > 0
                QQC.ToolTip.text: control.currentFilePath
                HoverHandler { id: titleHover }
            }

            Button {
                objectName: "previewFullscreenButton"
                visible: control.mode === "image" || control.mode === "video" || control.mode === "pdf"
                compact: true
                variant: "flat"
                text: qsTr("Expand")
                onClicked: control.openFullscreen()
                Accessible.name: qsTr("Open preview fullscreen")
            }

            FeedbackButton {
                id: copyAction
                objectName: "previewCopyButton"
                visible: control.mode === "text"
                compact: true
                text: qsTr("Copy text")
                feedbackText: qsTr("Copied!")
                onClicked: control.copyCurrentText()
                Accessible.name: qsTr("Copy preview text")
                QQC.ToolTip.visible: hovered && control.copyTooltip.length > 0
                QQC.ToolTip.text: control.copyTooltip
            }
        }

        Item {
            id: previewBody
            objectName: "previewBody"
            Layout.fillWidth: true
            Layout.fillHeight: true
            clip: true

            Text {
                renderType: Text.NativeRendering
                objectName: "previewMessage"
                anchors.fill: parent
                anchors.margins: Theme.space12
                visible: control.mode === "message"
                         || (control.mode === "pdf" && control.message.length > 0)
                text: control.mode === "message"
                      ? (control.message.length > 0 ? control.message : control.placeholderText)
                      : control.message
                color: Theme.muted
                font.family: Theme.fontFamily
                font.pixelSize: Theme.smFontSize
                horizontalAlignment: Text.AlignHCenter
                verticalAlignment: Text.AlignVCenter
                wrapMode: Text.Wrap
                textFormat: Text.PlainText
            }

            CodeEditor {
                id: editor
                objectName: "previewTextEditor"
                anchors.fill: parent
                visible: control.mode === "text"
                text: control.text
                readOnly: true
                lineNumbersVisible: control.lineNumbersVisible
                syntaxLanguage: control.syntaxLanguage
                filePath: control.currentFilePath
                wrapLines: true
            }

            FileTree {
                id: fileTree
                objectName: "previewDirectoryTree"
                anchors.fill: parent
                visible: control.mode === "directory" && control.directoryNodes.length === 0
                rootPaths: visible && control._directoryRoot.length > 0 ? [control._directoryRoot] : []
                directoryProvider: control.directoryProvider
                onFileActivated: path => control.activateFile(path)
            }

            TreeList {
                id: staticTree
                objectName: "previewStaticDirectoryTree"
                anchors.fill: parent
                visible: control.mode === "directory" && control.directoryNodes.length > 0
                nodes: control.directoryNodes
                onNodeActivated: node => {
                    if (node && node.path !== undefined && node.isDirectory !== true)
                        control.activateFile(node.path)
                }
            }

            Loader {
                id: previewPdfLoader
                objectName: "previewPdfLoader"
                anchors.fill: parent
                visible: control.mode === "pdf"
                active: control.mode === "pdf" && control._pdfSource.toString().length > 0
                sourceComponent: previewPdfComponent
            }

            Component {
                id: previewPdfComponent

                Item {
                    property alias document: pageDocument

                    Pdf.PdfDocument {
                        id: pageDocument
                        source: control._pdfSource
                        onStatusChanged: status => {
                            if (status === Pdf.PdfDocument.Error && control.mode === "pdf") {
                                control.message = error.length > 0
                                        ? error : qsTr("Could not render PDF preview")
                            }
                        }
                    }

                    Pdf.PdfPageView {
                        objectName: "previewPdfPage"
                        anchors.fill: parent
                        visible: pageDocument.status === Pdf.PdfDocument.Ready
                        document: pageDocument
                        onStatusChanged: {
                            if (status === Image.Error && control.mode === "pdf")
                                control.message = qsTr("Could not render PDF preview")
                        }
                    }
                }
            }

            Flickable {
                id: imageViewport
                objectName: "previewImageViewport"
                anchors.fill: parent
                visible: control.mode === "image" || control.mode === "video"
                clip: true
                contentWidth: width
                contentHeight: height

                Image {
                    id: previewImageItem
                    objectName: "previewImage"
                    anchors.fill: parent
                    source: control.mode === "image" ? control.imageSource
                            : (control.mode === "video" ? control.videoFrameSource : "")
                    asynchronous: true
                    cache: false
                    sourceSize.width: 2048
                    sourceSize.height: 2048
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                    onStatusChanged: {
                        if (status === Image.Error)
                            control.handlePreviewImageError()
                    }
                    Rectangle {
                        anchors.fill: parent
                        z: -1
                        color: control.imageCanvasColor
                    }
                }
            }
        }
    }

    Window {
        id: previewFullscreenWindow
        objectName: "filePreviewFullscreenWindow"
        transientParent: control.Window.window
        modality: Qt.ApplicationModal
        flags: Qt.Dialog
        visible: control._fullscreenOpen
        color: Theme.window
        title: control.title

        onClosing: control._fullscreenOpen = false
        onVisibleChanged: {
            if (visible)
                fullscreenKeys.forceActiveFocus()
        }

        Item {
            id: fullscreenKeys
            anchors.fill: parent
            focus: true
            Keys.priority: Keys.BeforeItem
            Keys.onPressed: event => {
                if (event.key === Qt.Key_Escape || event.key === Qt.Key_Space) {
                    event.accepted = true
                    control.closeFullscreen()
                }
            }

            Rectangle {
                anchors.fill: parent
                color: Theme.window
            }

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.space16
                spacing: Theme.space8

                RowLayout {
                    Layout.fillWidth: true
                    Label {
                        Layout.fillWidth: true
                        text: control.title
                        textStyle: "section"
                        elide: Text.ElideMiddle
                    }
                    Button {
                        compact: true
                        variant: "flat"
                        text: qsTr("Close")
                        onClicked: control.closeFullscreen()
                        Accessible.name: qsTr("Close fullscreen preview")
                    }
                }

                Flickable {
                    id: fullscreenTextViewport
                    objectName: "fullscreenTextViewport"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    visible: control._fullscreenMode === "text"
                    clip: true
                    contentWidth: width
                    contentHeight: paper.height

                    Rectangle {
                        id: paper
                        width: Math.min(794, fullscreenTextViewport.width - Theme.space32)
                        height: width * 1.4142
                        x: Math.max(0, (fullscreenTextViewport.width - width) / 2)
                        radius: Theme.smallRadius
                        color: Theme.surface
                        border.width: 1
                        border.color: Theme.borderSubtle

                        CodeEditor {
                            anchors.fill: parent
                            anchors.margins: Theme.space32
                            text: control._fullscreenText
                            readOnly: true
                            lineNumbersVisible: control.lineNumbersVisible
                            syntaxLanguage: control._fullscreenSyntax
                            filePath: control._fullscreenSyntax.length === 0 ? control.currentFilePath : ""
                            wrapLines: true
                        }
                    }
                }

                Image {
                    objectName: "fullscreenPreviewImage"
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    visible: control._fullscreenMode === "image"
                    source: control._fullscreenImageSource
                    asynchronous: true
                    cache: false
                    sourceSize.width: 4096
                    sourceSize.height: 4096
                    fillMode: Image.PreserveAspectFit
                    smooth: true
                }

                Loader {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    visible: active
                    active: control._fullscreenOpen && control._fullscreenMode === "pdf"
                    sourceComponent: fullscreenPdfComponent
                }

                Component {
                    id: fullscreenPdfComponent

                    Item {
                        property alias document: fullscreenPageDocument

                        Pdf.PdfDocument {
                            id: fullscreenPageDocument
                            source: control._fullscreenPdfSource
                        }

                        Pdf.PdfMultiPageView {
                            anchors.fill: parent
                            document: fullscreenPageDocument
                        }
                    }
                }
            }
        }
    }
}
