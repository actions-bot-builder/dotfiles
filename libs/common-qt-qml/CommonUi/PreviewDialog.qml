import QtQuick
import QtQuick.Window

// Full-parent image preview equivalent to CommonUi::PreviewDialog. Put this
// item near the root of the host scene so it can cover the whole window.
Item {
    id: control

    property url imageSource: ""
    readonly property bool isOpen: visible
    readonly property real maxImageWidth: Math.min(width * 0.82, 960)
    readonly property real maxImageHeight: Math.min(height * 0.88, 1100)
    readonly property real previewImageWidth: image.implicitWidth > 0 && image.implicitHeight > 0
            ? image.implicitWidth * Math.min(maxImageWidth / image.implicitWidth,
                                             maxImageHeight / image.implicitHeight)
            : 0
    readonly property real previewImageHeight: image.implicitWidth > 0 && image.implicitHeight > 0
            ? image.implicitHeight * Math.min(maxImageWidth / image.implicitWidth,
                                              maxImageHeight / image.implicitHeight)
            : 0
    readonly property alias previewImage: image
    readonly property alias previewFrame: frame
    readonly property var hostWindow: Window.window

    property string _closeReason: ""

    signal previewOpened()
    signal previewClosed(string reason)

    anchors.fill: parent
    z: 10000
    visible: false
    focus: visible

    // Like the C++ static helper, the source may be provided when showing or
    // assigned beforehand and reused after closing the preview.
    function showPreview(source) {
        const nextSource = source === undefined ? imageSource : source
        if (nextSource === undefined || nextSource === null || String(nextSource).length === 0)
            return false

        imageSource = nextSource
        _closeReason = ""
        if (!visible)
            visible = true
        else
            forceActiveFocus()
        return true
    }

    function closePreview(reason) {
        if (!visible)
            return false
        _closeReason = reason || "programmatic"
        visible = false
        return true
    }

    onVisibleChanged: {
        if (visible) {
            forceActiveFocus()
            previewOpened()
        } else {
            previewClosed(_closeReason || "programmatic")
            _closeReason = ""
        }
    }

    Keys.enabled: visible
    Keys.onPressed: function(event) {
        if (event.key === Qt.Key_Escape) {
            event.accepted = true
            closePreview("escape")
        }
    }

    Connections {
        target: control.hostWindow
        enabled: control.visible && control.hostWindow !== null

        function onActiveChanged() {
            if (!control.hostWindow.active)
                control.closePreview("window-deactivated")
        }

        function onVisibleChanged() {
            if (!control.hostWindow.visible)
                control.closePreview("window-deactivated")
        }
    }

    Rectangle {
        anchors.fill: parent
        color: Qt.rgba(0, 0, 0, 185 / 255)

    }

    Rectangle {
        id: frame
        anchors.centerIn: parent
        width: control.previewImageWidth + 8
        height: control.previewImageHeight + 8
        radius: 10
        color: Qt.rgba(0, 0, 0, 110 / 255)

        Image {
            id: image
            anchors.centerIn: parent
            width: control.previewImageWidth
            height: control.previewImageHeight
            source: control.imageSource
            fillMode: Image.PreserveAspectFit
            asynchronous: true
            cache: false
        }

    }

    // The C++ dialog closes on any mouse press, including one over the image.
    // Dismissing is not a pointer affordance; the backdrop keeps the arrow.
    // click-cursor: exempt
    MouseArea {
        anchors.fill: parent
        z: 1
        onPressed: control.closePreview("click")
    }
}
