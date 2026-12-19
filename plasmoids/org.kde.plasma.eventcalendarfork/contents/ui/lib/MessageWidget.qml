// Version 6

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import "../../../../common-ui" as UI

// Origionally from digitalclock's configTimeZones.qml
// Recoloured with Bootstrap color scheme
Rectangle {
	id: messageWidget

	Layout.fillWidth: true

	property alias text: label.text
	property alias wrapMode: label.wrapMode
	property alias closeButtonVisible: closeButton.visible
	property alias animate: visibleAnimation.enabled
	property int iconSize: Kirigami.Units.iconSizes.large

	enum MessageType {
		Positive,
		Information,
		Warning,
		Error
	}
	property int messageType: MessageWidget.MessageType.Warning

	clip: true
	radius: 5
	border.width: 1

	property var icon: {
		if (messageType == MessageWidget.MessageType.Information) {
			return "dialog-information"
		} else if (messageType == MessageWidget.MessageType.Warning) {
			return "dialog-warning"
		} else if (messageType == MessageWidget.MessageType.Error) {
			return "dialog-error"
		} else { // positive
			return "dialog-ok"
		}
	}

	property color gradBaseColor: {
		if (messageType == MessageWidget.MessageType.Information) {
			return UI.Theme.info
		} else if (messageType == MessageWidget.MessageType.Warning) {
			return UI.Theme.warningSurface
		} else if (messageType == MessageWidget.MessageType.Error) {
			return UI.Theme.dangerSurface
		} else { // positive
			return UI.Theme.successSurface
		}
	}

	border.color: {
		if (messageType == MessageWidget.MessageType.Information) {
			return UI.Theme.info
		} else if (messageType == MessageWidget.MessageType.Warning) {
			return UI.Theme.warningBorder
		} else if (messageType == MessageWidget.MessageType.Error) {
			return UI.Theme.danger
		} else { // positive
			return UI.Theme.success
		}
	}

	property color labelColor: {
		if (messageType == MessageWidget.MessageType.Information) {
			return UI.Theme.info
		} else if (messageType == MessageWidget.MessageType.Warning) {
			return UI.Theme.warning
		} else if (messageType == MessageWidget.MessageType.Error) {
			return UI.Theme.danger
		} else { // positive
			return UI.Theme.success
		}
	}

	function show(message, messageType) {
		if (typeof messageType !== "undefined") {
			messageWidget.messageType = messageType
		}
		text = message
		visible = true
	}

	function success(message) {
		show(message, MessageWidget.MessageType.Positive)
	}

	function info(message) {
		show(message, MessageWidget.MessageType.Information)
	}

	function warn(message) {
		show(message, MessageWidget.MessageType.Warning)
	}

	function err(message) {
		show(message, MessageWidget.MessageType.Error)
	}

	function close() {
		visible = false
	}

	gradient: Gradient {
		GradientStop { position: 0.0; color: Qt.lighter(messageWidget.gradBaseColor, 1.1) }
		GradientStop { position: 0.1; color: messageWidget.gradBaseColor }
		GradientStop { position: 1.0; color: Qt.darker(messageWidget.gradBaseColor, 1.1) }
	}

	readonly property int expandedHeight: layout.implicitHeight + (2 * layout.anchors.margins)

	visible: text
	opacity: visible ? 1.0 : 0
	implicitHeight: visible ? messageWidget.expandedHeight : 0

	Behavior on visible {
		id: visibleAnimation

		ParallelAnimation {
			PropertyAnimation {
				target: messageWidget
				property: "opacity"
				to: messageWidget.visible ? 0 : 1.0
				easing.type: Easing.Linear
			}
			PropertyAnimation {
				target: messageWidget
				property: "implicitHeight"
				to: messageWidget.visible ? 0 : messageWidget.expandedHeight
				easing.type: Easing.Linear
			}
		}
	}

	RowLayout {
		id: layout
		anchors.fill: parent
		anchors.margins: Kirigami.Units.smallSpacing
		spacing: Kirigami.Units.smallSpacing

		Kirigami.Icon {
			id: iconItem
			Layout.alignment: Qt.AlignVCenter
			implicitHeight: messageWidget.iconSize
			implicitWidth: messageWidget.iconSize
			source: messageWidget.icon
		}

		Label {
			id: label
			Layout.alignment: Qt.AlignVCenter
			Layout.fillWidth: true
			verticalAlignment: Text.AlignVCenter
			wrapMode: Text.WordWrap
			color: messageWidget.labelColor
		}

		ToolButton {
			id: closeButton
			Layout.alignment: Qt.AlignVCenter
			icon.name: "dialog-close"

			onClicked: {
				messageWidget.close()
			}
		}
	}
}
