import QtQuick
import QtQuick.Controls
import org.kde.kirigami as Kirigami
import "../../../../common-ui" as UI

Button {
	id: colorTextButton
	padding: Kirigami.Units.smallSpacing
	implicitWidth: padding + colorTextLabel.implicitWidth + padding
	implicitHeight: padding + colorTextLabel.implicitHeight + padding

	property alias label: colorTextLabel.text

	Label {
		id: colorTextLabel
		anchors.centerIn: parent
		color: UI.Theme.text === undefined
			? UI.Theme.text
			: UI.Theme.text
	}
}
