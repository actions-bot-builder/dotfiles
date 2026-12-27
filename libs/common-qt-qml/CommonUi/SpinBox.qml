import QtQuick
import QtQuick.Templates as T

// CC_SpinBox: the shared editor panel (idle/hover/focus fills, focus
// underline) with two stroked accent chevrons in a 16px arrow column. Unlike
// Qt Quick's integer-only SpinBox template, this control keeps a real value so
// it can also represent QDoubleSpinBox values without scaled-integer surprises.
T.Control {
    id: control

    property real from: 0
    property real to: 99
    property real value: 0
    property real stepSize: 1
    property int decimals: 0
    property bool editable: true
    property bool wrapping: false
    property bool wrap: false
    property bool keyboardTracking: true
    // QML applies initial property bindings as the component is constructed.
    // Keep the caller's fractional `value` intact until `decimals`, bounds and
    // the rest of the initial configuration have arrived, then normalize once.
    property bool _initializing: true
    property string prefix: ""
    property string suffix: ""
    property string specialValueText: ""
    property var valueLocale: Qt.locale()
    property var validator: null
    readonly property var _defaultTextFromValue: function (value, locale) {
        return Number(value).toLocaleString(locale || valueLocale, "f", decimals)
    }
    readonly property var _defaultValueFromText: function (text) {
        let candidateText = text.trim()
        if (prefix.length > 0 && candidateText.startsWith(prefix))
            candidateText = candidateText.slice(prefix.length).trim()
        if (suffix.length > 0 && candidateText.endsWith(suffix))
            candidateText = candidateText.slice(0, candidateText.length - suffix.length).trim()
        if (specialValueText.length > 0 && candidateText === specialValueText)
            return minimumValue

        try {
            return Number.fromLocaleString(valueLocale, candidateText)
        } catch (error) {
            return Number.NaN
        }
    }
    property var textFromValue: _defaultTextFromValue
    property var valueFromText: _defaultValueFromText
    property alias inputMethodHints: editor.inputMethodHints
    property alias editorItem: editor

    readonly property real minimumValue: Math.min(from, to)
    readonly property real maximumValue: Math.max(from, to)
    readonly property bool canStepUp: wrapping || wrap || value < maximumValue
    readonly property bool canStepDown: wrapping || wrap || value > minimumValue
    readonly property string displayText: {
        if (specialValueText.length > 0 && value === minimumValue)
            return specialValueText
        return prefix + textFromValue(value, valueLocale) + suffix
    }

    signal valueModified()

    focusPolicy: Qt.StrongFocus
    font.family: Theme.fontFamily
    font.pixelSize: Theme.fontSize
    font.weight: Theme.fontWeight

    TextMetrics {
        id: labelMetrics
        font: control.font
        text: control.decimals > 0 ? "-0000.00" : "-000"
    }

    implicitWidth: Math.max(120, Math.ceil(labelMetrics.width) + 2 * Tokens.inputSpinboxPadding + Tokens.inputSpinboxArrowWidth)
    implicitHeight: Math.ceil(labelMetrics.height) + 10
    leftPadding: Tokens.inputSpinboxPadding
    rightPadding: Tokens.inputSpinboxArrowWidth + Theme.space4
    topPadding: Theme.contractInputPaddingVerticalPx
    bottomPadding: Theme.contractInputPaddingVerticalPx

    function roundedValue(candidate) {
        if (!isFinite(candidate))
            return minimumValue
        const bounded = Math.max(minimumValue, Math.min(maximumValue, candidate))
        return Number(bounded.toFixed(Math.max(0, Math.min(15, decimals))))
    }

    function updateValueFromText(text) {
        const parsed = valueFromText(text)
        if (!isFinite(parsed))
            return false
        const previousValue = value
        value = roundedValue(parsed)
        if (value !== previousValue)
            valueModified()
        return true
    }

    function commitInput(text) {
        if (!updateValueFromText(text))
            return false
        inputDirty = false
        editor.text = displayText
        return true
    }

    function finishEditing() {
        if (!inputDirty)
            return true
        if (!commitInput(editor.text)) {
            inputDirty = false
            editor.text = displayText
            return false
        }
        return true
    }

    function stepBy(steps) {
        if (!enabled || steps === 0 || stepSize <= 0)
            return

        let candidate = value + stepSize * steps
        if (wrapping || wrap) {
            if (candidate > maximumValue)
                candidate = minimumValue
            else if (candidate < minimumValue)
                candidate = maximumValue
        }

        const nextValue = roundedValue(candidate)
        if (nextValue === value)
            return
        value = nextValue
        inputDirty = false
        editor.text = displayText
        valueModified()
    }

    property bool inputDirty: false

    onValueChanged: {
        if (_initializing)
            return
        const normalized = roundedValue(value)
        if (normalized !== value) {
            value = normalized
        }
    }
    onDisplayTextChanged: {
        if (!inputDirty)
            editor.text = displayText
    }
    onFromChanged: if (!_initializing) value = roundedValue(value)
    onToChanged: if (!_initializing) value = roundedValue(value)
    onDecimalsChanged: {
        if (decimals < 0)
            decimals = 0
        else if (decimals > 15)
            decimals = 15
        if (_initializing)
            return
        value = roundedValue(value)
        editor.text = displayText
    }

    Component.onCompleted: {
        _initializing = false
        value = roundedValue(value)
        editor.text = displayText
    }

    contentItem: TextInput {
        id: editor
        objectName: "spinBoxEditor"

        text: control.displayText
        font: control.font
        color: control.enabled ? Theme.text : Theme.dimText
        selectionColor: Theme.selection
        selectedTextColor: Theme.text
        horizontalAlignment: Qt.AlignLeft
        verticalAlignment: Text.AlignVCenter
        readOnly: !control.editable || !control.enabled
        selectByMouse: true

        DoubleValidator {
            id: numericValidator
            bottom: control.minimumValue
            top: control.maximumValue
            decimals: control.decimals
            locale: control.valueLocale.name
            notation: DoubleValidator.StandardNotation
        }

        validator: control.validator || (control.prefix.length === 0
                                         && control.suffix.length === 0
                                         && control.specialValueText.length === 0
                                         && control.textFromValue === control._defaultTextFromValue
                                         && control.valueFromText === control._defaultValueFromText
                                         ? numericValidator : null)

        onTextEdited: {
            control.inputDirty = true
            if (control.keyboardTracking)
                control.updateValueFromText(text)
        }
        onEditingFinished: control.finishEditing()

        Keys.onUpPressed: event => {
            control.stepBy(1)
            event.accepted = true
        }
        Keys.onDownPressed: event => {
            control.stepBy(-1)
            event.accepted = true
        }
        Keys.onEscapePressed: event => {
            control.inputDirty = false
            text = control.displayText
            event.accepted = true
        }
    }

    background: Item {
        Rectangle {
            anchors.fill: parent
            radius: Theme.radius
            color: !control.enabled ? Theme.elevated
                  : (control.activeFocus ? Theme.inputSurface
                     : (control.hovered ? Theme.inputHover : Theme.inputIdle))
        }

        // drawEditorUnderline(): the same curved arc every editor panel uses.
        EditorUnderline {
            anchors.fill: parent
            color: control.activeFocus ? Theme.accent : Theme.border
            thickness: control.activeFocus ? Theme.contractInputUnderlineThicknessFocusedPx : Theme.contractInputUnderlineThicknessRestPx
            radius: Theme.contractInputUnderlineRadiusPx
            visible: control.enabled
        }

        Canvas {
            id: upArrow
            x: control.width - width
            y: 0
            width: Tokens.inputSpinboxArrowWidth
            height: control.height / 2

            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                ctx.strokeStyle = control.enabled && control.canStepUp ? Theme.accent : Theme.dimText
                ctx.lineWidth = 1.6
                ctx.lineCap = "round"
                ctx.lineJoin = "round"
                ctx.beginPath()
                // The C++ chevron is 6px wide inside the 16px arrow cell.
                ctx.moveTo(5, height - 5)
                ctx.lineTo(width / 2, 5)
                ctx.lineTo(width - 5, height - 5)
                ctx.stroke()
            }

            MouseArea {
                anchors.fill: parent
                enabled: control.enabled && control.canStepUp
                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                onClicked: control.stepBy(1)
            }
        }

        Canvas {
            id: downArrow
            x: control.width - width
            y: control.height / 2
            width: Tokens.inputSpinboxArrowWidth
            height: control.height - control.height / 2

            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                ctx.strokeStyle = control.enabled && control.canStepDown ? Theme.accent : Theme.dimText
                ctx.lineWidth = 1.6
                ctx.lineCap = "round"
                ctx.lineJoin = "round"
                ctx.beginPath()
                ctx.moveTo(5, 5)
                ctx.lineTo(width / 2, height - 5)
                ctx.lineTo(width - 5, 5)
                ctx.stroke()
            }

            MouseArea {
                anchors.fill: parent
                enabled: control.enabled && control.canStepDown
                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                onClicked: control.stepBy(-1)
            }
        }
    }

    onCanStepUpChanged: upArrow.requestPaint()
    onCanStepDownChanged: downArrow.requestPaint()
    onEnabledChanged: {
        upArrow.requestPaint()
        downArrow.requestPaint()
    }
}
