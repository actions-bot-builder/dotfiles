import { test, describe } from 'node:test';
import assert from 'node:assert/strict';
import { fakeDocument, loadLibs } from './harness.mjs';

const { lib, document, observers } = loadLibs(['libs/core-utils.js', 'libs/dom-utils.js']);
const { core, dom } = lib;

describe('core-utils', () => {
  test('normalizeWhitespace collapses every run of whitespace', () => {
    assert.equal(core.normalizeWhitespace('  two   words\tand\nnewlines '), 'two words and newlines');
    assert.equal(core.normalizeWhitespace(''), '');
  });

  test('randomString uses the url-safe alphabet and the requested length', () => {
    const value = core.randomString(64);
    assert.match(value, /^[a-z0-9]{64}$/);
    assert.notEqual(core.randomString(32), core.randomString(32));
    assert.equal(core.randomString(0), '');
    assert.equal(core.randomString().length, 8);
  });

  test('sleep resolves after the specified duration', async () => {
    const start = Date.now();
    await core.sleep(15);
    assert.ok(Date.now() - start >= 10);
  });

  test('debounce keeps only the last call and forwards its arguments', async () => {
    const calls = [];
    const fn = core.debounce((...args) => calls.push(args), 5);
    fn('first');
    fn('second', 2);
    assert.deepEqual(calls, [], 'nothing runs before the timer');
    await core.sleep(30);
    assert.deepEqual(calls, [['second', 2]]);
  });

  test('debounce preserves execution context (this)', async () => {
    let capturedThis = null;
    const obj = {
      method: core.debounce(function () { capturedThis = this; }, 5)
    };
    obj.method();
    await core.sleep(20);
    assert.equal(capturedThis, obj);
  });

  test('ready runs immediately unless the document is still loading', () => {
    const loading = fakeDocument({ readyState: 'loading' });
    const loadingLibs = loadLibs(['libs/core-utils.js'], { document: loading }).lib;
    let called = 0;
    loadingLibs.core.ready(() => called++);
    assert.equal(called, 0);
    loading.listeners.get('DOMContentLoaded')();
    assert.equal(called, 1);

    let ready = 0;
    core.ready(() => ready++);
    assert.equal(ready, 1);
  });

  test('whenBody resolves with the body once the observer sees it', async () => {
    const empty = fakeDocument({ withBody: false });
    const emptyLibs = loadLibs(['libs/core-utils.js'], { document: empty });
    const pending = emptyLibs.lib.core.whenBody();
    let resolved = null;
    pending.then(body => (resolved = body));
    await core.sleep(1);
    assert.equal(resolved, null, 'no body yet');

    empty.body = empty.createElement('body');
    emptyLibs.observers.at(-1).trigger();
    await core.sleep(1);
    assert.equal(resolved, empty.body);
    assert.equal(emptyLibs.observers.at(-1).disconnected, true);
  });

  test('whenBody resolves at once when the body already exists', async () => {
    assert.equal(await core.whenBody(), document.body);
  });

  test('observeChanges observes childList and subtree by default', () => {
    const root = document.createElement('div');
    const observer = core.observeChanges(root, () => {});
    assert.equal(observers.at(-1), observer);
    assert.deepEqual({ ...observer.observing.options }, { childList: true, subtree: true });
    assert.equal(observer.observing.target, root);
  });
});

describe('dom-utils', () => {
  test('el applies props, style, dataset, text and children', () => {
    const child = document.createElement('span');
    const node = dom.el(
      'a',
      { className: 'link', href: '/x', style: 'color: red', dataset: { id: '7' }, text: 'open' },
      child
    );
    assert.equal(node.tagName, 'A');
    assert.equal(node.className, 'link');
    assert.equal(node.href, '/x');
    assert.equal(node.style.cssText, 'color: red');
    assert.equal(node.dataset.id, '7');
    assert.equal(node.textContent, 'open');
    assert.deepEqual(node.children, [child]);
  });

  test('el assigns a style object member by member', () => {
    const node = dom.el('div', { style: { color: 'red', display: 'flex' } });
    assert.equal(node.style.color, 'red');
    assert.equal(node.style.display, 'flex');
    assert.equal(node.style.cssText, undefined, 'the object form is not a cssText write');
  });

  test('addStyle appends to the head and returns the style node', () => {
    const style = dom.addStyle('.a{color:red}');
    assert.equal(style.tagName, 'STYLE');
    assert.equal(style.textContent, '.a{color:red}');
    assert.equal(document.head.children.at(-1), style);
  });

  test('addStyle appends to documentElement if document.head is missing', () => {
    const headlessDoc = fakeDocument();
    headlessDoc.head = null;
    const { lib } = loadLibs(['libs/dom-utils.js'], { document: headlessDoc });
    const style = lib.dom.addStyle('.headless{margin:0}');
    assert.equal(headlessDoc.documentElement.children.includes(style), true);
  });

  test('el supports string style, props, and event handlers', () => {
    let clicked = false;
    const node = dom.el('button', {
      id: 'btn-1',
      style: 'display: block; opacity: 1;',
      onclick: () => { clicked = true; }
    });
    assert.equal(node.id, 'btn-1');
    assert.equal(node.style.cssText, 'display: block; opacity: 1;');
    node.onclick();
    assert.equal(clicked, true);
  });

  test('setText writes only when the text actually changes', () => {
    let writes = 0;
    const node = { _text: 'same' };
    Object.defineProperty(node, 'textContent', {
      get: () => node._text,
      set: value => {
        writes++;
        node._text = value;
      }
    });
    dom.setText(node, 'same');
    assert.equal(writes, 0, 'an unchanged label must not repaint');
    dom.setText(node, 'other');
    assert.equal(writes, 1);
    assert.equal(node.textContent, 'other');
    dom.setText(null, 'ignored');
  });
});
