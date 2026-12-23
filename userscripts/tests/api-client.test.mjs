import { test, describe } from 'node:test';
import assert from 'node:assert/strict';
import { loadLibs } from './harness.mjs';

const { lib } = loadLibs(['libs/api-client.js']);
const { api } = lib;
// Values parsed inside the vm carry that realm's prototypes; compare plain copies.
const plain = value => JSON.parse(JSON.stringify(value));

function clientWith(handler) {
  const seen = [];
  const client = api.createGmJsonClient('http://127.0.0.1:8787/api', options => {
    seen.push(options);
    handler(options);
  });
  return { client, seen };
}

describe('createGmJsonClient', () => {
  test('sends the method, url, JSON headers and encoded body', async () => {
    const { client, seen } = clientWith(options => options.onload({ status: 201, responseText: '{"ok":true}' }));
    const body = await client('POST', '/items', { id: 'tt123', tags: ['a'] });
    assert.deepEqual(plain(body), { ok: true });
    assert.equal(seen[0].method, 'POST');
    assert.equal(seen[0].url, 'http://127.0.0.1:8787/api/items');
    assert.equal(seen[0].headers['Content-Type'], 'application/json');
    assert.equal(seen[0].data, '{"id":"tt123","tags":["a"]}');
  });

  test('sends no body for calls without data', async () => {
    const { client, seen } = clientWith(options => options.onload({ status: 200, responseText: '' }));
    assert.equal(await client('GET', '/items'), null);
    assert.equal(seen[0].data, null);
  });

  test('treats 204 and empty 2xx bodies as no content', async () => {
    for (const status of [200, 204]) {
      const { client } = clientWith(options => options.onload({ status }));
      assert.equal(await client('DELETE', '/items/tt1'), null);
    }
  });

  test('rejects every non-2xx status and names the endpoint', async () => {
    for (const status of [301, 404, 409, 500, 503]) {
      const { client } = clientWith(options => options.onload({ status }));
      await assert.rejects(client('GET', '/items/tt1'), new RegExp(`HTTP ${status} for /items/tt1`));
    }
  });

  test('puts the status on the rejection so a caller can tell 404 from a refusal', async () => {
    const { client } = clientWith(options => options.onload({ status: 404 }));
    await assert.rejects(client('DELETE', '/items/tt1'), error => error.status === 404);
  });

  test('rejects a truncated body instead of resolving it as empty data', async () => {
    const { client } = clientWith(options => options.onload({ status: 200, responseText: '{"items":[{"id":"tt1"' }));
    await assert.rejects(client('GET', '/items'), /Malformed JSON from \/items/);
  });

  test('preserves a JSON null response', async () => {
    const { client } = clientWith(options => options.onload({ status: 200, responseText: 'null' }));
    assert.equal(await client('GET', '/items'), null);
  });

  test('rejects with the transport error', async () => {
    const failure = new Error('network down');
    const { client } = clientWith(options => options.onerror(failure));
    await assert.rejects(client('GET', '/items'), failure);
  });

  test('rejects when Violentmonkey times out', async () => {
    const { client, seen } = clientWith(options => options.ontimeout());
    await assert.rejects(client('GET', '/items'), /timed out for \/items/);
    assert.ok(Number.isFinite(seen[0].timeout) && seen[0].timeout > 0);
  });

  test('rejects when Violentmonkey aborts the request', async () => {
    const { client } = clientWith(options => options.onabort());
    await assert.rejects(client('DELETE', '/items/tt1'), /aborted for \/items\/tt1/);
  });

  test('sends a false JSON value as a body', async () => {
    const { client, seen } = clientWith(options => options.onload({ status: 204 }));
    await client('PUT', '/setting', false);
    assert.equal(seen[0].data, 'false');
  });
});
