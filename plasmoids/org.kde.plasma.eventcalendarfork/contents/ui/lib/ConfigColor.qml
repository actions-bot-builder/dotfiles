// Version 5

// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

import "ConfigUtils.js" as ConfigUtils
import CommonUi 1.0 as UI

RowLayout {
	id: configColor
	spacing: 2
	// Layout.fillWidth: true
	Layout.maximumWidth: 300 * Screen.devicePixelRatio

	property alias label: label.text
	property alias labelColor: label.color
	property alias horizontalAlignment: label.horizontalAlignment
	property bool showAlphaChannel: true
	property color buttonOutlineColor: {
		if (valueColor.r + valueColor.g + valueColor.b > 0.5) {
			return UI.Theme.window
		} else {
			return UI.Theme.text
		}
	}

	property TextField textField: textField
	property ColorDialog dialog: dialog

	property string configKey: ''
	property var configBridge: null
	property var defaultColor: ''
	property string value: {
		if (configKey) {
			if (configBridge) {
				return configBridge.read(configKey, "")
			}
			if (typeof plasmoid !== "undefined" && plasmoid.configuration) {
				return plasmoid.configuration[configKey]
			}
			return ""
		} else {
			return UI.Theme.window.toString()
		}
	}

	readonly property color defaultColorValue: defaultColor
	readonly property color valueColor: {
		if (value == '' && defaultColor) {
			return defaultColor
		} else {
			return value
		}
	}

	onValueChanged: {
		if (!textField.activeFocus) {
			textField.text = configColor.value
		}
		if (configKey) {
			if (String(value).toLowerCase() === String(defaultColorValue).toLowerCase()) {
				if (configBridge) {
					configBridge.write(configKey, "")
				} else if (typeof plasmoid !== "undefined" && plasmoid.configuration) {
					plasmoid.configuration[configKey] = ""
					if (typeof kcm !== "undefined") {
						kcm.needsSave = true
					}
				}
			} else {
				if (configBridge) {
					configBridge.write(configKey, value)
				} else if (typeof plasmoid !== "undefined" && plasmoid.configuration) {
					plasmoid.configuration[configKey] = value
					if (typeof kcm !== "undefined") {
						kcm.needsSave = true
					}
				}
			}
		}
	}

	function setValue(newColor) {
		textField.text = newColor
	}

	Component.onCompleted: configBridge = ConfigUtils.findBridge(configColor)

	Label {
		id: label
		text: "Label"
		Layout.fillWidth: horizontalAlignment == Text.AlignRight
		horizontalAlignment: Text.AlignLeft
	}

	MouseArea {
		id: mouseArea
		Layout.preferredWidth: textField.height
		Layout.preferredHeight: textField.height
		hoverEnabled: true

		onClicked: {
			dialog.selectedColor = configColor.valueColor
			dialog.open()
		}

		Rectangle {
			anchors.fill: parent
			color: configColor.valueColor
			border.width: 2
			border.color: parent.containsMouse ? UI.Theme.accent : buttonOutlineColor
		}
	}

	TextField {
		placeholderText: defaultColor ? String(defaultColor) : "#AARRGGBB"
		Layout.fillWidth: label.horizontalAlignment == Text.AlignLeft
		onTextChanged: {
			// Make sure the text is:
			//   Empty (use default)
			//   or #123 or #112233 or #11223344 before applying the color.
			if (text.length === 0
				|| (text.indexOf('#') === 0 && (text.length == 4 || text.length == 7 || text.length == 9))
			) {
				configColor.value = text
			}
		}
	}

	ColorDialog {
		visible: false
		modality: Qt.WindowModal
		title: configColor.label
		options: configColor.showAlphaChannel ? ColorDialog.ShowAlphaChannel : 0
		onSelectedColorChanged: {
			if (visible) {
				configColor.value = selectedColor
			}
		}
		onAccepted: configColor.value = selectedColor
	}
}
