import { test, describe } from 'node:test';
import assert from 'node:assert/strict';
import { loadLibs } from './harness.mjs';

const scheduledTimers = new Map();
let timerSeq = 1;
const fakeSetTimeout = (fn, ms) => {
  const id = timerSeq++;
  scheduledTimers.set(id, { fn, ms });
  return id;
};
const fakeClearTimeout = id => {
  scheduledTimers.delete(id);
};

const { lib, document } = loadLibs(['libs/dom-utils.js', 'libs/ui-components.js'], {
  setTimeout: fakeSetTimeout,
  clearTimeout: fakeClearTimeout
});
const { ui } = lib;

describe('undoToast', () => {
  test('creates container if missing and appends toast with title and prefix', () => {
    const toast = ui.undoToast({
      containerId: 'test-undo-container',
      prefix: 'Archived',
      title: 'Movie Title',
      onUndo: () => {}
    });
    const container = document.getElementById('test-undo-container');
    assert.ok(container);
    assert.equal(container.children.includes(toast), true);
    assert.equal(toast.textContent.includes('Archived'), true);
    assert.equal(toast.textContent.includes('Movie Title'), true);
  });

  test('reuses existing container on subsequent calls', () => {
    const container = document.getElementById('test-undo-container');
    const toast2 = ui.undoToast({
      containerId: 'test-undo-container',
      title: 'Second Title',
      onUndo: () => {}
    });
    assert.equal(document.getElementById('test-undo-container'), container);
    assert.equal(container.children.includes(toast2), true);
  });

  test('clicking Undo triggers onUndo callback and disables the button', () => {
    let undone = false;
    const toast = ui.undoToast({
      containerId: 'test-undo-action',
      title: 'Item',
      onUndo: () => { undone = true; }
    });
    const btn = toast.children.find(c => c.className === 'tm-undo-btn');
    assert.ok(btn);
    btn.onclick();
    assert.equal(undone, true);
    assert.equal(btn.disabled, true);
    assert.equal(toast.style.opacity, '0');
  });

  test('auto-dismisses and removes toast when timer expires', () => {
    const toast = ui.undoToast({
      containerId: 'test-auto-dismiss',
      title: 'Expiring',
      duration: 3000,
      onUndo: () => {}
    });
    const container = document.getElementById('test-auto-dismiss');
    assert.ok(container.children.includes(toast));

    const autoCloseTimer = [...scheduledTimers.entries()].find(([, t]) => t.ms === 3000);
    assert.ok(autoCloseTimer);
    autoCloseTimer[1].fn();
    assert.equal(toast.style.opacity, '0');

    const removeTimer = [...scheduledTimers.entries()].reverse().find(([, t]) => t.ms === 200);
    assert.ok(removeTimer);
    removeTimer[1].fn();
    assert.equal(container.children.includes(toast), false);
  });
});

