import { test, describe } from 'node:test';
import assert from 'node:assert/strict';
import { loadLibs } from './harness.mjs';

const { lib } = loadLibs([
  'modules/music-stream/music-db.js',
  'modules/music-stream/music-sync.js',
  'modules/music-stream/track-matcher.js',
  'modules/music-stream/spotify-dom.js',
  'modules/music-stream/spotidown.js'
]);
const { matcher, spotify, spotidown, sync } = lib.music;
// Values parsed inside the vm carry that realm's prototypes; compare plain copies.
const plain = value => (value ? JSON.parse(JSON.stringify(value)) : value);

const soundElement = (title, user) => ({
  querySelector: selector =>
    selector.includes('soundTitle__title') || selector.includes('trackItem__trackTitle')
      ? { textContent: title }
      : selector.includes('soundTitle__username') || selector.includes('trackItem__username')
        ? { textContent: user }
        : null
});

describe('track matcher', () => {
  test('cleanStr folds case and punctuation', () => {
    assert.equal(matcher.cleanStr('  Daft Punk — One More Time! '), 'daft punk one more time');
    assert.equal(matcher.cleanStr(null), '');
  });

  test('normalizeUrl drops origin, query, fragment, and trailing slash', () => {
    assert.equal(matcher.normalizeUrl('/a/b?in=c'), '/a/b');
    assert.equal(matcher.normalizeUrl('https://soundcloud.com/a/b/?in=c#t=10'), '/a/b');
    assert.equal(matcher.normalizeUrl(''), '');
  });

  test('a direct Spotify key wins without any cross-index work', () => {
    const db = { 'spotify:hello world::some artist': 1 };
    const matcherWithDb = matcher.createMatcher(() => db);
    assert.equal(matcherWithDb.isSpotifyTrackPlayed('Hello World', 'Some Artist'), true);
    assert.equal(matcherWithDb.isSpotifyTrackPlayed('Hello World', 'Other Artist'), false);
  });

  test('a SoundCloud row matches a Spotify play through shared slug and artist', () => {
    const db = { 'spotify:hello world::some artist': 1 };
    const matcherWithDb = matcher.createMatcher(() => db);
    assert.equal(matcherWithDb.isScTrackPlayed('/some-artist/hello-world', null), true);
    assert.equal(matcherWithDb.isScTrackPlayed('/other-artist/another-song', null), false);
  });

  test('a SoundCloud row matches on the DOM title after removing release noise', () => {
    const db = { 'spotify:midnight city::m83': 1 };
    const matcherWithDb = matcher.createMatcher(() => db);
    assert.equal(
      matcherWithDb.isScTrackPlayed('/m83/midnight-city', soundElement('M83 - Midnight City (Official Video)', 'M83')),
      true
    );
  });

  test('an artist mismatch is respected when the DOM title alone would match', () => {
    const db = { 'spotify:midnight city::some cover band': 1 };
    const matcherWithDb = matcher.createMatcher(() => db);
    assert.equal(
      matcherWithDb.isScTrackPlayed('/m83/midnight-city', soundElement('Midnight City', 'M83')),
      false,
      'the same title by another act is a different track'
    );
  });

  test('stripNoise removes common release qualifiers', () => {
    const db = { 'spotify:fade::alan walker': 1 };
    const matcherWithDb = matcher.createMatcher(() => db);
    assert.equal(
      matcherWithDb.isScTrackPlayed('/alan-walker/fade', soundElement('Alan Walker - Fade [NCS Release] (Free Download)', 'Alan Walker')),
      true
    );
  });

  test('titles shorter than three characters do not drive the loose fallback', () => {
    const db = { 'spotify:go::a band': 1 };
    const matcherWithDb = matcher.createMatcher(() => db);
    assert.equal(matcherWithDb.isScTrackPlayed('/someone/let-go', soundElement('Let Go', 'Someone')), false);
  });

  test('the cross index follows the revision, not the database object', () => {
    const playedDb = {};
    let revision = 1;
    const matcherWithDb = matcher.createMatcher(() => playedDb, () => revision);
    assert.equal(matcherWithDb.isSpotifyTrackPlayed('Another Song', 'Some Artist'), false);

    // An in-place merge keeps the same object, so a revision bump is what
    // tells the matcher to look for new keys.
    playedDb['/some-artist/another-song'] = 20423;
    assert.equal(
      matcherWithDb.isSpotifyTrackPlayed('Another Song', 'Some Artist'),
      false,
      'the index is not rebuilt until the database says it changed'
    );

    revision++;
    assert.equal(matcherWithDb.isSpotifyTrackPlayed('Another Song', 'Some Artist'), true);
    assert.equal(matcherWithDb.isSpotifyTrackPlayed('Hello World', 'Some Artist'), false);
  });

  test('a later merge only indexes the keys it added', () => {
    const playedDb = { '/some-artist/first-song': 1 };
    let revision = 1;
    const matcherWithDb = matcher.createMatcher(() => playedDb, () => revision);

    assert.equal(matcherWithDb.isSpotifyTrackPlayed('First Song', 'Some Artist'), true);

    playedDb['spotify:second song::other artist'] = 2;
    revision++;

    assert.equal(matcherWithDb.isSpotifyTrackPlayed('Second Song', 'Other Artist'), true);
    assert.equal(matcherWithDb.isSpotifyTrackPlayed('First Song', 'Some Artist'), true, 'the first pass is kept');
    assert.equal(matcherWithDb.isScTrackPlayed('/other-artist/second-song', null), true);
  });

  test('a replaced database is indexed from its first key', () => {
    let playedDb = { '/some-artist/first-song': 1 };
    let revision = 1;
    const matcherWithDb = matcher.createMatcher(() => playedDb, () => revision);

    assert.equal(matcherWithDb.isScTrackPlayed('/some-artist/first-song', null), true);

    // Nothing in the app replaces the object, but a caller that does must not
    // have its first keys skipped by the resume offset.
    playedDb = { '/other-artist/third-song': 2, 'spotify:fourth song::some artist': 3 };
    revision++;

    assert.equal(matcherWithDb.isScTrackPlayed('/other-artist/third-song', null), true);
    assert.equal(matcherWithDb.isSpotifyTrackPlayed('Fourth Song', 'Some Artist'), true);
  });
});

