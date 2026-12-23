const assert = require('node:assert/strict')
const fs = require('node:fs')
const path = require('node:path')
const test = require('node:test')

const uiRoot = path.join(__dirname, '../contents/ui')

function readUiSources(directory) {
	return fs.readdirSync(directory, { withFileTypes: true }).flatMap(entry => {
		const entryPath = path.join(directory, entry.name)
		if (entry.isDirectory()) return readUiSources(entryPath)
		return /\.(qml|js)$/.test(entry.name) ? [fs.readFileSync(entryPath, 'utf8')] : []
	})
}

test('widget source does not read OAuth credentials from a user config file', () => {
	const sources = readUiSources(uiRoot).join('\n')
	assert.doesNotMatch(sources, /Steal accessToken/i)
	assert.doesNotMatch(sources, /file:\/\/\/home\/[^/]+\/\.config\/plasma-org\.kde\.plasma\.desktop-appletsrc/)
	assert.doesNotMatch(sources, /DebugGoogleCalendarManager/)
})
