pragma ComponentBehavior: Bound

import QtQuick

// Editable time value with section-aware stepping, matching QTimeEdit's
// HH:mm:ss default format and its bounded spin behavior.
Item {
    id: control

    property var time: new Date(2000, 0, 1, 0, 0, 0, 0)
    property var minimumTime: new Date(2000, 0, 1, 0, 0, 0, 0)
    property var maximumTime: new Date(2000, 0, 1, 23, 59, 59, 999)
    property string displayFormat: "HH:mm:ss"
    property int stepSize: 1
    property bool wrapping: false
    property bool keyboardTracking: true
    property bool readOnly: false
    property bool inputDirty: false
    property string editText: displayText
    property int currentSectionIndex: 0

    readonly property alias editor: field
    readonly property string displayText: formattedTime(time, displayFormat).text
    readonly property var sections: formattedTime(time, displayFormat).sections
    readonly property string currentSection: currentSectionIndex >= 0
                                              && currentSectionIndex < sections.length
                                              ? sections[currentSectionIndex].token : ""
    readonly property int minimumMilliseconds: millisecondsFromTime(minimumTime)
    readonly property int maximumMilliseconds: Math.max(minimumMilliseconds,
                                                         millisecondsFromTime(maximumTime))
    readonly property int millisecondsSinceMidnight: millisecondsFromTime(time)
    readonly property bool canStepUp: wrapping || millisecondsSinceMidnight < maximumMilliseconds
    readonly property bool canStepDown: wrapping || millisecondsSinceMidnight > minimumMilliseconds

    property bool _normalizingTime: false

    implicitWidth: 140
    implicitHeight: field.implicitHeight

    function toDate(value) {
        if (value instanceof Date)
            return value
        return new Date(value)
    }

    function millisecondsFromTime(value) {
        const date = toDate(value)
        if (!isFinite(date.getTime()))
            return 0
        return (((date.getHours() * 60 + date.getMinutes()) * 60 + date.getSeconds()) * 1000)
                + date.getMilliseconds()
    }

    function timeFromMilliseconds(milliseconds) {
        const value = Math.max(0, Math.min(86399999, Math.round(milliseconds)))
        const hour = Math.floor(value / 3600000)
        const minute = Math.floor((value % 3600000) / 60000)
        const second = Math.floor((value % 60000) / 1000)
        const millisecond = value % 1000
        return new Date(2000, 0, 1, hour, minute, second, millisecond)
    }

    function tokenAt(format, index) {
        const tokens = ["AP", "ap", "HH", "hh", "mm", "ss", "zzz", "zz",
                        "H", "h", "m", "s", "z"]
        for (const token of tokens) {
            if (format.slice(index, index + token.length) === token)
                return token
        }
        return ""
    }

    function literalAt(format, index) {
        if (format.charAt(index) !== "'")
            return { text: format.charAt(index), length: 1 }
        if (format.charAt(index + 1) === "'")
            return { text: "'", length: 2 }

        const end = format.indexOf("'", index + 1)
        if (end < 0)
            return { text: format.slice(index + 1), length: format.length - index }
        return { text: format.slice(index + 1, end), length: end - index + 1 }
    }

    function formattedTime(value, format) {
        let text = ""
        const sectionList = []
        let index = 0
        while (index < format.length) {
            const token = tokenAt(format, index)
            if (token.length > 0) {
                const start = text.length
                text += Qt.formatTime(value, token)
                sectionList.push({ token: token, start: start, end: text.length })
                index += token.length
            } else {
                const literal = literalAt(format, index)
                text += literal.text
                index += literal.length
            }
        }
        return { text: text, sections: sectionList }
    }

    function escapeRegExp(value) {
        return value.replace(/[.*+?^${}()|[\]\\]/g, "\\$&")
    }

    function parseTimeText(candidate) {
        const format = displayFormat
        let pattern = "^"
        const capturedTokens = []
        let index = 0
        while (index < format.length) {
            const token = tokenAt(format, index)
            if (token.length > 0) {
                if (token === "AP" || token === "ap")
                    pattern += "([AaPp][Mm])"
                else if (token.charAt(0) === "z")
                    pattern += "(\\d{1,3})"
                else
                    pattern += "(\\d{1,2})"
                capturedTokens.push(token)
                index += token.length
            } else {
                const literal = literalAt(format, index)
                pattern += escapeRegExp(literal.text)
                index += literal.length
            }
        }
        pattern += "$"

        const match = new RegExp(pattern, "i").exec(String(candidate).trim())
        if (!match)
            return NaN

        const current = toDate(time)
        let hour = current.getHours()
        let hour12 = -1
        let minute = current.getMinutes()
        let second = current.getSeconds()
        let millisecond = current.getMilliseconds()
        let ampm = ""
        for (let capture = 0; capture < capturedTokens.length; ++capture) {
            const token = capturedTokens[capture]
            const value = match[capture + 1]
            if (token === "AP" || token === "ap") {
                ampm = value.toLowerCase()
            } else if (token === "H" || token === "HH") {
                hour = Number(value)
            } else if (token === "h" || token === "hh") {
                hour12 = Number(value)
            } else if (token === "m" || token === "mm") {
                minute = Number(value)
            } else if (token === "s" || token === "ss") {
                second = Number(value)
            } else if (token.charAt(0) === "z") {
                millisecond = Number(value)
            }
        }

        if (hour12 >= 0 && ampm.length > 0) {
            if (hour12 < 1 || hour12 > 12)
                return NaN
            hour = (hour12 % 12) + (ampm === "pm" ? 12 : 0)
        } else if (hour12 >= 0) {
            hour = hour12
        }

        if (hour < 0 || hour > 23 || minute < 0 || minute > 59
                || second < 0 || second > 59 || millisecond < 0 || millisecond > 999)
            return NaN
        return (((hour * 60 + minute) * 60 + second) * 1000) + millisecond
    }

    function lowerBound() {
        return Math.max(0, Math.min(86399999, minimumMilliseconds))
    }

    function upperBound() {
        return Math.max(lowerBound(), Math.min(86399999, millisecondsFromTime(maximumTime)))
    }

    function clampMilliseconds(value) {
        return Math.max(lowerBound(), Math.min(upperBound(), Math.round(value)))
    }

    function isCanonicalTime(value, normalizedMilliseconds) {
        const date = toDate(value)
        return isFinite(date.getTime()) && date.getFullYear() === 2000 && date.getMonth() === 0
                && date.getDate() === 1 && millisecondsFromTime(date) === normalizedMilliseconds
    }

    function normalizeTime() {
        if (_normalizingTime)
            return
        const normalizedMilliseconds = clampMilliseconds(millisecondsFromTime(time))
        if (!isCanonicalTime(time, normalizedMilliseconds)) {
            _normalizingTime = true
            time = timeFromMilliseconds(normalizedMilliseconds)
            _normalizingTime = false
        }
        if (!inputDirty)
            editText = displayText
        currentSectionIndex = sections.length > 0
                ? Math.max(0, Math.min(currentSectionIndex, sections.length - 1)) : 0
    }

    function sectionIndexAt(position) {
        if (sections.length === 0)
            return -1
        for (let index = 0; index < sections.length; ++index) {
            if (position >= sections[index].start && position < sections[index].end)
                return index
        }

        let nearest = 0
        let nearestDistance = Math.abs(position - sections[0].start)
        for (let index = 1; index < sections.length; ++index) {
            const distance = Math.abs(position - sections[index].start)
            if (distance < nearestDistance) {
                nearest = index
                nearestDistance = distance
            }
        }
        return nearest
    }

    function updateCurrentSection(position) {
        const sectionIndex = sectionIndexAt(position)
        if (sectionIndex >= 0)
            currentSectionIndex = sectionIndex
    }

    function selectSection(index) {
        if (index < 0 || index >= sections.length)
            return false
        currentSectionIndex = index
        field.forceActiveFocus(Qt.OtherFocusReason)
        field.select(sections[index].start, sections[index].end)
        return true
    }

    function moveSection(delta) {
        if (sections.length === 0)
            return false
        const next = Math.max(0, Math.min(sections.length - 1, currentSectionIndex + delta))
        if (next === currentSectionIndex)
            return false
        return selectSection(next)
    }

    function stepBy(steps) {
        if (!enabled || steps === 0 || sections.length === 0)
            return false

        const section = sections[Math.max(0, Math.min(currentSectionIndex, sections.length - 1))]
        let unit = 0
        if (section.token === "H" || section.token === "HH"
                || section.token === "h" || section.token === "hh") {
            unit = 3600000
        } else if (section.token === "AP" || section.token === "ap") {
            unit = 12 * 3600000
        } else if (section.token === "m" || section.token === "mm") {
            unit = 60000
        } else if (section.token === "s" || section.token === "ss") {
            unit = 1000
        } else if (section.token.charAt(0) === "z") {
            unit = 1
        }
        if (unit === 0)
            return false

        const lower = lowerBound()
        const upper = upperBound()
        const span = upper - lower + 1
        let next = millisecondsSinceMidnight + unit * Math.trunc(steps) * Math.max(1, stepSize)
        if (wrapping && span > 0) {
            next = lower + (((next - lower) % span) + span) % span
        } else {
            next = Math.max(lower, Math.min(upper, next))
        }
        if (next === millisecondsSinceMidnight)
            return false

        time = timeFromMilliseconds(next)
        inputDirty = false
        editText = displayText
        selectSection(Math.min(currentSectionIndex, sections.length - 1))
        return true
    }

    function commitInput(candidate) {
        const parsed = parseTimeText(candidate)
        if (!isFinite(parsed)) {
            inputDirty = false
            editText = displayText
            return false
        }
        time = timeFromMilliseconds(clampMilliseconds(parsed))
        inputDirty = false
        editText = displayText
        return true
    }

    function editUserText(candidate) {
        editText = candidate
        inputDirty = true
        if (!keyboardTracking)
            return

        const parsed = parseTimeText(candidate)
        if (!isFinite(parsed))
            return
        time = timeFromMilliseconds(clampMilliseconds(parsed))
        inputDirty = false
        editText = displayText
    }

    function handleKey(event) {
        if (!event)
            return false
        if (event.key === Qt.Key_Up || event.key === Qt.Key_Down) {
            stepBy(event.key === Qt.Key_Up ? 1 : -1)
            event.accepted = true
            return true
        }
        if (event.key === Qt.Key_PageUp || event.key === Qt.Key_PageDown) {
            stepBy(event.key === Qt.Key_PageUp ? 10 : -10)
            event.accepted = true
            return true
        }
        if (event.key === Qt.Key_Left || event.key === Qt.Key_Right) {
            moveSection(event.key === Qt.Key_Right ? 1 : -1)
            event.accepted = true
            return true
        }
        if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
            commitInput(field.text)
            event.accepted = true
            return true
        }
        if (event.key === Qt.Key_Escape) {
            inputDirty = false
            editText = displayText
            event.accepted = true
            return true
        }
        return false
    }

    onTimeChanged: normalizeTime()
    onMinimumTimeChanged: normalizeTime()
    onMaximumTimeChanged: normalizeTime()
    onDisplayFormatChanged: {
        if (!inputDirty)
            editText = displayText
        currentSectionIndex = sections.length > 0
                ? Math.max(0, Math.min(currentSectionIndex, sections.length - 1)) : 0
    }
    onStepSizeChanged: stepSize = Math.max(1, Math.abs(stepSize))

    TextField {
        id: field
        anchors.fill: parent
        rightPadding: Tokens.inputSpinboxArrowWidth + Theme.space4
        text: control.editText
        readOnly: control.readOnly
        inputMethodHints: Qt.ImhTime
        onTextEdited: control.editUserText(text)
        onEditingFinished: control.commitInput(text)
        onAccepted: control.commitInput(text)
        onCursorPositionChanged: control.updateCurrentSection(cursorPosition)
        onActiveFocusChanged: {
            if (activeFocus)
                control.updateCurrentSection(cursorPosition)
        }
        Keys.priority: Keys.BeforeItem
        Keys.onPressed: event => control.handleKey(event)
    }

    Item {
        anchors.fill: parent

        Canvas {
            id: upArrow
            x: parent.width - Tokens.inputSpinboxArrowWidth
            width: Tokens.inputSpinboxArrowWidth
            height: parent.height / 2

            onPaint: {
                const context = getContext("2d")
                context.reset()
                context.strokeStyle = control.enabled && control.canStepUp ? Theme.accent : Theme.dimText
                context.lineWidth = 1.6
                context.lineCap = "round"
                context.lineJoin = "round"
                context.beginPath()
                context.moveTo(5, height - 5)
                context.lineTo(width / 2, 5)
                context.lineTo(width - 5, height - 5)
                context.stroke()
            }

            MouseArea {
                anchors.fill: parent
                enabled: control.enabled && control.canStepUp
                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                onClicked: {
                    field.forceActiveFocus()
                    control.stepBy(1)
                }
            }
        }

        Canvas {
            id: downArrow
            x: parent.width - Tokens.inputSpinboxArrowWidth
            y: parent.height / 2
            width: Tokens.inputSpinboxArrowWidth
            height: parent.height - parent.height / 2

            onPaint: {
                const context = getContext("2d")
                context.reset()
                context.strokeStyle = control.enabled && control.canStepDown ? Theme.accent : Theme.dimText
                context.lineWidth = 1.6
                context.lineCap = "round"
                context.lineJoin = "round"
                context.beginPath()
                context.moveTo(5, 5)
                context.lineTo(width / 2, height - 5)
                context.lineTo(width - 5, 5)
                context.stroke()
            }

            MouseArea {
                anchors.fill: parent
                enabled: control.enabled && control.canStepDown
                cursorShape: enabled ? Qt.PointingHandCursor : Qt.ArrowCursor
                onClicked: {
                    field.forceActiveFocus()
                    control.stepBy(-1)
                }
            }
        }
    }

    onCanStepUpChanged: upArrow.requestPaint()
    onCanStepDownChanged: downArrow.requestPaint()
    onEnabledChanged: {
        upArrow.requestPaint()
        downArrow.requestPaint()
    }
    Component.onCompleted: {
        normalizeTime()
        currentSectionIndex = 0
    }
}
