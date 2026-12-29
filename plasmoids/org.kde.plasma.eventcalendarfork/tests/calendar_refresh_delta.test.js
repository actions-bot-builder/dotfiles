const assert = require('assert')
const fs = require('fs')
const path = require('path')

const delta = require('../contents/ui/lib/CalendarModelDelta.js')
const agendaScroll = require('../contents/ui/lib/AgendaScroll.js')

function event(id, options) {
	return Object.assign({
		id,
		summary: id,
		startDateTime: new Date(2026, 0, 1, 9, 0),
		endDateTime: new Date(2026, 0, 1, 10, 0),
		end: { dateTime: new Date(2026, 0, 1, 10, 0) },
	}, options || {})
}

// Storage for nested ListModel roles behaves like a list with count/get rather
// than a JavaScript Array; comparisons must handle both representations.
function listLike(items) {
	return {
		count: items.length,
		get(index) {
			return items[index]
		},
	}
}

function day(year, month, dayNumber, events, showEventBadge) {
	return {
		yearNumber: year,
		monthNumber: month,
		dayNumber,
		events: listLike(events || []),
		showEventBadge: showEventBadge === undefined ? (events || []).length > 0 : showEventBadge,
	}
}

function agendaItem(dayNumber, events, tasks) {
	return {
		date: new Date(2026, 0, dayNumber),
		events: listLike(events || []),
		tasks: listLike(tasks || []),
	}
}

// An unchanged refresh produces no row rewrites at all.
const existingAgenda = [
	agendaItem(1, [event('a')]),
	agendaItem(2, []),
	agendaItem(3, [event('c')]),
]
const refreshedAgenda = [
	{ date: new Date(2026, 0, 1), events: [event('a')], tasks: [] },
	{ date: new Date(2026, 0, 2), events: [], tasks: [] },
	{ date: new Date(2026, 0, 3), events: [event('c')], tasks: [] },
]
assert.deepStrictEqual(
	delta.planAgendaUpdate(existingAgenda, refreshedAgenda),
	[],
	'an unchanged refresh must not rewrite agenda rows'
)

// Adding an event rewrites only its day row.
const addedAgenda = refreshedAgenda.map(item => ({
	...item,
	events: item.events.slice(),
	tasks: item.tasks.slice(),
}))
addedAgenda[1].events.push(event('b'))
assert.deepStrictEqual(
	delta.planAgendaUpdate(existingAgenda, addedAgenda).map(op => ({
		type: op.type,
		index: op.index,
	})),
	[{ type: 'set', index: 1 }],
	'adding an event must only update that day'
)

// Deleting an event rewrites only its day row.
const removedAgenda = refreshedAgenda.map(item => ({
	...item,
	events: item.events.slice(),
	tasks: item.tasks.slice(),
}))
removedAgenda[2].events = []
assert.deepStrictEqual(
	delta.planAgendaUpdate(existingAgenda, removedAgenda).map(op => ({
		type: op.type,
		index: op.index,
	})),
	[{ type: 'set', index: 2 }],
	'deleting an event must only update that day'
)

// Inserting and removing days still keeps surviving day rows in place.
const shiftedAgenda = [
	{ date: new Date(2026, 0, 2), events: [], tasks: [] },
	{ date: new Date(2026, 0, 4), events: [], tasks: [] },
]
assert.deepStrictEqual(
	delta.planAgendaUpdate(existingAgenda, shiftedAgenda).map(op => ({
		type: op.type,
		index: op.index,
	})),
	[
		{ type: 'remove', index: 0 },
		{ type: 'remove', index: 1 },
		{ type: 'insert', index: 1 },
	],
	'date changes must update only affected agenda rows'
)


// Month day updates only touch days whose events or badge changed.
const days = [
	day(2026, 1, 1, [event('a')]),
	day(2026, 1, 2, [event('b')]),
	day(2026, 1, 3, []),
]
const sameEvents = [
	[event('a')],
	[event('b')],
	[],
]
assert.deepStrictEqual(
	delta.planDayUpdates(days, sameEvents),
	[],
	'an unchanged refresh must not touch month day rows'
)

const addedEvents = [
	[event('a')],
	[event('b'), event('c')],
	[],
]
assert.deepStrictEqual(
	delta.planDayUpdates(days, addedEvents).map(update => update.index),
	[1],
	'adding an event must only touch its day'
)

const removedEvents = [
	[],
	[event('b')],
	[],
]
assert.deepStrictEqual(
	delta.planDayUpdates(days, removedEvents).map(update => update.index),
	[0],
	'deleting an event must only touch its day'
)

