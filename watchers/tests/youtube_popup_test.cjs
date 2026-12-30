const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const { test } = require("node:test");
const { runInNewContext } = require("node:vm");
const {
  extensionDir,
  MockDocument,
  createStorageArea,
  createFakeTimers,
  flush,
  waitFor
} = require("./extension_harness.cjs");

const popupPath = join(extensionDir, "popup.js");
const popupHtmlPath = join(extensionDir, "popup.html");
const trackerLibraryPath = join(extensionDir, "youtube_tracker_lib.js");

function video(videoId, title) {
  return {
    videoId,
    title,
    author: "Example Channel",
    authorUrl: "https://www.youtube.com/@example",
    thumbnailUrl: `https://i.ytimg.com/vi/${videoId}/mqdefault.jpg`,
    duration: "1:00",
    time: "1 hour ago",
    videoUrl: `https://www.youtube.com/watch?v=${videoId}`
  };
}

async function loadPopup({ stored = {} } = {}) {
  const html = readFileSync(popupHtmlPath, "utf8");
  const document = new MockDocument(html);
  const storage = createStorageArea(stored);
  const timers = createFakeTimers();
  const createdTabs = [];
  const messages = [];
  const videos = [
    video("aaaaaaaaaaa", "First upload"),
    video("bbbbbbbbbbb", "Second upload")
  ];
  const chrome = {
    runtime: {
      getURL: (path) => `chrome-extension://watchers-test-id/${path}`,
      sendMessage: async (message) => {
        messages.push(JSON.parse(JSON.stringify(message)));
        if (message.type === "youtube_popup_opened" || message.type === "youtube_badge_refresh") {
          return { ok: true };
        }
        if (message.type === "youtube_tracker_operation") {
          const tracker = context.WatchersYouTubeTracker;
          const current = tracker.normalize(storage.data[tracker.STORAGE_KEY]);
          if (message.operation === "get") return { ok: true, state: current };
          const next = message.operation === "reset"
            ? tracker.reset(current, message.videoId)
            : tracker.mark(current, message.videoId, message.operation);
          const state = next || current;
          await storage.change(tracker.STORAGE_KEY, state);
          return { ok: true, state };
        }
        if (message.type === "youtube_subscriptions_get") return { ok: true, videos };
        if (message.type === "keyjump_config_get") {
          return {
            ok: true,
            options: {
              optionsVersion: 4,
              activationShortcut: { key: ",", shiftKey: false, ctrlKey: true, altKey: false, metaKey: false },
              newTabActivationShortcut: { key: ".", shiftKey: false, ctrlKey: true, altKey: false, metaKey: false },
              autoTrigger: false,
              activateNewTab: true,
              ignoreWhileInputFocused: false
            }
          };
        }
        if (message.type === "site_volume_get") return { ok: true, volume: null };
        return { ok: false, error: "Unexpected message" };
      }
    },
    tabs: {
      query: async (query) => query?.url ? [] : [],
      get: async () => null,
      create: async (options) => { createdTabs.push(JSON.parse(JSON.stringify(options))); },
      sendMessage: async () => {}
    },
    storage,
    windows: { create: async () => {} }
  };
  const windowListeners = new Map();
  const windowObj = {
    close() {},
    addEventListener(type, fn) {
      const list = windowListeners.get(type) || [];
      list.push(fn);
      windowListeners.set(type, list);
    },
    emit(type) {
      for (const fn of windowListeners.get(type) || []) fn();
    }
  };
  const context = {
    chrome,
    console,
    document,
    location: { search: "" },
    navigator: { platform: "Linux x86_64", clipboard: { readText: async () => "" } },
    window: windowObj,
    URL,
    URLSearchParams,
    setTimeout: timers.setTimeout,
    clearTimeout: timers.clearTimeout,
    Date
  };

  runInNewContext(readFileSync(trackerLibraryPath, "utf8"), context, { filename: trackerLibraryPath });
  runInNewContext(readFileSync(popupPath, "utf8"), context, { filename: popupPath });
  await flush(10);
  const list = document.getElementById("yt-subs-list");
  await waitFor(() => list.children.length === 2);

  return {
    document,
    window: windowObj,
    storage,
    timers,
    createdTabs,
    messages,
    list,
    cards: list.children
  };
}

test("opening the popup dismisses the YouTube badge before and after loading subscriptions", async () => {
  const popup = await loadPopup();
  const types = popup.messages.map((message) => message.type);
  const subscriptionIndex = types.indexOf("youtube_subscriptions_get");
  assert.ok(subscriptionIndex !== -1);
  assert.ok(types.indexOf("youtube_popup_opened") !== -1);
  assert.ok(types.indexOf("youtube_popup_opened") < subscriptionIndex);
  assert.ok(types.lastIndexOf("youtube_popup_opened") > subscriptionIndex);
  assert.deepEqual(popup.cards.map((card) => card.dataset.status), ["new", "new"]);
  assert.equal(Object.keys(popup.storage.data.yt_subs_tracker_v3?.entries || {}).length, 0, "opening the popup must not ACK videos");
});

