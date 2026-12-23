import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import { test } from 'node:test';
import vm from 'node:vm';
import { fakeDocument, loadLibs } from './harness.mjs';

const imdbId = 'tt9900003';
const legacyKey = 'tm_locally_hidden_ids';
const scriptUrl = new URL('../src/imdb-watchlist.user.js', import.meta.url);
const script = readFileSync(scriptUrl, 'utf8');
const settled = () => new Promise(resolve => setImmediate(resolve));
const click = { stopPropagation() {}, preventDefault() {} };

function startScript({
  hidden = new Set(), items = new Set([imdbId]), ignored = new Set([imdbId]),
  offline = false, alreadyGone = false, storage = new Map(), titlePage,
  fetchTitle = async () => ({ ok: false })
} = {}) {
  const document = fakeDocument();
  const createElement = document.createElement;
  const findClass = (node, selector) => {
    const own = node.className === selector.slice(1) ? [node] : [];
    return own.concat(node.children.flatMap(child => findClass(child, selector)));
  };
  document.createElement = tag => {
    const node = createElement(tag);
    Object.defineProperty(node, 'nextElementSibling', {
      get() {
        const siblings = this.parentNode?.children;
        const index = siblings?.indexOf(this) ?? -1;
        return index >= 0 ? siblings[index + 1] ?? null : null;
      }
    });
    node.matches = selector => selector.startsWith('#')
      ? node.id === selector.slice(1)
      : selector.startsWith('.') && node.className === selector.slice(1);
    node.after = function (sibling) {
      sibling.parentNode = this.parentNode;
      const siblings = this.parentNode.children;
      siblings.splice(siblings.indexOf(this) + 1, 0, sibling);
    };
    node.closest = function (selector) {
      const tag = selector.split('.')[0].toUpperCase();
      let ancestor = this.parentNode;
      while (ancestor && ancestor.tagName !== tag) ancestor = ancestor.parentNode;
      return ancestor;
    };
    node.querySelector = selector => {
      if (selector.startsWith('#')) return document.getElementById(selector.slice(1));
      return findClass(node, selector)[0] ?? null;
    };
    return node;
  };
  const row = document.createElement('li');
  const watched = document.createElement('button');
  row.appendChild(watched);
  if (!titlePage) document.body.appendChild(row);
  row.querySelector = selector => {
    if (selector.startsWith('a.')) return { getAttribute: () => `/title/${imdbId}/` };
    if (selector.startsWith('button[')) return watched;
    return findClass(row, selector)[0] ?? null;
  };
  const hero = document.createElement('section');
  const heading = document.createElement('h1');
  if (titlePage) {
    heading.innerText = 'Example Title';
    hero.textContent = titlePage.heroText ?? '';
    hero.appendChild(heading);
    document.body.appendChild(hero);
  }
  document.querySelector = selector => {
    if (!titlePage) return null;
    if (selector === 'h1[data-testid="hero__pageTitle"]') return heading;
    if (selector === 'section[data-testid="Hero"]') return hero;
    return null;
  };
  document.querySelectorAll = selector => {
    if (selector.startsWith('li.')) return titlePage ? [] : [row];
    if (selector === 'script[type="application/ld+json"]') {
      return titlePage?.jsonLd ? [{ textContent: titlePage.jsonLd }] : [];
    }
    return findClass(document.body, selector);
  };
  document.contains = node => document.getElementById(node.id) === node;

  const { context } = loadLibs([
    'libs/core-utils.js', 'libs/dom-utils.js', 'libs/api-client.js', 'libs/watchlist-api.js', 'libs/ui-components.js'
  ], {
    document, storage, setTimeout: () => 0, clearTimeout() {}
  });
  const windowEvents = new Map();
  const location = { pathname: titlePage ? `/title/${imdbId}/` : '/chart/top/' };
  context.window = {
    location,
    addEventListener: (event, handler) => windowEvents.set(event, handler)
  };
  context.fetch = fetchTitle;
  const alerts = [];
  context.alert = message => alerts.push(message);
  const requests = [];
  let holdHiddenRead = false;
  let replyToHiddenRead;
  context.GM_xmlhttpRequest = ({ method, url, onload, onerror }) => {
    const path = new URL(url).pathname;
    requests.push(`${method} ${path}`);
    const reply = (status, body) => onload({ status, responseText: body ? JSON.stringify(body) : '' });
    if (offline) return onerror(new Error('Offline'));
    if (method === 'GET') {
      if (path === '/api/items') return reply(200, [...items].map(id => ({ id })));
      if (path === '/api/ignored') return reply(200, [...ignored]);
      if (path === '/api/hidden') {
        const snapshot = [...hidden];
        if (holdHiddenRead) {
          holdHiddenRead = false;
          replyToHiddenRead = () => reply(200, snapshot);
          return;
        }
        return reply(200, snapshot);
      }
    }
    const [, , list, id, action] = path.split('/');
    if (list === 'items') {
      if (method === 'POST' && action === 'restore') {
        items.add(id);
        return reply(200, { id });
      }
      assert.equal(method, 'DELETE');
      if (alreadyGone) return reply(404, { code: 'ITEM_NOT_FOUND', message: 'item was not found' });
      items.delete(id);
      ignored.delete(id);
      return reply(204);
    }
    const ids = { hidden, ignored }[list];
    assert.ok(ids && id, path);
    if (method === 'POST') {
      ids.add(id);
      return reply(200);
    }
    assert.equal(method, 'DELETE');
    ids.delete(id);
    return reply(204);
  };
  vm.runInContext(script, context, { filename: scriptUrl.href });
  return {
    document, row, hero, hidden, items, ignored, requests, alerts, location,
    get hideButton() { return findClass(row, '.tm-chart-hide-btn')[0]; },
    get openMymediaButton() { return findClass(row, '.tm-chart-open-mymedia-btn')[0]; },
    get watchlistButton() { return findClass(row, '.tm-chart-watchlist-btn')[0]; },
    get ignoreButton() { return findClass(row, '.tm-chart-ignore-btn')[0]; },
    get writes() { return requests.filter(request => !request.startsWith('GET')); },
    detectTitleMediaType() {
      // The detected type is internal and is currently absent from the MyMedia URL.
      const probe = script.replace('  ready(init);', '  return detectTitlePageMediaType();');
      return vm.runInContext(probe, context);
    },
    openIgnoredModal() {
      document.getElementById('tm-floating-show-ignored').onclick();
      return document.getElementById('tm-ignored-modal-overlay');
    },
    focus() { windowEvents.get('focus')(); },
    reconnect() { offline = false; },
    disconnect() { offline = true; },
    holdNextHiddenRead() { holdHiddenRead = true; },
    finishHiddenRead() { replyToHiddenRead(); }
  };
}

