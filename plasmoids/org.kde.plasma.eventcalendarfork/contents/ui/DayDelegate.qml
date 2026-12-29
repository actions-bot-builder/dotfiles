/*
 * Copyright 2013 Heena Mahour <heena393@gmail.com>
 * Copyright 2013 Sebastian Kügler <sebas@kde.org>
 * Copyright 2015 Kai Uwe Broulik <kde@privat.broulik.de>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License as
 * published by the Free Software Foundation; either version 2 of
 * the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
// Legacy QML/JS keeps var declarations in block scope; changing to let would alter closure semantics.
// qmllint disable block-scope-var-declaration
// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Layouts
import QtQuick.Controls as QQC2
import org.kde.kirigami as Kirigami
import org.kde.plasma.core as PlasmaCore
import org.kde.plasma.workspace.calendar as PlasmaCalendar

import "LocaleFuncs.js" as LocaleFuncs
import "Shared.js" as Shared
import "DisplayLocale.js" as DisplayLocale
import CommonUi 1.0 as UI

MouseArea {
	id: dayStyle

	hoverEnabled: true
	clip: true
	property string eventBadgeType: "bottomBar"
	property string todayStyle: "theme"
	property real radius: plasmoid.configuration.monthCellRadius > 0
		? Math.min(width, height) * plasmoid.configuration.monthCellRadius
		: UI.Theme.smallRadius

	signal activated()

	readonly property date thisDate: new Date(yearNumber, typeof monthNumber !== "undefined" ? monthNumber - 1 : 0, typeof dayNumber !== "undefined" ? dayNumber : 1)
	readonly property bool isDayView: typeof dayNumber !== "undefined"

	readonly property bool today: {
		var today = root.today
		var result = true
		if (dateMatchingPrecision >= PlasmaCalendar.Calendar.MatchYear) {
			result = result && today.getFullYear() === thisDate.getFullYear()
		}
		if (dateMatchingPrecision >= PlasmaCalendar.Calendar.MatchYearAndMonth) {
			result = result && today.getMonth() === thisDate.getMonth()
		}
		if (dateMatchingPrecision >= PlasmaCalendar.Calendar.MatchYearMonthAndDay) {
			result = result && today.getDate() === thisDate.getDate()
		}
		return result
	}
	readonly property bool selected: {
		var current = root.currentDate
		var result = true
		if (dateMatchingPrecision >= PlasmaCalendar.Calendar.MatchYear) {
			result = result && current.getFullYear() === thisDate.getFullYear()
		}
		if (dateMatchingPrecision >= PlasmaCalendar.Calendar.MatchYearAndMonth) {
			result = result && current.getMonth() === thisDate.getMonth()
		}
		if (dateMatchingPrecision >= PlasmaCalendar.Calendar.MatchYearMonthAndDay) {
			result = result && current.getDate() === thisDate.getDate()
		}
		return result
	}

	function eventsLength(events) {
		if (!events) {
			return 0
		}
		if (typeof events.count === "number") {
			return events.count
		}
		if (typeof events.length === "number") {
			return events.length
		}
		return 0
	}
	function eventAt(events, index) {
		if (!events) {
			return null
		}
		if (typeof events.get === "function") {
			return events.get(index)
		}
		return events[index]
	}

	property int eventCount: eventsLength(model.events)
	property int hoveredEventIndex: -1
	property var eventColors: []
	property bool useHightlightColor: eventColors.length === 0

	function activateEvent(eventItem) {
		if (!eventItem) {
			return
		}
		dayStyle.clicked(null)
		if (Shared.isSafeExternalUrl(eventItem.htmlLink)) {
			Shared.openExternalUrl(eventItem.htmlLink)
		}
	}

	onEventCountChanged: updateEventColors()
	function updateEventColors() {
		var set = {}
		for (var i = 0; i < eventCount; i++) {
			var eventItem = eventAt(model.events, i)
			if (eventItem && eventItem.backgroundColor) {
				set[eventItem.backgroundColor] = true
			}
		}
		eventColors = Object.keys(set)
	}

	// Selection / Hover highlight
	Rectangle {
		id: highlightDate
		anchors.fill: parent
		anchors.margins: 1
		radius: dayStyle.radius
		color: UI.Theme.accent
		opacity: {
			if (selected) {
				return 0.35
			} else if (dayStyle.containsMouse || dayStyle.hoveredEventIndex >= 0) {
				return 0.15
			} else {
				return 0
			}
		}
		Behavior on opacity { NumberAnimation { duration: Kirigami.Units.shortDuration } }
	}

	// Today cell border highlight
	Rectangle {
		id: todayCellBorder
		anchors.fill: parent
		anchors.margins: 1
		radius: dayStyle.radius
		color: "transparent"
		border.width: today ? 1 : 0
		border.color: UI.Theme.accent
		visible: today && isDayView
	}

	// Year / Decade overview today highlight
	Rectangle {
		id: todayOverviewRect
		anchors.fill: parent
		anchors.margins: 1
		radius: dayStyle.radius
		visible: today && !isDayView
		color: UI.Theme.accent
		opacity: selected ? 0.6 : 0.3
	}

	// Year / Decade overview label
	Text {
		id: overviewLabel
		anchors.fill: parent
		anchors.margins: Kirigami.Units.smallSpacing
		visible: !isDayView
		horizontalAlignment: Text.AlignHCenter
		verticalAlignment: Text.AlignVCenter
		text: model.label || ""
		opacity: isCurrent ? 1.0 : 0.5
		font.pixelSize: UI.Theme.mdFontSize
		color: today ? UI.Theme.accent : UI.Theme.text
		renderType: Text.NativeRendering
		elide: Text.ElideRight
	}

	// Day View Header (Day number with badge on today, plus overflow counter)
	Item {
		id: dayHeader
		visible: isDayView
		anchors.top: parent.top
		anchors.left: parent.left
		anchors.right: parent.right
		anchors.topMargin: 2
		anchors.leftMargin: 4
		anchors.rightMargin: 4
		height: Math.max(dayNumberLabel.implicitHeight, 14)

		Rectangle {
			id: todayBadge
			visible: today
			anchors.centerIn: dayNumberLabel
			width: Math.max(dayNumberLabel.implicitWidth + 6, dayNumberLabel.implicitHeight)
			height: Math.max(dayNumberLabel.implicitHeight, 14)
			radius: Math.min(height / 2, UI.Theme.xsRadius)
			color: UI.Theme.accent
		}

		Text {
			id: dayNumberLabel
			anchors.left: parent.left
			anchors.verticalCenter: parent.verticalCenter
			text: model.label || (typeof dayNumber !== "undefined" ? dayNumber : "")
			font.pixelSize: Math.max(9, Math.min(UI.Theme.smallFontSize, Math.floor(dayStyle.height / 3.5)))
			font.weight: today ? Font.Bold : Font.Normal
			color: today ? UI.Theme.textOnAccent : UI.Theme.text
			renderType: Text.NativeRendering
		}

		Text {
			id: overflowCountLabel
			anchors.right: parent.right
			anchors.verticalCenter: parent.verticalCenter
			visible: canShowText && eventCount > maxTextRows
			text: "+" + (eventCount - maxTextRows)
			font.pixelSize: Math.max(8, UI.Theme.xxsFontSize - 1)
			font.weight: Font.DemiBold
			color: UI.Theme.muted
			renderType: Text.NativeRendering
		}
	}

	// Tooltip displaying all events on hover
	PlasmaCore.ToolTipArea {
		id: dayToolTipArea
		anchors.fill: parent
		active: root.showTooltips
		visible: root.showTooltips
		mainText: containsMouse ? DisplayLocale.formatDate(thisDate, DisplayLocale.displayLocale().dateFormat(Locale.LongFormat)) : ""
		subText: containsMouse ? tooltipBody() : ""
		function tooltipBody() {
			if (!eventsLength(model.events)) {
				return ''
			}
			var lines = []
			for (var i = 0; i < eventsLength(model.events); i++) {
				var eventItem = eventAt(model.events, i)
				if (!eventItem) {
					continue
				}
				var line = ''
				var eventBullet = "■"
				if (new Date(eventItem.end.dateTime) < new Date()) {
					eventBullet = "✓"
				}
				line += '<font color="' + eventItem.backgroundColor + '">' + eventBullet + '</font> '
				line += '<b>' + Shared.escapeHtml(eventItem.summary) + ':</b> '
				line += Shared.escapeHtml(LocaleFuncs.formatEventDuration(eventItem, {
					relativeDate: thisDate,
					clock24h: (typeof appletConfig !== "undefined" && appletConfig) ? appletConfig.clock24h : true,
				}))
				lines.push(line)
			}
			return lines.join('<br>')
		}
	}

	// Dynamic sizing calculations
	readonly property int headerHeight: isDayView ? Math.max(dayNumberLabel.implicitHeight, 14) + 4 : 0
	readonly property int eventFontSize: Math.max(8, Math.min(10, UI.Theme.xxsFontSize))
	readonly property int eventRowHeight: Math.max(12, eventFontSize + 3)
	readonly property int availableEventsHeight: Math.max(0, dayStyle.height - headerHeight - 2)
	readonly property int maxTextRows: Math.floor(availableEventsHeight / (eventRowHeight + 1))
	readonly property bool canShowText: isDayView && maxTextRows >= 1 && dayStyle.width >= 36 && eventCount > 0
	onCanShowTextChanged: if (!canShowText) hoveredEventIndex = -1
	readonly property int visibleRowsCount: Math.min(eventCount, maxTextRows)

	// Events Column: small font, single line, ellipsis at end
	Column {
		id: eventsColumn
		z: 2
		visible: canShowText
		anchors.top: dayHeader.bottom
		anchors.topMargin: 2
		anchors.left: parent.left
		anchors.leftMargin: 2
		anchors.right: parent.right
		anchors.rightMargin: 2
		spacing: 1
		clip: true

		Repeater {
			model: visibleRowsCount

			Rectangle {
				id: eventRowItem
				required property int index

				readonly property var eventItem: eventAt(model.events, index)
				readonly property color eventColor: (eventItem && eventItem.backgroundColor) ? eventItem.backgroundColor : UI.Theme.accent
				readonly property string eventSummary: (eventItem && (eventItem.summary || eventItem._summary)) || i18nc("event with no summary", "(No title)")

				width: eventsColumn.width
				height: eventRowHeight
				radius: 2
				color: Qt.rgba(
					eventColor.r,
					eventColor.g,
					eventColor.b,
					eventMouseArea.pressed ? 0.45 : (eventMouseArea.containsMouse ? 0.35 : 0.22)
				)
				clip: true

				Accessible.role: Accessible.Button
				Accessible.name: eventSummary
				Accessible.onPressAction: dayStyle.activateEvent(eventRowItem.eventItem)

				QQC2.ToolTip.visible: eventMouseArea.containsMouse
				QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
				QQC2.ToolTip.text: {
					if (!eventRowItem.eventItem) {
						return eventRowItem.eventSummary
					}
					var lines = [eventRowItem.eventSummary]
					var duration = LocaleFuncs.formatEventDuration(eventRowItem.eventItem, {
						relativeDate: dayStyle.thisDate,
						clock24h: (typeof appletConfig !== "undefined" && appletConfig) ? appletConfig.clock24h : true,
					})
					if (duration && duration !== eventRowItem.eventSummary) {
						lines.push(duration)
					}
					if (eventRowItem.eventItem.location) {
						lines.push(eventRowItem.eventItem.location)
					}
					return lines.join("\n")
				}

				RowLayout {
					anchors.fill: parent
					anchors.leftMargin: 2
					anchors.rightMargin: 2
					spacing: 2

					Rectangle {
						Layout.preferredWidth: 2.5
						Layout.fillHeight: true
						Layout.topMargin: 1
						Layout.bottomMargin: 1
						radius: 1
						color: eventRowItem.eventColor
					}

					Text {
						Layout.fillWidth: true
						Layout.minimumWidth: 1
						text: eventRowItem.eventSummary
						font.pixelSize: eventFontSize
						font.family: UI.Theme.fontFamily
						color: UI.Theme.text
						elide: Text.ElideRight
						maximumLineCount: 1
						wrapMode: Text.NoWrap
						verticalAlignment: Text.AlignVCenter
						renderType: Text.NativeRendering
					}
				}

				MouseArea {
					id: eventMouseArea
					z: 1
					anchors.fill: parent
					hoverEnabled: true
					acceptedButtons: Qt.LeftButton
					cursorShape: Qt.PointingHandCursor
					onEntered: dayStyle.hoveredEventIndex = eventRowItem.index
					onExited: {
						if (dayStyle.hoveredEventIndex === eventRowItem.index) {
							dayStyle.hoveredEventIndex = -1
						}
					}
					onClicked: function(mouse) {
						mouse.accepted = true
						dayStyle.activateEvent(eventRowItem.eventItem)
					}
					onDoubleClicked: function(mouse) {
						// The first click already activated the event. Consume the
						// double-click so the day cell does not open its
						// new-event page instead.
						mouse.accepted = true
					}
					Component.onDestruction: {
						if (dayStyle.hoveredEventIndex === eventRowItem.index) {
							dayStyle.hoveredEventIndex = -1
						}
					}
				}
			}
		}
	}

	// Dots row: shown when events exist but cell size cannot fit text rows
	Row {
		id: dotsRow
		z: 1
		visible: isDayView && !canShowText && eventCount > 0
		anchors.horizontalCenter: parent.horizontalCenter
		anchors.bottom: parent.bottom
		anchors.bottomMargin: Math.max(2, Math.floor(dayStyle.height * 0.1))
		spacing: 2

		readonly property int maxDots: Math.max(1, Math.min(5, Math.floor((dayStyle.width - 4) / 6)))

		Repeater {
			model: Math.min(eventCount, dotsRow.maxDots)

			Rectangle {
				id: dotItem
				required property int index

				readonly property var ev: eventAt(model.events, index)
				width: Math.max(3, Math.min(5, Math.floor(dayStyle.width / 12)))
				height: width
				radius: width / 2
				color: (ev && ev.backgroundColor) ? ev.backgroundColor : UI.Theme.accent
			}
		}
	}

	Component.onCompleted: {
		if (stack.depth === 1 && today) {
			root.date = model
		}
	}
}

