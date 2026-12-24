// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick

import "lib"
import "lib/ColorUtil.js" as ColorUtil
import "DisplayLocale.js" as DisplayLocale
import CommonUi 1.0 as UI

QtObject {
	id: config

	property color alternateBackgroundColor: {
		var textColor = UI.Theme.text
		var bgColor = UI.Theme.button
		if (ColorUtil.hasEnoughContrast(textColor, bgColor)) {
			return bgColor
		} else {
			// 10% of Text color should be a large enough contrast
			return ColorUtil.setAlpha(textColor, 0.1)
		}
	}

	property color agendaHoverBackground: alternateBackgroundColor
	property color agendaInProgressColorDefault: UI.Theme.accent
	property color agendaInProgressColor: plasmoid.configuration.agendaInProgressColor || agendaInProgressColorDefault

	property int agendaColumnSpacing: 10 * Screen.devicePixelRatio
	property int agendaDaySpacing: plasmoid.configuration.agendaDaySpacing * Screen.devicePixelRatio
	property int agendaEventSpacing: plasmoid.configuration.agendaEventSpacing * Screen.devicePixelRatio
	property int agendaDateColumnWidth: 50 * Screen.devicePixelRatio + agendaColumnSpacing * 2
	property int eventIndicatorWidth: 2 * Screen.devicePixelRatio

	property int agendaFontSize: plasmoid.configuration.agendaFontSize === 0 ? UI.Theme.fontSize : plasmoid.configuration.agendaFontSize * Screen.devicePixelRatio

	property QtObject icalCalendarList: Base64Json {
		configKey: 'icalCalendarList'
	}

	property ListModel icalCalendarListModel: Base64JsonListModel {
		configKey: 'icalCalendarList'
	}

	readonly property string clockFontFamily: plasmoid.configuration.clockFontFamily || UI.Theme.fontFamily

	readonly property int lineWeight1: plasmoid.configuration.clockLineBold1 ? Font.Bold : Font.Normal
	readonly property int lineWeight2: plasmoid.configuration.clockLineBold2 ? Font.Bold : Font.Normal

	readonly property string localeTimeFormat: Qt.locale().timeFormat(Locale.ShortFormat)
	readonly property string localeDateFormat: DisplayLocale.displayLocale().dateFormat(Locale.ShortFormat)
	readonly property string line1TimeFormat: plasmoid.configuration.clockTimeFormat1 || localeTimeFormat
	readonly property string line2TimeFormat: plasmoid.configuration.clockTimeFormat2 || localeDateFormat
	readonly property string combinedFormat: {
		if (plasmoid.configuration.clockShowLine2) {
			return line1TimeFormat + '\n' + line2TimeFormat
		} else {
			return line1TimeFormat
		}
	}
	readonly property bool clock24h: {
		var is12hour = combinedFormat.toLowerCase().indexOf('ap') >= 0
		return !is12hour
	}
}