test('IMDb hide, modal unhide, and undo use watchlistd without changing ignored status', async () => {
  const app = startScript({ hidden: new Set([imdbId]) });
  await settled();
  assert.equal(app.row.style.display, 'none');
  assert.equal(app.hideButton.textContent, 'Unhide');

  app.document.getElementById('tm-floating-show-hidden').onclick();
  const modal = app.document.getElementById('tm-ignored-modal-overlay');
  const unhide = modal.children[0].children[1].children[0].children[1];
  await unhide.onclick();
  assert.equal(app.row.style.display, '');
  assert.match(app.row.style.filter, /grayscale/);
  assert.deepEqual([...app.hidden], []);

  await app.hideButton.onclick(click);
  assert.equal(app.row.style.display, 'none');
  assert.deepEqual([...app.hidden], [imdbId]);
  await app.document.querySelectorAll('.tm-undo-btn')[0].onclick();
  assert.equal(app.row.style.display, '');
  assert.deepEqual([...app.hidden], []);
  assert.deepEqual(app.requests.filter(request => !request.startsWith('GET')), [
    `DELETE /api/hidden/${imdbId}`, `POST /api/hidden/${imdbId}`, `DELETE /api/hidden/${imdbId}`
  ]);
});

test('IMDb imports browser-local hides after watchlistd becomes available', async () => {
  const storage = new Map([[legacyKey, JSON.stringify({ [imdbId.toUpperCase()]: true, tt0: false })]]);
  const app = startScript({ offline: true, storage });
  await settled();
  assert.equal(app.row.style.display, 'none');
  assert.ok(storage.has(legacyKey));
  assert.deepEqual([...app.hidden], []);

  app.reconnect();
  app.focus();
  await settled();
  assert.equal(app.row.style.display, 'none');
  assert.equal(storage.has(legacyKey), false);
  assert.deepEqual([...app.hidden], [imdbId]);

  await app.hideButton.onclick(click);
  app.focus();
  await settled();
  assert.equal(app.row.style.display, '');
  assert.deepEqual([...app.hidden], []);
  assert.equal(app.requests.filter(request => request === `POST /api/hidden/${imdbId}`).length, 1);
});

