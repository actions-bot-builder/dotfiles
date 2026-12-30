"use strict";

const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const { runInNewContext } = require("node:vm");

const extensionDir = join(__dirname, "..", "chrome-media-extension");
const backgroundPath = join(extensionDir, "background.js");

function eventHook() {
  const listeners = [];
  return {
    addListener(callback) { listeners.push(callback); },
    removeListener(callback) {
      const index = listeners.indexOf(callback);
      if (index !== -1) listeners.splice(index, 1);
    },
    emit(...args) {
      for (const callback of [...listeners]) callback(...args);
    },
    first() { return listeners[0]; },
    get size() { return listeners.length; }
  };
}

function clone(value) {
  if (value === undefined || value === null) return value;
  return JSON.parse(JSON.stringify(value));
}

async function flush(rounds = 6) {
  for (let index = 0; index < rounds; index += 1) {
    await new Promise((resolve) => setImmediate(resolve));
  }
}

async function waitFor(predicate, { attempts = 200 } = {}) {
  for (let attempt = 0; attempt < attempts; attempt += 1) {
    if (predicate()) return;
    await new Promise((resolve) => setImmediate(resolve));
  }
  throw new Error("Timed out waiting for extension test condition");
}

class MockClassList {
  constructor(owner) {
    this.owner = owner;
  }

  names() {
    return this.owner._className.split(/\s+/).filter(Boolean);
  }

  add(...names) {
    const merged = new Set([...this.names(), ...names.filter(Boolean)]);
    this.owner._className = [...merged].join(" ");
  }

  remove(...names) {
    const remove = new Set(names);
    this.owner._className = this.names().filter((name) => !remove.has(name)).join(" ");
  }

  contains(name) {
    return this.names().includes(name);
  }
}

class MockElement {
  constructor(tagName = "div") {
    this.tagName = String(tagName).toUpperCase();
    this.id = "";
    this._className = "";
    this.classList = new MockClassList(this);
    this.dataset = {};
    this.style = {};
    this.children = [];
    this.parentNode = null;
    this.attributes = new Map();
    this.listeners = new Map();
    this._textContent = "";
    this.value = "";
    this.checked = false;
    this.disabled = false;
    this.hidden = false;
    this.title = "";
    this.href = "";
    this.target = "";
    this.rel = "";
    this.src = "";
    this.alt = "";
    this.loading = "";
    this.isContentEditable = false;
  }

  get className() {
    return this._className;
  }

  set className(value) {
    this._className = value == null ? "" : String(value);
  }

  get textContent() {
    if (this.children.length === 0) return this._textContent;
    return this._textContent + this.children.map((child) => child.textContent || "").join("");
  }

  set textContent(value) {
    this._textContent = value == null ? "" : String(value);
    for (const child of this.children) child.parentNode = null;
    this.children = [];
  }

  append(...children) {
    for (const child of children) this.appendChild(child);
  }

  appendChild(child) {
    if (!child || typeof child !== "object") return child;
    if (child.isFragment) {
      for (const item of [...child.children]) this.appendChild(item);
      child.children = [];
      return child;
    }
    if (child.parentNode) {
      const index = child.parentNode.children.indexOf(child);
      if (index !== -1) child.parentNode.children.splice(index, 1);
    }
    child.parentNode = this;
    this.children.push(child);
    return child;
  }

  remove() {
    if (!this.parentNode) return;
    const index = this.parentNode.children.indexOf(this);
    if (index !== -1) this.parentNode.children.splice(index, 1);
    this.parentNode = null;
  }

  addEventListener(type, callback) {
    const callbacks = this.listeners.get(type) || [];
    callbacks.push(callback);
    this.listeners.set(type, callbacks);
  }

  removeEventListener(type, callback) {
    const callbacks = this.listeners.get(type) || [];
    this.listeners.set(type, callbacks.filter((item) => item !== callback));
  }

