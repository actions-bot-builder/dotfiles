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

function copy(value) {
  return JSON.parse(JSON.stringify(value));
}

async function loadBackground() {
  const nativeMessages = [];
  const tabMessages = [];
  const removedTabs = [];
  const stored = {};
  const nativeMessage = eventHook();
  const nativeDisconnect = eventHook();
  const runtimeMessage = eventHook();
  const port = {
    onMessage: nativeMessage,
    onDisconnect: nativeDisconnect,
    postMessage(message) { nativeMessages.push(copy(message)); }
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
      create: async () => {},
      get: async () => null,
      query: async () => [],
      sendMessage: async (tabId, message, options) => {
        tabMessages.push(copy({ tabId, message, options }));
      },
      remove: async (tabId) => { removedTabs.push(tabId); },
      update: async () => {},
      onRemoved: eventHook(),
      onUpdated: eventHook()
    },
    windows: { update: async () => {} },
    storage: {
      local: {
        get: async (key) => ({ [key]: stored[key] }),
        set: async (values) => Object.assign(stored, values)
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

  const configRequest = nativeMessages.find((message) => message.type === "keyjump_config_get");
  nativeMessage.emit({
    type: "keyjump_config_response",
    request_id: configRequest.request_id,
    ok: true,
    options: {
      optionsVersion: 4,
      activationShortcut: { key: ",", shiftKey: false, ctrlKey: true, altKey: false, metaKey: false },
      newTabActivationShortcut: { key: ".", shiftKey: false, ctrlKey: true, altKey: false, metaKey: false },
      autoTrigger: false,
      activateNewTab: true,
      ignoreWhileInputFocused: false
    }
  });
  await new Promise(setImmediate);

  return {
    nativeMessage,
    nativeMessages,
    runtimeMessage,
    removedTabs,
    tabMessages,
    tabs: chrome.tabs
  };
}

test("the service worker sends browser players to Watchers and routes pie menu controls back to their frame", async () => {
  const extension = await loadBackground();
  const sender = {
    tab: {
      id: 42,
      windowId: 7,
      incognito: true,
      title: "A browser video",
      url: "https://www.youtube.com/watch?v=video"
    },
    frameId: 3
  };
  const player = {
    localId: "el_12",
    site: "youtube",
    title: "A browser video",
    artist: "",
    url: "https://www.youtube.com/watch?v=video",
    playing: true,
    paused: false,
    muted: false,
    live: false,
    can_seek: true,
    position: 12.5,
    duration: 90,
    last_played_at_ms: 1234,
    volume: 0.8,
    playback_rate: 1,
    width: 1280,
    height: 720,
    frame_data_url: null,
    artwork_url: null,
    updated_at_ms: 5678
  };

  extension.runtimeMessage.first()({ type: "player_upsert", player }, sender, () => {});

  const reported = extension.nativeMessages.findLast((message) => message.type === "player_upsert");
  assert.deepEqual(reported, {
    type: "player_upsert",
    player: {
      id: "tab_42_frame_3_el_12",
      local_id: "el_12",
      tab_id: 42,
      frame_id: 3,
      window_id: 7,
      site: "youtube",
      title: "A browser video",
      artist: "",
      url: "https://www.youtube.com/watch?v=video",
      playing: true,
      paused: false,
      muted: false,
      live: false,
      can_seek: true,
      position: 12.5,
      duration: 90,
      last_played_at_ms: 1234,
      volume: 0.8,
      playback_rate: 1,
      width: 1280,
      height: 720,
      frame_data_url: null,
      artwork_url: null,
      updated_at_ms: 5678
    }
  });

  extension.nativeMessage.emit({
    type: "command",
    id: "tab_42_frame_3_el_12",
    action: "play_pause"
  });
  extension.nativeMessage.emit({
    type: "command",
    id: "tab_42_frame_3_el_12",
    action: "set_volume",
    value: 0.4
  });

  assert.deepEqual(extension.tabMessages, [
    {
      tabId: 42,
      message: { type: "media_command", localId: "el_12", action: "play_pause" },
      options: { frameId: 3 }
    },
    {
      tabId: 42,
      message: { type: "media_command", localId: "el_12", action: "set_volume", value: 0.4 },
      options: { frameId: 3 }
    }
  ]);

  extension.nativeMessage.emit({
    type: "command",
    id: "tab_42_frame_3_el_12",
    action: "close_tab"
  });
  assert.deepEqual(extension.removedTabs, [42]);

  extension.runtimeMessage.first()({ type: "frame_clear" }, sender, () => {});
  assert.deepEqual(
    extension.nativeMessages.findLast((message) => message.type === "player_remove"),
    { type: "player_remove", id: "tab_42_frame_3_el_12" }
  );
});

test("removing a browser tab clears every player reported by its frames", async () => {
  const extension = await loadBackground();
  const player = { localId: "el_1", playing: true };
  for (const frameId of [0, 4]) {
    extension.runtimeMessage.first()(
      { type: "player_upsert", player },
      { tab: { id: 19, windowId: 2, url: "https://example.com/" }, frameId },
      () => {}
    );
  }

  extension.tabs.onRemoved.emit(19);

  const removals = extension.nativeMessages.filter((message) => message.type === "player_remove");
  assert.deepEqual(removals, [
    { type: "player_remove", id: "tab_19_frame_0_el_1" },
    { type: "player_remove", id: "tab_19_frame_4_el_1" }
  ]);
});
