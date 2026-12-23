const assert = require('node:assert/strict')
const fs = require('node:fs')
const path = require('node:path')
const test = require('node:test')

const uiRoot = path.join(__dirname, '../contents/ui')

test('calendar event colors use shared semantic tokens', () => {
	const plasmaCalendar = fs.readFileSync(
		path.join(uiRoot, 'calendars/PlasmaCalendarManager.qml'),
		'utf8'
	)
	assert.equal(
		(plasmaCalendar.match(/"backgroundColor": UI\.Theme\.accent\.toString\(\),/g) || []).length,
		2
	)
	assert.doesNotMatch(plasmaCalendar, /#[0-9a-f]{3,8}/i)
})
