const assert = require('assert')
const fs = require('fs')
const path = require('path')

function read(relativePath) {
	return fs.readFileSync(path.join(__dirname, '..', relativePath), 'utf8')
}

const daysCalendar = read('contents/ui/DaysCalendar.qml')
const popupView = read('contents/ui/PopupView.qml')
const agendaView = read('contents/ui/AgendaView.qml')

// The old agenda refresh button must not come back alongside the header one.
for (const [name, source] of [['PopupView.qml', popupView], ['AgendaView.qml', agendaView]]) {
	assert.ok(
		!source.includes('id: refreshButton') && !source.includes('view-refresh'),
		`${name} must not define the old agenda refresh button`
	)
}
assert.ok(
	/anchors\.right:\s*parent\.right/.test(popupView),
	'the agenda error message must not anchor against a removed refresh button'
)

// The refresh action belongs to the calendar header row, before the
// previous/today/next controls and using the same ToolButton type.
const headerStart = daysCalendar.indexOf('RowLayout {')
const refreshIndex = daysCalendar.indexOf('id: refreshButton')
const previousIndex = daysCalendar.indexOf('id: previousButton')
const canvasStart = daysCalendar.indexOf('// Paints the inner grid')
assert.ok(headerStart >= 0 && headerStart < refreshIndex, 'refresh must be in the header row')
assert.ok(refreshIndex < previousIndex && previousIndex < canvasStart,
	'refresh must sit directly before the previous button')
assert.match(
	daysCalendar.slice(headerStart, refreshIndex),
	/PlasmaComponents3\.ToolButton\s*\{\s*$/,
	'refresh must use the shared header ToolButton style'
)
const refreshBlock = daysCalendar.slice(refreshIndex, previousIndex)
assert.match(refreshBlock, /icon\.name:\s*["']view-refresh["']/)
assert.match(refreshBlock, /onClicked:\s*logic\.update\(\)/)

console.log('PASS calendar_refresh_placement')
