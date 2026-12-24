// Version 4

// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Layouts

ColumnLayout {
	id: configNotification
	property alias label: notificationEnabledCheckBox.text
	property alias notificationEnabledKey: notificationEnabledCheckBox.configKey

	property alias notificationEnabled: notificationEnabledCheckBox.checked

	property alias sfxLabel: configSound.label
	property alias sfxEnabledKey: configSound.sfxEnabledKey
	property alias sfxPathKey: configSound.sfxPathKey

	property alias sfxEnabled: configSound.sfxEnabled
	property alias sfxPathValue: configSound.sfxPathValue
	property alias sfxPathDefaultValue: configSound.sfxPathDefaultValue

	property int indentWidth: 24 * Screen.devicePixelRatio

	ConfigCheckBox {
		id: notificationEnabledCheckBox
	}

	RowLayout {
		spacing: 0
		Item { implicitWidth: indentWidth } // indent
		ConfigSound {
			id: configSound
			label: i18n("SFX:")
			enabled: notificationEnabled
		}
	}
}
