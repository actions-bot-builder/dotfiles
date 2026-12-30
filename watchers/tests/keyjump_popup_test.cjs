const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const { test } = require("node:test");
const { runInNewContext } = require("node:vm");

const popupDir = join(__dirname, "..", "chrome-media-extension");

function makeElement(id) {
  return {
    id,
    listeners: new Map(),
    dataset: {},
    value: "",
    checked: false,
    disabled: false,
    hidden: false,
    textContent: "",
    children: [],
    className: "",
    classList: { add() {}, remove() {}, contains() { return false; } },
    addEventListener(type, callback) {
      const callbacks = this.listeners.get(type) || [];
      callbacks.push(callback);
      this.listeners.set(type, callbacks);
    },
    emit(type, event = {}) {
      for (const callback of this.listeners.get(type) || []) {
        callback({ target: this, preventDefault() {}, ...event });
      }
    }
  };
}

function copy(value) {
  return JSON.parse(JSON.stringify(value));
}

test("the popup loads and saves each Key Jump option through Watchers", async () => {
  const requiredIds = [
    "volume",
    "volume-value",
    "site",
    "status",
    "reset",
    "spotify-download",
    "spotify-download-status",
    "keyjump-activation-shortcut",
    "keyjump-new-tab-shortcut",
    "keyjump-auto-trigger",
    "keyjump-activate-new-tab",
    "keyjump-ignore-while-input-focused",
    "keyjump-config-status",
    "yt-subs-list",
    "yt-subs-status",
    "yt-refresh",
    "popout-btn"
  ];
  const elements = new Map(requiredIds.map((id) => [id, makeElement(id)]));
  const popupHtml = readFileSync(join(popupDir, "popup.html"), "utf8");
  for (const id of requiredIds) assert.match(popupHtml, new RegExp(`id="${id}"`));

  let settings = {
    optionsVersion: 4,
    activationShortcut: { key: ",", shiftKey: false, ctrlKey: true, altKey: false, metaKey: false },
    newTabActivationShortcut: { key: ".", shiftKey: false, ctrlKey: true, altKey: false, metaKey: false },
    autoTrigger: false,
    activateNewTab: true,
    ignoreWhileInputFocused: false
  };
  const messages = [];
  const storageListeners = [];
  const chrome = {
    runtime: {
      sendMessage: async (message) => {
        messages.push(copy(message));
        if (message.type === "youtube_tracker_operation") {
          return {
            ok: true,
            state: context.WatchersYouTubeTracker.normalize(undefined)
          };
        }
        if (message.type === "site_volume_get") return { ok: true, volume: null };
        if (message.type === "keyjump_config_get") return { ok: true, options: copy(settings) };
        if (message.type === "keyjump_config_set") {
          settings = { ...settings, [message.key]: copy(message.value) };
          return { ok: true, options: copy(settings) };
        }
        return { ok: false, error: "Unexpected message" };
      }
    },
    tabs: {
      query: async (filter) => filter?.url ? [] : [{ id: 1, index: 0, url: "https://example.com/" }],
      sendMessage: async () => {}
    },
    windows: { create: async () => {} },
    storage: {
      local: {
        get: async (key) => ({ [key]: undefined }),
        set: async () => {}
      },
      onChanged: {
        addListener(callback) { storageListeners.push(callback); }
      }
    }
  };
  const context = {
    chrome,
    document: {
      documentElement: { classList: { add() {} } },
      getElementById: (id) => elements.get(id),
      body: { appendChild() {} },
      createElement: () => makeElement("clipboard"),
      createDocumentFragment: () => makeElement("fragment")
    },
    location: { search: "" },
    navigator: { platform: "Linux x86_64" },
    URL,
    URLSearchParams,
    setTimeout,
    clearTimeout
  };

  runInNewContext(readFileSync(join(popupDir, "youtube_tracker_lib.js"), "utf8"), context);
  runInNewContext(readFileSync(join(popupDir, "popup.js"), "utf8"), context);
  await new Promise(setImmediate);
  await new Promise(setImmediate);

  assert.equal(elements.get("keyjump-activation-shortcut").value, "Ctrl + ,");
  assert.equal(elements.get("keyjump-new-tab-shortcut").value, "Ctrl + .");
  assert.equal(elements.get("keyjump-auto-trigger").disabled, false);
  assert.equal(storageListeners.length, 1);

  elements.get("keyjump-auto-trigger").checked = true;
  elements.get("keyjump-auto-trigger").emit("change");
  elements.get("keyjump-activate-new-tab").checked = false;
  elements.get("keyjump-activate-new-tab").emit("change");
  elements.get("keyjump-ignore-while-input-focused").checked = true;
  elements.get("keyjump-ignore-while-input-focused").emit("change");
  elements.get("keyjump-activation-shortcut").emit("keydown", {
    key: "k", shiftKey: true, ctrlKey: true, altKey: false, metaKey: false
  });
  elements.get("keyjump-new-tab-shortcut").emit("keydown", {
    key: "j", shiftKey: false, ctrlKey: false, altKey: true, metaKey: false
  });

  const saved = messages.filter((message) => message.type === "keyjump_config_set");
  assert.deepEqual(saved.map(({ key }) => key), [
    "autoTrigger",
    "activateNewTab",
    "ignoreWhileInputFocused",
    "activationShortcut",
    "newTabActivationShortcut"
  ]);
  assert.deepEqual(saved[3].value, {
    key: "k", shiftKey: true, ctrlKey: true, altKey: false, metaKey: false
  });
  assert.deepEqual(saved[4].value, {
    key: "j", shiftKey: false, ctrlKey: false, altKey: true, metaKey: false
  });
  assert.equal(settings.autoTrigger, true);
  assert.equal(settings.activateNewTab, false);
  assert.equal(settings.ignoreWhileInputFocused, true);
});
