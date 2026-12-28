const assert = require('assert')
const fs = require('fs')
const path = require('path')
const vm = require('vm')

const source = fs.readFileSync(
	path.join(__dirname, '../contents/ui/Shared.js'),
	'utf8'
).replace(/^\.pragma library\s*/, '')

const openedUrls = []
const warnings = []
const context = {
	Qt: {
		openUrlExternally(url) {
			openedUrls.push(url)
		},
		formatDateTime(date, format) {
			if (format !== 'yyyy-MM-dd') {
				return ''
			}
			const pad = value => String(value).padStart(2, '0')
			return date.getFullYear() + '-' + pad(date.getMonth() + 1) + '-' + pad(date.getDate())
		},
	},
	console: {
		warn(...args) {
			warnings.push(args)
		},
	},
}
vm.runInNewContext(source, context)

// External-link safety.
assert.strictEqual(context.isSafeExternalUrl('https://example.com/event'), true)
assert.strictEqual(context.isSafeExternalUrl('  http://example.com/event  '), true)
assert.strictEqual(context.isSafeExternalUrl('javascript:alert(1)'), false)
assert.strictEqual(context.isSafeExternalUrl('file:///etc/passwd'), false)
assert.strictEqual(context.isSafeExternalUrl('data:text/html,<script>'), false)
assert.strictEqual(context.isSafeExternalUrl('https://example.com/a b'), false)
assert.strictEqual(context.isSafeExternalUrl(''), false)
assert.strictEqual(context.isSafeExternalUrl(null), false)
assert.strictEqual(context.isSafeExternalUrl(42), false)

openedUrls.length = 0
warnings.length = 0
assert.strictEqual(context.openExternalUrl(' https://example.com/event '), true)
assert.deepStrictEqual(openedUrls, ['https://example.com/event'])
assert.strictEqual(context.openExternalUrl('javascript:alert(1)'), false)
assert.deepStrictEqual(openedUrls, ['https://example.com/event'])
assert.strictEqual(warnings.length, 1)

// Google Calendar new-event URL generation.
openedUrls.length = 0
context.openGoogleCalendarNewEventUrl(new Date(2026, 0, 5))
assert.deepStrictEqual(openedUrls, [
	'https://calendar.google.com/calendar/render?action=TEMPLATE&dates=20260105/20260106',
])
openedUrls.length = 0
context.openGoogleCalendarNewEventUrl(new Date(2026, 11, 31))
assert.deepStrictEqual(openedUrls, [
	'https://calendar.google.com/calendar/render?action=TEMPLATE&dates=20261231/20270101',
])

// Date comparisons and formatting helpers.
assert.strictEqual(
	context.isSameDate(new Date(2026, 11, 15, 1), new Date(2026, 11, 15, 23)),
	true
)
assert.strictEqual(
	context.isSameDate(new Date(2026, 11, 15), new Date(2026, 11, 16)),
	false
)
assert.strictEqual(
	context.isDateEarlier(new Date(2026, 11, 14, 23), new Date(2026, 11, 15)),
	true
)
assert.strictEqual(
	context.isDateEarlier(new Date(2026, 11, 15), new Date(2026, 11, 15)),
	false
)
assert.strictEqual(
	context.isDateAfter(new Date(2026, 11, 16), new Date(2026, 11, 15)),
	true
)
assert.strictEqual(
	context.isDateAfter(new Date(2026, 11, 15, 23), new Date(2026, 11, 15)),
	false
)
assert.strictEqual(context.dateString(new Date(Date.UTC(2026, 0, 5, 12))), '2026-01-05')
assert.strictEqual(context.localeDateString(new Date(2026, 0, 5, 12)), '2026-01-05')

// HTML/text rendering used by calendar tooltips and agenda items.
assert.strictEqual(context.escapeHtml(null), '')
assert.strictEqual(
	context.escapeHtml('<b>"x" & \'y\'</b>'),
	'&lt;b&gt;&quot;x&quot; &amp; &#39;y&#39;&lt;/b&gt;'
)
assert.strictEqual(
	context.renderText('<b>hi</b> & bye'),
	'&lt;b&gt;hi&lt;/b&gt; &amp; bye'
)
assert.strictEqual(context.renderText('line1\nline2'), 'line1<br>line2')
assert.strictEqual(context.renderText('line1\r\nline2'), 'line1<br>line2')
assert.strictEqual(context.renderText('a <br> b', true), 'a — b')
assert.strictEqual(
	context.renderText('see https://example.com/x now'),
	'see <a href="https://example.com/x">https://example.com/x</a>&nbsp; now'
)

// Merge helpers.
const target = { a: 1, b: 2 }
context.merge(target, { b: 3, c: 4 })
assert.deepStrictEqual(target, { a: 1, b: 3, c: 4 })
context.removeMissingKeys(target, { a: 10, c: 4 })
assert.deepStrictEqual(target, { a: 1, c: 4 })

console.log('PASS shared_helpers')
