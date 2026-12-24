// Legacy QML/JS keeps var declarations in block scope; changing to let would alter closure semantics.
// qmllint disable block-scope-var-declaration
// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick

import "./calendars/PlasmaCalendarUtils.js" as PlasmaCalendarUtils

QtObject {
	signal migrate()
	readonly property bool showDebug: typeof plasmoid !== "undefined"
		&& plasmoid.configuration
		&& plasmoid.configuration.debugging === true

	function logMigration(message) {
		if (showDebug) {
			console.log("[eventcalendar:migrate] " + message)
		}
	}

	function copy(oldKey, newKey) {
		if (typeof plasmoid.configuration[oldKey] === 'undefined') return
		if (typeof plasmoid.configuration[newKey] === 'undefined') return
		if (plasmoid.configuration[oldKey] === plasmoid.configuration[newKey]) return
		plasmoid.configuration[newKey] = plasmoid.configuration[oldKey]
		logMigration('copy ' + oldKey + ' => ' + newKey)
	}

	Component.onCompleted: migrate()
	onMigrate: {
		// Modified in: v72
		if (!plasmoid.configuration.v72Migration) {
			var oldValue = plasmoid.configuration.enabledCalendarPlugins
			var newValue = PlasmaCalendarUtils.pluginPathToFilenameList(plasmoid.configuration.enabledCalendarPlugins)
			plasmoid.configuration.enabledCalendarPlugins = newValue
			logMigration('convert enabledCalendarPlugins (' + oldValue + ' => ' + newValue + ')')

			plasmoid.configuration.v72Migration = true
		}

		// Added in: v73
		if (!plasmoid.configuration.v73Migration) {
			if (!plasmoid.configuration.enabledCalendarPluginsAllowEmpty) {
				var oldEnabledCalendarPlugins = plasmoid.configuration.enabledCalendarPlugins
				var newEnabledCalendarPlugins = PlasmaCalendarUtils.getEffectivePluginFilenameList(
					null,
					oldEnabledCalendarPlugins,
					false
				)
				plasmoid.configuration.enabledCalendarPlugins = newEnabledCalendarPlugins
				logMigration('fallback enabledCalendarPlugins (' + oldEnabledCalendarPlugins + ' => ' + newEnabledCalendarPlugins + ')')
			}

			plasmoid.configuration.v73Migration = true
		}

		// Renamed in: v71
		if (!plasmoid.configuration.v71Migration) {
			copy('widget_show_agenda', 'widgetShowAgenda')
			copy('widget_show_calendar', 'widgetShowCalendar')
			copy('clock_fontfamily', 'clockFontFamily')
			copy('clock_timeformat', 'clockTimeFormat1')
			copy('clock_timeformat_2', 'clockTimeFormat2')
			copy('clock_line_2', 'clockShowLine2')
			copy('clock_line_2_height_ratio', 'clockLine2HeightRatio')
			copy('clock_line_1_bold', 'clockLineBold1')
			copy('clock_line_2_bold', 'clockLineBold2')
			copy('clock_maxheight', 'clockMaxHeight')
			copy('clock_mousewheel_up', 'clockMouseWheelUp')
			copy('clock_mousewheel_down', 'clockMouseWheelDown')
			copy('show_outlines', 'showOutlines')

			copy('month_show_border', 'monthShowBorder')
			copy('month_show_weeknumbers', 'monthShowWeekNumbers')
			copy('month_eventbadge_type', 'monthEventBadgeType')
			copy('month_today_style', 'monthTodayStyle')
			copy('month_cell_radius', 'monthCellRadius')

			copy('agenda_newevent_remember_calendar', 'agendaNewEventRememberCalendar')
			copy('agenda_newevent_last_calendar_id', 'agendaNewEventLastCalendarId')
			copy('agenda_breakup_multiday_events', 'agendaBreakupMultiDayEvents')
			copy('agenda_inProgressColor', 'agendaInProgressColor')
			copy('agenda_fontSize', 'agendaFontSize')

			copy('events_pollinterval', 'eventsPollInterval')
			plasmoid.configuration.v71Migration = true
		}
	}

}