describe('Spotify modules', () => {
  test('track ids are read from the URL and album links are rejected', () => {
    assert.equal(spotidown.getTrackIdFromSpotifyUrl('https://open.spotify.com/track/abc123?si=123'), 'abc123');
    assert.equal(spotidown.getTrackIdFromSpotifyUrl('https://open.spotify.com/intl-es/track/xyz789'), 'xyz789');
    assert.equal(spotidown.getTrackIdFromSpotifyUrl('https://open.spotify.com/album/abc123'), null);
    assert.equal(spotidown.getTrackIdFromSpotifyUrl(''), null);
  });

  test('row helpers stay quiet for a missing row and never fetch', () => {
    const helpers = spotify.createSpotifyHelpers({
      originalFetch: () => {
        throw new Error('unexpected network call');
      },
      cleanStr: matcher.cleanStr,
      trackUrlCache: new Map()
    });
    assert.equal(helpers.getTrackInfoFromRow(null), null);
    assert.equal(helpers.getTrackUrlFromRow(null), null);
    assert.equal(helpers.getReleaseDateForRow(null), '');
  });

  test('getTrackInfoFromRow extracts title and artist links from row elements', () => {
    const row = {
      querySelector: sel => sel.includes('listRowTitle') ? { textContent: 'Starboy' } : null,
      querySelectorAll: sel => sel.includes('/artist/') ? [{ textContent: 'The Weeknd' }, { textContent: 'Daft Punk' }] : []
    };
    const helpers = spotify.createSpotifyHelpers({
      originalFetch: () => {},
      cleanStr: matcher.cleanStr,
      trackUrlCache: new Map()
    });
    assert.deepEqual(plain(helpers.getTrackInfoFromRow(row)), {
      artist: 'The Weeknd, Daft Punk',
      title: 'Starboy'
    });
  });

  test('getTrackInfoFromCard extracts title and artist or falls back to play button label', () => {
    const helpers = spotify.createSpotifyHelpers({
      originalFetch: () => {},
      cleanStr: matcher.cleanStr,
      trackUrlCache: new Map()
    });
    const cardWithHeader = {
      querySelector: sel => sel.includes('cardTitle') || sel.includes('header h2') ? { textContent: 'Blinding Lights' } : null,
      querySelectorAll: sel => sel.includes('/artist/') ? [{ textContent: 'The Weeknd' }] : []
    };
    assert.deepEqual(plain(helpers.getTrackInfoFromCard(cardWithHeader)), {
      title: 'Blinding Lights',
      artist: 'The Weeknd'
    });

    const cardWithPlayBtn = {
      querySelector: sel => sel.includes('play-button') ? { getAttribute: a => a === 'aria-label' ? 'Play After Hours by The Weeknd' : null } : null,
      querySelectorAll: () => []
    };
    assert.deepEqual(plain(helpers.getTrackInfoFromCard(cardWithPlayBtn)), {
      title: 'After Hours',
      artist: 'The Weeknd'
    });
  });

  test('getTrackUrlFromRow resolves internal track link, anchors, or data-uri', () => {
    const helpers = spotify.createSpotifyHelpers({
      originalFetch: () => {},
      cleanStr: matcher.cleanStr,
      trackUrlCache: new Map()
    });
    const rowWithInternal = {
      querySelector: sel => sel.includes('internal-track-link') ? { getAttribute: () => '/track/12345?si=abc' } : null,
      querySelectorAll: () => []
    };
    assert.equal(helpers.getTrackUrlFromRow(rowWithInternal), 'https://open.spotify.com/track/12345');

    const rowWithDataUri = {
      querySelector: () => null,
      querySelectorAll: () => [],
      hasAttribute: attr => attr === 'data-uri',
      getAttribute: attr => attr === 'data-uri' ? 'spotify:track:67890' : null
    };
    assert.equal(helpers.getTrackUrlFromRow(rowWithDataUri), 'https://open.spotify.com/track/67890');
  });

  test('getReleaseDateForRow reads release date directly from row', () => {
    const helpers = spotify.createSpotifyHelpers({
      originalFetch: () => {},
      cleanStr: matcher.cleanStr,
      trackUrlCache: new Map()
    });
    const row = {
      querySelector: sel => sel.includes('release-date') ? { textContent: 'Nov 29, 2024' } : null
    };
    assert.equal(helpers.getReleaseDateForRow(row), 'Nov 29, 2024');
  });
});

