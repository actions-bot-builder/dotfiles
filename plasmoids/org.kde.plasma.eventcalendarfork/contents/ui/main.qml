// Legacy QML/JS keeps var declarations in block scope; changing to let would alter closure semantics.
// qmllint disable block-scope-var-declaration
// Loader/StackView items and Plasma config maps are dynamic at runtime; qmllint sees only base types.
// qmllint disable missing-property
// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Layouts

import org.kde.kirigami as Kirigami
import org.kde.plasma.plasmoid
import org.kde.plasma.core as PlasmaCore
import org.kde.plasma.components as PlasmaComponents3
import org.kde.plasma.plasma5support as Plasma5Support
import org.kde.config as KConfig
import org.kde.kcmutils as KCMUtils


import "./lib"
import "DisplayLocale.js" as DisplayLocale

PlasmoidItem {
	id: root

	Logger {
		id: logger
		name: 'eventcalendar'
		showDebug: plasmoid.configuration.debugging
		// showDebug: true
	}

	ConfigMigration { id: configMigration }
	AppletConfig { id: appletConfig }
	NotificationManager { id: notificationManager }
	NetworkMonitor { id: networkMonitor }

	property alias eventModel: eventModelImpl
	property alias agendaModel: agendaModel
	property alias timeModel: timeModelImpl

	TimeModel { id: timeModelImpl }
	EventModel { id: eventModelImpl }
	UpcomingEvents { id: upcomingEvents }
	AgendaModel {
		id: agendaModel
		eventModel: eventModelImpl
		timeModel: timeModelImpl
		Component.onCompleted: logger.debug('AgendaModel.onCompleted')
	}
	Logic { id: logic }

	function formatClipboardText() {
		return DisplayLocale.formatDateTime(timeModel.currentTime, DisplayLocale.displayLocale().dateTimeFormat(Locale.LongFormat))
	}

	function copyCurrentDateTime() {
		clipboardHelper.copyText(formatClipboardText())
	}

	TextEdit {
		id: clipboardHelper
		visible: false
		function copyText(text) {
			clipboardHelper.text = text
			clipboardHelper.selectAll()
			clipboardHelper.copy()
		}
	}

	toolTipItem: Loader {
		id: tooltipLoader

		Layout.minimumWidth: item ? item.implicitWidth : 0
		Layout.maximumWidth: item ? item.implicitWidth : 0
		Layout.minimumHeight: item ? item.implicitHeight : 0
		Layout.maximumHeight: item ? item.implicitHeight : 0

		source: "TooltipView.qml"
		onStatusChanged: {
			if (status === Loader.Ready && item) {
				item.appletItem = root
			}
		}
	}

	Plasma5Support.DataSource {
		id: executable
		engine: "executable"
		connectedSources: []
		function onNewData(sourceName, data) {
			disconnectSource(sourceName) // cmd finished
		}
		function getUniqueId(cmd) {
			// Note: we assume that 'cmd' is executed quickly so that a previous call
			// with the same 'cmd' has already finished (otherwise no new cmd will be
			// added because it is already in the list)
			// Workaround: We append spaces onto the user's command to workaround this.
			var cmd2 = cmd
			for (var i = 0; i < 10; i++) {
				if (executable.connectedSources.includes(cmd2)) {
					cmd2 += ' '
				}
			}
			return cmd2
		}
		function exec(cmd) {
			connectSource(getUniqueId(cmd))
		}
	}

	property Component clockComponent: ClockView {
		id: clock

		currentTime: timeModel.currentTime

		MouseArea {
			id: mouseArea
			anchors.fill: parent

			property int wheelDelta: 0

			onClicked: function(mouse) {
				if (mouse.button == Qt.LeftButton) {
					root.expanded = !root.expanded
				}
			}

			onWheel: function(wheel) {
				var delta = wheel.angleDelta.y || wheel.angleDelta.x
				wheelDelta += delta

				// Magic number 120 for common "one click"
				// See: https://doc.qt.io/qt-5/qml-qtquick-wheelevent.html#angleDelta-prop
				while (wheelDelta >= 120) {
					wheelDelta -= 120
					onScrollUp()
				}
				while (wheelDelta <= -120) {
					wheelDelta += 120
					onScrollDown()
				}
			}

			function onScrollUp() {
				if (plasmoid.configuration.clockMouseWheel === 'RunCommands') {
					executable.exec(plasmoid.configuration.clockMouseWheelUp)
				}
			}
			function onScrollDown() {
				if (plasmoid.configuration.clockMouseWheel === 'RunCommands') {
					executable.exec(plasmoid.configuration.clockMouseWheelDown)
				}
			}
		}
	}

	property Component popupComponent: PopupView {
		id: popup

		eventModel: root.eventModel
		agendaModel: root.agendaModel

		// Keep the pin button clear of the calendar at the top-right of the popup.
		property bool isPinVisible: {
			// plasmoid.location == PlasmaCore.Types.Floating when using plasmawindowed and when used as a desktop widget.
			return plasmoid.location != PlasmaCore.Types.Floating
		}
		padding: Kirigami.Units.largeSpacing
		topPadding: isPinVisible ? padding + pinButton.height : padding

		property bool isExpanded: root.expanded
		onIsExpandedChanged: {
			logger.debug('isExpanded', isExpanded)
			if (isExpanded) {
				updateToday()
			}
		}

		function updateToday() {
			setToday(timeModel.currentTime)
		}

		function setToday(d) {
			logger.debug('setToday', d)
			today = d
			// console.log(root.timezone, dataSource.data[root.timezone]["DateTime"])
			logger.debug('currentTime', timeModel.currentTime)
			monthViewDate = today
			selectedDate = today
			scrollToSelection()
		}

		Connections {
			target: timeModel
			function onDateChanged() {
				popup.updateToday()
				logger.debug('root.onDateChanged', timeModel.currentTime, popup.today)
			}
		}

		// Allows the user to keep the calendar open for reference
		PlasmaComponents3.ToolButton {
			id: pinButton
			visible: isPinVisible
			anchors.right: parent.right
			width: Math.round(Kirigami.Units.gridUnit * 1.25)
			height: width
			checkable: true
			icon.name: "window-pin"
			checked: plasmoid.configuration.pin
			onCheckedChanged: plasmoid.configuration.pin = checked
		}

	}

	Plasmoid.backgroundHints: PlasmaCore.Types.NoBackground
	hideOnWindowDeactivate: !plasmoid.configuration.pin

	property bool isDesktopContainment: plasmoid.location == PlasmaCore.Types.Floating
	preferredRepresentation: isDesktopContainment ? fullRepresentation : compactRepresentation
	compactRepresentation: clockComponent
	fullRepresentation: popupComponent

	Plasmoid.contextualActions: [
		PlasmaCore.Action {
			id: clipboardAction
			text: i18n("Copy to Clipboard")
			icon.name: "edit-copy"
			onTriggered: copyCurrentDateTime()
		},
		PlasmaCore.Action {
			text: i18n("Refresh Events")
			icon.name: "view-refresh"
			onTriggered: logic.updateEvents()
		},
		PlasmaCore.Action {
			text: i18nd("plasma_applet_org.kde.plasma.digitalclock", "Adjust Date and Time…")
			// icon.name: "clock"
			icon.name: "preferences-system-time"
			visible: KConfig.KAuthorized.authorize("kcm_clock")
			onTriggered: KCMUtils.KCMLauncher.openSystemSettings("kcm_clock")
		},
		PlasmaCore.Action {
			// text: i18nd("plasma_applet_org.kde.plasma.digitalclock", "Set Time Format…")
			// icon.name: "gnumeric-format-thousand-separator"
			text: i18n("Set Language…")
			icon.name: "preferences-desktop-locale"
			visible: KConfig.KAuthorized.authorizeControlModule("kcm_regionandlang")
			onTriggered: KCMUtils.KCMLauncher.openSystemSettings("kcm_regionandlang")
		}
	]

	Component.onCompleted: {
		// Plasmoid.internalAction("configure").trigger()
	}

	// Timer {
	// 	interval: 400
	// 	running: true
	// 	onTriggered: {
	// 		plasmoid.expanded = true
	// 		root.Plasmoid.fullRepresentationItem.Layout.minimumWidth = 1000
	// 		root.Plasmoid.fullRepresentationItem.Layout.minimumHeight = 600
	// 	}
	// }
}
