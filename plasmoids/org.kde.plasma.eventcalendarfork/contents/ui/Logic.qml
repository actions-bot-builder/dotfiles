// Legacy QML/JS keeps var declarations in block scope; changing to let would alter closure semantics.
// qmllint disable block-scope-var-declaration
// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import "./ErrorType.js" as ErrorType
import "./lib/GoogleOAuthConfig.js" as GoogleOAuthConfig
import "./lib/SafeConfig.js" as SafeConfig

Item {
	readonly property var popup: root.fullRepresentationItem

	//--- Main
	Component.onCompleted: {
		pollTimer.start()
	}


	//--- Update
	Timer {
		id: pollTimer

		repeat: true
		triggeredOnStart: true
		interval: plasmoid.configuration.eventsPollInterval * 60000
		onTriggered: logic.update()
	}

	function update() {
		logger.debug('update')
		logic.updateData()
	}

	function updateData() {
		logger.debug('updateData')
		logic.updateEvents()
	}



	//--- Events
	function updateEvents() {
		updateEventsTimer.restart()
	}
	Timer {
		id: updateEventsTimer
		interval: 1000
		onTriggered: logic.deferredUpdateEvents()
	}
	function deferredUpdateEvents() {
		var range = agendaModel.getDateRange(agendaModel.currentMonth)
		// console.log('   first', monthView.firstDisplayedDate())
		// console.log('    last', monthView.lastDisplayedDate())

		agendaModel.visibleDateMin = range.min
		agendaModel.visibleDateMax = range.max
		eventModel.fetchAll(range.min, range.max)
	}


	//---
	Connections {
		target: plasmoid.configuration

		//--- Events
		function onAccessTokenChanged() { logic.updateEvents() }
		function onCalendarIdListChanged() { logic.updateEvents() }
		function onEnabledCalendarPluginsChanged() { logic.updateEvents() }
		function onTasklistIdListChanged() { logic.updateEvents() }
		function onGoogleAccountsChanged() { logic.updateEvents() }
		function onGoogleActiveAccountIdChanged() { logic.updateEvents() }
		function onGoogleEventClickActionChanged() { logic.updateEvents() }

		//--- UI
		function onAgendaBreakupMultiDayEventsChanged() { if (popup) popup.updateUI() }
	}

	//---
	Connections {
		target: appletConfig
		function onClock24hChanged() { if (popup) popup.updateUI() }
	}

	//---
	property int currentErrorType: ErrorType.UnknownError
	function normalizedConfigValue(value) {
		return value ? String(value).trim() : ""
	}
	function currentGoogleCredentials() {
		return GoogleOAuthConfig.effectiveClientCredentials(plasmoid.configuration)
	}
	function currentGoogleClientId() {
		return currentGoogleCredentials().clientId
	}
	function currentGoogleUsesPkce() {
		return !currentGoogleCredentials().clientSecret
	}
	function parseGoogleAccounts() {
		var raw = plasmoid.configuration.googleAccounts
		if (!raw) {
			return []
		}
		if (Array.isArray(raw)) {
			return raw
		}
		try {
			var parsed = SafeConfig.parseBase64Json(raw, [])
			return Array.isArray(parsed) ? parsed : []
		} catch (e) {
			return []
		}
	}
	property string currentErrorMessage: {
		var accounts = parseGoogleAccounts()
		for (var i = 0; i < accounts.length; i++) {
			var account = accounts[i]
			if (account.reauthRequired) {
				return i18n("Google authorization expired or was revoked. Open Event Calendar Settings, select the account, and use Update Selected to reconnect it.")
			}
			if (account.sessionClientId && account.sessionClientId !== currentGoogleClientId()) {
				return i18n("Widget has been updated. Please logout and login to Google Calendar again.")
			}
			if (account.sessionUsesPkce === false) {
				continue
			}
			if (account.sessionUsesPkce === true && currentGoogleUsesPkce() === false) {
				return i18n("Widget has been updated. Please logout and login to Google Calendar again.")
			}
		}
		if (plasmoid.configuration.access_token) {
			return i18n("Logged out of Google. Please login again.")
		} else {
			return ""
		}
	}
	function clearError() {
		currentErrorType = ErrorType.NoError
		if (popup) popup.clearError()
	}
	Connections {
		target: eventModel
		function onError(msg, errorType) {
			logic.currentErrorMessage = msg
			logic.currentErrorType = errorType
			if (popup) popup.showError(logic.currentErrorMessage)
		}
	}

	//---
	Connections {
		target: eventModel
		function onCalendarFetched(calendarId, data) {
			logger.debug('onCalendarFetched', calendarId)
			// logger.debug('onCalendarFetched', calendarId, JSON.stringify(data, null, '\t'))
			if (popup) popup.deferredUpdateUI()
		}
		function onAllDataFetched() {
			logger.debug('onAllDataFetched')
			if (popup) popup.deferredUpdateUI()
		}
		function onEventCreated(calendarId, data) {
			logger.logJSON('onEventCreated', calendarId, data)
			if (popup) popup.deferredUpdateUI()
		}
		function onEventUpdated(calendarId, eventId, data) {
			logger.logJSON('onEventUpdated', calendarId, eventId, data)
			if (popup) popup.deferredUpdateUI()
		}
		function onEventDeleted(calendarId, eventId, data) {
			logger.logJSON('onEventDeleted', calendarId, eventId, data)
			if (popup) popup.deferredUpdateUI()
		}
	}

	//---
	Connections {
		target: networkMonitor
		function onIsConnectedChanged() {
			if (networkMonitor.isConnected) {
				if (logic.currentErrorType == ErrorType.NetworkError) {
					logic.clearError()
				}
				logic.update()
			}
		}
	}
}
