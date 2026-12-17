import QtQuick
import QtQuick.Controls as QQC
import QtQuick.Layouts
import QtQuick.Window
import CommonUi
import style_debugger_rust as App

QQC.ApplicationWindow {
    id: window

    width: 1200
    height: 900
    visible: true
    title: qsTr("Style Debugger — Rust / QML")
    // The shared C++ chrome draws inside a frameless window; the QML port
    // replaces the native titlebar the same way.
    flags: Qt.FramelessWindowHint
    color: "transparent"
    // Quicks' default is the desktop font; the C++ apps set Atkinson on
    // QApplication, so anything that does not name a family inherits the same
    // face here too.
    font.family: Theme.fontFamily
    font.pixelSize: Theme.fontSize

    ClientWindowChrome {
        anchors.fill: parent
        title: window.title
        maximized: window.visibility === Window.Maximized

        onMinimizeRequested: window.showMinimized()
        onMaximizeRequested: window.visibility === Window.Maximized
                             ? window.showNormal() : window.showMaximized()
        onCloseRequested: window.close()

        ColumnLayout {
            anchors.fill: parent
            spacing: 0

            Header {
                title: tabs.currentIndex >= 0 && tabs.currentIndex < tabs.tabs.length
                       ? tabs.tabs[tabs.currentIndex] : ""
                Layout.fillWidth: true
                Layout.margins: Theme.padding
            }

            // The shared TabWidget: pane tabs that open into the framed page
            // below, with the frame's top edge cleared under the selected tab.
            TabPane {
                id: tabs

                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.leftMargin: Theme.padding
                Layout.rightMargin: Theme.padding
                Layout.bottomMargin: Theme.padding

                tabs: [qsTr("Standard Widgets"), qsTr("Views & Delegates"),
                       qsTr("Components"), qsTr("Component Matrix"),
                       qsTr("Dialogs & Toasts"), qsTr("Score Badges & Meters"),
                       qsTr("Theme & Contrast"), qsTr("Editor & Syntax")]

                StandardWidgetsGallery {}
                ViewsDelegatesGallery {}
                CommonComponentsGallery {}
                ComponentMatrixGallery {}
                DialogsToastsGallery {}
                RatingsMetersGallery {}
                ThemeContrastGallery {}
                EditorSyntaxGallery {}
            }

            Rectangle {
                Layout.fillWidth: true
                implicitHeight: 26
                color: Theme.surface

                Rectangle {
                    anchors.top: parent.top
                    anchors.left: parent.left
                    anchors.right: parent.right
                    height: 1
                    color: Theme.borderSubtle
                }

                Label {
                    anchors.fill: parent
                    anchors.leftMargin: Theme.padding
                    anchors.rightMargin: Theme.padding
                    verticalAlignment: Text.AlignVCenter
                    elide: Text.ElideRight
                    text: App.Backend.statusText.length > 0 ? App.Backend.statusText : qsTr("Ready")
                    textStyle: App.Backend.statusIsError ? "danger" : "caption"
                }
            }
        }
    }
}