test('a stale focus refresh cannot overwrite a hide queued while its GET is pending', async () => {
  const app = startScript();
  await settled();
  app.holdNextHiddenRead();
  app.focus();
  await settled();
  assert.equal(app.requests.filter(request => request === 'GET /api/hidden').length, 2);

  const editing = app.hideButton.onclick(click);
  await settled();
  assert.equal(app.hideButton.disabled, true);
  assert.deepEqual(app.writes, []);
  app.finishHiddenRead();
  await editing;
  assert.deepEqual(app.writes, [`POST /api/hidden/${imdbId}`]);
  assert.equal(app.row.style.display, 'none');
  assert.equal(app.hideButton.textContent, 'Unhide');
  assert.equal(app.hideButton.disabled, false);
});

test('adding an ignored title launches MyMedia and unignores it', async () => {
  const app = startScript({ items: new Set() });
  await settled();
  app.watchlistButton.onclick(click);
  await settled();
  assert.equal(app.location.href, `mymedia://${imdbId}`);
  assert.deepEqual(app.writes, [`DELETE /api/ignored/${imdbId}`]);
  assert.equal(app.ignored.has(imdbId), false);
  assert.equal(app.row.style.filter, '');
});

test('IMDb chart rows open their title in MyMedia next to Hide without changing the watchlist', async () => {
  const app = startScript();
  await settled();
  const hide = app.hideButton;
  const open = app.openMymediaButton;
  assert.ok(open);
  assert.equal(open.parentNode, hide.parentNode);
  assert.equal(hide.nextElementSibling, open);
  assert.equal(open.textContent, 'Open in mymedia');

  open.onclick(click);

  assert.equal(app.location.href, `mymedia://${imdbId}/view`);
  assert.deepEqual(app.writes, []);
});

test('removing a watchlist title shows an undo action that restores it', async () => {
  const app = startScript({ ignored: new Set() });
  await settled();
  app.watchlistButton.onclick(click);
  await settled();
  assert.equal(app.watchlistButton.textContent, '+ WL');
  assert.equal(app.items.has(imdbId), false);
  await app.document.querySelectorAll('.tm-undo-btn')[0].onclick();
  assert.equal(app.watchlistButton.textContent, '✕ WL');
  assert.equal(app.items.has(imdbId), true);
  assert.deepEqual(app.writes, [`DELETE /api/items/${imdbId}`, `POST /api/items/${imdbId}/restore`]);
});

test('a title another client already removed is dropped without an undo offer', async () => {
  const app = startScript({ ignored: new Set(), alreadyGone: true });
  await settled();
  assert.equal(app.watchlistButton.textContent, '✕ WL');
  app.watchlistButton.onclick(click);
  await settled();
  // The daemon answers 404 because the title is gone: the click asked for that
  // state, so the button must stop offering to remove what is not there.
  assert.equal(app.watchlistButton.textContent, '+ WL');
  assert.equal(app.document.querySelectorAll('.tm-undo-btn').length, 0);
  assert.deepEqual(app.writes, [`DELETE /api/items/${imdbId}`]);
});

test('the chart and ignored modal can both unignore titles', async () => {
  const app = startScript({ ignored: new Set() });
  await settled();
  app.ignoreButton.onclick(click);
  await settled();
  assert.equal(app.ignoreButton.textContent, '✕ Ign');
  assert.match(app.row.style.filter, /grayscale/);
  app.ignoreButton.onclick(click);
  await settled();
  assert.equal(app.row.style.filter, '');
  app.ignoreButton.onclick(click);
  await settled();

  const modal = app.openIgnoredModal();
  const [header, content] = modal.children[0].children;
  assert.equal(header.children[0].textContent, 'Ignored Shows (1)');
  await content.children[0].children[1].onclick();
  assert.equal(header.children[0].textContent, 'Ignored Shows (0)');
  assert.equal(app.ignoreButton.textContent, '⊘ Ign');
  assert.equal(app.ignored.size, 0);
  assert.deepEqual(app.writes, [
    `POST /api/ignored/${imdbId}`, `DELETE /api/ignored/${imdbId}`,
    `POST /api/ignored/${imdbId}`, `DELETE /api/ignored/${imdbId}`
  ]);
});

test('losing watchlistd after a refresh blocks removal and ignore writes', async () => {
  const app = startScript();
  await settled();
  assert.equal(app.watchlistButton.textContent, '✕ WL');
  app.disconnect();
  app.focus();
  await settled();
  app.watchlistButton.onclick(click);
  app.ignoreButton.onclick(click);
  assert.deepEqual(app.alerts, Array(2).fill('Watchlist server is offline at 127.0.0.1:8787'));
  assert.deepEqual(app.writes, []);
  assert.equal(app.watchlistButton.textContent, '✕ WL');
});

