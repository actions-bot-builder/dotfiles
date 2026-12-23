import { readFileSync } from 'node:fs';
import vm from 'node:vm';
import { webcrypto } from 'node:crypto';

// Enough of a DOM for the libs: element creation, style/dataset assignment,
// append/appendChild, textContent and the two document-level queries they ask.
export function fakeElement(tag = 'div') {
  const node = {
    tagName: tag.toUpperCase(),
    style: {},
    dataset: {},
    children: [],
    parentNode: null,
    _textContent: '',
    get textContent() {
      if (this.children.length === 0) return this._textContent;
      return this._textContent + this.children.map(c => c.textContent || '').join('');
    },
    set textContent(value) {
      this._textContent = value;
    },
    append(...children) {
      for (const child of children) {
        if (typeof child === 'string') {
          this._textContent += child;
        } else if (child && typeof child === 'object') {
          child.parentNode = this;
          this.children.push(child);
        }
      }
      return undefined;
    },
    appendChild(child) {
      if (child && typeof child === 'object') {
        child.parentNode = this;
        this.children.push(child);
      }
      return child;
    },
    remove() {
      if (this.parentNode) {
        const idx = this.parentNode.children.indexOf(this);
        if (idx !== -1) this.parentNode.children.splice(idx, 1);
        this.parentNode = null;
      }
    }
  };
  return node;
}

export function fakeDocument({ readyState = 'complete', withBody = true } = {}) {
  const head = fakeElement('head');
  const documentElement = fakeElement('html');
  const listeners = new Map();
  let body = withBody ? fakeElement('body') : null;
  documentElement.appendChild(head);
  if (body) documentElement.appendChild(body);

  const document = {
    readyState,
    head,
    documentElement,
    listeners,
    get body() {
      return body;
    },
    set body(value) {
      if (body) body.remove();
      body = value;
      if (value) documentElement.appendChild(value);
    },
    createElement: tag => fakeElement(tag),
    getElementById(id) {
      const search = el => {
        if (!el) return null;
        if (el.id === id) return el;
        for (const child of el.children) {
          const found = search(child);
          if (found) return found;
        }
        return null;
      };
      return search(documentElement);
    },
    addEventListener(type, fn) {
      listeners.set(type, fn);
    },
    removeEventListener(type, fn) {
      if (listeners.get(type) === fn) listeners.delete(type);
    }
  };
  return document;
}

export function createContext({
  document = fakeDocument(),
  storage = new Map(),
  setTimeout: customSetTimeout = setTimeout,
  clearTimeout: customClearTimeout = clearTimeout
} = {}) {
  const observers = [];
  class FakeMutationObserver {
    constructor(callback) {
      this.callback = callback;
      this.observing = null;
      this.disconnected = false;
      observers.push(this);
    }
    observe(target, options) {
      this.observing = { target, options };
    }
    disconnect() {
      this.disconnected = true;
    }
    trigger() {
      if (!this.disconnected) this.callback([], this);
    }
  }
  const context = vm.createContext({
    setTimeout: customSetTimeout,
    clearTimeout: customClearTimeout,
    crypto: webcrypto,
    URLSearchParams,
    document,
    MutationObserver: FakeMutationObserver,
    observers,
    localStorage: {
      getItem: key => (storage.has(key) ? storage.get(key) : null),
      setItem: (key, value) => storage.set(key, String(value)),
      removeItem: key => storage.delete(key)
    }
  });
  context.globalThis = context;
  return { context, document, observers, storage };
}

export function loadLibs(files, options = {}) {
  const harness = createContext(options);
  for (const path of files) {
    const url = new URL(`../${path}`, import.meta.url);
    const source = readFileSync(url, 'utf8');
    vm.runInContext(source, harness.context, { filename: url.href });
  }
  return { ...harness, lib: harness.context.UserScriptLib };
}
