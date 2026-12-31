import QtQuick

// The shared recessed content panel: the dark surface and inset shade used by
// list panes and editors, matching QWidget CommonUi::Panel.
Rectangle {
    id: root

    color: Theme.surface
    radius: Theme.radius
    clip: true

    InsetShadow {
        anchors.fill: parent
        topOpacity: 0.09
        bottomOpacity: 0.11
        sideOpacity: 0.04
    }
}