// All-day and multi-day events span the right local-day cells.
const firstDay = new Date(2026, 0, 1)
assert.deepStrictEqual(
	delta.eventDayRange(event('timed'), firstDay, 31),
	{ startIndex: 0, endIndex: 0 }
)
assert.deepStrictEqual(
	delta.eventDayRange(event('all-day', {
		startDateTime: new Date(2026, 0, 2),
		endDateTime: new Date(2026, 0, 4),
		end: { date: '2026-01-04' },
	}), firstDay, 31),
	{ startIndex: 1, endIndex: 2 },
	'all-day events must end on the previous day'
)
assert.deepStrictEqual(
	delta.eventDayRange(event('multi-day', {
		startDateTime: new Date(2026, 0, 3, 20, 0),
		endDateTime: new Date(2026, 0, 5, 8, 0),
		end: { dateTime: new Date(2026, 0, 5, 8, 0) },
	}), firstDay, 31),
	{ startIndex: 2, endIndex: 4 },
	'multi-day events must fill each day they touch'
)
assert.strictEqual(
	delta.eventDayRange(event('outside', {
		startDateTime: new Date(2026, 1, 10),
		endDateTime: new Date(2026, 1, 10, 1),
	}), firstDay, 31),
	null
)

// All-day events ending the following midnight cover just the start day.
assert.deepStrictEqual(
	delta.eventDayRange(event('single-all-day', {
		startDateTime: new Date(2026, 0, 2),
		endDateTime: new Date(2026, 0, 3),
		end: { date: '2026-01-03' },
	}), firstDay, 31),
	{ startIndex: 1, endIndex: 1 },
	'a single all-day event must not spill into the next day'
)

// Events that span the grid boundaries clip to the visible days.
assert.deepStrictEqual(
	delta.eventDayRange(event('clips-start', {
		startDateTime: new Date(2025, 11, 30),
		endDateTime: new Date(2026, 0, 2),
		end: { dateTime: new Date(2026, 0, 2) },
	}), firstDay, 31),
	{ startIndex: 0, endIndex: 1 },
	'events starting before the grid must clip to its first day'
)
assert.deepStrictEqual(
	delta.eventDayRange(event('clips-end', {
		startDateTime: new Date(2026, 0, 30),
		endDateTime: new Date(2026, 1, 5),
		end: { dateTime: new Date(2026, 1, 5) },
	}), firstDay, 31),
	{ startIndex: 29, endIndex: 30 },
	'events ending after the grid must clip to its last day'
)
assert.strictEqual(
	delta.eventDayRange(event('ends-before-grid', {
		startDateTime: new Date(2025, 11, 1),
		endDateTime: new Date(2025, 11, 2),
	}), firstDay, 31),
	null
)

// Invalid dates and invalid day counts return null instead of throwing or
// producing negative/inverted ranges.
assert.strictEqual(delta.eventDayRange(null, firstDay, 31), null)
assert.strictEqual(
	delta.eventDayRange(event('bad-start', {
		startDateTime: new Date('invalid'),
		endDateTime: new Date(2026, 0, 2),
	}), firstDay, 31),
	null
)
assert.strictEqual(
	delta.eventDayRange(event('bad-end', {
		startDateTime: new Date(2026, 0, 1),
		endDateTime: new Date(NaN),
	}), firstDay, 31),
	null
)
assert.strictEqual(
	delta.eventDayRange(event('backwards', {
		startDateTime: new Date(2026, 0, 5),
		endDateTime: new Date(2026, 0, 3),
	}), firstDay, 31),
	null
)
assert.strictEqual(delta.eventDayRange(event('valid'), new Date(NaN), 31), null)
for (const badDayCount of [0, -2, NaN, Infinity, 'bad', undefined]) {
	assert.strictEqual(
		delta.eventDayRange(event('valid'), firstDay, badDayCount),
		null,
		`dayCount ${String(badDayCount)} must be rejected`
	)
}

// listValues accepts arrays and Qt list-likes, but never walks string
// characters or primitive wrappers.
assert.deepStrictEqual(delta.listValues('abc'), [])
assert.deepStrictEqual(delta.listValues(42), [])
assert.deepStrictEqual(delta.listValues(null), [])
assert.deepStrictEqual(delta.listValues(undefined), [])
assert.deepStrictEqual(delta.listValues([1, 2]), [1, 2])
assert.deepStrictEqual(delta.listValues(listLike([1, 2])), [1, 2])
assert.deepStrictEqual(delta.listValues({ length: 2, 0: 'a', 1: 'b' }), ['a', 'b'])

