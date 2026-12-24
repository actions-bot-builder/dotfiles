// Version 2

// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Layouts
import CommonUi 1.0 as UI

GridLayout {
	id: configDimension
	columnSpacing: 0
	rowSpacing: 0

	property int orientation: Qt.Horizontal
	property color lineColor: UI.Theme.border
	property int lineThickness: 2 * Screen.devicePixelRatio

	property alias configKey: configSpinBox.configKey
	property alias configValue: configSpinBox.configValue
	property alias horizontalAlignment: configSpinBox.horizontalAlignment
	property alias maximumValue: configSpinBox.maximumValue
	property alias minimumValue: configSpinBox.minimumValue
	property alias prefix: configSpinBox.prefix
	property alias stepSize: configSpinBox.stepSize
	property alias suffix: configSpinBox.suffix
	property alias value: configSpinBox.value

	property alias before: configSpinBox.before
	property alias after: configSpinBox.after

	states: [
		State {
			name: "horizontal"
			when: orientation == Qt.Horizontal

			PropertyChanges {
				configDimension.rows: 1
			}
			PropertyChanges {
				lineA.implicitWidth: configDimension.lineThickness
				lineA.Layout.fillHeight: true
			}
			PropertyChanges {
				lineSpanA.Layout.fillWidth: true
				lineSpanA.Layout.alignment: Qt.AlignVCenter
				lineSpanA.implicitHeight: configDimension.lineThickness
			}
			PropertyChanges {
				configSpinBox.Layout.alignment: Qt.AlignVCenter
			}
			PropertyChanges {
				lineSpanB.Layout.fillWidth: true
				lineSpanB.Layout.alignment: Qt.AlignVCenter
				lineSpanB.implicitHeight: configDimension.lineThickness
			}
			PropertyChanges {
				lineB.implicitWidth: configDimension.lineThickness
				lineB.Layout.fillHeight: true
			}
		}
		, State {
			name: "vertical"
			when: orientation == Qt.Vertical

			PropertyChanges {
				configDimension.columns: 1
			}
			PropertyChanges {
				lineA.Layout.alignment: Qt.AlignHCenter
				lineA.implicitHeight: configDimension.lineThickness
				lineA.implicitWidth: configSpinBox.implicitHeight
			}
			PropertyChanges {
				lineSpanA.Layout.fillHeight: true
				lineSpanA.Layout.alignment: Qt.AlignHCenter
				lineSpanA.implicitWidth: configDimension.lineThickness
			}
			PropertyChanges {
				configSpinBox.Layout.alignment: Qt.AlignHCenter
			}
			PropertyChanges {
				lineSpanB.Layout.fillHeight: true
				lineSpanB.Layout.alignment: Qt.AlignHCenter
				lineSpanB.implicitWidth: configDimension.lineThickness
			}
			PropertyChanges {
				lineB.Layout.alignment: Qt.AlignHCenter
				lineB.implicitHeight: configDimension.lineThickness
				lineB.implicitWidth: configSpinBox.implicitHeight
			}
		}
	]

	Rectangle {
		id: lineA
		color: configDimension.lineColor
	}
	Rectangle {
		id: lineSpanA
		color: configDimension.lineColor
	}
	ConfigSpinBox {
		id: configSpinBox
	}
	Rectangle {
		id: lineSpanB
		color: configDimension.lineColor
	}
	Rectangle {
		id: lineB
		color: configDimension.lineColor
	}
}
