import QtQuick
import QtQuick.Layouts
import org.kde.kirigami as Kirigami
import CommonUi 1.0 as UI

Item {
	id: root
	Layout.fillWidth: true
	implicitWidth: layout.implicitWidth
	implicitHeight: layout.implicitHeight

	property alias text: heading.text
	property alias level: heading.level
	property alias color: heading.color
	property bool showUnderline: heading.level <= 2
	readonly property real contentWidth: layout.implicitWidth

	ColumnLayout {
		id: layout
		width: parent ? parent.width : implicitWidth
		spacing: 0

		Kirigami.Heading {
			id: heading
			text: "Heading"
			level: 2
			color: UI.Theme.text
			Layout.fillWidth: true
		}

		Rectangle {
			visible: root.showUnderline
			Layout.fillWidth: true
			Layout.preferredHeight: 1
			color: heading.color
		}
	}
}