  emit(type, event = {}) {
    const emitted = {
      target: this,
      defaultPrevented: false,
      preventDefault() { this.defaultPrevented = true; },
      stopPropagation() {},
      ...event
    };
    for (const callback of this.listeners.get(type) || []) callback(emitted);
    return emitted;
  }

  matches(selector) {
    for (const part of String(selector).split(",").map((item) => item.trim())) {
      if (!part) continue;
      if (part.startsWith(".")) {
        if (this.classList.contains(part.slice(1))) return true;
        continue;
      }
      if (part.startsWith("#")) {
        if (this.id === part.slice(1)) return true;
        continue;
      }
      const attribute = /^\[([\w-]+)(?:="([^"]*)")?\]$/.exec(part);
      if (attribute) {
        const value = this.getAttribute(attribute[1]);
        if (attribute[2] === undefined ? value !== null : value === attribute[2]) return true;
        continue;
      }
      if (part === "*" || part.toUpperCase() === this.tagName) return true;
    }
    return false;
  }

  querySelector(selector) {
    if (typeof selector !== "string" || !selector) return null;
    if (/^:scope\s*>/.test(selector)) {
      const childSelector = selector.replace(/^:scope\s*>\s*/, "").trim();
      for (const child of this.children) {
        if (child.matches(childSelector)) return child;
      }
      return null;
    }
    for (const child of this.children) {
      if (child.matches(selector)) return child;
      const nested = child.querySelector(selector);
      if (nested) return nested;
    }
    return null;
  }

  querySelectorAll(selector) {
    if (typeof selector !== "string" || !selector) return [];
    const results = [];
    for (const child of this.children) {
      if (child.matches(selector)) results.push(child);
      results.push(...child.querySelectorAll(selector));
    }
    return results;
  }

  setAttribute(name, value) {
    const text = String(value);
    this.attributes.set(name, text);
    if (name === "id") this.id = text;
    if (name === "class") this.className = text;
  }

  getAttribute(name) {
    return this.attributes.has(name) ? this.attributes.get(name) : null;
  }

  removeAttribute(name) {
    this.attributes.delete(name);
  }

  focus() {
    this.focused = true;
  }
}

class MockDocument {
  constructor(html = "") {
    this.readyState = "complete";
    this.documentElement = new MockElement("html");
    this.head = new MockElement("head");
    this.body = new MockElement("body");
    this.documentElement.appendChild(this.head);
    this.documentElement.appendChild(this.body);
    this.listeners = new Map();
    this.elementsById = new Map();
    this._registerIds(html);
  }

  _registerIds(html) {
    const tags = /<([a-zA-Z][\w-]*)([^>]*)>/g;
    let match;
    while ((match = tags.exec(html)) !== null) {
      const idMatch = /\bid="([^"]+)"/.exec(match[2] || "");
      if (!idMatch || this.elementsById.has(idMatch[1])) continue;
      const element = new MockElement(match[1]);
      element.id = idMatch[1];
      this.elementsById.set(element.id, element);
      this.body.appendChild(element);
    }
  }

  createElement(tagName) {
    return new MockElement(tagName);
  }

  createDocumentFragment() {
    const fragment = new MockElement("#fragment");
    fragment.isFragment = true;
    return fragment;
  }

  getElementById(id) {
    return this.elementsById.get(id) || null;
  }

  querySelector(selector) {
    return this.documentElement.querySelector(selector);
  }

  querySelectorAll(selector) {
    return this.documentElement.querySelectorAll(selector);
  }

  addEventListener(type, callback) {
    const callbacks = this.listeners.get(type) || [];
    callbacks.push(callback);
    this.listeners.set(type, callbacks);
  }

  removeEventListener(type, callback) {
    this.listeners.set(type, (this.listeners.get(type) || []).filter((item) => item !== callback));
  }
}

