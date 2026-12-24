// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Layouts
import CommonUi 1.0 as UI

Item {
	id: eventColorsBarColor

	Item {
		anchors.left: eventColorsBarColor.left
		anchors.right: eventColorsBarColor.right
		anchors.bottom: eventColorsBarColor.bottom
		height: parent.height / 8

		property bool usePadding: !plasmoid.configuration.monthShowBorder
		anchors.leftMargin: usePadding ? parent.width/8 : 0
		anchors.rightMargin: usePadding ? parent.width/8 : 0
		anchors.bottomMargin: usePadding ? parent.height/16 : 0

		RowLayout {
			anchors.fill: parent
			spacing: 0

			Repeater {
				model: dayStyle.useHightlightColor ? [UI.Theme.accent] : dayStyle.eventColors

				Rectangle {
					Layout.fillHeight: true
					Layout.fillWidth: true
					color: modelData

					Rectangle {
						anchors.fill: parent
						color: "transparent"
						border.width: 1
						border.color: UI.Theme.window
						opacity: 0.5
					}
				}

			}
		}
	}
}
