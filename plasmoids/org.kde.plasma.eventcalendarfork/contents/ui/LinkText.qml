// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Controls

import "Shared.js" as Shared
import CommonUi 1.0 as UI

Label {
	function plainText() {
		return (text || "").replace(/<[^>]+>/g, " ").replace(/\s+/g, " ").trim()
	}

	Accessible.role: Accessible.StaticText
	Accessible.name: plainText()

	linkColor: UI.Theme.accent
	onLinkActivated: Shared.openExternalUrl(link)

	MouseArea {
		anchors.fill: parent
		acceptedButtons: Qt.NoButton // we don't want to eat clicks on the Text
		cursorShape: parent.hoveredLink ? Qt.PointingHandCursor : Qt.ArrowCursor
	}
}