function createStorageArea(initial = {}) {
  const data = {};
  for (const [key, value] of Object.entries(initial)) data[key] = clone(value);
  const onChanged = eventHook();

  async function get(keys) {
    if (keys == null) return clone(data);
    if (typeof keys === "string") return { [keys]: clone(data[keys]) };
    if (Array.isArray(keys)) {
      const result = {};
      for (const key of keys) result[key] = clone(data[key]);
      return result;
    }
    if (typeof keys === "object") {
      const result = {};
      for (const [key, fallback] of Object.entries(keys)) {
        result[key] = data[key] === undefined ? clone(fallback) : clone(data[key]);
      }
      return result;
    }
    return {};
  }

  async function set(values) {
    const changes = {};
    for (const [key, value] of Object.entries(values || {})) {
      const oldValue = clone(data[key]);
      data[key] = clone(value);
      changes[key] = { oldValue, newValue: clone(value) };
    }
    if (Object.keys(changes).length > 0) onChanged.emit(changes, "local");
  }

  async function change(key, value) {
    const oldValue = clone(data[key]);
    data[key] = clone(value);
    onChanged.emit({ [key]: { oldValue, newValue: clone(value) } }, "local");
  }

  async function remove(keys) {
    const changes = {};
    for (const key of Array.isArray(keys) ? keys : [keys]) {
      if (!Object.hasOwn(data, key)) continue;
      changes[key] = { oldValue: clone(data[key]), newValue: undefined };
      delete data[key];
    }
    if (Object.keys(changes).length > 0) onChanged.emit(changes, "local");
  }

  return { local: { get, set, remove }, onChanged, data, change };
}

function createFakeTimers() {
  let now = 0;
  let nextId = 1;
  const timers = new Map();

  function setTimeoutFn(callback, delay = 0, ...args) {
    const id = nextId++;
    const ms = Math.max(0, Number(delay) || 0);
    timers.set(id, { at: now + ms, delay: ms, callback, args });
    return id;
  }

  function clearTimeoutFn(id) {
    timers.delete(id);
  }

  function advance(ms) {
    const target = now + Math.max(0, Number(ms) || 0);
    while (true) {
      const due = [...timers.entries()]
        .filter(([, timer]) => timer.at <= target)
        .sort((a, b) => a[1].at - b[1].at);
      if (due.length === 0) break;
      const [id, timer] = due[0];
      timers.delete(id);
      now = Math.max(now, timer.at);
      timer.callback(...timer.args);
    }
    now = target;
  }

  return {
    setTimeout: setTimeoutFn,
    clearTimeout: clearTimeoutFn,
    advance,
    now: () => now,
    pendingDelays: () => [...timers.values()].map((timer) => timer.delay),
    pendingCount: () => timers.size
  };
}

const DEFAULT_KEYJUMP_OPTIONS = {
  optionsVersion: 4,
  activationShortcut: { key: ",", shiftKey: false, ctrlKey: true, altKey: false, metaKey: false },
  newTabActivationShortcut: { key: ".", shiftKey: false, ctrlKey: true, altKey: false, metaKey: false },
  autoTrigger: false,
  activateNewTab: true,
  ignoreWhileInputFocused: false
};

