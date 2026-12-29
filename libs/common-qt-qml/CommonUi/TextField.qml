import QtQuick
import QtQuick.Templates as T

// drawEditorPanel() in `style_controls.cpp`: a borderless rounded well with a
// focus underline, not an outlined box. At rest the field is @input-idle; the
// pointer lifts it to @input-hover; focus drops it to @input-surface and paints
// a 2px accent underline. An invalid field is tinted with the error colour and
// underlined in @danger-hover; a disabled one sits on the elevated surface with
// no underline.
T.TextField {
    id: control

    /// none | valid | error. `valid` is the shared success ink (what
    /// TextStyles + @success-hover did in the galleries); `error` is
    /// setValidationError().
    property string validation: "none"
    property bool compact: false
    property bool clearButtonEnabled: false
    property string leadingIconName: ""
    property url leadingIconSource: ""
    property string leadingActionAccessibleName: ""
    property string trailingIconName: ""
    property url trailingIconSource: ""
    property string trailingActionAccessibleName: ""
    property bool passwordToggleEnabled: false
    property bool passwordVisible: false
    property int passwordEchoMode: TextInput.Password

    signal cleared()
    signal leadingActionTriggered()
    signal trailingActionTriggered()

    readonly property bool placeholderVisible: control.text.length === 0
                                               && control.placeholderText.length > 0
    readonly property bool invalid: validation === "error"

    font.family: Theme.fontFamily
    font.pixelSize: Theme.fontSize
    font.weight: Theme.fontWeight
    // QWidget text is grid-fitted by the platform engine; Qt Quick's default
    // distance-field renderer is not, which made gallery fields look softer
    // than their C++ counterparts.
    renderType: Text.NativeRendering

    TextMetrics {
        id: labelMetrics
        font: control.font
        text: "Ag"
    }

    implicitWidth: 160
    implicitHeight: compact ? Theme.controlHeight : Math.ceil(labelMetrics.height) + 10
    readonly property int baseHorizontalPadding: compact ? Theme.contractInputPaddingHorizontalCompactPx
                                                         : Theme.contractInputPaddingHorizontalPx
    readonly property int actionButtonSize: compact ? Theme.controlHeight - Tokens.space4
                                                    : Theme.contractButtonIconSizePx + Tokens.space4

    leftPadding: baseHorizontalPadding + (leadingAction.visible ? leadingAction.width + Tokens.space4 : 0)
    rightPadding: baseHorizontalPadding + trailingActions.width
    topPadding: Theme.contractInputPaddingVerticalPx
    bottomPadding: Theme.contractInputPaddingVerticalPx
    placeholderTextColor: Theme.dimText
    color: !control.enabled ? Theme.dimText
                            : (validation === "valid" ? Theme.successHover : Theme.text)
    selectionColor: Theme.selection
    selectedTextColor: Theme.text

    // tintedSurface(colour, amount): the theme background with the tint over it.
    function mix(base, tint, amount) {
        return Qt.rgba(base.r + amount * (tint.r - base.r),
                       base.g + amount * (tint.g - base.g),
                       base.b + amount * (tint.b - base.b), 1)
    }

    readonly property color fillColor: {
        if (!control.enabled)
            return Theme.controlInputDisabled
        if (control.invalid)
            return mix(Theme.window, Theme.danger, Tokens.inputErrorTintAmount)
        if (control.activeFocus)
            return Theme.controlInputFocus
        if (control.hovered)
            return Theme.controlInputHover
        return Theme.controlInputRest
    }

    readonly property color underlineColor: {
        if (!control.enabled)
            return "transparent"
        if (control.invalid)
            return Theme.controlInputUnderlineError
        return control.activeFocus ? Theme.controlInputUnderlineFocus : Theme.controlInputUnderlineRest
    }

    /// The fill's corner radius; the underline clips to its own 2.5px radius
    /// (see EditorUnderline), matching drawEditorUnderline(). `T.TextField` has
    /// no `radius` of its own.
    readonly property real frameRadius: Theme.radius

    background: Item {
        Rectangle {
            anchors.fill: parent
            radius: control.frameRadius
            color: control.fillColor
        }

        // drawEditorUnderline(): an arc that curves up ~2.5px at the ends, not a
        // straight bar. 1px @border at rest, 2px @accent (or @danger-hover) under
        // focus; a disabled field has no underline at all.
        EditorUnderline {
            anchors.fill: parent
            color: control.underlineColor
            thickness: control.activeFocus ? Theme.contractInputUnderlineThicknessFocusedPx : Theme.contractInputUnderlineThicknessRestPx
            radius: Theme.contractInputUnderlineRadiusPx
            visible: control.enabled
        }
    }

    // The optional actions live inside the field well. Their widths are also
    // reserved in the text paddings above, so selection, the caret and the
    // placeholder never sit underneath a button.
    Button {
        id: leadingAction

        anchors.left: parent.left
        anchors.leftMargin: Tokens.space4
        anchors.verticalCenter: parent.verticalCenter
        width: control.actionButtonSize
        height: width
        visible: control.leadingIconName.length > 0 || control.leadingIconSource.toString().length > 0
        icon.name: control.leadingIconName
        icon.source: control.leadingIconSource
        variant: "flat"
        compact: true
        focusPolicy: Qt.NoFocus
        Accessible.name: control.leadingActionAccessibleName.length > 0
            ? control.leadingActionAccessibleName
            : (control.leadingIconName.length > 0 ? control.leadingIconName : qsTr("Action"))
        onClicked: control.leadingActionTriggered()
    }

    Row {
        id: trailingActions

        width: implicitWidth
        height: implicitHeight
        anchors.right: parent.right
        anchors.rightMargin: Tokens.space4
        anchors.verticalCenter: parent.verticalCenter
        spacing: Tokens.space2

        Button {
            id: trailingAction

            width: control.actionButtonSize
            height: width
            visible: control.trailingIconName.length > 0 || control.trailingIconSource.toString().length > 0
            icon.name: control.trailingIconName
            icon.source: control.trailingIconSource
            variant: "flat"
            compact: true
            focusPolicy: Qt.NoFocus
            Accessible.name: control.trailingActionAccessibleName.length > 0
                ? control.trailingActionAccessibleName
                : (control.trailingIconName.length > 0 ? control.trailingIconName : qsTr("Action"))
            onClicked: control.trailingActionTriggered()
        }

        Button {
            id: passwordToggle

            width: control.actionButtonSize
            height: width
            visible: control.passwordToggleEnabled && control.enabled
            icon.name: control.passwordVisible ? "view-visible" : "view-hidden"
            variant: "flat"
            compact: true
            focusPolicy: Qt.NoFocus
            Accessible.name: control.passwordVisible ? qsTr("Hide password") : qsTr("Show password")
            onClicked: {
                control.passwordVisible = !control.passwordVisible
                control.forceActiveFocus()
            }
        }

        Button {
            id: clearAction
            objectName: "textFieldClearAction"

            width: control.actionButtonSize
            height: width
            visible: control.clearButtonEnabled && control.text.length > 0
                     && control.enabled && !control.readOnly
            icon.name: "edit-clear"
            variant: "flat"
            compact: true
            focusPolicy: Qt.NoFocus
            Accessible.name: qsTr("Clear text")
            onClicked: {
                control.text = ""
                control.cleared()
                control.forceActiveFocus()
            }

            // Keep the clear affordance's pointing hand explicit in the field
            // template rather than relying only on the shared button hover.
            HoverHandler {
                objectName: "textFieldClearHover"
                cursorShape: Qt.PointingHandCursor
            }
        }
    }

    Binding {
        target: control
        property: "echoMode"
        when: control.passwordToggleEnabled
        value: control.passwordVisible ? TextInput.Normal : control.passwordEchoMode
    }

    // T.TextField has no placeholder item: the stock control's style layer adds
    // one, so a template-based field has to draw it itself.
    Text {
        anchors.fill: parent
        anchors.leftMargin: control.leftPadding
        anchors.rightMargin: control.rightPadding
        anchors.topMargin: control.topPadding
        anchors.bottomMargin: control.bottomPadding
        visible: control.placeholderVisible
        text: control.placeholderText
        color: Theme.dimText
        font: control.font
        renderType: Text.NativeRendering
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
}