// Task-only changes rewrite their day row, and a badge change without an event
// change still updates the badge.
const taskBase = [
	{ date: new Date(2026, 0, 1), events: listLike([event('a')]), tasks: listLike([]) },
]
const taskAdded = [
	{
		date: new Date(2026, 0, 1),
		events: listLike([event('a')]),
		tasks: listLike([{ id: 'task-1', summary: 'Pay rent' }]),
	},
]
assert.deepStrictEqual(
	delta.planAgendaUpdate(taskBase, taskAdded).map(op => ({ type: op.type, index: op.index })),
	[{ type: 'set', index: 0 }],
	'adding a task must update that day even when its events did not change'
)
assert.deepStrictEqual(
	delta.planAgendaUpdate(taskAdded, taskBase).map(op => ({ type: op.type, index: op.index })),
	[{ type: 'set', index: 0 }],
	'removing a task must update that day'
)
assert.deepStrictEqual(
	delta.planDayUpdates(
		[day(2026, 1, 1, [], true)],
		[[]]
	),
	[{ index: 0, events: [], showEventBadge: false, eventsChanged: false, badgeChanged: true }],
	'a stale event badge must be cleared even when the event list is unchanged'
)

const buckets = delta.buildDayEventBuckets(days, [
	event('a'),
	event('b', {
		startDateTime: new Date(2026, 0, 2, 9),
		endDateTime: new Date(2026, 0, 3, 10),
		end: { dateTime: new Date(2026, 0, 3, 10) },
	}),
])
assert.deepStrictEqual(
	buckets.map(items => items.map(item => item.id)),
	[['a'], ['b'], ['b']]
)

