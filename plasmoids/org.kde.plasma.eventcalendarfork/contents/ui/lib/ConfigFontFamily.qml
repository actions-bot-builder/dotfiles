// Version 2

// Legacy QML/JS keeps var declarations in block scope; changing to let would alter closure semantics.
// qmllint disable block-scope-var-declaration
// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick

ConfigComboBox {
	id: configFontFamily

	isPopulated: false

	// Based on: org.kde.plasma.digitalclock
	onPopulate: {
		var arr = [] // Use temp array to avoid constant binding stuff
		arr.push({ text: i18nc("Use default font", "Default"), value: "" })

		var fonts = Qt.fontFamilies()
		for (var i = 0; i < fonts.length; i++) {
			arr.push({ text: fonts[i], value: fonts[i] })
		}
		model = arr
		isPopulated = true
	}
}