test("popup renders new subscriptions without marking them acknowledged", async () => {
  const popup = await loadPopup();
  assert.equal(popup.cards.length, 2);
  assert.deepEqual(popup.cards.map((card) => card.dataset.videoId), ["aaaaaaaaaaa", "bbbbbbbbbbb"]);
  assert.deepEqual(popup.cards.map((card) => card.dataset.status), ["new", "new"]);
  assert.equal(popup.timers.pendingCount(), 0);
  assert.ok(popup.messages.some((message) => message.type === "youtube_subscriptions_get"));
});

test("hover ACK requires pointer movement over that card and cancels on leave/scroll/blur", async () => {
  const popup = await loadPopup();
  const [first, second] = popup.cards;

  popup.list.emit("pointermove", { clientX: 12, clientY: 24 });
  first.emit("mouseenter");
  popup.timers.advance(600);
  await flush(4);
  assert.equal(first.dataset.status, "new");
  assert.equal(popup.storage.data.yt_subs_tracker_v3, undefined);

  first.emit("mouseenter");
  first.emit("pointermove", { clientX: 12, clientY: 24 });
  await flush(2);
  assert.equal(popup.timers.pendingCount(), 1);
  assert.deepEqual(popup.timers.pendingDelays(), [400]);

  popup.timers.advance(399);
  await flush(4);
  assert.equal(first.dataset.status, "new");
  assert.equal(popup.storage.data.yt_subs_tracker_v3, undefined);

  popup.timers.advance(1);
  await waitFor(() => first.dataset.status === "ack");
  assert.equal(first.querySelector(":scope > .yt-badge").textContent, "ACK");
  assert.equal(popup.document.getElementById("yt-counts").textContent, "2 (1 new, 1 ack, 0 seen)");
  await waitFor(() => popup.storage.data.yt_subs_tracker_v3?.entries?.aaaaaaaaaaa?.ack > 0);

  second.emit("mouseenter");
  second.emit("pointermove", { clientX: 24, clientY: 36 });
  assert.deepEqual(popup.timers.pendingDelays(), [400]);
  second.emit("mouseleave");
  assert.equal(popup.timers.pendingCount(), 0);

  second.emit("mouseenter");
  second.emit("pointermove", { clientX: 24, clientY: 36 });
  popup.list.emit("scroll");
  assert.equal(popup.timers.pendingCount(), 0);

  second.emit("mouseenter");
  second.emit("pointermove", { clientX: 24, clientY: 36 });
  popup.window.emit("blur");
  assert.equal(popup.timers.pendingCount(), 0);

  popup.timers.advance(600);
  await flush(4);
  assert.equal(second.dataset.status, "new");
  assert.equal(popup.storage.data.yt_subs_tracker_v3.entries.bbbbbbbbbbb, undefined);
});

test("clicking a new card marks it SEEN and opens the video", async () => {
  const popup = await loadPopup();
  const [first] = popup.cards;
  const titleLink = first.querySelector(".yt-title");
  assert.ok(titleLink);

  const event = titleLink.emit("click", { button: 0 });
  assert.equal(event.defaultPrevented, true);
  await waitFor(() => first.dataset.status === "seen");
  await flush(4);

  assert.equal(first.querySelector(":scope > .yt-badge").textContent, "SEEN");
  assert.ok(popup.storage.data.yt_subs_tracker_v3.entries.aaaaaaaaaaa.seen > 0);
  assert.ok(popup.storage.data.yt_subs_tracker_v3.entries.aaaaaaaaaaa.ack > 0);
  assert.deepEqual(popup.createdTabs, [{
    url: "https://www.youtube.com/watch?v=aaaaaaaaaaa",
    active: true
  }]);
});

test("badge click resets a card to new and storage deletions are respected without resurrection", async () => {
  const popup = await loadPopup();
  for (const card of popup.cards) {
    card.emit("mouseenter");
    card.emit("pointermove", { clientX: 5, clientY: 5 });
    popup.timers.advance(500);
    await flush(4);
    card.emit("mouseleave");
  }
  await waitFor(() => Object.keys(popup.storage.data.yt_subs_tracker_v3?.entries || {}).length === 2);
  assert.deepEqual(popup.cards.map((card) => card.dataset.status), ["ack", "ack"]);

  popup.cards[1].querySelector(":scope > .yt-badge").emit("click");
  await flush(4);
  assert.equal(popup.cards[1].dataset.status, "new");
  assert.equal(popup.storage.data.yt_subs_tracker_v3.entries.bbbbbbbbbbb, undefined);

  await popup.storage.change("yt_subs_tracker_v3", { data_revision: 1, entries: {} });
  await flush(4);
  assert.deepEqual(popup.cards.map((card) => card.dataset.status), ["new", "new"]);
  assert.deepEqual(popup.storage.data.yt_subs_tracker_v3, { data_revision: 1, entries: {} });
});