test('floating filters restore saved preferences and persist changes independently', async () => {
  const storage = new Map([['tm_hide_watchlist', 'true']]);
  const app = startScript({ storage });
  await settled();
  const watchlist = app.document.getElementById('tm-floating-watchlist-toggle');
  const ignored = app.document.getElementById('tm-floating-ignore-toggle');
  assert.match(watchlist.textContent, /Hidden/);
  assert.equal(app.row.style.display, 'none');

  watchlist.onclick();
  assert.equal(app.row.style.display, '');
  assert.equal(storage.get('tm_hide_watchlist'), 'false');
  ignored.onclick();
  assert.match(ignored.textContent, /Hidden/);
  assert.equal(app.row.style.display, 'none');
  assert.equal(storage.get('tm_hide_ignored'), 'true');
  ignored.onclick();
  assert.match(ignored.textContent, /Visible/);
  assert.equal(app.row.style.display, '');
  assert.equal(storage.get('tm_hide_ignored'), 'false');
  assert.deepEqual(app.writes, []);
});

test('IMDb title pages inject watchlist, ignore and hide actions into the heading', async () => {
  const app = startScript({ titlePage: { jsonLd: '{"@type":"TVSeries"}' } });
  await settled();
  const watchlist = app.document.getElementById('tm-title-watchlist-btn');
  const ignore = app.document.getElementById('tm-title-ignore-btn');
  const hide = app.document.getElementById('tm-title-hide-btn');
  const openMymedia = app.document.getElementById('tm-title-open-mymedia-btn');
  assert.equal(watchlist.parentNode.parentNode.tagName, 'H1');
  assert.equal(watchlist.dataset.title, 'Example Title');
  assert.equal(watchlist.textContent, '✕ Remove');
  assert.equal(hide.textContent, 'Hide');
  assert.equal(hide.nextElementSibling, openMymedia);
  assert.equal(openMymedia.textContent, 'Open in mymedia');
  assert.match(app.hero.style.filter, /grayscale/);
  ignore.onclick(click);
  await settled();
  assert.equal(app.hero.style.filter, '');
  assert.equal(ignore.textContent, '⊘ Ignore');
  openMymedia.onclick(click);
  assert.equal(app.location.href, `mymedia://${imdbId}/view`);
  await hide.onclick(click);
  assert.equal(hide.textContent, 'Unhide');
  assert.deepEqual(app.writes, [`DELETE /api/ignored/${imdbId}`, `POST /api/hidden/${imdbId}`]);
});

test('title pages prefer structured media types and fall back to hero text', () => {
  for (const [jsonLd, heroText, expected] of [
    ['{"@type":"TVEpisode"}', '', 'tv'],
    ['{"@type":"Movie"}', 'TV Series', 'movie'],
    ['{invalid JSON', 'TV Mini Series', 'tv'],
    [undefined, '', 'movie']
  ]) {
    const app = startScript({ titlePage: { jsonLd, heroText } });
    assert.equal(app.detectTitleMediaType(), expected);
  }
});

test('the ignored modal caches successful title lookups and shows the ID on failure', async () => {
  const unknownId = 'tt404';
  const lookups = [];
  const app = startScript({
    ignored: new Set([imdbId, unknownId]),
    async fetchTitle(url) {
      lookups.push(new URL(url).pathname);
      if (url.endsWith(`/${unknownId}.json`)) throw new Error('Unavailable');
      return { ok: true, json: async () => ({ d: [{ id: 'tt99', l: 'Other' }, { id: imdbId, l: 'Example', y: 2024 }] }) };
    }
  });
  await settled();
  const first = app.openIgnoredModal();
  await settled();
  const rows = first.children[0].children[1].children;
  assert.equal(rows[0].children[0].children[0].textContent, 'Example (2024)');
  assert.equal(rows[1].children[0].children[0].textContent, unknownId);
  first.onclick({ target: first });

  const second = app.openIgnoredModal();
  await settled();
  assert.equal(second.children[0].children[1].children[0].children[0].children[0].textContent, 'Example (2024)');
  assert.deepEqual(lookups, [
    `/suggestion/t/${imdbId}.json`, `/suggestion/t/${unknownId}.json`, `/suggestion/t/${unknownId}.json`
  ]);
});