// The production refresh paths must use these incremental helpers instead of
// clearing or rewriting all rows.
const root = path.join(__dirname, '..')
const popup = fs.readFileSync(path.join(root, 'contents/ui/PopupView.qml'), 'utf8')
const agenda = fs.readFileSync(path.join(root, 'contents/ui/AgendaModel.qml'), 'utf8')
assert.ok(
	popup.includes('CalendarDelta.applyDayUpdates(monthView.daysModel, dayEvents)'),
	'PopupView must apply only changed month-day updates'
)
assert.ok(
	!/for \(var i = 0; i < monthView\.daysModel\.count; i\+\+\) \{\s*monthView\.daysModel\.setProperty\(i, 'showEventBadge', false\)/.test(popup),
	'PopupView must not clear all month-day badges before parsing'
)
assert.ok(
	agenda.includes('CalendarDelta.planAgendaUpdate(existingItems, agendaItemList)'),
	'AgendaModel must plan incremental agenda row updates'
)
assert.ok(
	!/for \(var i = 0; i < minCount; i\+\+\) \{\s*agendaModel\.set\(i, agendaItemList\[i\]\)/.test(agenda),
	'AgendaModel must not rewrite every agenda row on refresh'
)
assert.ok(
	agenda.includes('function parseGCalEvents(data, onComplete)'),
	'AgendaModel must report when asynchronous refresh parsing completes'
)

// Refreshing must preserve the current agenda scroll position instead of
// jumping back to the selected date.
const updateUiStart = popup.indexOf('function updateUI() {')
assert.ok(updateUiStart >= 0, 'PopupView is missing updateUI')
const updateUiEnd = popup.indexOf('\n\t}', updateUiStart)
const updateUi = popup.slice(updateUiStart, updateUiEnd)
assert.ok(
	updateUi.includes('agendaView.captureScrollAnchor()'),
	'PopupView must record the agenda scroll anchor before refreshing'
)
assert.ok(
	updateUi.includes('agendaView.restoreScrollAnchor(scrollAnchor)'),
	'PopupView must restore the recorded scroll anchor after refreshing'
)
assert.ok(
	!/scrollToSelection\(/.test(updateUi),
	'refreshing calendar data must not jump the agenda to the selected date'
)
const agendaView = fs.readFileSync(path.join(root, 'contents/ui/AgendaView.qml'), 'utf8')
assert.ok(
	agendaView.includes('AgendaScroll.captureAnchor(') && agendaView.includes('AgendaScroll.resolveAnchor('),
	'AgendaView must anchor and restore agenda scroll positions across refreshes'
)
assert.ok(
	agendaView.includes('onContentHeightChanged: agendaView.reapplyScrollAnchor()')
		&& agendaView.includes('onHeightChanged: agendaView.reapplyScrollAnchor()'),
	'AgendaView must reapply the scroll anchor when refreshed rows change height'
)
assert.ok(
	agendaView.includes('onMovementStarted: agendaView.noteUserScroll()'),
	'AgendaView must cancel refresh anchoring when the user starts scrolling'
)
const calendarManager = fs.readFileSync(path.join(root, 'contents/ui/calendars/CalendarManager.qml'), 'utf8')
assert.ok(
	calendarManager.includes('clearingData || startingFetch')
		&& calendarManager.includes('startingFetch = true'),
	'CalendarManager must not complete a fetch while later providers are still being started'
)

// Scroll-anchor pure helper: capture the visible day and offset, then resolve
// it against rows after insertions, removals or row resizes.
const scrollDay = dayNumber => new Date(2026, 0, dayNumber)
const anchor = agendaScroll.captureAnchor(
	[scrollDay(1), scrollDay(2), scrollDay(3)],
	[100, 80, 120],
	10,
	230
)
assert.strictEqual(anchor.date.getTime(), scrollDay(3).getTime())
assert.strictEqual(anchor.offset, 30)
assert.strictEqual(anchor.y, 230)

const topAnchor = agendaScroll.captureAnchor([scrollDay(1)], [100], 10, 0)
assert.strictEqual(topAnchor.date.getTime(), scrollDay(1).getTime())
assert.strictEqual(topAnchor.offset, 0)

// A boundary exactly at the next row starts that row; spacing still belongs to
// the previous row's offset.
const gapAnchor = agendaScroll.captureAnchor([scrollDay(1), scrollDay(2)], [100, 50], 10, 105)
assert.strictEqual(gapAnchor.date.getTime(), scrollDay(1).getTime())
assert.strictEqual(gapAnchor.offset, 105)
const nextAnchor = agendaScroll.captureAnchor([scrollDay(1), scrollDay(2)], [100, 50], 10, 110)
assert.strictEqual(nextAnchor.date.getTime(), scrollDay(2).getTime())
assert.strictEqual(nextAnchor.offset, 0)

// Inserting a row above keeps the same day and in-row offset visible.
const movedY = agendaScroll.resolveAnchor(
	anchor,
	[scrollDay(0), scrollDay(1), scrollDay(2), scrollDay(3)],
	[50, 100, 80, 120],
	10
)
assert.strictEqual(movedY, 290)

// Removing an earlier row shifts the restored offset upward accordingly.
const removedY = agendaScroll.resolveAnchor(
	anchor,
	[scrollDay(1), scrollDay(3)],
	[50, 120],
	10
)
assert.strictEqual(removedY, 90)
// Missing anchor dates keep the numeric fallback rather than snapping elsewhere.
assert.strictEqual(agendaScroll.resolveAnchor(gapAnchor, [scrollDay(2)], [80], 10), 105)
assert.strictEqual(agendaScroll.resolveAnchor(null, [], [], 10), null)
assert.strictEqual(agendaScroll.resolveAnchor(anchor, [], [], 10), 230)
assert.strictEqual(agendaScroll.resolveAnchor(anchor, [scrollDay(3)], [100], 10), 30)

// Taller/shorter changed rows clamp the in-row offset to that row.
const shortRowAnchor = agendaScroll.captureAnchor([scrollDay(1), scrollDay(2)], [100, 100], 10, 180)
assert.strictEqual(shortRowAnchor.date.getTime(), scrollDay(2).getTime())
assert.strictEqual(shortRowAnchor.offset, 70)
assert.strictEqual(
	agendaScroll.resolveAnchor(shortRowAnchor, [scrollDay(1), scrollDay(2)], [100, 20], 10),
	140
)

// Invalid inputs never produce NaN coordinates.
const emptyAnchor = agendaScroll.captureAnchor([], [], 10, NaN)
assert.strictEqual(emptyAnchor.date, null)
assert.strictEqual(emptyAnchor.offset, 0)
assert.strictEqual(emptyAnchor.y, 0)
const invalidDateAnchor = agendaScroll.captureAnchor([new Date('invalid')], [10], 0, 5)
assert.strictEqual(invalidDateAnchor.date, null)
assert.strictEqual(invalidDateAnchor.y, 5)
assert.strictEqual(
	agendaScroll.resolveAnchor({ date: null, offset: 10, y: 42 }, [scrollDay(1)], [10], 0),
	42
)

console.log('PASS calendar_refresh_delta')
