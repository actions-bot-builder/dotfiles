// Plasma exposes context properties (plasmoid, config, i18n, ...) at runtime; qmllint lints the file standalone.
// qmllint disable unqualified
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtCore

import "../lib"
import CommonUi 1.0 as UI

ConfigPage {
	id: page

	readonly property string localCalendarDir: String(StandardPaths.writableLocation(StandardPaths.GenericDataLocation)).replace(/^file:\/\//, "") + "/plasma_org.kde.plasma.eventcalendarfork"

	function normalizeLocalPath(value) {
		var path = String(value || "").trim()
		if (path.indexOf("file://") === 0) {
			path = path.slice(7)
		}
		return path
	}

	function isAllowedCalendarUrl(value) {
		var trimmed = String(value || "").trim()
		if (!trimmed) {
			return true
		}
		if (/^https?:\/\/\S+$/i.test(trimmed)) {
			return true
		}
		var path = normalizeLocalPath(trimmed)
		return path.indexOf(localCalendarDir + "/") === 0 && /\.ics$/i.test(path)
	}

	Base64JsonListModel {
		id: calendarsModel
		configKey: 'icalCalendarList'

		function addCalendar() {
			addItem({
				url: '',
				name: 'Label',
				backgroundColor: '' + UI.Theme.accent,
				show: true,
				isReadOnly: true,
			})
		}

		function addNewCalendar() {
			var icsPath = localCalendarDir + '/calendar.ics'
			addItem({
				url: icsPath,
				name: 'Label',
				backgroundColor: '' + UI.Theme.accent,
				show: true,
				isReadOnly: true,
			})
		}
	}

	RowLayout {
		HeaderText {
			text: i18n("Calendars")
		}
		Button {
			icon.name: "resource-calendar-insert"
			text: i18n("Add Calendar")
			onClicked: calendarsModel.addCalendar()
		}
		Button {
			icon.name: "resource-calendar-insert"
			text: i18n("New Calendar")
			onClicked: calendarsModel.addNewCalendar()
		}
	}

	ColumnLayout {
		Layout.fillWidth: true
		spacing: 20 * Screen.devicePixelRatio // x4 the default spacing (5px)

		Repeater {
			model: calendarsModel
			delegate: RowLayout {
				spacing: 0

				CheckBox {
					Layout.preferredHeight: labelTextField.height
					Layout.preferredWidth: height
					Layout.alignment: Qt.AlignTop
					checked: show

					onClicked: {
						calendarsModel.setProperty(index, 'show', checked)
					}
				}
				ColumnLayout {
					RowLayout {
						Rectangle {
							Layout.preferredHeight: labelTextField.height
							Layout.preferredWidth: height
							color: model.backgroundColor
						}
						TextField {
							id: labelTextField
							Layout.fillWidth: true
							text: model.name
							placeholderText: i18n("Calendar Label")
						}
						Button {
							icon.name: "trash-empty"
							onClicked: calendarsModel.removeIndex(index)
						}
					}
					RowLayout {
						TextField {
							id: calendarUrlField
							Layout.fillWidth: true
							text: model.url
							placeholderText: i18n("https:// URL or local %1/*.ics file", localCalendarDir)
							onTextChanged: {
								if (isAllowedCalendarUrl(text)) {
									calendarsModel.setItemProperty(index, 'url', text.trim())
								}
							}
						}

						Button {
							icon.name: "folder-open"
							text: i18n("Browse")
							onClicked: {
								filePicker.open()
							}

								FileDialog {
									id: filePicker

									nameFilters: [ i18n("iCalendar (*.ics)") ]
									currentFolder: "file://" + localCalendarDir

								onAccepted: {
									var selected = selectedFile.toString()
									if (isAllowedCalendarUrl(selected)) {
										calendarUrlField.text = selected
									}
								}
							}
						}
					}
				}
			}
		}
	}
}
