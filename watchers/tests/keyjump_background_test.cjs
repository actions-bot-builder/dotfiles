const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const { test } = require("node:test");
const { runInNewContext } = require("node:vm");

const backgroundPath = join(__dirname, "..", "chrome-media-extension", "background.js");
const trackerLibraryPath = join(__dirname, "..", "chrome-media-extension", "youtube_tracker_lib.js");

function eventHook() {
  const listeners = [];
  return {
    addListener(callback) { listeners.push(callback); },
    emit(...args) { for (const callback of listeners) callback(...args); },
    first() { return listeners[0]; }
  };
}

test("the service worker reads and writes Key Jump settings through Native Messaging", async () => {
  const nativeMessages = [];
  const createdTabs = [];
  const localStorage = {};
  const nativeMessage = eventHook();
  const nativeDisconnect = eventHook();
  const runtimeMessage = eventHook();
  const port = {
    onMessage: nativeMessage,
    onDisconnect: nativeDisconnect,
    postMessage(message) { nativeMessages.push(JSON.parse(JSON.stringify(message))); }
  };
  const chrome = {
    runtime: {
      id: "watchers-test-id",
      getURL: (path) => `chrome-extension://watchers-test-id/${path}`,
      connectNative: () => port,
      onMessage: runtimeMessage,
      onStartup: eventHook(),
      onInstalled: eventHook()
    },
    tabs: {
      create: async (options) => { createdTabs.push(options); },
      get: async () => null,
      query: async () => [],
      sendMessage: async () => {},
      remove: async () => {},
      update: async () => {},
      onRemoved: eventHook(),
      onUpdated: eventHook()
    },
    windows: { update: async () => {} },
    storage: {
      local: {
        get: async (key) => ({ [key]: localStorage[key] }),
        set: async (values) => Object.assign(localStorage, values)
      }
    },
    alarms: { create() {}, onAlarm: eventHook() }
  };

  const context = {
    importScripts() {},
    chrome,
    URL,
    Date,
    Map,
    Set,
    Promise,
    TextEncoder,
    setTimeout,
    clearTimeout
  };
  runInNewContext(readFileSync(trackerLibraryPath, "utf8"), context, { filename: trackerLibraryPath });
  runInNewContext(readFileSync(backgroundPath, "utf8"), context, { filename: backgroundPath });

  const initialGet = nativeMessages.find((message) => message.type === "keyjump_config_get");
  assert.ok(initialGet);
  const options = {
    optionsVersion: 4,
    activationShortcut: { key: ",", shiftKey: false, ctrlKey: true, altKey: false, metaKey: false },
    newTabActivationShortcut: { key: ".", shiftKey: false, ctrlKey: true, altKey: false, metaKey: false },
    autoTrigger: false,
    activateNewTab: true,
    ignoreWhileInputFocused: false
  };
  nativeMessage.emit({
    type: "keyjump_config_response",
    request_id: initialGet.request_id,
    ok: true,
    options
  });
  await new Promise(setImmediate);
  assert.deepEqual(localStorage.keyjumpSettings, options);

  const popupSender = {
    id: "watchers-test-id",
    url: "chrome-extension://watchers-test-id/popup.html"
  };
  const saveResponse = new Promise((resolve) => {
    runtimeMessage.first()({ type: "keyjump_config_set", key: "autoTrigger", value: true }, popupSender, resolve);
  });
  const saveRequest = nativeMessages.filter((message) => message.type === "keyjump_config_set").at(-1);
  assert.ok(saveRequest);
  assert.match(saveRequest.request_id, /^keyjump-/);
  assert.equal(saveRequest.key, "autoTrigger");
  assert.equal(saveRequest.value, true);
  const updatedOptions = { ...options, autoTrigger: true };
  nativeMessage.emit({
    type: "keyjump_config_response",
    request_id: saveRequest.request_id,
    ok: true,
    options: updatedOptions
  });
  assert.deepEqual(
    JSON.parse(JSON.stringify(await saveResponse)),
    { ok: true, options: updatedOptions }
  );
  await new Promise(setImmediate);
  assert.deepEqual(localStorage.keyjumpSettings, updatedOptions);

  runtimeMessage.first()(
    { openUrlInNewTab: "https://target.example/", activate: false },
    { id: "watchers-test-id", tab: { id: 8, index: 4 } },
    () => {}
  );
  await new Promise(setImmediate);
  assert.deepEqual(JSON.parse(JSON.stringify(createdTabs)), [{
    url: "https://target.example/",
    index: 5,
    active: false
  }]);
});