describe('music sync cache', () => {
  test('invalidate and setRevision preserve prior played matches during revalidation', async () => {
    const listeners = new Set();
    const gmStore = new Map();
    let matchCalls = 0;
    let matchNotifyCount = 0;

    const mockWindow = {
      location: { origin: 'https://soundcloud.com' },
      addEventListener(type, fn) { if (type === 'message') listeners.add(fn); },
      removeEventListener(type, fn) { if (type === 'message') listeners.delete(fn); },
      postMessage(data) {
        if (data?.source !== '__watchers_music_request') return;
        const { request_id, action, payload } = data;
        let response;
        if (action === 'match') {
          matchCalls++;
          response = {
            success: true,
            version: 1,
            revision: matchCalls === 1 ? 10 : 11,
            results: payload.records.map(r => ({ request_id: r.request_id, played: true }))
          };
        } else {
          response = { success: true, version: 1, status: { revision: 10 }, tags: [] };
        }
        queueMicrotask(() => {
          for (const fn of [...listeners]) {
            fn({ source: mockWindow, origin: 'https://soundcloud.com', data: { source: '__watchers_music_response', request_id, response } });
          }
        });
      }
    };

    const client = sync.createMusicSync({
      window: mockWindow,
      gmGet: (k, d) => (gmStore.has(k) ? gmStore.get(k) : d),
      gmSet: (k, v) => gmStore.set(k, v),
      gmDelete: k => gmStore.delete(k),
      gmList: () => [...gmStore.keys()],
      onMatches: () => { matchNotifyCount++; }
    });

    const candidate = { kind: 'soundcloud', track_id: '/artist/song', title: 'Song', user: 'Artist' };
    assert.equal(client.lookup(candidate), false);
    await new Promise(resolve => setTimeout(resolve, 40));
    assert.equal(client.lookup(candidate), true);
    const notifiesAfterFirstMatch = matchNotifyCount;

    client.invalidate();
    assert.equal(client.lookup(candidate), true, 'must not flash false while revalidating');
    await new Promise(resolve => setTimeout(resolve, 40));
    assert.equal(client.lookup(candidate), true);
    assert.equal(matchCalls, 2);
    assert.equal(matchNotifyCount, notifiesAfterFirstMatch + 2);
  });
});
