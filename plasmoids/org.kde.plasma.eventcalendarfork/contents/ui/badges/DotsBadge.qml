// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import org.kde.kirigami as Kirigami
import CommonUi 1.0 as UI

Item {
	id: dotsBadge
	property int dotSize: (height / 8) + dotBorderWidth*2
	property color dotColor: UI.Theme.accent
	property int dotBorderWidth: plasmoid.configuration.showOutlines ? 1 : 0
	property color dotBorderColor: UI.Theme.window

	Row {
		anchors.horizontalCenter: dotsBadge.horizontalCenter
		anchors.bottom: dotsBadge.bottom
		anchors.margins: dotsBadge.height / 8
		spacing: Kirigami.Units.smallSpacing

		Rectangle {
			visible: modelEventsCount >= 1
			width: dotsBadge.dotSize
			height: dotsBadge.dotSize
			radius: width / 2
			color: dotsBadge.dotColor
			border.width: dotsBadge.dotBorderWidth
			border.color: dotsBadge.dotBorderColor
		}
		Rectangle {
			visible: modelEventsCount >= 2
			width: dotsBadge.dotSize
			height: dotsBadge.dotSize
			radius: width / 2
			color: dotsBadge.dotColor
			border.width: dotsBadge.dotBorderWidth
			border.color: dotsBadge.dotBorderColor
		}
		Rectangle {
			visible: modelEventsCount >= 3
			width: dotsBadge.dotSize
			height: dotsBadge.dotSize
			radius: width / 2
			color: dotsBadge.dotColor
			border.width: dotsBadge.dotBorderWidth
			border.color: dotsBadge.dotBorderColor
		}
	}
}
