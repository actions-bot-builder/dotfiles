import QtQuick
import QtTest

import "../contents/ui/theme" as WidgetTheme
import CommonUi as Shared

TestCase {
	name: "WidgetTheme"

	function test_metricsMatchTheSharedTokens() {
		var names = ["padding", "smallPadding", "spacing", "tightSpacing",
			"radius", "smallRadius", "cardRadius", "controlHeight",
			"space2", "space4", "space8", "space12", "space16",
			"fontSize", "smallFontSize", "titleFontSize"]
		for (var i = 0; i < names.length; i++)
			compare(WidgetTheme.Theme[names[i]], Shared.Theme[names[i]], names[i])
	}

	function test_paletteMatchesTheSharedTokens() {
		var names = ["window", "surface", "elevated", "selection", "border",
			"text", "muted", "dimText", "accent", "accentText", "danger",
			"warning", "success", "rowHover"]
		for (var i = 0; i < names.length; i++)
			compare(WidgetTheme.Theme[names[i]], Shared.Theme[names[i]], names[i])
	}
}
