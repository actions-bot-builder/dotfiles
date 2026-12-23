const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const { test } = require("node:test");
const { runInNewContext } = require("node:vm");

const extensionDir = join(__dirname, "..", "chrome-media-extension");

test("Key Jump defaults to Ctrl+comma and Ctrl+period and upgrades stale settings", () => {
  const context = { window: {} };
  runInNewContext(readFileSync(join(extensionDir, "keyjump-bootstrap.js"), "utf8"), context);

  const processOptions = context.window.__KEYJUMP__.processOptions;
  const expected = {
    optionsVersion: 4,
    activationShortcut: { key: ",", shiftKey: false, ctrlKey: true, altKey: false, metaKey: false },
    newTabActivationShortcut: { key: ".", shiftKey: false, ctrlKey: true, altKey: false, metaKey: false },
    autoTrigger: false,
    activateNewTab: true,
    ignoreWhileInputFocused: false
  };

  assert.deepEqual(JSON.parse(JSON.stringify(processOptions(undefined))), expected);
  assert.deepEqual(
    JSON.parse(JSON.stringify(processOptions({ optionsVersion: 3 }))),
    expected
  );
});

class MockEventTarget {
  constructor() {
    this.listeners = new Map();
  }

  addEventListener(type, callback) {
    const callbacks = this.listeners.get(type) || [];
    callbacks.push(callback);
    this.listeners.set(type, callbacks);
  }

  removeEventListener(type, callback) {
    this.listeners.set(
      type,
      (this.listeners.get(type) || []).filter((item) => item !== callback)
    );
  }

  dispatchEvent(event) {
    event.target ||= this;
    for (const callback of this.listeners.get(event.type) || []) callback(event);
  }
}

class MockClassList {
  constructor() {
    this.names = new Set();
  }

  add(...names) { names.forEach((name) => this.names.add(name)); }
  remove(...names) { names.forEach((name) => this.names.delete(name)); }
  contains(name) { return this.names.has(name); }
}

class MockElement extends MockEventTarget {
  constructor(tagName, rect = { top: 10, left: 20, bottom: 30, right: 140, width: 120, height: 20 }) {
    super();
    this.tagName = tagName.toUpperCase();
    this.rect = rect;
    this.children = [];
    this.parentElement = null;
    this.parentNode = null;
    this.classList = new MockClassList();
    this.style = {};
    this.offsetWidth = 24;
    this.offsetHeight = 18;
    this.clientHeight = 800;
    this.clientWidth = 1000;
    this.isContentEditable = false;
    this.readOnly = false;
    this.disabled = false;
    this.type = "";
    this.href = "";
    this.textContent = "";
    this.innerHTML = "";
  }

  appendChild(child) {
    const children = child.fragmentChildren || [child];
    for (const item of children) {
      item.parentNode = this;
      item.parentElement = this;
      this.children.push(item);
    }
    if (child.fragmentChildren) child.fragmentChildren = [];
    return child;
  }

  removeChild(child) {
    this.children = this.children.filter((item) => item !== child);
    child.parentNode = null;
    child.parentElement = null;
    return child;
  }

  cloneNode() {
    const clone = new MockElement(this.tagName, this.rect);
    clone.classList.add(...this.classList.names);
    return clone;
  }

  getAttribute(name) {
    return name === "href" ? this.href : null;
  }

  getClientRects() { return [this.rect]; }
  getBoundingClientRect() { return this.rect; }
  focus() { this.focused = true; }
}

class MockKeyboardEvent {
  constructor(type, key, modifiers = {}) {
    Object.assign(this, {
      type,
      key,
      repeat: false,
      shiftKey: false,
      ctrlKey: false,
      altKey: false,
      metaKey: false,
      defaultPrevented: false,
      preventDefault() { this.defaultPrevented = true; },
      stopPropagation() {},
      stopImmediatePropagation() {},
      ...modifiers
    });
  }
}

test("Ctrl+comma activates Key Jump and Ctrl+period selects a new tab", () => {
  const messages = [];
  const storageListeners = [];
  const options = {
    optionsVersion: 4,
    activationShortcut: { key: ",", shiftKey: false, ctrlKey: true, altKey: false, metaKey: false },
    newTabActivationShortcut: { key: ".", shiftKey: false, ctrlKey: true, altKey: false, metaKey: false },
    autoTrigger: false,
    activateNewTab: false,
    ignoreWhileInputFocused: false
  };
  const root = new MockElement("html", { top: 0, left: 0, bottom: 800, right: 1000, width: 1000, height: 800 });
  root.querySelectorAll = () => [link];
  const link = new MockElement("a");
  link.href = "https://target.example/page";
  link.parentElement = root;
  link.parentNode = root;

  const window = new MockEventTarget();
  window.getComputedStyle = () => ({
    display: "block",
    visibility: "visible",
    opacity: "1",
    "overflow-x": "visible",
    "overflow-y": "visible"
  });
  const document = {
    documentElement: root,
    addEventListener() {},
    removeEventListener() {},
    createElement: (tagName) => new MockElement(tagName),
    createDocumentFragment: () => ({ fragmentChildren: [], appendChild(child) { this.fragmentChildren.push(child); } })
  };
  const chrome = {
    storage: {
      local: {
        get: (_key, callback) => callback({ keyjumpSettings: options })
      },
      onChanged: {
        addListener(callback) { storageListeners.push(callback); }
      }
    },
    runtime: {
      sendMessage: (message) => { messages.push(JSON.parse(JSON.stringify(message))); }
    }
  };
  const context = {
    chrome,
    document,
    window,
    navigator: { platform: "Linux x86_64" },
    URL,
    requestAnimationFrame: () => 1,
    cancelAnimationFrame() {},
    setTimeout,
    clearTimeout
  };

  for (const file of ["keyjump-bootstrap.js", "keyjump-content.js"]) {
    runInNewContext(readFileSync(join(extensionDir, file), "utf8"), context);
  }

  assert.equal(storageListeners.length, 1);
  storageListeners[0]({ keyjumpSettings: { newValue: options } }, "local");
  window.dispatchEvent(new MockKeyboardEvent("keydown", ",", { ctrlKey: true }));
  window.dispatchEvent(new MockKeyboardEvent("keydown", ".", { ctrlKey: true }));
  window.dispatchEvent(new MockKeyboardEvent("keydown", "a"));
  window.dispatchEvent(new MockKeyboardEvent("keydown", "Enter"));
  window.dispatchEvent(new MockKeyboardEvent("keyup", "Enter"));

  assert.deepEqual(messages, [{
    openUrlInNewTab: "https://target.example/page",
    activate: false
  }]);
});
