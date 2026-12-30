const assert = require("node:assert/strict");
const { readFileSync } = require("node:fs");
const { join } = require("node:path");
const { test } = require("node:test");
const { runInNewContext } = require("node:vm");
const {
  extensionDir,
  eventHook,
  createStorageArea,
  flush
} = require("./extension_harness.cjs");

const trackerPath = join(extensionDir, "youtube_tracker_sync.js");
const libraryPath = join(extensionDir, "youtube_tracker_lib.js");
const STORAGE_KEY = "yt_subs_tracker_v3";
const LEGACY_KEY = "yt_subs_tracker_v2";

function loadTrackerBridge({ stored = {}, local = {} } = {}) {
  const storage = createStorageArea(stored);
  const localValues = new Map(Object.entries(local).map(([key, value]) => [key, JSON.stringify(value)]));
  const localWrites = [];
  const runtimeMessage = eventHook();
  const windowListeners = new Set();
  const windowObject = {
    location: { origin: "https://www.youtube.com" },
    addEventListener(type, callback) {
      if (type === "message") windowListeners.add(callback);
    },
    removeEventListener(type, callback) {
      if (type === "message") windowListeners.delete(callback);
    },
    postMessage(data, origin) {
      if (origin !== this.location.origin) return;
      queueMicrotask(() => {
        for (const callback of [...windowListeners]) {
          callback({ source: windowObject, origin, data });
        }
      });
    }
  };
  let context;

  async function sendMessage(message) {
    if (message?.type !== "youtube_tracker_operation") {
      return { ok: false, error: "Unexpected tracker message." };
    }
    const tracker = context.WatchersYouTubeTracker;
    const current = tracker.normalize(storage.data[STORAGE_KEY]);
    if (message.operation === "get") return { ok: true, state: current };
    if (!tracker.canWrite(current)) return { ok: false, error: "Unsupported tracker revision." };
    const next = message.operation === "merge"
      ? tracker.merge(current, message.state)
      : tracker.mark(current, message.videoId, message.operation);
    const state = next || current;
    await storage.local.set({ [STORAGE_KEY]: state });
    return { ok: true, state };
  }

  context = {
    window: windowObject,
    URL,
    console,
    setTimeout,
    clearTimeout,
    localStorage: {
      getItem: (key) => localValues.has(key) ? localValues.get(key) : null,
      setItem: (key, value) => {
        localWrites.push(JSON.parse(value));
        localValues.set(key, String(value));
      },
      removeItem: (key) => localValues.delete(key)
    },
    chrome: {
      storage: { local: storage.local, onChanged: storage.onChanged },
      runtime: {
        sendMessage,
        onMessage: runtimeMessage
      }
    }
  };

  runInNewContext(readFileSync(libraryPath, "utf8"), context, { filename: libraryPath });
  runInNewContext(readFileSync(trackerPath, "utf8"), context, { filename: trackerPath });
  return {
    context,
    storage,
    localValues,
    localWrites,
    runtimeMessage,
    async request(operation, videoId) {
      return context.WatchersYouTubeTracker
        .createPageBridge(windowObject, windowObject.location.origin, 200)
        .request(operation, videoId);
    },
    localState(key = STORAGE_KEY) {
      return localValues.has(key) ? JSON.parse(localValues.get(key)) : null;
    }
  };
}

test("the YouTube page bridge auto-migrates legacy URL-keyed state into extension storage", async () => {
  const seenAt = Date.now() - 500;
  const ackAt = Date.now() - 400;
  const bridge = loadTrackerBridge({
    stored: {
      [STORAGE_KEY]: {
        data_revision: 1,
        entries: { aaaaaaaaaaa: { ack: 100 } }
      }
    },
    local: {
      [LEGACY_KEY]: {
        "https://www.youtube.com/watch?v=aaaaaaaaaaa": { seen: seenAt },
        bbbbbbbbbbb: { ack: ackAt }
      }
    }
  });
  await flush(8);

  const expected = {
    data_revision: 1,
    entries: {
      aaaaaaaaaaa: { ack: 100, seen: seenAt },
      bbbbbbbbbbb: { ack: ackAt }
    }
  };
  assert.deepEqual(bridge.storage.data[STORAGE_KEY], expected);
  assert.deepEqual(bridge.localState(), expected);
  assert.equal(bridge.localState(LEGACY_KEY), null);
});

test("userscript actions update canonical storage and popup changes flow back to the page", async () => {
  const bridge = loadTrackerBridge();
  await flush(8);

  const response = await bridge.request("seen", "aaaaaaaaaaa");
  assert.equal(response.ok, true);
  const seen = bridge.storage.data[STORAGE_KEY].entries.aaaaaaaaaaa;
  assert.ok(seen.seen > 0);
  assert.equal(seen.ack, seen.seen);

  await bridge.storage.local.set({
    [STORAGE_KEY]: {
      data_revision: 1,
      entries: {
        ...bridge.storage.data[STORAGE_KEY].entries,
        bbbbbbbbbbb: { ack: 123 }
      }
    }
  });
  await flush(4);
  assert.deepEqual(bridge.localState(), bridge.storage.data[STORAGE_KEY]);
});

test("a future or corrupt tracker revision is never overwritten by the page bridge", async () => {
  for (const data_revision of [2, 1.5, true]) {
    const bridge = loadTrackerBridge({
      stored: { [STORAGE_KEY]: { data_revision, entries: { aaaaaaaaaaa: { ack: 100 } } } }
    });
    await flush(6);
    const original = bridge.storage.data[STORAGE_KEY];
    const response = await bridge.request("seen", "bbbbbbbbbbb");
    assert.ok(response === null || response.ok === false);
    assert.deepEqual(bridge.storage.data[STORAGE_KEY], original);
  }
});
