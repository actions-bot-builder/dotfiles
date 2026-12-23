import { test, describe } from 'node:test';
import assert from 'node:assert/strict';
import { loadLibs } from './harness.mjs';

const { lib } = loadLibs(['modules/music-stream/music-db.js']);
const { db } = lib.music;

const DAY_MS = 24 * 60 * 60 * 1000;

describe('music db days', () => {
  test('a listening day is the local calendar date', () => {
    const early = new Date(2025, 11, 1, 0, 30).getTime();
    const late = new Date(2025, 11, 1, 23, 30).getTime();
    const nextDay = new Date(2025, 11, 2, 0, 30).getTime();

    assert.equal(db.localDay(early), db.localDay(late), 'both ends of a local day share one day');
    assert.equal(db.localDay(nextDay) - db.localDay(early), 1);
  });

  test('a local day is the calendar date the listener saw', () => {
    for (const [month, day] of [[0, 1], [6, 15], [11, 1]]) {
      const when = new Date(2025, month, day, 0, 30);
      const expected = Math.floor(
        Date.UTC(when.getFullYear(), when.getMonth(), when.getDate()) / DAY_MS
      );

      assert.equal(db.localDay(when.getTime()), expected, `${when.toDateString()} 00:30`);
    }
  });

  test('runtime dates are integer calendar days, not timestamps', () => {
    const stamp = Date.UTC(2025, 11, 1, 12, 0);

    assert.equal(db.toDay(20423), 20423);
    assert.equal(db.toDay(stamp), null, 'the runtime does not accept millisecond stamps');
    assert.equal(db.toDay(20423.5), null);
    assert.equal(db.toDay(0), null);
    assert.equal(db.toDay(-5), null);
    assert.equal(db.toDay('20423'), null, 'a string is not a date');
    assert.equal(db.toDay(NaN), null);
  });

});

describe('music db merging', () => {
  test('merging keeps the earliest day and reports what changed', () => {
    const played = { '/a/old': 100 };

    assert.equal(db.mergePlayed(played, { '/a/old': 120, '/a/new': 110 }), 1, 'a later day is not a change');
    assert.equal(played['/a/old'], 100);
    assert.equal(played['/a/new'], 110);

    assert.equal(db.mergePlayed(played, { '/a/old': 99 }), 1, 'an earlier day wins');
    assert.equal(played['/a/old'], 99);
    assert.equal(db.mergePlayed(played, { '/a/old': 99 }), 0, 're-applying the same data changes nothing');
  });

  test('timestamp values are skipped during runtime merges', () => {
    const played = {};
    const stamp = Date.UTC(2025, 11, 1, 8, 0);

    assert.equal(db.mergePlayed(played, { '/a/b': stamp }), 0);
    assert.deepEqual(played, {});
  });

  test('merging mutates in place so the database keeps its identity', () => {
    const played = { '/a/b': 10 };
    const sameObject = played;

    db.mergePlayed(played, { '/c/d': 11 });

    assert.equal(played, sameObject);
    assert.deepEqual({ ...played }, { '/a/b': 10, '/c/d': 11 });
  });

  test('values that are not dates are skipped, not fabricated', () => {
    const played = {};
    db.mergePlayed(played, { '/a/b': 'yesterday', '/c/d': null, '/e/f': 0, '/g/h': 12 });

    assert.deepEqual({ ...played }, { '/g/h': 12 });
  });
});