describe('createListModal', () => {
  test('displays items, updates counter, and shows empty text when list is empty', () => {
    const emptyModal = ui.createListModal({
      id: 'empty-modal',
      title: 'Ignored Items',
      items: [],
      emptyText: 'No items found',
      actionLabel: 'Remove',
      getUrl: id => `https://example.com/${id}`,
      getLabel: id => `Label for ${id}`,
      onAction: () => {}
    });
    assert.ok(document.getElementById('empty-modal'));
    const box = emptyModal.element.children[0];
    const header = box.children[0];
    const content = box.children[1];
    assert.equal(header.children[0].textContent, 'Ignored Items (0)');
    assert.equal(content.children[0].textContent, 'No items found');
    emptyModal.close();
  });

  test('renders item rows and invokes getLabel asynchronously', async () => {
    const modal = ui.createListModal({
      id: 'items-modal',
      title: 'Items',
      items: ['tt001', 'tt002'],
      emptyText: 'None',
      actionLabel: 'Unignore',
      getUrl: id => `https://example.com/${id}`,
      getLabel: id => Promise.resolve(`Title ${id}`),
      onAction: () => {}
    });
    const box = modal.element.children[0];
    const content = box.children[1];
    assert.equal(content.children.length, 2);

    await new Promise(resolve => setImmediate(resolve));

    const firstLink = content.children[0].children[0].children[0];
    assert.equal(firstLink.textContent, 'Title tt001');
    assert.equal(firstLink.href, 'https://example.com/tt001');
    modal.close();
  });

  test('onAction removes the item row and refreshes title counter', async () => {
    let actionItem = null;
    const modal = ui.createListModal({
      id: 'action-modal',
      title: 'Items',
      items: ['tt100'],
      emptyText: 'All cleared',
      actionLabel: 'Delete',
      getUrl: id => `/${id}`,
      getLabel: id => id,
      onAction: async id => { actionItem = id; }
    });
    const box = modal.element.children[0];
    const content = box.children[1];
    const actionBtn = content.children[0].children[1];

    await actionBtn.onclick();
    assert.equal(actionItem, 'tt100');
    assert.equal(box.children[0].children[0].textContent, 'Items (0)');
    assert.equal(content.children[0].textContent, 'All cleared');
    modal.close();
  });

  test('Escape key triggers close and invokes onClose callback', () => {
    let closed = false;
    const modal = ui.createListModal({
      id: 'escape-modal',
      title: 'Items',
      items: [],
      emptyText: 'Empty',
      actionLabel: 'X',
      getUrl: id => id,
      getLabel: id => id,
      onAction: () => {},
      onClose: () => { closed = true; }
    });
    assert.ok(document.getElementById('escape-modal'));
    const keyHandler = document.listeners.get('keydown');
    assert.ok(keyHandler);
    keyHandler({ key: 'Escape' });
    assert.equal(closed, true);
    assert.equal(document.getElementById('escape-modal'), null);
  });

  test('a failed action keeps the row and allows a retry', async () => {
    const failure = new Error('server unavailable');
    const errors = [];
    let shouldFail = true;
    const modal = ui.createListModal({
      id: 'retry-modal',
      title: 'Items',
      items: ['tt100'],
      emptyText: 'All cleared',
      actionLabel: 'Delete',
      getUrl: id => `/${id}`,
      getLabel: id => id,
      onAction: async () => { if (shouldFail) throw failure; },
      onError: error => errors.push(error)
    });
    const [header, content] = modal.element.children[0].children;
    const [row] = content.children;
    const action = row.children[1];
    const firstAttempt = action.onclick();
    assert.equal(action.disabled, true);
    await firstAttempt;
    assert.equal(action.disabled, false);
    assert.equal(content.children[0], row);
    assert.equal(header.children[0].textContent, 'Items (1)');
    assert.deepEqual(errors, [failure]);

    shouldFail = false;
    await action.onclick();
    assert.equal(content.children[0].textContent, 'All cleared');
    modal.close();
  });

  test('clicking inside leaves the modal open and clicking the backdrop closes it', () => {
    const id = 'backdrop-modal';
    const modal = ui.createListModal({
      id, title: 'Items', items: [], emptyText: 'Empty', actionLabel: 'Delete',
      getUrl: id => id, getLabel: id => id, onAction() {}
    });
    modal.element.onclick({ target: modal.element.children[0] });
    assert.equal(document.getElementById(id), modal.element);
    modal.element.onclick({ target: modal.element });
    assert.equal(document.getElementById(id), null);
  });

  test('a rejected title lookup leaves the ID and link available', async () => {
    const modal = ui.createListModal({
      id: 'label-error-modal', title: 'Items', items: ['tt100'], emptyText: 'Empty', actionLabel: 'Delete',
      getUrl: id => `/${id}`,
      getLabel: async () => { throw new Error('lookup failed'); },
      onAction() {}
    });
    const [link, subtitle] = modal.element.children[0].children[1].children[0].children[0].children;
    assert.match(subtitle.textContent, /Loading/);
    await new Promise(resolve => setImmediate(resolve));
    assert.equal(link.textContent, 'tt100');
    assert.equal(link.href, '/tt100');
    assert.equal(subtitle.textContent, 'tt100');
    modal.close();
  });
});

describe('notice', () => {
  test('creates a notice with success styling and message', () => {
    const node = ui.notice({ id: 'test-notice', message: 'Operation successful', isError: false });
    assert.equal(document.getElementById('test-notice'), node);
    assert.equal(node.textContent, 'Operation successful');
    assert.equal(node.style.borderLeft, '4px solid #5b8');
  });

  test('updates message and sets error styling on existing notice node', () => {
    const existing = document.getElementById('test-notice');
    const node = ui.notice({ id: 'test-notice', message: 'Operation failed', isError: true });
    assert.equal(node, existing);
    assert.equal(node.textContent, 'Operation failed');
    assert.equal(node.style.borderLeft, '4px solid #e55');
  });
});
