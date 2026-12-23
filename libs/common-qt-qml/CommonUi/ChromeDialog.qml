import QtQuick
import QtQuick.Controls as QQC

// An in-app dialog framed like the application window: the same 24px titlebar,
// title, icon and control cells as `ClientWindowChrome`, with the dialog's
// content below the bar. The C++ dialogs are `QDialog`s that carry the shared
// chrome (`CommonUi::applyDialogChrome`), so an internal dialog reads as a
// window of this app rather than as a platform sheet.
//
//     ChromeDialog {
//         heading: "Issues"
//         width: 480
//         height: 320
//         ColumnLayout { ... }
//         footer: RowLayout { ... }
//     }
QQC.Dialog {
    id: dialog

    property string heading: ""

    modal: true
    // The titlebar is painted by the chrome in `background`; the content starts
    // under it, at the bar's height plus this dialog's own inset.
    topPadding: Tokens.windowTitlebarHeight + Theme.space12
    padding: Theme.space12

    background: ClientWindowChrome {
        title: dialog.heading
        maximized: false
        onCloseRequested: dialog.reject()
        onMinimizeRequested: dialog.reject()
        onMaximizeRequested: dialog.reject()
    }
}