async function loadBackgroundExtension({
  stored = {},
  fetchImpl = null,
  existingAlarms = [],
  keyjumpOptions = DEFAULT_KEYJUMP_OPTIONS,
  timers = null
} = {}) {
  const storage = createStorageArea(stored);
  const nativeMessages = [];
  const tabMessages = [];
  const createdTabs = [];
  const removedTabs = [];
  const nativeMessage = eventHook();
  const nativeDisconnect = eventHook();
  const runtimeMessage = eventHook();
  const onStartup = eventHook();
  const onInstalled = eventHook();
  const onRemoved = eventHook();
  const onUpdated = eventHook();
  const onAlarm = eventHook();
  const alarmCreations = [];
  const alarmMap = new Map(existingAlarms.map((alarm) => [alarm.name, clone(alarm)]));
  const fetchCalls = [];
  const logs = [];
  const badge = {
    text: "",
    backgroundColor: null,
    textHistory: [],
    colorHistory: []
  };

  const port = {
    onMessage: nativeMessage,
    onDisconnect: nativeDisconnect,
    postMessage(message) { nativeMessages.push(clone(message)); }
  };

  const chrome = {
    runtime: {
      id: "watchers-test-id",
      getURL: (path) => `chrome-extension://watchers-test-id/${path}`,
      connectNative: () => port,
      onMessage: runtimeMessage,
      onStartup,
      onInstalled
    },
    tabs: {
      create: async (options) => { createdTabs.push(clone(options)); },
      get: async () => null,
      query: async () => [],
      sendMessage: async (tabId, message, options) => {
        tabMessages.push(clone({ tabId, message, options }));
      },
      remove: async (tabId) => { removedTabs.push(tabId); },
      update: async () => {},
      onRemoved,
      onUpdated
    },
    windows: { update: async () => {} },
    storage,
    alarms: {
      create(name, info = {}) {
        const alarm = { name, ...clone(info) };
        alarmCreations.push(clone(alarm));
        alarmMap.set(name, alarm);
      },
      get: async (name) => clone(alarmMap.get(name)),
      onAlarm
    },
    action: {
      setBadgeText: async ({ text }) => {
        badge.text = String(text || "");
        badge.textHistory.push(badge.text);
      },
      setBadgeBackgroundColor: async ({ color }) => {
        badge.backgroundColor = color;
        badge.colorHistory.push(color);
      }
    }
  };

  const context = {
    importScripts: (...files) => {
      for (const file of files) {
        const path = join(extensionDir, file);
        runInNewContext(readFileSync(path, "utf8"), context, { filename: path });
      }
    },
    chrome,
    console: {
      warn: (...args) => logs.push(args.map(String).join(" ")),
      error: (...args) => logs.push(args.map(String).join(" ")),
      log: (...args) => logs.push(args.map(String).join(" "))
    },
    URL,
    URLSearchParams,
    Date,
    Map,
    Set,
    Promise,
    TextEncoder,
    setTimeout: timers?.setTimeout || setTimeout,
    clearTimeout: timers?.clearTimeout || clearTimeout,
    fetch: async (...args) => {
      fetchCalls.push({ url: args[0], options: clone(args[1] || {}) });
      if (!fetchImpl) throw new Error("Unexpected fetch in extension test");
      return fetchImpl(...args);
    }
  };

  runInNewContext(readFileSync(backgroundPath, "utf8"), context, { filename: backgroundPath });
  await flush();

  const configRequest = nativeMessages.find((message) => message.type === "keyjump_config_get");
  if (configRequest) {
    nativeMessage.emit({
      type: "keyjump_config_response",
      request_id: configRequest.request_id,
      ok: true,
      options: clone(keyjumpOptions)
    });
  }
  await flush();

  return {
    chrome,
    storage,
    nativeMessage,
    nativeMessages,
    runtimeMessage,
    onStartup,
    onInstalled,
    onRemoved,
    onUpdated,
    alarmCreations,
    fetchCalls,
    logs,
    badge,
    tabMessages,
    createdTabs,
    removedTabs,
    emitAlarm(name = "watchers_youtube_subscriptions_refresh") {
      onAlarm.emit({ name });
    },
    setTracker(value) {
      return storage.change("yt_subs_tracker_v3", context.WatchersYouTubeTracker.normalize(value));
    }
  };
}

module.exports = {
  extensionDir,
  eventHook,
  clone,
  flush,
  waitFor,
  MockClassList,
  MockElement,
  MockDocument,
  createStorageArea,
  createFakeTimers,
  loadBackgroundExtension,
  DEFAULT_KEYJUMP_OPTIONS
};
