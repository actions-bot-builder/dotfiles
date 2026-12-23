import QtQuick

// Bands approximate the QProxyStyle inset shadow in the Qt Quick scene graph.
Item {
    id: shadow

    required property real topOpacity
    required property real bottomOpacity
    property real sideOpacity: 0

    clip: true

    Rectangle {
        width: shadow.width
        height: Math.min(5, shadow.height / 2)
        gradient: Gradient {
            GradientStop { position: 0.0; color: Qt.rgba(0, 0, 0, shadow.topOpacity) }
            GradientStop { position: 1.0; color: "transparent" }
        }
    }

    Rectangle {
        visible: shadow.sideOpacity > 0
        width: Math.min(5, shadow.width / 2)
        y: 5
        height: Math.max(0, shadow.height - 5)
        gradient: Gradient {
            GradientStop { position: 0.0; color: Qt.rgba(0, 0, 0, shadow.sideOpacity) }
            GradientStop { position: 1.0; color: "transparent" }
        }
    }

    Rectangle {
        visible: shadow.sideOpacity > 0
        width: Math.min(5, shadow.width / 2)
        x: shadow.width - width
        y: 5
        height: Math.max(0, shadow.height - 5)
        gradient: Gradient {
            GradientStop { position: 0.0; color: Qt.rgba(0, 0, 0, shadow.sideOpacity) }
            GradientStop { position: 1.0; color: "transparent" }
        }
    }

    Rectangle {
        width: shadow.width
        height: Math.min(10, shadow.height / 2)
        y: shadow.height - height
        gradient: Gradient {
            GradientStop { position: 0.0; color: "transparent" }
            GradientStop { position: 1.0; color: Qt.rgba(0, 0, 0, shadow.bottomOpacity) }
        }
    }
}