test("ACKing all YouTube cards requests a badge update and reports zero new videos", async () => {
  const popup = await loadPopup();
  for (const card of popup.cards) {
    card.emit("mouseenter");
    card.emit("pointermove", { clientX: 5, clientY: 5 });
    popup.timers.advance(400);
    await flush(4);
    card.emit("mouseleave");
  }
  await waitFor(() => Object.keys(popup.storage.data.yt_subs_tracker_v3?.entries || {}).length === 2);
  assert.deepEqual(popup.cards.map((card) => card.dataset.status), ["ack", "ack"]);
  assert.equal(popup.document.getElementById("yt-counts").textContent, "2 (0 new, 2 ack, 0 seen)");
  await waitFor(() =>
    popup.messages.filter((message) => message.type === "youtube_badge_refresh").length >= 2
  );
});

test("clicking refresh forces a refetch and ignores stale auto-refresh responses", async () => {
  const html = readFileSync(popupHtmlPath, "utf8");
  const document = new MockDocument(html);
  const storage = createStorageArea({
    yt_subscriptions_cache_v2: {
      schema_version: 1,
      videos: [video("oldvid11111", "Cached upload")],
      updated_at_ms: 1
    }
  });
  const timers = createFakeTimers();
  const messages = [];
  const pending = [];
  const chrome = {
    runtime: {
      getURL: (path) => `chrome-extension://watchers-test-id/${path}`,
      sendMessage: (message) => {
        messages.push(JSON.parse(JSON.stringify(message)));
        if (message.type === "youtube_popup_opened" || message.type === "youtube_badge_refresh") {
          return Promise.resolve({ ok: true });
        }
        if (message.type === "youtube_tracker_operation") {
          return Promise.resolve({
            ok: true,
            state: context.WatchersYouTubeTracker.normalize(storage.data.yt_subs_tracker_v3)
          });
        }
        if (message.type === "youtube_subscriptions_get") {
          return new Promise((resolve) => {
            pending.push({ force: message.force, resolve });
          });
        }
        if (message.type === "keyjump_config_get") {
          return Promise.resolve({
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
        }
        if (message.type === "site_volume_get") return Promise.resolve({ ok: true, volume: null });
        return Promise.resolve({ ok: false, error: "Unexpected message" });
      }
    },
    tabs: {
      query: async () => [],
      get: async () => null,
      create: async () => {},
      sendMessage: async () => {}
    },
    storage,
    windows: { create: async () => {} }
  };
  const context = {
    chrome,
    console,
    document,
    location: { search: "" },
    navigator: { platform: "Linux x86_64", clipboard: { readText: async () => "" } },
    window: { close() {} },
    URL,
    URLSearchParams,
    setTimeout: timers.setTimeout,
    clearTimeout: timers.clearTimeout,
    Date
  };

  runInNewContext(readFileSync(trackerLibraryPath, "utf8"), context, { filename: trackerLibraryPath });
  runInNewContext(readFileSync(popupPath, "utf8"), context, { filename: popupPath });
  await waitFor(() => pending.length === 1);
  assert.equal(pending[0].force, false);

  const refreshBtn = document.getElementById("yt-refresh");
  const list = document.getElementById("yt-subs-list");
  assert.equal(refreshBtn.classList.contains("spinning"), true);

  refreshBtn.emit("click");
  await waitFor(() => pending.length === 2);
  assert.equal(pending[1].force, true);
  assert.equal(refreshBtn.classList.contains("spinning"), true);

  pending[1].resolve({
    ok: true,
    videos: [
      video("fresh111111", "Fresh first"),
      video("fresh222222", "Fresh second")
    ]
  });
  await waitFor(() => list.children.length === 2);
  assert.deepEqual(
    list.children.map((card) => card.dataset.videoId),
    ["fresh111111", "fresh222222"]
  );
  assert.equal(refreshBtn.classList.contains("spinning"), false);

  pending[0].resolve({
    ok: true,
    videos: [video("stale111111", "Stale auto-refresh")]
  });
  await flush(10);
  assert.deepEqual(
    list.children.map((card) => card.dataset.videoId),
    ["fresh111111", "fresh222222"],
    "stale auto-refresh response must not overwrite the forced refresh result"
  );
});
