import QtQuick
import org.kde.kirigami as Kirigami
import "../../../../common-ui" as UI

Item {
	id: highlightBarBadge

	Rectangle {
		anchors.left: highlightBarBadge.left
		anchors.right: highlightBarBadge.right
		anchors.bottom: parent.bottom
		height: parent.height / 8
		opacity: 0.6
		color: UI.Theme.accent
	}
}
