import assert from 'node:assert/strict';
import { createHash } from 'node:crypto';
import { existsSync, readFileSync } from 'node:fs';
import { test } from 'node:test';
import { loadLibs } from './harness.mjs';

const libraryUrl = new URL('../libs/watchlist-api.js', import.meta.url);

function setup(status = 200, responseText = '') {
  const { lib } = loadLibs(['libs/api-client.js', 'libs/watchlist-api.js']);
  const requests = [];
  const api = lib.watchlistApi.createClient(options => {
    requests.push(options);
    options.onload({ status, responseText });
  });
  return { api, requests };
}

test('generated operations keep each route relative to the server origin', async () => {
  const { api, requests } = setup(200, '{"version":"test"}');
  const version = await api.version();
  await api.listItems();
  assert.equal(version.version, 'test');
  assert.deepEqual(requests.map(({ url }) => url), [
    'http://127.0.0.1:8787/version', 'http://127.0.0.1:8787/api/items'
  ]);
});

test('generated operations encode path segments and pass JSON to the shared transport', async () => {
  const { api, requests } = setup();
  await api.setWatchOrderEntryWatched('show:/#?', 12, { watched: false });
  assert.equal(requests[0].method, 'POST');
  assert.equal(requests[0].url, 'http://127.0.0.1:8787/api/anime/watch-order/show%3A%2F%23%3F/entries/12/watched');
  assert.equal(requests[0].data, '{"watched":false}');
});

test('generated queries escape values, keep false and zero, and omit unset or unknown keys', async () => {
  const { api, requests } = setup();
  await api.searchImdb({ q: 'A & B / 日本語', extra: 'ignore me' });
  await api.listItems({ include_trash: false, type: undefined });
  await api.getSeriesGraph({ title: 'Show', watched_seasons: 0, imdb_id: null });
  assert.deepEqual(requests.map(({ url }) => new URL(url).search), [
    '?q=A+%26+B+%2F+%E6%97%A5%E6%9C%AC%E8%AA%9E',
    '?include_trash=false',
    '?title=Show&watched_seasons=0'
  ]);
});

test('generated operations preserve transport errors and no-content responses', async () => {
  const { api } = setup(204);
  assert.equal(await api.removeHidden('tt123'), null);
  const offline = setup(503);
  await assert.rejects(offline.api.getHiddenList(), /HTTP 503 for \/api\/hidden/);
});

test('the checked-in client matches the adjacent watchlistd specification', t => {
  const spec = process.env.WATCHLIST_OPENAPI_SPEC ??
    new URL('../../watchlistd/openapi.yaml', import.meta.url);
  if (!process.env.WATCHLIST_OPENAPI_SPEC && !existsSync(spec)) {
    t.skip('watchlistd checkout is unavailable');
    return;
  }
  const digest = createHash('sha256').update(readFileSync(spec)).digest('hex');
  const client = readFileSync(libraryUrl, 'utf8');
  assert.equal(client.match(/^\/\/ OpenAPI SHA-256: ([a-f0-9]+)$/m)?.[1], digest,
    'Watchlist API client is stale. Run make build APP=userscripts from the repository root.');
});
