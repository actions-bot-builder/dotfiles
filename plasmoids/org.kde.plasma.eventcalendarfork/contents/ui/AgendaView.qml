// Legacy QML/JS keeps var declarations in block scope; changing to let would alter closure semantics.
// qmllint disable block-scope-var-declaration
// Loader/StackView items and Plasma config maps are dynamic at runtime; qmllint sees only base types.
// qmllint disable missing-property
// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts

import "Shared.js" as Shared
import "LocaleFuncs.js" as LocaleFuncs
import "lib/AgendaScroll.js" as AgendaScroll
import CommonUi 1.0 as UI

Item {
	id: agendaView

	Rectangle {
		z: -1
		anchors.fill: parent
		color: UI.Theme.surface
		radius: UI.Theme.cardRadius
		border.width: UI.Theme.borderWidth
		border.color: UI.Theme.border
		clip: true
	}

	property int scrollbarWidth: 0
	property var pendingScrollAnchor: null
	property real scrollAnchorY: -1
	property int scrollRevision: 0
	property int capturedScrollRevision: 0

	function agendaTimelineDates() {
		var dates = []
		var count = root.agendaModel ? root.agendaModel.count : 0
		for (var i = 0; i < count; i++) {
			var agendaItem = root.agendaModel.get(i)
			dates.push(agendaItem ? agendaItem.date : null)
		}
		return dates
	}

	function agendaTimelineHeights() {
		var heights = []
		for (var i = 0; i < agendaRepeater.count; i++) {
			var agendaListItem = agendaRepeater.itemAt(i)
			heights.push(agendaListItem ? agendaListItem.height : 0)
		}
		return heights
	}

	function captureScrollAnchor() {
		capturedScrollRevision = scrollRevision
		return AgendaScroll.captureAnchor(agendaTimelineDates(), agendaTimelineHeights(),
			agendaColumn.spacing, agendaScrollView.scrollY)
	}

	function applyScrollAnchor() {
		if (!pendingScrollAnchor) {
			return -1
		}
		var y = AgendaScroll.resolveAnchor(pendingScrollAnchor, agendaTimelineDates(),
			agendaTimelineHeights(), agendaColumn.spacing)
		if (y === null) {
			return -1
		}
		agendaScrollView.scrollToY(y)
		return agendaScrollView.scrollY
	}

	function stopScrollAnchorRestore() {
		scrollAnchorTimer.stop()
		scrollToIndexTimer.stop()
		pendingScrollAnchor = null
		scrollAnchorY = -1
	}

	function noteUserScroll() {
		scrollRevision += 1
		stopScrollAnchorRestore()
	}

	function restoreScrollAnchor(anchor) {
		if (!anchor) {
			return
		}
		if (capturedScrollRevision !== scrollRevision || agendaScrollView.moving) {
			stopScrollAnchorRestore()
			return
		}
		// An anchor restore supersedes a delayed scroll-to-date timer.
		scrollToIndexTimer.stop()
		pendingScrollAnchor = anchor
		scrollAnchorY = applyScrollAnchor()
		if (scrollAnchorY >= 0) {
			scrollAnchorTimer.restart()
		} else {
			stopScrollAnchorRestore()
		}
	}

	function reapplyScrollAnchor() {
		if (!pendingScrollAnchor) {
			return
		}
		scrollAnchorY = applyScrollAnchor()
		if (scrollAnchorY >= 0) {
			scrollAnchorTimer.restart()
		}
	}

	function updateScrollbarWidth() {
		var bar = agendaScrollView.QQC2.ScrollBar.vertical
		var width = 0
		if (bar && bar.visible && bar.size < 1.0) {
			width = bar.width > 0 ? bar.width : (bar.implicitWidth || 0)
		}
		if (scrollbarWidth !== width) {
			scrollbarWidth = width
		}
	}

	property color inProgressColor: appletConfig.agendaInProgressColor
	property int inProgressFontWeight: Font.Bold

	property color isOverdueColor: UI.Theme.danger
	property int isOverdueFontWeight: Font.Bold

	signal newEventFormOpened(var agendaItem, var calendarSelector)
	signal submitNewEventForm(string calendarId, var date, string text)

	Connections {
		target: eventModel
		function onEventCreated(calendarId, data) {
			notificationManager.notify({
				appName: i18n("Event Calendar"),
				appIcon: "resource-calendar-insert",
				// expireTimeout: 10000,
				summary: data.summary,
				body: LocaleFuncs.formatEventDuration(data, {
					relativeDate: timeModel.currentTime,
					clock24h: appletConfig.clock24h,
				})
			})
		}
		function onEventDeleted(calendarId, eventId, data) {
			logger.logJSON('AgendaView.onEventDeleted', data)
			notificationManager.notify({
				appName: i18n("Event Calendar"),
				appIcon: "user-trash-symbolic",
				// expireTimeout: 10000,
				summary: data.summary,
				body: LocaleFuncs.formatEventDuration(data, {
					relativeDate: timeModel.currentTime,
					clock24h: appletConfig.clock24h,
				})
			})
		}
	}

	Component.onCompleted: updateScrollbarWidth()
	onWidthChanged: updateScrollbarWidth()
	onHeightChanged: updateScrollbarWidth()

	Flickable {
		id: agendaScrollView
		anchors.fill: parent
		anchors.leftMargin: UI.Theme.padding
		anchors.topMargin: UI.Theme.padding
		anchors.bottomMargin: UI.Theme.padding
		anchors.rightMargin: UI.Theme.space2
		clip: true
		boundsBehavior: Flickable.StopAtBounds
		flickableDirection: Flickable.VerticalFlick
		readonly property int verticalBarWidth: verticalScrollBar.width > 0 ? verticalScrollBar.width : verticalScrollBar.implicitWidth
		readonly property int contentRightPadding: (verticalScrollBar.visible && verticalScrollBar.size < 1.0)
			? verticalBarWidth + UI.Theme.space6
			: Math.max(0, UI.Theme.padding - UI.Theme.space2)
		readonly property int viewportWidth: Math.max(0, width - contentRightPadding)
		readonly property int viewportHeight: height
		readonly property int scrollY: contentY
		readonly property int contentHeightValue: contentHeight
		contentWidth: width
		contentHeight: agendaColumn.implicitHeight

		HoverHandler {
			id: scrollAreaHover
		}

		QQC2.ScrollBar.vertical: UI.ScrollBar {
			id: verticalScrollBar
			autoHide: true
			areaHovered: scrollAreaHover.hovered
			onPressedChanged: if (pressed) agendaView.noteUserScroll()
		}

		onContentHeightChanged: agendaView.reapplyScrollAnchor()
		onMovementStarted: agendaView.noteUserScroll()

		// onScrollYChanged: console.log('scrollY', scrollY)

		ColumnLayout {
			id: agendaColumn
			width: agendaScrollView.viewportWidth
			spacing: appletConfig.agendaDaySpacing

			Repeater {
				id: agendaRepeater

				property bool populated: false
				// onPopulatedChanged: console.log(Date.now(), 'agendaRepeater.populated', populated)
				model: root.agendaModel
				delegate: AgendaListItem {
					// visible: agendaRepeater.populated
					width: parent.width
					onHeightChanged: agendaView.reapplyScrollAnchor()
					// onHeightChanged: {
					// 	if (scrollToIndexTimer.running) {
					// 		scrollToIndexTimer.updatePosition()
					// 	}
					// }

					// Component.onCompleted: console.log(Date.now(), 'AgendaListItem.onCompleted', index)
					// Component.onDestruction: console.log(Date.now(), 'AgendaListItem.onDestruction', index)
				}

				function onItemAdded(index, item) {
					// console.log(Date.now(), 'agendaRepeater.itemAdded', index)
					if (index === root.agendaModel.count-1) {
						populated = true
					}
				}
				function onItemRemoved(index, item) {
					// console.log(Date.now(), 'agendaRepeater.onItemRemoved', index)
					populated = false
				}
			}
		}

		function getCurrentAgendaItem() {
			if (agendaRepeater.count === 0 || scrollY < 0) {
				return null
			} else {
				var offsetY = 0
				for (var i = 0; i < agendaRepeater.count; i++) {
					var agendaListItem = agendaRepeater.itemAt(i)
					offsetY += agendaListItem ? agendaListItem.height : 0
					// console.log('\t', i, agendaListItem, agendaListItem.height)
					if (i != agendaRepeater.count-1) {
						offsetY += agendaColumn.spacing
					}

					if (offsetY >= scrollY) {
						return agendaListItem
					}
				}
				return null
			}
		}

		function getItemOffsetY(index) {
			// console.log('getItemOffsetY', index)
			if (index <= 0) {
				return 0
			} else if (index < agendaRepeater.count) {
				// console.log('\t', index < agendaRepeater.count)
				var offsetY = 0
				for (var i = 0; i < Math.min(index, agendaRepeater.count); i++) {
					var agendaListItem = agendaRepeater.itemAt(i)
					offsetY += agendaListItem ? agendaListItem.height : 0
					// console.log('\t', i, agendaListItem, agendaListItem.height)
					if (i != agendaRepeater.count-1) {
						offsetY += agendaColumn.spacing
					}
				}
				return offsetY
			} else { // index >= agendaRepeater.count
				return agendaScrollView.contentHeightValue
			}
		}

		function scrollToY(offsetY) {
			var maxY = Math.max(0, contentHeightValue - viewportHeight)
			contentY = Math.max(0, Math.min(offsetY, maxY))
		}

		function positionViewAtBeginning() {
			agendaView.stopScrollAnchorRestore()
			agendaView.scrollRevision += 1
			scrollToY(0)
		}

		function positionViewAtIndex(i) {
			agendaView.stopScrollAnchorRestore()
			agendaView.scrollRevision += 1
			var offsetY = getItemOffsetY(i)
			scrollToY(offsetY)
		}

		function positionViewAtEvent(agendaItemIndex, eventIndex) {
			agendaView.stopScrollAnchorRestore()
			agendaView.scrollRevision += 1
			var offsetY = getItemOffsetY(agendaItemIndex)
			var agendaListItem = agendaRepeater.itemAt(agendaItemIndex)
			offsetY += agendaListItem.getEventOffset(eventIndex)
			scrollToY(offsetY)
		}

		function positionViewAtTask(agendaItemIndex, taskIndex) {
			agendaView.stopScrollAnchorRestore()
			agendaView.scrollRevision += 1
			var offsetY = getItemOffsetY(agendaItemIndex)
			var agendaListItem = agendaRepeater.itemAt(agendaItemIndex)
			var eventIndex = agendaListItem.agendaItemEvents.count + taskIndex
			offsetY += agendaListItem.getEventOffset(eventIndex)
			scrollToY(offsetY)
		}

		function positionViewAtEnd() {
			agendaView.stopScrollAnchorRestore()
			agendaView.scrollRevision += 1
			scrollToY(contentHeightValue)
		}
	}

	Connections {
		target: agendaScrollView.QQC2.ScrollBar.vertical
		function onWidthChanged() { updateScrollbarWidth() }
		function onImplicitWidthChanged() { updateScrollbarWidth() }
		function onVisibleChanged() { updateScrollbarWidth() }
		function onSizeChanged() { updateScrollbarWidth() }
	}

	Timer {
		id: scrollAnchorTimer
		interval: 100
		repeat: false
		onTriggered: {
			if (!agendaView.pendingScrollAnchor) {
				return
			}
			// Never pull the view back after the user has scrolled away from
			// the restored position.
			if (agendaView.scrollAnchorY >= 0
					&& Math.abs(agendaScrollView.scrollY - agendaView.scrollAnchorY) > 1) {
				agendaView.stopScrollAnchorRestore()
				return
			}
			var previousAnchorY = agendaView.scrollAnchorY
			agendaView.scrollAnchorY = agendaView.applyScrollAnchor()
			if (agendaView.scrollAnchorY >= 0
					&& Math.abs(agendaView.scrollAnchorY - previousAnchorY) > 0.5) {
				agendaView.scrollAnchorTimer.restart()
				return
			}
			// Layout has settled; stop reacting to later row height changes.
			agendaView.stopScrollAnchorRestore()
		}
	}

	// TODO: properly detect when all events have completed loading
	Timer {
		id: scrollToIndexTimer
		property int itemIndex: -1
		interval: 400 // Give events time to populate
		onTriggered: updatePosition()
		function scrollTo(i) {
			itemIndex = i
			restart()
		}
		function updatePosition() {
			// console.log('updatePosition', itemIndex, Date.now())
			agendaScrollView.positionViewAtIndex(itemIndex)
		}
	}

	function scrollToTop() {
		stopScrollAnchorRestore()
		agendaScrollView.positionViewAtBeginning()
	}

	function scrollToDate(date) {
		stopScrollAnchorRestore()
		for (var i = 0; i < root.agendaModel.count; i++) {
			var agendaItem = root.agendaModel.get(i)
			if (Shared.isSameDate(date, agendaItem.date)) {
				agendaScrollView.positionViewAtIndex(i)
				scrollToIndexTimer.scrollTo(i)
				return
			} else if (Shared.isDateEarlier(date, agendaItem.date)) {
				// If the date is smaller than the current agendaItem.date, scroll to the previous agendaItem.
				if (i > 0) {
					agendaScrollView.positionViewAtIndex(i-1)
					scrollToIndexTimer.scrollTo(i-1)
				} else {
					agendaScrollView.positionViewAtBeginning()
				}
				return
			}
		}
		// If the date is greater than any item in the agenda, scroll to the bottom.
		agendaScrollView.positionViewAtEnd()
	}

	// [Note] This function is untested!
	function scrollToEvent(date, eventId) {
		stopScrollAnchorRestore()
		for (var i = 0; i < agendaRepeater.model.count; i++) {
			var agendaItem = agendaRepeater.model.get(i)
			if (Shared.isSameDate(date, agendaItem.date)) {
				var agendaListItem = agendaRepeater.itemAt(i)
				var eventIndex = agendaListItem.indexOfEvent(eventId)
				if (eventIndex >= 0) {
					scrollToIndexTimer.scrollTo(i)
				}
				return
			} else if (Shared.isDateEarlier(date, agendaItem.date)) {
				// If the date is smaller than the current agendaItem.date, then we've iterated past the target date.
				return
			}
		}
		// The date was greater than any item in the agenda.
	}
}
