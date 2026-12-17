import QtQuick

// Small profile images need an antialiased edge; a MultiEffect mask becomes
// visibly stepped at avatar sizes around 25px.
Item {
    id: control

    property url source: ""
    property color borderColor: "transparent"
    property real borderWidth: 0

    implicitWidth: 25
    implicitHeight: 25

    Canvas {
        id: imageCanvas
        anchors.fill: parent
        antialiasing: true

        property string loadedSource: ""
        property size loadedSize: Qt.size(0, 0)

        function loadAvatarSource() {
            const imageUrl = control.source.toString()
            if (width <= 0 || height <= 0)
                return

            const pixelSize = Qt.size(
                Math.max(1, Math.ceil(width * Screen.devicePixelRatio)),
                Math.max(1, Math.ceil(height * Screen.devicePixelRatio)))
            if (imageUrl === loadedSource
                    && pixelSize.width === loadedSize.width
                    && pixelSize.height === loadedSize.height) {
                requestPaint()
                return
            }

            if (loadedSource.length > 0)
                unloadImage(loadedSource)
            loadedSource = imageUrl
            loadedSize = pixelSize
            if (imageUrl.length > 0)
                loadImage(imageUrl, pixelSize)
            requestPaint()
        }

        onImageLoaded: requestPaint()
        onWidthChanged: loadAvatarSource()
        onHeightChanged: loadAvatarSource()
        Component.onCompleted: loadAvatarSource()

        onPaint: {
            const context = getContext("2d")
            context.reset()
            context.clearRect(0, 0, width, height)

            const diameter = Math.min(width, height)
            if (diameter <= 0)
                return

            context.beginPath()
            context.arc(width / 2, height / 2, Math.max(0.5, diameter / 2 - 0.5),
                        0, Math.PI * 2)
            context.closePath()
            context.clip()

            const imageUrl = control.source.toString()
            if (imageUrl.length > 0 && isImageLoaded(imageUrl))
                context.drawImage(imageUrl, 0, 0, width, height)
        }
    }

    Rectangle {
        anchors.fill: parent
        visible: control.borderWidth > 0
        radius: width / 2
        color: "transparent"
        border.width: control.borderWidth
        border.color: control.borderColor
        antialiasing: true
    }

    onSourceChanged: imageCanvas.loadAvatarSource()
}
